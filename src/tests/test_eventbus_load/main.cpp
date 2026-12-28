/**
 * @file main.cpp
 * @brief 【负载测试】EventBus 发布/订阅强度：固定次数耗时 + 1 秒墙钟吞吐。
 *
 * ---------------------------------------------------------------------------
 * 测的是什么
 * ---------------------------------------------------------------------------
 * 走 simfw::EventBus 的真实路径，不是同步函数调用：
 *   publish(T)  →  shared_ptr 装箱 EventPayload
 *               →  eventpp::EventQueue::enqueue（异步，不阻塞订阅者）
 *               →  后台 workerLoop waitFor + process
 *               →  类型检查后回调 subscribe 的 lambda
 *
 * 与 cMessage 测试对比：那边是仿真 FES；这边是进程内插件总线。
 *
 * ---------------------------------------------------------------------------
 * 两场测试
 * ---------------------------------------------------------------------------
 * [1] 连续 publish N 次（缺省 100000），等到 received==N 再停表
 * [2] 墙钟约 1 秒内尽量 publish；每 10000 条等订阅者追上，避免队列把内存打满
 *     结束后再排空尾部，次数以订阅回调为准
 *
 * ---------------------------------------------------------------------------
 * 怎么跑
 * ---------------------------------------------------------------------------
 * 工作目录建议为 <build>/bin（与 SimHost 相同，好找 config/ 与 DLL）：
 *   test_eventbus_load.exe
 *   test_eventbus_load.exe 1000000
 * 只需 simfw.dll（与 exe 同在 bin/）。不加载 NED、不启动仿真引擎。
 *
 * VS：解决方案文件夹 Test → test_eventbus_load → F5。工作目录已写成 bin/。
 */

#include "simfw/EventBus.h"  // publish / subscribe / unsubscribe / Handle

#include <atomic>    // 发布线程与总线工作线程同时改计数
#include <chrono>    // 墙钟计时与超时
#include <cstdint>   // std::uint64_t
#include <cstdlib>   // std::strtoull
#include <iostream>  // 打印结果
#include <string>    // unsubscribe 需要主题字符串
#include <thread>    // waitReceived 里短暂 sleep，避免空转占满 CPU

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>  // 控制台 UTF-8
#endif

namespace {  // 本文件内部类型与辅助函数

/** @brief Windows 控制台改为 UTF-8，中文标题/结果不乱码。 */
void setupConsoleUtf8(void) {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
}

/**
 * @brief 本测试专用的总线事件（不放进 simapi/BusEvents.h，避免污染产品协议）。
 *
 * EventBus::publish(T) / subscribe<T> 要求 T::topic()。
 * 字段只放序号：测的是入队+投递开销，不是业务结构体拷贝。
 */
struct LoadTickEvent {
    std::uint64_t seq;  ///< 发布序号，回调里目前不用，留作以后对账

    /** @brief 默认序号 0。 */
    LoadTickEvent(void) : seq(0) {}
    /** @brief 指定序号。 */
    explicit LoadTickEvent(std::uint64_t s) : seq(s) {}

    /** @brief 总线主题。publish(T) 无主题重载会调用它。 */
    static const char *topic(void) { return "test/load_tick"; }
};

/**
 * @brief 打印一场：完成次数、墙钟毫秒、每秒次数。
 * @param title 小节标题
 * @param count 订阅回调实际执行次数（不是仅 publish 次数）
 * @param sec   从开始 publish 到 received 达标的墙钟秒
 */
void printResult(const char *title, std::uint64_t count, double sec) {
    const double ms = sec * 1000.0;
    const double rate = (sec > 0.0) ? (static_cast<double>(count) / sec) : 0.0;
    std::cout << title << "\n"
              << "    完成次数 : " << count << "\n"
              << "    墙钟耗时 : " << ms << " ms\n"
              << "    吞吐     : " << rate << " 次/秒\n";
}

/**
 * @brief 等到订阅计数达到 need，或超过 timeoutSec。
 * @param got        回调里 fetch_add 的原子计数
 * @param need       期望收到的条数
 * @param timeoutSec 超时秒；超时返回 false，避免死等
 * @return true=已收到 need 条；false=超时
 *
 * 总线是异步的：publish 返回时回调未必已跑完。固定次数测试必须等齐，
 * 否则停表会把「还在队列里的消息」算成已经完成。
 */
bool waitReceived(const std::atomic<std::uint64_t> &got, std::uint64_t need, double timeoutSec) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(timeoutSec));
    while (got.load() < need) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;  // 超时：调用方打印已收到/已发布
        }
        // 50µs：既让出 CPU 给 workerLoop，又不把等待误差放到毫秒级
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    return true;
}

}  // namespace

