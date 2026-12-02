#include"../include/AIUtil/MQManager.h"

// ------------------- MQManager -------------------
MQManager::MQManager(size_t poolSize)
    : poolSize_(poolSize), counter_(0) {  // 1. 初始化成员变量
    for (size_t i = 0; i < poolSize_; ++i) {
        auto conn = std::make_shared<MQConn>();
        
        // 2. 创建 RabbitMQ 连接（Channel）
        // 参数：主机名, 端口, 用户名, 密码, 虚拟主机路径
        conn->channel = AmqpClient::Channel::Create("localhost", 5672, "guest", "guest", "/");

        // 3. 放进池子
        pool_.push_back(conn);
    }
}

void MQManager::publish(const std::string& queue, const std::string& msg) {
    //原子操作 fetch_add(1) 实现轮询（负载均衡）
    //对poolsize取余，index属于0~poolsize-1
    size_t index = counter_.fetch_add(1) % poolSize_;//fetch_add(1) 是原子操作，把 counter_ 的值 +1，同时返回加 1 之前的值。
    auto& conn = pool_[index];

    std::lock_guard<std::mutex> lock(conn->mtx);
    auto message = AmqpClient::BasicMessage::Create(msg);
    conn->channel->BasicPublish("", queue, message);//Exchange（交换机）名称、队列（路由键）、消息体
}

// ------------------- RabbitMQThreadPool -------------------

void RabbitMQThreadPool::start() {
    for (int i = 0; i < thread_num_; ++i) {
        workers_.emplace_back(&RabbitMQThreadPool::worker, this, i);
    }
}

void RabbitMQThreadPool::shutdown() {
    stop_ = true;
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
}

void RabbitMQThreadPool::worker(int id) {
    try {
        // ============================================================
        // 1. 建立连接：每个线程独立一个 Channel
        //    RabbitMQ 的 Channel 不是线程安全的，多线程共享会协议错乱，
        //    所以每个 worker 线程自己建连接，互不干扰。
        //    参数：主机, 端口(5672), 用户名, 密码, vhost("/")
        // ============================================================
        auto channel = AmqpClient::Channel::Create(rabbitmq_host_, 5672, "guest", "guest", "/");

        // ============================================================
        // 2. 声明队列（幂等：不存在就创建，存在就忽略）
        //    DeclareQueue(queue, passive, durable, exclusive, auto_delete)
        //      passive     = false  -> 不检查是否存在，直接声明
        //      durable     = true   -> 队列持久化（RabbitMQ 重启后队列还在）
        //      exclusive   = false  -> 非排他（允许多个消费者连接同一队列）
        //      auto_delete = false  -> 没有消费者时不自动删除队列
        // ============================================================
        channel->DeclareQueue(queue_name_, false, true, false, false);

        // ============================================================
        // 3. 创建消费者，订阅队列
        //    BasicConsume(queue, consumer_tag, no_local, no_ack, exclusive)
        //      queue_name_ = 队列名
        //      ""          = 空标签，让 RabbitMQ 自动生成唯一 consumer_tag
        //      no_local    = true   -> 不接收本连接自己发布的消息
        //      no_ack      = false  -> 手动 ACK！（处理完才确认，防丢消息）
        //      exclusive   = false  -> 非排他
        //
        //    ⚠️ 曾经踩过的坑（见代码上方原注释）：
        //    如果 exclusive 传 true，多个 worker 线程同时订阅同一个队列，
        //    第 2 个及以后的连接会报错：
        //      403 ACCESS_REFUSED - queue 'sql_queue' in vhost '/' in exclusive use
        //    排他队列只允许一个连接消费，所以必须传 false。
        // ============================================================
        std::string consumer_tag = channel->BasicConsume(queue_name_, "", true, false, false);

        // ============================================================
        // 4. 设置 QoS（服务质量 / 预取数量）
        //    BasicQos(consumer_tag, prefetch_count = 1)
        //    告诉 RabbitMQ：“我手里最多同时放 1 条未 ACK 的消息。”
        //    处理完（ACK）一条，才会再给我推下一条。
        //
        //    作用：公平分发（Fair Dispatch）
        //    - 不设 QoS：RabbitMQ 会把队列里的消息一次性"批发"给第一个空闲消费者，
        //      导致某个线程忙死、其他线程闲死。
        //    - 设 QoS=1：每个线程均匀分到消息，负载均衡。
        // ============================================================
        channel->BasicQos(consumer_tag, 1);

        // ============================================================
        // 5. 消费主循环
        //    只要没收到 stop_ 信号，就一直拉消息、处理、ACK。
        // ============================================================
        while (!stop_) {
            AmqpClient::Envelope::ptr_t env;  // 消息信封（含消息体 + 投递标签）

            // BasicConsumeMessage：拉一条消息，最多阻塞 500ms
            //   - 有消息：返回 true，env 填充
            //   - 500ms 没消息：返回 false
            //
            // ⚠️ 为什么要设 500ms 超时？
            // 如果不设超时（无限阻塞），线程会死在网络等待上。
            // 服务器要 shutdown 时，stop_ = true 了，但线程还在等消息，
            // join() 会永远卡住。设 500ms，每 0.5 秒醒来检查一次 stop_，
            // 实现优雅退出。
            bool ok = channel->BasicConsumeMessage(consumer_tag, env, 500);

            if (ok && env) {
                // 提取消息体（字符串）
                std::string msg = env->Message()->Body();

                // 调用业务回调处理消息（比如执行 SQL）
                // 注意：如果 handler_ 抛异常，下面的 BasicAck 不会执行，
                //       RabbitMQ 会把这条消息重新投递给其他消费者 -> 消息不丢
                handler_(msg);

                // 手动 ACK：告诉 RabbitMQ "这条我处理完了，可以删除"
                // 只有 ACK 后，RabbitMQ 才会从队列里彻底移除这条消息
                channel->BasicAck(env);
            }
        }

        // ============================================================
        // 6. 优雅退出：取消订阅
        //    告诉 RabbitMQ "我不干了"，停止推送消息，
        //    释放 consumer_tag 对应的服务端资源。
        // ============================================================
        channel->BasicCancel(consumer_tag);

    } catch (const std::exception& e) {
        // ============================================================
        // 7. 异常兜底
        //    连接失败、网络断开、协议错误都会抛异常。
        //    这里只打日志不重新抛，避免一个线程挂了影响整个进程。
        //    但这个线程就此退出，不再消费消息（可以考虑重连逻辑）。
        // ============================================================
        std::cerr << "Thread " << id << " exception: " << e.what() << std::endl;
    }
}
