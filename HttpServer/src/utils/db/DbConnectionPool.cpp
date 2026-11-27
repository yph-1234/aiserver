#include "../../../include/utils/db/DbConnectionPool.h"
#include "../../../include/utils/db/DbException.h"
#include <muduo/base/Logging.h>

namespace http
{
namespace db
{

// ── PoolDeleter + returnConnection ────────────────────────────
// PoolDeleter就是把连接归还
void PoolDeleter::operator()(DbConnection* conn) const
{
    pool->returnConnection(conn);
}

void DbConnectionPool::returnConnection(DbConnection* conn)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto now = std::chrono::steady_clock::now();
    // LIFO: 业务归还到 deque 尾部，尾部保持为热连接区域
    connections_.push_back({std::unique_ptr<DbConnection, PoolDeleter>(conn, PoolDeleter{this}),
                            now,//业务归还时间
                            now});//最后一次探活时间
    cv_.notify_one();//通知一个线程来取链接
}

// ── 初始化 ────────────────────────────────────────────────────

void DbConnectionPool::init(const std::string& host,
                          const std::string& user,
                          const std::string& password,
                          const std::string& database,
                          size_t poolSize)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_)
    {
        return;
    }

    host_     = host;
    user_     = user;
    password_ = password;
    database_ = database;
    //初始化创建连接并放入连接队列
    for (size_t i = 0; i < poolSize; ++i)
    {
        auto now = std::chrono::steady_clock::now();
        connections_.push_back({createConnection(), now, now});
    }

    initialized_ = true;
    LOG_INFO << "Database connection pool initialized with " << poolSize << " connections (LIFO)";
}
//构造函数里启动一个后台线程：定期检查连接池里的连接是否还活着
DbConnectionPool::DbConnectionPool()
{
    checkThread_ = std::thread(&DbConnectionPool::checkConnections, this);
}

DbConnectionPool::~DbConnectionPool()
{
    stop_ = true;
    if (checkThread_.joinable())
    {
        checkThread_.join();//阻塞等待checkThread_结束
    }

    // 唯一真正释放连接的地方：release 绕过 PoolDeleter，再 delete 裸指针
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& entry : connections_)//遍历队列
    {
        DbConnection* raw = entry.conn.release();//release() 的作用：把 unique_ptr 的内部裸指针交出来，同时让 unique_ptr 变成空，不调用删除器
        delete raw;//真正释放连接
    }
    connections_.clear();
    LOG_INFO << "Database connection pool destroyed";
}

// ── createConnection / spawnReplacement ──────────────────────

std::unique_ptr<DbConnection, PoolDeleter> DbConnectionPool::createConnection()
{
    return std::unique_ptr<DbConnection, PoolDeleter>(
        new DbConnection(host_, user_, password_, database_),
        PoolDeleter{this});
}

std::unique_ptr<DbConnection, PoolDeleter> DbConnectionPool::spawnReplacement()
{
    return createConnection();
}

// ── 获取连接（LIFO：总是取尾部热连接）─────────────────────────

std::unique_ptr<DbConnection, PoolDeleter> DbConnectionPool::getConnection()
{
    std::unique_ptr<DbConnection, PoolDeleter> conn;
    {
        std::unique_lock<std::mutex> lock(mutex_);

        while (connections_.empty())//如果连接为空
        {
            if (!initialized_)//未初始化
            {
                throw DbException("Connection pool not initialized");
            }
            LOG_INFO << "Waiting for available connection...";
            // 带超时等待：避免连接耗尽时业务线程永久阻塞，超时则快速失败
            if (cv_.wait_for(lock, acquireTimeout_,
                             [this] { return !connections_.empty(); }))//5s等待连接
            {
                break;  // 谓词为真：有可用连接
            }
            // 超时仍无可用连接
            throw DbException("Timeout acquiring database connection from pool");
        }

        // LIFO: 从尾部取（最后归还的 = 最热的）
        conn = std::move(connections_.back().conn);
        connections_.pop_back();
    }

    try
    {
        if (!conn->ping())//如果连接死了
        {
            LOG_WARN << "Connection lost, attempting to reconnect...";
            try
            {
                conn->reconnect();
            }
            catch (const std::exception& e)
            {
                LOG_ERROR << "Reconnect failed: " << e.what() << ", replacing with new connection";
                // PoolDeleter returns connections to the pool; discard the failed one instead.
                delete conn.release();
                conn = spawnReplacement();//创建一个新连接
            }
        }

        return conn;
    }
    //如果有conn，把 conn 放回池中，是为了避免“获取连接过程中出错，连接却从池里消失”。
    catch (const std::exception& e)
    {
        LOG_ERROR << "Failed to get connection: " << e.what();
        if (conn)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto now = std::chrono::steady_clock::now();
            connections_.push_back({std::move(conn), now, now});
            cv_.notify_one();
        }
        throw;
    }
}

// ── 健康检查：时间戳过滤 + 采样上限 + 坏连接替换 ───────────────

void DbConnectionPool::checkConnections()
{
    while (!stop_)
    {
        for (int i = 0; i < 60 && !stop_; ++i)
        {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
        if (stop_) break;

        try
        {
            int checked = 0;
            size_t i = 0;

            // deque 头部是冷连接，尾部是热连接；健康检查只扫描冷端。
            while (checked < maxCheckPerRound_ && !stop_)
            {
                ConnEntry entry;
                size_t insertIndex = 0;

                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (i >= connections_.size()) break;

                    auto now = std::chrono::steady_clock::now();
                    auto idle = now - connections_[i].lastReturned;//现在的时间-归还时间
                    //现在的时间-归还时间<保活阈值时间
                    if (idle < idleThreshold_)
                    {
                        break;  // 冷端都不够冷，后面的连接更不需要探活
                    }
                    //冷端够冷则往下执行
                    //现在的时间-最后一次探活时间
                    auto sinceCheck = now - connections_[i].lastChecked;
                    if (sinceCheck < healthCheckInterval_)//小于探活空闲时间
                    {
                        ++i;    // 仍是冷连接，但刚探活过，继续看下一个冷连接
                        continue;
                    }

                    // 保序摘出待检查连接，不触碰尾部热连接。
                    insertIndex = i;
                    entry = std::move(connections_[i]);//拿到需要探活的对象
                    connections_.erase(connections_.begin() + i);// 从 deque 里删掉第 i 个位置
                }
                // 探活
                // 锁外 ping，不阻塞业务线程
                if (!entry.conn->ping())//如果死了就尝试重连
                {
                    try
                    {
                        entry.conn->reconnect();
                        LOG_INFO << "Connection reconnected successfully";
                    }
                    catch (const std::exception& e)
                    {
                        LOG_ERROR << "Reconnect failed, replacing: " << e.what();
                        // PoolDeleter returns connections to the pool; discard the failed one instead.
                        delete entry.conn.release();
                        entry.conn = spawnReplacement();
                    }
                }

                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    entry.lastChecked = std::chrono::steady_clock::now();
                    if (insertIndex > connections_.size())
                    {
                        insertIndex = connections_.size();
                    }
                    //把连接插回原位置。用 insert 而不是 push_back，是为了保持 deque 的“冷→热”顺序
                    connections_.insert(connections_.begin() + insertIndex, std::move(entry));
                    cv_.notify_one();
                }

                ++checked;
                ++i;
            }
        }
        catch (const std::exception& e)
        {
            LOG_ERROR << "Error in check thread: " << e.what();
        }
    }
}

} // namespace db
} // namespace http
