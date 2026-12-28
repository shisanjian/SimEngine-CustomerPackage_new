/**
 * @file ThreadPool.cpp
 * @brief 固定线程池与进程默认池的实现细节
 *
 * 建议对照 ThreadPool.h 顶部「心智模型」一起看：
 *   调用方 submit → 任务入队 → 工人被 cv_ 唤醒 → 取出执行 → future 就绪
 */

#include "simfw/ThreadPool.h"

#include <chrono>
#include <stdexcept>
#include <vector>

namespace simfw {

ThreadPool::ThreadPool(std::size_t threadCount) : stop_(false) {
    // 0 个工人没有意义：没人干活，任务会永远堆在队列里
    if (threadCount == 0) {
        threadCount = 1;
    }
    workers_.reserve(threadCount);
    // 立刻启动 N 个线程；每个线程一进来就进入 workerLoop 阻塞等待
    for (std::size_t i = 0; i < threadCount; ++i) {
        workers_.emplace_back([this](void) { workerLoop(); });
    }
}

ThreadPool::~ThreadPool(void) {
    // 先把没开始的任务从队列拿出来。工人看到「已停止且队列空」才会退出；
    // 若留在队列里，析构期间它们仍会被执行。
    std::queue<PoolTask> dropped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
        std::swap(tasks_, dropped);
    }
    cv_.notify_all();
    // 在 join 之前丢掉这些任务，让还在 future::get() 上等待的调用方立刻得到 broken_promise，
    // 而不是跟着正在跑的那个任务一起干等。packaged_task 析构时写入 broken_promise。
    dropped = std::queue<PoolTask>();
    for (std::size_t i = 0; i < workers_.size(); ++i) {
        if (workers_[i].joinable()) {
            workers_[i].join();
        }
    }
}

std::size_t ThreadPool::threadCount(void) const {
    return workers_.size();
}

bool ThreadPool::stopped(void) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stop_;
}

std::size_t ThreadPool::dropQueuedFor(const std::string &pluginId) {
    if (pluginId.empty()) {
        return 0;
    }
    std::vector<PoolTask> dropped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::queue<PoolTask> keep;
        while (!(tasks_.empty())) {
            PoolTask item = std::move(tasks_.front());
            tasks_.pop();
            if (item.owner == pluginId) {
                dropped.push_back(std::move(item));
            } else {
                keep.push(std::move(item));
            }
        }
        tasks_.swap(keep);
    }
    return dropped.size();
}

bool ThreadPool::waitOwnerIdle(const std::string &pluginId, int timeoutMs) {
    if (pluginId.empty()) {
        return true;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    const auto idle = [this, &pluginId](void) {
        const std::map<std::string, int>::const_iterator it = running_.find(pluginId);
        return (it == running_.end()) || (it->second <= 0);
    };
    if (timeoutMs < 0) {
        idleCv_.wait(lock, idle);
        return true;
    }
    return idleCv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), idle);
}

void ThreadPool::workerLoop(void) {
    // 每个工人线程一辈子都在这个 for 循环里转
    while (1) {
        PoolTask task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            // 条件变量：没有任务且未停止时，释放锁并休眠；
            // 被 notify 或虚假唤醒后，重新判断谓词：
            //   stop_ == true  或  队列非空  → 醒着继续往下走
            cv_.wait(lock, [this](void) { return stop_ || !(tasks_.empty()); });

            // 停止且队列已空 → 本工人安全退出（析构路径）
            if ((stop_) && (tasks_.empty())) {
                return;
            }

            // 取出队首任务；锁还在手里，保证不会和别的工人抢同一个任务
            task = std::move(tasks_.front());
            tasks_.pop();
            if (!(task.owner.empty())) {
                running_[task.owner] += 1;
            }
        }  // 这里解锁：执行任务时不要占着锁，否则别的工人无法取任务

        // 真正干活（可能较久）；异常会留在 packaged_task/future 里，由 get() 重抛
        try {
            if (task.fn) {
                task.fn();
            }
        } catch (...) {
            // 单个任务的异常不能把工人线程带走
        }
        if (!(task.owner.empty())) {
            std::lock_guard<std::mutex> lock(mutex_);
            const std::map<std::string, int>::iterator it = running_.find(task.owner);
            if (it != running_.end()) {
                it->second -= 1;
                if (it->second <= 0) {
                    running_.erase(it);
                }
            }
            idleCv_.notify_all();
        }
    }
}

ThreadPool &defaultThreadPool(void) {
    // 工人数策略（无硬性上限）：
    // - 默认池 = max(2, 逻辑核数 hardware_concurrency())
    // - 核数未知（返回 0）时用 2
    // - 自己 new ThreadPool(n) 时传几就建几个；n==0 会当成 1
    // 运行时可用 pool.threadCount() 查看当前工人数
    static const std::size_t kDefault =
        [](void) -> std::size_t {
            const unsigned hc = std::thread::hardware_concurrency();
            const std::size_t n = (hc == 0) ? 2U : static_cast<std::size_t>(hc);
            return (n < 2U) ? 2U : n;
        }();

    // 故意用堆上的对象，且从不 delete。
    // 若写成函数内的静态 ThreadPool，进程退出时 ExitProcess 会先拆掉其它线程，
    // 再在 libsimfw 的 DLL_PROCESS_DETACH 里析构它。析构要 join 工人，那些线程
    // 已经不在了，join 会永久等下去，加载器锁不放开，taskkill 也杀不掉。
    // 池占用的内存和线程由操作系统在进程结束时回收。
    static ThreadPool *pool = new ThreadPool(kDefault);
    return *pool;
}

}  // namespace simfw
