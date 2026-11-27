#include "../../include/utils/ThreadPool.h"

namespace http {
namespace utils {

ThreadPool::ThreadPool(size_t numThreads) {
    for (size_t i = 0; i < numThreads; ++i) {
        workers_.emplace_back([this] {
            for (;;) {
                std::function<void()> task;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    //不停止且任务为空就释放锁等待
                    cv_.wait(lock, [this] { return stop_ || !tasks_.empty(); });//如果停止或者任务非空就持锁不等待，往下走
                    if (stop_ && tasks_.empty()) return;//停止且任务为空直接返回
                    task = std::move(tasks_.front());
                    tasks_.pop();
                }
                task();
            }
        });
    }
}

ThreadPool::~ThreadPool() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();//唤醒所有线程
    for (auto& worker : workers_) {
        if (worker.joinable()) worker.join();//阻塞等待所有任务完成
    }
}

} // namespace utils
} // namespace http