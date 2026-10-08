/**
 * @file ThreadPool.cpp
 * @brief 固定线程池与进程默认池的实现细节
 *
 * 建议对照 ThreadPool.h 顶部「心智模型」一起看：
 *   调用方 submit → 任务入队 → 工人被 cv_ 唤醒 → 取出执行 → future 就绪
 */

#include "simfw/ThreadPool.h"

#include <stdexcept>

namespace simfw {

ThreadPool::ThreadPool(std::size_t threadCount) : stop_(false) {
    // 0 个工人没有意义：没人干活，任务会永远堆在队列里
    if (threadCount == 0) {
        threadCount = 1;
    }
    workers_.reserve(threadCount);
    // 立刻启动 N 个线程；每个线程一进来就进入 workerLoop 阻塞等待
    for (std::size_t i = 0; i < threadCount; ++i) {
        workers_.emplace_back([this]() { workerLoop(); });
    }
}

ThreadPool::~ThreadPool() {
    // 1) 标记停止（持锁改 stop_，避免和 submit 竞态）
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    // 2) 叫醒所有可能还在 wait 的工人，让它们检查 stop_ 并决定退出
    cv_.notify_all();
    // 3) join：主线程卡在这里，直到每个工人都从 workerLoop return
    for (std::size_t i = 0; i < workers_.size(); ++i) {
        if (workers_[i].joinable()) {
            workers_[i].join();
        }
    }
}

std::size_t ThreadPool::threadCount() const {
    return workers_.size();
}

bool ThreadPool::stopped() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stop_;
}

void ThreadPool::workerLoop() {
    // 每个工人线程一辈子都在这个 for 循环里转
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            // 条件变量：没有任务且未停止时，释放锁并休眠；
            // 被 notify 或虚假唤醒后，重新判断谓词：
            //   stop_ == true  或  队列非空  → 醒着继续往下走
            cv_.wait(lock, [this]() { return stop_ || !tasks_.empty(); });

            // 停止且队列已空 → 本工人安全退出（析构路径）
            if (stop_ && tasks_.empty()) {
                return;
            }

            // 取出队首任务；锁还在手里，保证不会和别的工人抢同一个任务
            task = std::move(tasks_.front());
            tasks_.pop();
        }  // 这里解锁：执行任务时不要占着锁，否则别的工人无法取任务

        // 真正干活（可能较久）；异常会留在 packaged_task/future 里，由 get() 重抛
        task();
    }
}

ThreadPool &defaultThreadPool() {
    // 工人数策略（无硬性上限）：
    // - 默认池 = max(2, 逻辑核数 hardware_concurrency())
    // - 核数未知（返回 0）时用 2
    // - 自己 new ThreadPool(n) 时传几就建几个；n==0 会当成 1
    // 运行时可用 pool.threadCount() 查看当前工人数
    static const std::size_t kDefault =
        []() -> std::size_t {
            const unsigned hc = std::thread::hardware_concurrency();
            const std::size_t n = (hc == 0) ? 2u : static_cast<std::size_t>(hc);
            return (n < 2u) ? 2u : n;
        }();

    // C++ 静态局部变量：第一次进函数时构造，之后线程安全地复用同一对象
    static ThreadPool pool(kDefault);
    return pool;
}

}  // namespace simfw