/**
 * @brief 测试入口：订阅 → 固定次数 → 1 秒泵送 → 取消订阅。
 */
int main(int argc, char **argv) {
    setupConsoleUtf8();
    std::cout << std::unitbuf;  // 立即输出，方便看卡在「等待投递」的哪一步

    std::uint64_t count = 100000;  // 缺省十万次
    if ((argc >= 2) && (argv[1]) && (argv[1][0] != '\0')) {
        count = static_cast<std::uint64_t>(std::strtoull(argv[1], 0, 10));
        if (count == 0) {
            count = 100000;
        }
    }

    std::cout << "======== EventBus 发布/订阅负载测试 ========\n"
              << "  主题     : " << LoadTickEvent::topic() << "\n"
              << "  模式     : publish 异步入队，后台线程投递给订阅者\n\n";

    simfw::EventBus bus;  // 构造即启动 workerLoop；析构会 stop 并 process 残留
    std::atomic<std::uint64_t> received(0);  // 仅在订阅回调里增加
    // 先订阅再发布，避免消息在「尚无监听」时被 process 掉
    simfw::EventBus::Handle sub = bus.subscribe<LoadTickEvent>(
        [&received](const LoadTickEvent &) { received.fetch_add(1); });

    // ---------- [1] 固定次数：发完再等齐 ----------
    received.store(0);
    const auto t0 = std::chrono::steady_clock::now();
    for (std::uint64_t i = 0; i < count; ++i) {
        bus.publish(LoadTickEvent(i));  // 入队立即返回；回调在工作线程
    }
    if (!(waitReceived(received, count, 60.0))) {
        std::cerr << "固定次数测试超时，已收到 " << received.load() << " / " << count << "\n";
        bus.unsubscribe(std::string(LoadTickEvent::topic()), sub);
        return 1;
    }
    const double sec0 = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printResult("[1] 固定次数（publish + 订阅回调）", received.load(), sec0);

    // ---------- [2] 约 1 秒内尽量发；每 1 万条等订阅者追上，防止队列无限涨 ----------
    received.store(0);
    std::uint64_t published = 0;
    const auto t1 = std::chrono::steady_clock::now();
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count() < 1.0) {
        bus.publish(LoadTickEvent(published));
        ++published;
        if ((published % 10000ULL) == 0ULL) {
            if (!(waitReceived(received, published, 30.0))) {
                std::cerr << "1 秒测试中途排空超时，已发布 " << published << " 已收到 "
                          << received.load() << "\n";
                bus.unsubscribe(std::string(LoadTickEvent::topic()), sub);
                return 1;
            }
        }
    }
    // 最后不足 10000 的尾巴也要等齐，完成次数才等于发布次数
    if (!(waitReceived(received, published, 60.0))) {
        std::cerr << "1 秒测试排空超时，已发布 " << published << " 已收到 " << received.load() << "\n";
        bus.unsubscribe(std::string(LoadTickEvent::topic()), sub);
        return 1;
    }
    const double sec1 = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
    printResult("[2] 1 秒墙钟尽量发布并等待投递完成", received.load(), sec1);

    bus.unsubscribe(std::string(LoadTickEvent::topic()), sub);  // 对称取消；随后 ~EventBus
    std::cout << "\n测试结束。可用参数覆盖固定次数，例如: test_eventbus_load.exe 1000000\n";
    return 0;
}
