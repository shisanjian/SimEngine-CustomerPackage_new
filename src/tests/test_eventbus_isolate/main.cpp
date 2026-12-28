/**
 * @file main.cpp
 * @brief EventBus 监听器异常隔离。
 *
 * 同一主题三个监听器 A / B / C。第一条事件里 B 抛 std::runtime_error，
 * A 与 C 仍执行；B 保持订阅。第二条事件 A/B/C 都执行。
 * 第三条事件里 D 抛非 std::exception，A/B/C 仍执行，工作线程继续派发。
 */

#include "simfw/EventBus.h"
#include "simlogger/SimLogger.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <mutex>
#include <stdexcept>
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

struct IsoEvent {
    int n;

    IsoEvent(void) : n(0) {}
    explicit IsoEvent(int v) : n(v) {}

    static const char *topic(void) { return "test/isolate"; }
};

struct LeftTypeEvent {
    static const char *topic(void) { return "test/type_left"; }
};

struct RightTypeEvent {
    static const char *topic(void) { return "test/type_right"; }
};

bool waitHits(const std::atomic<int> &hits, int need, double timeoutSec);

bool testTypeMismatch(void) {
    simfw::EventBus bus;
    std::atomic<int> leftHits(0);
    std::atomic<int> rightHits(0);
    const std::string topic = "test/same";
    bus.subscribe<LeftTypeEvent>(topic, [&](const LeftTypeEvent &) { leftHits.fetch_add(1); });
    bus.subscribe<LeftTypeEvent>(topic, [&](const LeftTypeEvent &) { leftHits.fetch_add(1); });
    bus.publish(topic, LeftTypeEvent());
    if (!(waitHits(leftHits, 2, 5.0))) {
        std::cerr << "相同类型订阅没有都收到\n";
        return false;
    }
    if (bus.typeMismatchCount() != 0) {
        std::cerr << "相同类型被当成冲突\n";
        return false;
    }

    simfw::EventBus::Handle rightSub =
        bus.subscribe<RightTypeEvent>(topic, [&](const RightTypeEvent &) { rightHits.fetch_add(1); });
    const std::string subscribed = bus.lastTypeMismatch();
    if ((bus.typeMismatchCount() < 1) || (subscribed.find("已有类型=") == std::string::npos) || (subscribed.find("新订阅类型=") == std::string::npos)) {
        std::cerr << "订阅不同类型没有报错: " << subscribed << "\n";
        return false;
    }

    const int beforePublish = bus.typeMismatchCount();
    bus.publish(topic, LeftTypeEvent());
    if ((!(waitHits(leftHits, 4, 5.0))) || (rightHits.load() != 0)) {
        std::cerr << "类型不一致时匹配的订阅没有继续收到\n";
        return false;
    }
    const std::string published = bus.lastTypeMismatch();
    if ((bus.typeMismatchCount() <= beforePublish) || (published.find("发布类型=") == std::string::npos) || (published.find("订阅类型=") == std::string::npos)) {
        std::cerr << "发布不同类型没有报错: " << published << "\n";
        return false;
    }

    bus.publish(topic, RightTypeEvent());
    if ((!(waitHits(rightHits, 1, 5.0))) || (leftHits.load() != 4)) {
        std::cerr << "另一类型的发布没有只交给自己的订阅\n";
        return false;
    }

    bus.unsubscribe(topic, rightSub);
    const int afterUnsubscribe = bus.typeMismatchCount();
    bus.publish(topic, LeftTypeEvent());
    if ((!(waitHits(leftHits, 6, 5.0))) || (bus.typeMismatchCount() != afterUnsubscribe)) {
        std::cerr << "退订后仍在报类型冲突\n";
        return false;
    }
    std::cout << "类型检查 : " << published << "\n";
    return true;
}

bool waitHits(const std::atomic<int> &hits, int need, double timeoutSec) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(timeoutSec));
    while (hits.load() < need) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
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

}  // namespace

int main(void) {
    setupConsoleUtf8();
    std::cout << std::unitbuf;

    std::mutex mu;
    std::vector<std::string> order;
    std::atomic<int> hits(0);
    bool ok = false;
    int faults = 0;
    std::string last;
    std::vector<std::string> got;

    auto record = [&](const char *name) {
        std::lock_guard<std::mutex> lock(mu);
        order.push_back(name);
        hits.fetch_add(1);
    };

    {
    simfw::EventBus bus;
    bus.subscribe<IsoEvent>([&](const IsoEvent &) { record("A"); });
    bus.subscribe<IsoEvent>([&](const IsoEvent &ev) {
        if (ev.n == 1) {
            throw std::runtime_error("listener boom");
        }
        record("B");
    });
    bus.subscribe<IsoEvent>([&](const IsoEvent &) { record("C"); });

    bus.publish(IsoEvent(1));
    if (!(waitHits(hits, 2, 5.0))) {
        std::cerr << "第一条事件超时，hits=" << hits.load() << "\n";
        ok = false;
    } else {
    bus.publish(IsoEvent(2));
    if (!(waitHits(hits, 5, 5.0))) {
        std::cerr << "第二条事件超时，hits=" << hits.load() << "\n";
        ok = false;
    } else {

    bus.subscribe<IsoEvent>([&](const IsoEvent &ev) {
        if (ev.n == 3) {
            throw 42;
        }
    });
    bus.publish(IsoEvent(3));
    if (!(waitHits(hits, 8, 5.0))) {
        std::cerr << "第三条事件超时，hits=" << hits.load() << "\n";
        ok = false;
    } else {

    const std::vector<std::string> expected = {"A", "C", "A", "B", "C", "A", "B", "C"};
    {
        std::lock_guard<std::mutex> lock(mu);
        got = order;
    }
    faults = bus.isolatedListenerFaults();
    last = bus.lastListenerFault();
    ok = (got == expected) && (faults == 2) && (last == "non-std exception");
    }
    }
    }
    }
    const bool typeOk = testTypeMismatch();
    ok = ok && typeOk;
    simlogger::SimLogger::instance().shutdown();

    std::cout << "处理顺序 : " << joinOrder(got) << "\n"
              << "隔离次数 : " << faults << "\n"
              << "最近原因 : " << last << "\n";
    std::cout << (ok ? "通过\n" : "失败\n");
    return ok ? 0 : 1;
}
