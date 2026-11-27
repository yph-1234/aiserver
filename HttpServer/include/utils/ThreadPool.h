#pragma once
#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <type_traits>
#include <stdexcept>

namespace http {
namespace utils {

class ThreadPool {
public:
    explicit ThreadPool(size_t numThreads);
    ~ThreadPool();

    // 提交任务，返回 future 用于获取结果
    template<class F>//F 是模板参数，代表任意可调用类型
    //F&& 是转发引用，可以同时接收左值和右值|auto ... -> std::future<...>尾置返回类型
    auto enqueue(F&& f) -> std::future<typename std::invoke_result_t<F>>;//std::invoke_result_t<F, Args...> 表示“用 Args... 调用 F 的返回类型”

    size_t threadCount() const { return workers_.size(); }
    //禁止拷贝构造和拷贝赋值
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

private:
    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> tasks_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = false;
};

// 模板实现必须在头文件中
template<class F>
auto ThreadPool::enqueue(F&& f) -> std::future<typename std::invoke_result_t<F>> {
    using return_type = typename std::invoke_result_t<F>;
    //packaged_task<return_type()>(f)	把 f 和内部 promise 绑在一起，可以用get_future拿到结果
    auto task = std::make_shared<std::packaged_task<return_type()>>(//packaged不可以拷贝，只能move，用shared就可以拷贝了
        std::forward<F>(f)
    );
    std::future<return_type> res = task->get_future();//从内部 promise 拿 future，返回给调用方
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stop_) throw std::runtime_error("ThreadPool is stopped");
        //task要放到tasks里面，tasks是function包装的，必须可以拷贝，所以用shared包装
        tasks_.emplace([task]() { (*task)(); });//工作线程执行：调 f()，返回值/异常塞进 promise
    }
    cv_.notify_one();
    return res;
}

} // namespace utils
} // namespace http