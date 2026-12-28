/**
 * @file ThreadTests.cpp
 * @brief 验收协议 1.5 多线程处理。
 *
 * 用 simfw::ThreadPool 检查：能创建工人、工人可以连续做多件任务、互不依赖的任务可以重叠、
 * 能查到排队数、一个任务抛错后后面的任务仍能做、析构时丢掉还没开始的任务并等正在执行的任务结束。
 * 协议里的「进程退出」在这里对应线程池析构。线程池没有另外的停止接口。
 */

#include "LoggerGuard.h"       // 进程退出前先关日志
#include "simfw/ThreadPool.h"  // 被测的线程池

#include <gtest/gtest.h>

#include <atomic>     // 多个线程同时改的计数和开关
#include <chrono>     // 让任务睡一会儿，才能看出它们重叠
#include <future>     // submit 返回的 future，用来等待结果
#include <mutex>      // 保护线程编号集合
#include <set>        // 统计实际用到了几个不同的工人
#include <stdexcept>  // 故意抛出的运行时错误
#include <thread>     // 线程编号和睡眠
#include <vector>     // 保存多次提交返回的 future

/**
 * @brief 任务能提交并执行，同一个工人可以连续做多件任务。
 *
 * 只建 2 个工人，却提交 6 件任务。6 件都能做完，说明工人做完一件会再取下一件。
 * 实际出现的线程编号不能多于 2 个。
 */
TEST(AccThread, SubmitAndReuseWorkers) {
    SCOPED_TRACE("线程与任务管理");
    simfw::ThreadPool pool(2);                        // 创建 2 个工人线程
    EXPECT_EQ(pool.threadCount(), 2U);                // 查询到的工人数应是 2
    std::mutex mu;                                    // 下面多个工人会同时往 ids 里插编号
    std::multiset<std::thread::id> ids;               // 允许同一个编号出现多次，用来数“做了 6 次”
    std::vector<std::future<void>> futs;              // 每件任务一个 future
    for (int i = 0; i < 6; ++i) {
        futs.push_back(pool.submit([&](void) {           // 把任务交给线程池
            std::lock_guard<std::mutex> lock(mu);    // 同一时刻只有一个任务能改 ids
            ids.insert(std::this_thread::get_id());  // 记下是哪个工人做的
        }));
    }
    for (std::size_t i = 0; i < futs.size(); ++i) {
        futs[i].get();                               // 等到这一件做完；如果任务抛错，get 会把异常带出来
    }
    EXPECT_EQ(ids.size(), 6U);                       // 6 件都执行了
    EXPECT_LE(std::set<std::thread::id>(ids.begin(), ids.end()).size(), 2U);  // 不同工人不超过 2 个
    EXPECT_GE(std::set<std::thread::id>(ids.begin(), ids.end()).size(), 1U);  // 至少有一个工人干活
}

/**
 * @brief 互不依赖的任务可以同时执行，并且都能做完。
 *
 * 4 个工人各领一件要睡 80 毫秒的任务。如果它们真的重叠，同一时刻正在做的数量峰值至少是 2。
 */
TEST(AccThread, IndependentTasksOverlap) {
    SCOPED_TRACE("并发执行与同步");
    simfw::ThreadPool pool(4);
    std::atomic<int> inflight(0);                    // 当前正在执行的任务数
    std::atomic<int> peak(0);                        // 看到过的最大重叠数
    std::vector<std::future<void>> futs;
    for (int i = 0; i < 4; ++i) {
        futs.push_back(pool.submit([&](void) {
            const int now = inflight.fetch_add(1) + 1;  // 进入任务：正在做的数量加 1，并拿到加完后的值
            int seen = peak.load();
            while ((now > seen) && (!(peak.compare_exchange_weak(seen, now)))) {
                // 别的任务可能同时在改峰值。比较并交换失败就用最新的 seen 再试。
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(80));  // 停住，让其它工人有机会重叠
            inflight.fetch_sub(1);                  // 离开任务
        }));
    }
    for (std::size_t i = 0; i < futs.size(); ++i) {
        futs[i].get();                               // 四件都要做完
    }
    EXPECT_GE(peak.load(), 2);                       // 至少有两件曾经同时在做
}

/**
 * @brief 能查到工人数量和排队数。一个任务失败后，工人还在，后面的任务照常执行。
 */
TEST(AccThread, QueryQueueAndIsolateTaskFailure) {
    SCOPED_TRACE("运行监控与异常处理");
    simfw::ThreadPool pool(1);                       // 只有 1 个工人，后面的任务才会在队列里等
    std::atomic<bool> hold(true);                    // true 时第一件任务一直循环等待
    std::atomic<bool> entered(false);                // 第一件任务已经开始
    auto blocker = pool.submit([&](void) {
        entered.store(true);                        // 告诉测试线程：工人已经进了这件任务
        while (hold.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));  // 占住唯一的工人
        }
    });
    for (int i = 0; (i < 50) && (!(entered.load())); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));  // 最多等约 250 毫秒，直到任务真正开始
    }
    ASSERT_TRUE(entered.load());                     // 没开始就不能判断“后面的任务在排队”
    auto queued = pool.submit([](void) { return 1; });   // 工人还被占着，这件应进队列
    EXPECT_EQ(pool.threadCount(), 1U);               // 工人数仍是 1
    EXPECT_GE(pool.queuedTasks(), 1U);               // 至少能看到 1 件在排队
    hold.store(false);                               // 放开第一件任务
    blocker.get();                                   // 等到它结束
    EXPECT_EQ(queued.get(), 1);                      // 排队的那件随后得到结果 1

    auto bad = pool.submit([](void) -> int { throw std::runtime_error("任务失败"); });  // 故意失败
    auto good = pool.submit([](void) { return 7; });     // 失败之后再提交一件正常任务
    EXPECT_EQ(good.get(), 7);                        // 正常任务不受前面那件失败的影响
    EXPECT_THROW(bad.get(), std::runtime_error);    // 取失败任务的结果时，异常会在这里抛出
    auto after = pool.submit([](void) { return 9; });    // 再提交一件，确认工人没有退出
    EXPECT_EQ(after.get(), 9);
    EXPECT_EQ(pool.threadCount(), 1U);               // 工人数量没有因为异常变成 0
}

/**
 * @brief 线程池销毁时，还没开始的任务不再执行，正在执行的任务会做完。
 *
 * 被丢掉的任务，将来对它的 future 调用 get 会得到 broken_promise。
 * 这表示“答应过的结果不会再来了”。
 */
TEST(AccThread, DestructorDropsQueuedAndJoinsRunning) {
    SCOPED_TRACE("停止与资源清理");
    std::atomic<bool> started(false);                // 正在执行的任务已经进入
    std::atomic<bool> finished(false);               // 正在执行的任务已经做完
    std::future<int> dropped;                        // 将要被丢掉的那件任务
    {
        simfw::ThreadPool pool(1);
        auto running = pool.submit([&](void) {
            started.store(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(150));  // 让析构发生时它还在跑
            finished.store(true);
        });
        for (int i = 0; (i < 50) && (!(started.load())); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        ASSERT_TRUE(started.load());
        dropped = pool.submit([](void) { return 3; });   // 唯一工人正忙，这件还在队列里
        // 离开花括号时 pool 析构：正在跑的任务会跑完，队列里的不会再开始。
        (void)running;                               // 明确不用这个 future 的返回值；池销毁时它一起结束
    }
    EXPECT_TRUE(finished.load());                    // 析构没有把正在跑的任务掐掉
    EXPECT_THROW(dropped.get(), std::future_error); // 没开始的任务不会再给出结果 3
}
