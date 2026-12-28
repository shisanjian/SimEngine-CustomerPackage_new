/**
 * @file main.cpp
 * @brief 退出路径的两处回归：线程池丢掉未开始的任务；总线等回调结束再继续。
 */

#include "simfw/EventBus.h"
#include "simfw/ThreadPool.h"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {

int g_failures = 0;

void expect(bool cond, const char *text) {
    if (cond) {
        std::cout << "通过: " << text << std::endl;
        return;
    }
    std::cout << "失败: " << text << std::endl;
    ++g_failures;
}

struct LifeEvent {
    static const char *topic(void) { return "test/shutdown_life"; }
};

/** @brief 析构时第二个任务还排在队列里，不能被拿去执行，析构本身要很快返回。 */
void testThreadPoolDropsQueuedWork(void) {
    std::atomic<bool> inFirst(false);
    std::atomic<bool> releaseFirst(false);
    std::atomic<bool> ranSecond(false);
    simfw::ThreadPool *pool = new simfw::ThreadPool(1);
    pool->submit([&](void) {
        inFirst.store(true);
        while (!(releaseFirst.load())) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });
    while (!(inFirst.load())) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::future<void> second = pool->submit([&](void) {
        ranSecond.store(true);
        std::this_thread::sleep_for(std::chrono::seconds(30));
    });

    std::atomic<bool> dtorDone(false);
    std::thread killer([&](void) {
        delete pool;
        pool = nullptr;
        dtorDone.store(true);
    });
    // stopped() 在清队列之后才为真，此时析构正卡在第一个任务上。之后不要再碰 pool。
    for (int i = 0; (i < 50) && (!(pool->stopped())); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    releaseFirst.store(true);
    killer.join();

    expect(dtorDone.load(), "线程池析构返回");
    expect(!(ranSecond.load()), "还没开始的任务不会在析构时执行");
    bool broken = false;
    try {
        second.get();
    } catch (const std::future_error &) {
        broken = true;
    }
    expect(broken, "被丢掉的任务让 future::get 得到 future_error");
}

/** @brief waitIdle 必须等正在执行的回调返回，之后 flush 仍能在本线程把新事件处理完。 */
void testBusWaitIdle(void) {
    simfw::EventBus bus;
    std::atomic<int> mode(1);
    std::atomic<int> stage(0);
    std::atomic<int> hits(0);
    bus.subscribe<LifeEvent>([&](const LifeEvent &) {
        if (mode.load() == 1) {
            stage.store(1);
            while (mode.load() == 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            stage.store(2);
            return;
        }
        hits.fetch_add(1);
    });
    bus.publish(LifeEvent());
    for (int i = 0; (i < 200) && (stage.load() != 1); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    expect(stage.load() == 1, "回调已经进入");

    std::atomic<bool> idleReturned(false);
    std::thread waiter([&](void) {
        bus.waitIdle();
        idleReturned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    expect(!(idleReturned.load()), "回调还没结束时 waitIdle 不返回");

    mode.store(0);
    waiter.join();
    expect(idleReturned.load(), "回调结束后 waitIdle 返回");
    expect(stage.load() == 2, "waitIdle 返回时回调已经走完");

    bus.publish(LifeEvent());
    bus.flush();
    expect(hits.load() == 1, "暂停期间 flush 仍能在当前线程处理事件");
    bus.resumeDispatch();
}

}  // namespace

int main(void) {
    std::cout << std::unitbuf;
    testThreadPoolDropsQueuedWork();
    testBusWaitIdle();
    if (g_failures != 0) {
        std::cout << "退出路径测试失败 " << g_failures << " 项" << std::endl;
        return 1;
    }
    std::cout << "退出路径测试全部通过" << std::endl;
    return 0;
}
