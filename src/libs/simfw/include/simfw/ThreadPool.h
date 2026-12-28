#pragma once

/**
 * @file ThreadPool.h
 * @brief 进程内通用「固定大小」线程池
 *
 * ============================================================================
 * 一句话理解
 * ============================================================================
 * 程序启动后，提前创建 N 个「工人线程」一直待命。
 * 谁有活（函数）就 submit 扔进公共任务队列；
 * 哪个工人空闲就从队列拿一个活干。
 * submit 立刻返回一个 future（欠条），调用方以后用 future.get() 取结果。
 *
 * ============================================================================
 * 最小用法
 * ============================================================================
 *   auto fut = simfw::defaultThreadPool().submit([](int x){ return x * 2; }, 21);
 *   int y = fut.get();   // 这里阻塞，直到工人算完；y == 42
 *
 * 或自己建池：
 *   simfw::ThreadPool pool(4);   // 4 个工人（无硬性上限，传几就建几个）
 *   auto fut = pool.submit(myFunc, arg1, arg2);
 *
 * 默认池工人数：max(2, std::thread::hardware_concurrency())；
 * hardware_concurrency()==0 时按 2。类本身没有「最大工人数」上限。
 *
 * ============================================================================
 * 和「每次 new std::thread」的区别
 * ============================================================================
 * - 线程池：工人复用，避免频繁创建/销毁线程的开销
 * - 临时线程：用完就没，创建成本高，也不方便统一生命周期管理
 *
 * ============================================================================
 * 本工程谁在用
 * ============================================================================
 * - Radar::performScan()：每次扫描给每个飞机目标 submit 一个探测任务，
 *   然后 future.get() 等全部算完，再 scheduleAt 下一次扫描
 * - 插件可通过 ctx.threadPool() 拿到同一个默认池
 */

