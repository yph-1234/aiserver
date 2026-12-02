#pragma once

#include <SimpleAmqpClient/SimpleAmqpClient.h>
#include <vector>
#include <mutex>
#include <memory>
#include <atomic>
#include <thread>
#include <iostream>
#include <chrono>
#include <functional>

// =========================================================================
// 生产者管理器：负责将消息发送到 RabbitMQ 的指定队列。
// 内部使用连接池（多个 Channel）来支持多线程高并发发送，并通过轮询机制负载均衡。
// =========================================================================
class MQManager {
public:
    // 单例模式：全局唯一实例
    static MQManager& instance() {
        static MQManager mgr;
        return mgr;
    }

    // 发送消息的核心方法：向指定的队列发送字符串消息
    void publish(const std::string& queue, const std::string& msg);

private:
    // 单个 RabbitMQ 连接节点
    struct MQConn {
        AmqpClient::Channel::ptr_t channel; // 实际负责通信的 channel（不是线程安全的）
        std::mutex mtx;                     // 保护该 channel 的互斥锁，确保同一时刻只有一个线程使用它
    };

    // 私有构造，默认创建 5 个连接
    MQManager(size_t poolSize = 5);

    // 禁用拷贝和赋值
    MQManager(const MQManager&) = delete;
    MQManager& operator=(const MQManager&) = delete;

    std::vector<std::shared_ptr<MQConn>> pool_; // 连接池
    size_t poolSize_;                           // 连接池大小
    std::atomic<size_t> counter_;               // 原子计数器，用于轮询（Round-Robin）选择连接
};

// =========================================================================
// 消费者线程池：负责从 RabbitMQ 拉取消息，并交给业务回调处理。
// =========================================================================
class RabbitMQThreadPool {
public:
    // 业务处理回调函数类型：接收一条消息内容，处理它
    using HandlerFunc = std::function<void(const std::string&)>;

    // 构造函数：传入 RabbitMQ 地址、监听的队列名、工作线程数、以及业务回调
    RabbitMQThreadPool(const std::string& host,
        const std::string& queue,
        int thread_num,
        HandlerFunc handler): 
        stop_(false),
        rabbitmq_host_(host),
        queue_name_(queue),
        thread_num_(thread_num),
        handler_(handler) {}

    void start();    // 启动所有工作线程
    void shutdown(); // 停止并等待所有线程退出

    ~RabbitMQThreadPool() {
        shutdown();  // 析构时自动关闭
    }

private:
    void worker(int id); // 每个线程的独立工作循环

private:
    std::vector<std::thread> workers_; // 工作线程列表
    std::atomic<bool> stop_;           // 停止标志（原子操作，线程安全）
    std::string queue_name_;           // 监听的队列名
    int thread_num_;                   // 线程数量
    std::string rabbitmq_host_;        // RabbitMQ 服务器地址
    HandlerFunc handler_;              // 业务处理回调
};