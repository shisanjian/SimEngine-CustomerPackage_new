/**
 * @file main.cpp
 * @brief 分发延迟测试：200 个主题，每主题 30 个订阅，每秒 5000 次发布。
 *
 * 订阅回调只记下到达时刻。分发延迟从发布开始，到该主题 30 个回调都执行完。
 * 合格：5000 次发布在约 1 秒内发完，回调全部到达，最大分发延迟不大于 1 毫秒。
 */

#include "simfanout/FanoutBus.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

namespace {

const int kTopics = 200;
const int kSubs = 30;
const int kPublishes = 5000;
const int kTrials = 3;
const double kLimitMs = 1.0;

struct Slot {
    std::atomic<int> started;
    std::atomic<long long> doneNs;
    Slot(void) : started(0), doneNs(0) {}
};

struct Watch {
    Slot *slots;
    int publishes;
    std::atomic<int> *callbacks;
};

long long nowNs(void) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void onEvent(void *user, int seq) {
    Watch *watch = static_cast<Watch *>(user);
    if ((!(watch)) || (seq < 0) || (seq >= watch->publishes)) {
        return;
    }
    Slot &slot = watch->slots[seq];
    const int n = slot.started.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == kSubs) {
        slot.doneNs.store(nowNs(), std::memory_order_relaxed);
    }
    watch->callbacks->fetch_add(1, std::memory_order_relaxed);
}

double percentile(std::vector<double> values, double p) {
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const std::size_t idx = static_cast<std::size_t>(p * static_cast<double>(values.size() - 1));
    return values[idx];
}

void spinUntil(const std::chrono::steady_clock::time_point &deadline) {
    while (std::chrono::steady_clock::now() < deadline) {
    }
}

struct TrialResult {
    double wallSec;
    double rate;
    int callbacks;
    int expectCallbacks;
    int missing;
    double p50;
    double p95;
    double p99;
    double maxMs;
    int over;
    bool pass;
};

TrialResult runTrial(void) {
    TrialResult result;
    result.wallSec = 0.0;
    result.rate = 0.0;
    result.callbacks = 0;
    result.expectCallbacks = kPublishes * kSubs;
    result.missing = 0;
    result.p50 = 0.0;
    result.p95 = 0.0;
    result.p99 = 0.0;
    result.maxMs = 0.0;
    result.over = 0;
    result.pass = false;

    simfanout::Bus bus;
    std::vector<Slot> slots(static_cast<std::size_t>(kPublishes));
    std::atomic<int> callbacks(0);
    Watch watch;
    watch.slots = slots.data();
    watch.publishes = kPublishes;
    watch.callbacks = &callbacks;

    for (int topic = 0; topic < kTopics; ++topic) {
        for (int sub = 0; sub < kSubs; ++sub) {
            bus.subscribe(topic, &onEvent, &watch);
        }
    }
    if (bus.subscriptionCount() != kTopics * kSubs) {
        result.missing = result.expectCallbacks;
        return result;
    }

    // 先发几条，让工作线程和回调路径热起来，不计入成绩。
    for (int i = 0; i < 200; ++i) {
        bus.publish(i % kTopics, 0);
    }
    bus.waitIdle();
    for (int i = 0; i < kPublishes; ++i) {
        slots[static_cast<std::size_t>(i)].started.store(0);
        slots[static_cast<std::size_t>(i)].doneNs.store(0);
    }
    callbacks.store(0);

    std::vector<long long> t0(static_cast<std::size_t>(kPublishes), 0);
    const std::chrono::steady_clock::time_point begin = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point next = begin;
    for (int i = 0; i < kPublishes; ++i) {
        next += std::chrono::microseconds(200);
        spinUntil(next);
        t0[static_cast<std::size_t>(i)] = nowNs();
        bus.publish(i % kTopics, i);
    }
    const std::chrono::steady_clock::time_point publishedAt = std::chrono::steady_clock::now();
    bus.waitIdle();

    result.wallSec = std::chrono::duration<double>(publishedAt - begin).count();
    result.rate = result.wallSec > 0.0 ? static_cast<double>(kPublishes) / result.wallSec : 0.0;
    result.callbacks = callbacks.load();

    std::vector<double> delays;
    delays.reserve(static_cast<std::size_t>(kPublishes));
    for (int i = 0; i < kPublishes; ++i) {
        const Slot &slot = slots[static_cast<std::size_t>(i)];
        if ((slot.started.load() < kSubs) || (slot.doneNs.load() == 0)) {
            ++result.missing;
            continue;
        }
        const double ms =
            static_cast<double>(slot.doneNs.load() - t0[static_cast<std::size_t>(i)]) / 1e6;
        delays.push_back(ms);
        if (ms > result.maxMs) {
            result.maxMs = ms;
        }
        if (ms > kLimitMs) {
            ++result.over;
        }
    }
    result.p50 = percentile(delays, 0.50);
    result.p95 = percentile(delays, 0.95);
    result.p99 = percentile(delays, 0.99);
    // 5000 次按 200 微秒间隔发出，整段应落在 1 秒附近。末尾多出的调度时间不把速率判失败。
    result.pass = (result.missing == 0) && (result.callbacks == result.expectCallbacks) && 
                  (result.wallSec <= 1.020) && (result.maxMs <= kLimitMs);
    return result;
}

}  // namespace

int main(void) {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    timeBeginPeriod(1);
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
#endif

    (void)std::printf("分发延迟测试\n");
    (void)std::printf("主题 %d，每主题订阅 %d，每秒发布 %d 次，延迟上限 %.0f 毫秒\n", kTopics, kSubs,
                kPublishes, kLimitMs);
    (void)std::printf("订阅回调只记录到达。延迟从发布算到该主题 %d 个回调都执行完。\n", kSubs);

    bool allPass = true;
    double worstMax = 0.0;
    for (int trial = 1; trial <= kTrials; ++trial) {
        const TrialResult one = runTrial();
        (void)std::printf("第 %d 次：用时 %.3f 秒，速率 %.1f 次/秒，回调 %d/%d，缺失 %d\n", trial,
                    one.wallSec, one.rate, one.callbacks, one.expectCallbacks, one.missing);
        (void)std::printf("  延迟 p50=%.3f p95=%.3f p99=%.3f 最大=%.3f 毫秒，超过 1 毫秒 %d 次\n", one.p50,
                    one.p95, one.p99, one.maxMs, one.over);
        if (one.maxMs > worstMax) {
            worstMax = one.maxMs;
        }
        if (!(one.pass)) {
            allPass = false;
        }
    }

    (void)std::printf("三次里最大延迟 %.3f 毫秒\n", worstMax);
    if (allPass) {
        (void)std::printf("合格\n");
    } else {
        (void)std::printf("不合格\n");
    }

#if defined(_WIN32)
    timeEndPeriod(1);
#endif
    return allPass ? 0 : 1;
}
