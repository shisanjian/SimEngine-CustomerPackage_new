/**
 * @file main.cpp
 * @brief 【优先级测试】EventBus 积压后再派发，按 priority 弹出；同档 FIFO。
 *
 * 必须先 pauseDispatch 再连续 publish，否则工作线程可能把先入队的 Low
 * 在 Urgent 入队之前就处理掉，看起来像「没有优先级」。
 *
 * 工作目录建议为 <build>/bin：  test_eventbus_priority.exe
 * VS：Test → test_eventbus_priority → F5。只需 simfw.dll。
 */

#include "simfw/EventBus.h"
#include "simapi/EventPriority.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

void setupConsoleUtf8(void) {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
}

struct PrioTickEvent {
    std::string tag;

    PrioTickEvent(void) {}
    explicit PrioTickEvent(std::string t) : tag(std::move(t)) {}

    static const char *topic(void) { return "test/priority_tick"; }
};

bool waitReceived(const std::atomic<std::uint64_t> &got, std::uint64_t need, double timeoutSec) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(timeoutSec));
    while (got.load() < need) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    return true;
}

std::string joinOrder(const std::vector<std::string> &v) {
    std::string s;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i != 0) {
            s += " -> ";
        }
        s += v[i];
    }
    return s;
}

bool checkOrder(const char *title, const std::vector<std::string> &got,
                const std::vector<std::string> &expected) {
    std::cout << title << "\n"
              << "    期望 : " << joinOrder(expected) << "\n"
              << "    实际 : " << joinOrder(got) << "\n";
    if (got != expected) {
        std::cerr << "    失败\n";
        return false;
    }
    std::cout << "    通过\n";
    return true;
}

}  // namespace

int main(void) {
    setupConsoleUtf8();
    std::cout << std::unitbuf;
    std::cout << "======== EventBus 优先级调度测试 ========\n"
              << "  约定 : 数值越小越先；同优先级 FIFO\n"
              << "  做法 : pauseDispatch → 入队 → resumeDispatch\n\n";

    simfw::EventBus bus;
    bus.pauseDispatch();  // 构造后立刻暂停，后续 publish 只积压

    std::atomic<std::uint64_t> received(0);
    std::mutex mu;
    std::vector<std::string> order;
    simfw::EventBus::Handle sub = bus.subscribe<PrioTickEvent>(
        [&received, &mu, &order](const PrioTickEvent &e) {
            {
                std::lock_guard<std::mutex> lock(mu);
                order.push_back(e.tag);
            }
            received.fetch_add(1);
        });

    // ---------- [1] 不同优先级：入队顺序 Low → Urgent → High → Normal ----------
    received.store(0);
    {
        std::lock_guard<std::mutex> lock(mu);
        order.clear();
    }
    bus.publish(PrioTickEvent("low"), simapi::EventPriority::Low);
    bus.publish(PrioTickEvent("urgent"), simapi::EventPriority::Urgent);
    bus.publish(PrioTickEvent("high"), simapi::EventPriority::High);
    bus.publish(PrioTickEvent("normal"));  // 默认 Normal
    bus.resumeDispatch();
    if (!(waitReceived(received, 4, 10.0))) {
        std::cerr << "不同优先级测试超时\n";
        bus.unsubscribe(std::string(PrioTickEvent::topic()), sub);
        return 1;
    }
    std::vector<std::string> gotMix;
    {
        std::lock_guard<std::mutex> lock(mu);
        gotMix = order;
    }
    const std::vector<std::string> expectMix = {"urgent", "high", "normal", "low"};
    const bool okMix = checkOrder("[1] 积压后按优先级弹出", gotMix, expectMix);

    // ---------- [2] 同优先级 FIFO ----------
    bus.pauseDispatch();
    received.store(0);
    {
        std::lock_guard<std::mutex> lock(mu);
        order.clear();
    }
    bus.publish(PrioTickEvent("fifoA"), simapi::EventPriority::Normal);
    bus.publish(PrioTickEvent("fifoB"), simapi::EventPriority::Normal);
    bus.publish(PrioTickEvent("fifoC"), simapi::EventPriority::Normal);
    bus.resumeDispatch();
    if (!(waitReceived(received, 3, 10.0))) {
        std::cerr << "FIFO 测试超时\n";
        bus.unsubscribe(std::string(PrioTickEvent::topic()), sub);
        return 1;
    }
    std::vector<std::string> gotFifo;
    {
        std::lock_guard<std::mutex> lock(mu);
        gotFifo = order;
    }
    const std::vector<std::string> expectFifo = {"fifoA", "fifoB", "fifoC"};
    const bool okFifo = checkOrder("[2] 同优先级保持 FIFO", gotFifo, expectFifo);

    bus.unsubscribe(std::string(PrioTickEvent::topic()), sub);

    if ((!(okMix)) || (!(okFifo))) {
        std::cerr << "\n未通过。\n";
        return 1;
    }
    std::cout << "\n通过。\n";
    return 0;
}