#include "simfw/Export.h"
#include "simfw/PluginScope.h"

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace simfw {

/**
 * @brief 固定大小工作线程池。
 *
 * 内部结构（读代码时按这个心智模型）：
 *
 *   [调用线程] --submit--> [tasks_ 队列] <--取任务-- [workers_ 工人线程们]
 *                |                                      |
 *                +--返回 future-------------------------+
 *                   （工人算完后，future 才有值）
 *
 * 线程安全：任意线程都可同时 submit；队列操作由 mutex_ 保护。
 */
class SIMFW_API ThreadPool {
public:
    /**
     * @brief 创建并启动 threadCount 个工作线程。
     * @param threadCount 工人数量；传 0 会当成 1（至少要有一个工人）
     *
     * 构造函数返回时，工人已经在跑 workerLoop()，卡在「等任务」上。
     */
    explicit ThreadPool(std::size_t threadCount);

    /**
     * @brief 析构：不再接收新任务，丢掉还没开始的任务，等正在跑的那一个结束。
     *
     * 工人的退出条件是「已经停止，并且队列是空的」。若析构时只设停止标志、
     * 不清队列，工人会把剩下的任务全部拿去执行；其中只要有一个卡住，join 就不返回。
     * 因此析构先把队列拿走。被丢掉的任务不会执行，对应的 future::get()
     * 会抛 std::future_error（broken_promise）。已经在跑的任务会跑完。
     * 析构后不可再 submit。
     */
    ~ThreadPool(void);

    ThreadPool(const ThreadPool &) = delete;
    ThreadPool &operator=(const ThreadPool &) = delete;

    /** @brief 当前工人线程数量。 */
    std::size_t threadCount(void) const;

    /**
     * @brief 丢掉还没开始、且属于 pluginId 的任务。
     * 已经在跑的不动。空 id 什么都不丢，避免误伤宿主任务。
     */
    std::size_t dropQueuedFor(const std::string &pluginId);

    /**
     * @brief 等到属于 pluginId 的任务都跑完。
     * timeoutMs < 0 一直等。超时返回 false。空 id 直接返回 true。
     */
    bool waitOwnerIdle(const std::string &pluginId, int timeoutMs);

    /** @brief 还排在队列里、没开始执行的任务数。 */
    std::size_t queuedTasks(void) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return tasks_.size();
    }

    /** @brief 是否已进入停止流程（通常只在析构时为 true）。 */
    bool stopped(void) const;

    /**
     * @brief 把「可调用对象 + 参数」打包成任务，丢进队列，立刻返回 future。
     *
     * 步骤拆解：
     * 1) 用 std::bind 把 f 和 args 绑成「无参可调用」
     * 2) 用 packaged_task 包一层，这样执行完能把返回值塞进关联的 future
     * 3) 把「执行 packaged_task」这个动作放进 tasks_ 队列
     * 4) notify_one 叫醒一个正在 wait 的工人
     * 5) 把 future 还给调用方；调用方稍后 .get() 取结果
     *
     * @tparam F     可调用类型（函数指针 / 成员函数指针 / lambda / 函数对象等）
     * @tparam Args  传给 f 的实参类型包（可为空）
     * @param f      要在工人线程执行的可调用对象（按完美转发传入）
     * @param args   传给 f 的实参列表（0 个或多个；由 std::bind 绑定，执行时再调用 f）
     * @return       std::future<返回值类型>；对 void 函数则是 future<void>
     * @throws       std::runtime_error 若池已 stop 仍 submit
     *
     * 常见写法（四种，效果等价，任选一种）：
     *
     *   // ① 无参 lambda：参数写进闭包捕获列表
     *   pool.submit([a, b](void) { return a + b; });
     *
     *   // ② 带形参 lambda + submit 后面跟实参
     *   pool.submit([](int a, int b) { return a + b; }, 1, 2);
     *
     *   // ③ 函数指针 / 静态成员函数指针 + 实参
     *   pool.submit(&Radar::detectOneTarget, lat, lon, range, snap);
     *
     *   // ④ 先 std::bind 再 submit（submit 只收一个可调用对象）
     *   pool.submit(std::bind(&Radar::detectOneTarget, lat, lon, range, snap));
     */
    template <typename F, typename... Args>
    auto submit(F &&f, Args &&... args)
        -> std::future<std::invoke_result_t<F, Args...>> {
        // R = 任务函数的返回类型（例如 ScanResult、int、void…）
        using R = std::invoke_result_t<F, Args...>;

        // packaged_task<R()>：执行后把 R 类型结果写入内部共享状态，
        // 与之关联的 future 才能 get 到值。
        // 用 shared_ptr 是因为要放进 std::function 队列，且工人线程稍后才执行。
        auto task = std::make_shared<std::packaged_task<R()>>(
            std::bind(std::forward<F>(f), std::forward<Args>(args)...));

        // 先拿到 future（欠条），再把真正干活的 lambda 入队
        std::future<R> fut = task->get_future();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) {
                throw std::runtime_error("ThreadPool: submit on stopped pool");
            }
            // 队列里存的是「无参 void()」：工人只负责调用，不关心返回值类型
            PoolTask item;
            item.owner = activePlugin();
            item.fn = [task](void) { (*task)(); };
            tasks_.push(std::move(item));
        }
        cv_.notify_one();  // 只叫醒一个工人即可（一个任务只需一人领）
        return fut;        // 注意：这里不阻塞；阻塞发生在调用方 fut.get()
    }

private:
    /** @brief 每个工人线程的主循环：等任务 → 取任务 → 执行 → 再等。 */
    void workerLoop(void);

    struct PoolTask {
        std::string owner;
        std::function<void()> fn;
    };

    std::vector<std::thread> workers_;        ///< 固定数量的工人线程
    std::queue<PoolTask> tasks_;              ///< 待办任务队列（FIFO）
    std::map<std::string, int> running_;      ///< 正在执行的、按插件 id 计数
    mutable std::mutex mutex_;                ///< 保护 tasks_、running_ 与 stop_
    std::condition_variable cv_;              ///< 「有新任务 / 要停止」时唤醒工人
    std::condition_variable idleCv_;          ///< 某个插件的在跑任务归零时叫醒等待方
    bool stop_;                               ///< true 后不再收新任务，工人排空后退出
};

/**
 * @brief 进程级默认线程池（懒创建单例）。
 *
 * - 第一次调用时创建，之后永远返回同一实例
 * - 工人数 ≈ CPU 核数
 * - 生命周期跟进程走；不要手动 delete
 * - 进程退出时也不析构。DLL 卸载阶段再 join 工人会和加载器锁卡死
 *
 * Radar / 插件应优先用这个，避免到处 new 自己的池。
 */
SIMFW_API ThreadPool &defaultThreadPool(void);

}  // namespace simfw
