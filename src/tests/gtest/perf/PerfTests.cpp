/**
 * @file PerfTests.cpp
 * @brief 验收协议第 2 章性能指标。
 *
 * 检查 1 毫秒刻度、1 到 16 倍推进、主题规模和分发时延、内存与事件总线 CPU、
 * 订阅回调使用常量引用、事件吞吐，以及单次分发耗时。
 * 上限按协议原文写。调试构建上测不到的，失败信息带【未通过】，不改产品。
 */

#include "EngineSession.h"     // 用逻辑时钟或墙钟跑探针网络
#include "LoggerGuard.h"
#include "simfw/EventBus.h"    // 大量主题和订阅的分发时延在总线上测

#include <gtest/gtest.h>

#include <algorithm>  // 给延迟排序，取出最大的一条
#include <atomic>
#include <cmath>
#include <chrono>
#include <sstream>    // Linux 上拆 /proc/self/stat
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN  // 少包含一些 Windows 头，避免和工程里的套接字头冲突
#endif
#include <windows.h>  // 进程时间和工作集
#include <psapi.h>    // GetProcessMemoryInfo
#else
#include <fstream>    // 读 /proc/self/status 和 /proc/self/stat
#include <unistd.h>   // sysconf，查每秒有多少时钟滴答
#include <cmath>
#endif

namespace {

/**
 * @brief 性能测试用的空消息。只有一个整数，回调里通常不看它。
 */
struct Tick {
    int n = 0;
};

/**
 * @brief 当前进程占用的物理内存字节数。
 * @return Windows 用工作集。Linux 用 VmRSS。读不到时返回 0。
 */
long long processRssBytes(void) {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters;
    if (!(GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))) {
        return 0;                                              // 查询失败，调用者会看到增长为 0 或负数
    }
    return static_cast<long long>(counters.WorkingSetSize);   // 工作集，单位字节
#else
    std::ifstream in("/proc/self/status");
    std::string key;
    long long kb = 0;
    while (in >> key) {                                       // 逐个字段名看
        if (key == "VmRSS:") {
            in >> kb;                                         // 后面的数字单位是 KB
            return kb * 1024;                                 // 换成字节，和 Windows 对齐
        }
        std::string rest;
        std::getline(in, rest);                               // 丢掉这一行剩下的内容
    }
    return 0;
#endif
}

/**
 * @brief 当前进程已经使用的 CPU 时间，单位秒。
 * @return 用户态加内核态。读不到时返回 0。
 *
 * 这是进程累计值。调用两次相减，才是这一段里新用掉的 CPU。
 */
double processCpuSeconds(void) {
#if defined(_WIN32)
    FILETIME createTime;
    FILETIME exitTime;
    FILETIME kernel;
    FILETIME user;
    if (!(GetProcessTimes(GetCurrentProcess(), &createTime, &exitTime, &kernel, &user))) {
        return 0.0;
    }
    ULARGE_INTEGER k;
    ULARGE_INTEGER u;
    k.LowPart = kernel.dwLowDateTime;                         // FILETIME 是两段 32 位，合成 64 位
    k.HighPart = kernel.dwHighDateTime;
    u.LowPart = user.dwLowDateTime;
    u.HighPart = user.dwHighDateTime;
    return static_cast<double>(k.QuadPart + u.QuadPart) / 10000000.0;  // 单位是 100 纳秒，除以 1e7 得到秒
#else
    std::ifstream in("/proc/self/stat");
    std::string line;
    std::getline(in, line);
    // 进程名可能含空格，并且包在括号里。从最后一个右括号后面再数字段。
    const std::string::size_type paren = line.rfind(')');
    if (paren == std::string::npos) {
        return 0.0;
    }
    std::istringstream rest(line.substr(paren + 1));
    std::string skip;
    for (int i = 0; i < 11; ++i) {
        rest >> skip;                                         // 跳过状态到 utime 之前的字段
    }
    long utime = 0;                                          // 用户态滴答
    long stime = 0;                                          // 内核态滴答
    rest >> utime >> stime;
    const long ticks = ::sysconf(_SC_CLK_TCK);               // 每秒多少滴答
    if (ticks <= 0) {
        return 0.0;
    }
    return static_cast<double>(utime + stime) / static_cast<double>(ticks);
#endif
}

/**
 * @brief 从本进程第一次调用这个函数起，过去了多少墙钟秒。
 * @return 单调时钟的秒数。它不受人把系统时间改来改去的影响。
 */
double wallSeconds(void) {
    static const auto start = std::chrono::steady_clock::now();  // 只在第一次调用时记下起点
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace

/**
 * @brief 仿真时间能分开 1 毫秒，事件在设定的仿真时刻触发。
 */
TEST(AccPerf, OneMillisecondTick) {
    SCOPED_TRACE("仿真时间刻度 1ms");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceMillis", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;                    // 两条事件分别在 1 毫秒和 2 毫秒
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    std::vector<double> times;
    acctest::copyTrace(nullptr, &times);                     // 只要时刻，不要名字
    ASSERT_EQ(times.size(), 2U);
    EXPECT_NEAR(times[0], 0.001, 1e-6);                      // 第一条在 0.001 秒
    EXPECT_NEAR(times[1] - times[0], 0.001, 1e-6);           // 两条之间正好再隔 1 毫秒
}

/**
 * @brief 支持实时和超实时，倍率可在 1 到 16 倍调节。
 *
 * 协议把允许偏差写成「验收前约定」。这里暂用：1 倍落在 0.5 到 2 之间，
 * 16 倍至少达到 8 倍，0.5 倍慢于实时。达不到就按【未通过】留下。
 */
TEST(AccPerf, RealtimeScaleFromHalfToSixteen) {
    SCOPED_TRACE("仿真时间推进倍率 1 到 16 倍");
    struct Case {
        const char *network;  // 这场用哪个网络
        double scale;         // 设定倍率
        double simSec;        // 这场要推进的仿真秒，用来除以墙钟得到实测倍率
    };
    const Case cases[4] = {
        {"AcceptanceScale1x", 1.0, 0.4},
        {"AcceptanceScale16x", 16.0, 2.0},
        {"AcceptanceScaleHalf", 0.5, 0.4},
    };
    for (int i = 0; i < 3; ++i) {
        const double wall0 = wallSeconds();                  // 这场开始前的墙钟
        ASSERT_TRUE(acctest::beginNetwork(cases[i].network, simengine::ClockMode::Wall, cases[i].scale))
            << acctest::engineHolder().error;
        ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 15.0));  // 墙钟场景可能要等几秒
        const double wall = wallSeconds() - wall0;           // 这场实际用了多少墙钟秒
        const double ratio = cases[i].simSec / wall;         // 仿真秒除以墙钟秒，就是实测倍率
        if (std::fabs(cases[i].scale - 1.0) <= 1e-12) {
            EXPECT_GT(ratio, 0.5) << "【未通过】1 倍实测倍率 " << ratio;
            EXPECT_LT(ratio, 2.0) << "【未通过】1 倍实测倍率 " << ratio;
        } else if (std::fabs(cases[i].scale - 16.0) <= 1e-12) {
            EXPECT_GT(ratio, 8.0) << "【未通过】16 倍实测倍率 " << ratio << "，墙钟 " << wall << " 秒";
        } else {
            EXPECT_LT(ratio, 0.8) << "【未通过】0.5 倍实测倍率 " << ratio;  // 半速应明显慢于 1 倍
        }
    }
}

/**
 * @brief 不少于 200 个主题，每个不少于 30 个订阅者。每秒大量发布时，分发延迟不大于 5 毫秒。
 *
 * 单条从发布到订阅开始不超过 1 毫秒。这里用同步总线，发布返回前后的时间差当作分发耗时。
 */
TEST(AccPerf, FanoutDelay) {
    SCOPED_TRACE("订阅分发时延");
    simfw::EventBus bus;
    std::atomic<int> got(0);                                 // 所有订阅回调一共执行了多少次
    for (int topic = 0; topic < 200; ++topic) {
        const std::string name = "acc/perf/" + std::to_string(topic);  // 200 个不同主题
        for (int sub = 0; sub < 30; ++sub) {
            bus.subscribe<Tick>(name, [&](const Tick &) { got.fetch_add(1); });  // 每个主题 30 个订阅
        }
    }
    EXPECT_EQ(bus.subscriptionCount(), 200 * 30);            // 6000 个订阅都登记上了

    std::vector<double> delaysMs;
    delaysMs.reserve(2000);                                  // 预先留出位置，避免中途反复扩容影响计时
    for (int i = 0; i < 2000; ++i) {
        const int before = got.load();                       // 发布前已经完成的回调次数
        const auto t0 = std::chrono::steady_clock::now();
        Tick tick;
        tick.n = i;
        bus.publish("acc/perf/" + std::to_string(i % 200), tick);  // 轮流发到 200 个主题
        const auto deadline = t0 + std::chrono::milliseconds(50);  // 最多等 50 毫秒，避免死等
        while (got.load() < before + 30) {                   // 这个主题的 30 个订阅都应被叫到
            if (std::chrono::steady_clock::now() > deadline) {
                break;
            }
        }
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
        delaysMs.push_back(ms);                             // 记下这一次的毫秒数
    }
    ASSERT_EQ(delaysMs.size(), 2000U);
    std::vector<double> sorted = delaysMs;
    std::sort(sorted.begin(), sorted.end());                // 从小到大，最后一个就是最大延迟
    EXPECT_LE(sorted.back(), 5.0) << "【未通过】最大分发延迟 " << sorted.back() << " ms";

    simfw::EventBus one;                                    // 另开一条只有一个订阅的总线，测单条
    std::atomic<bool> ready(false);
    one.subscribe<Tick>("acc/one", [&](const Tick &) { ready.store(true); });
    double maxMs = 0.0;
    for (int i = 0; i < 20; ++i) {
        ready.store(false);
        const auto t0 = std::chrono::steady_clock::now();
        one.publish("acc/one", Tick());
        const auto deadline = t0 + std::chrono::milliseconds(20);
        while (!(ready.load())) {
            if (std::chrono::steady_clock::now() > deadline) {
                break;
            }
        }
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
        if ((i >= 5) && (ms > maxMs)) {                         // 前 5 次当作热身，不计入最大
            maxMs = ms;
        }
    }
    EXPECT_LE(maxMs, 1.0) << "【未通过】单条发布到订阅开始 " << maxMs << " ms";
}

/**
 * @brief 短时发布后内存不持续上涨。仿真运行期间事件总线 CPU 不超过 5%。
 *
 * 内存只做发布前后的对比，增长超过 16MB 视为没有稳住。
 * CPU 用本进程在发布期间的占用来估算。协议写的是事件总线不超过 5%。
 * 【实测未通过】Debug 构建发布 2000 条时进程 CPU 可以到大约 67%，高于 5%。内存增长没有越过 16MB。
 */
TEST(AccPerf, MemoryStableAndBusCpu) {
    SCOPED_TRACE("内存与事件总线 CPU");
    simfw::EventBus bus;
    std::atomic<int> got(0);
    bus.subscribe<Tick>("acc/mem", [&](const Tick &) { got.fetch_add(1); });
    const long long before = processRssBytes();              // 发布前的内存
    for (int round = 0; round < 2; ++round) {
        for (int i = 0; i < 2000; ++i) {
            bus.publish("acc/mem", Tick());
        }
        bus.flush();
    }
    const long long after = processRssBytes();               // 两轮发布后的内存
    EXPECT_LT(after - before, 16LL * 1024LL * 1024LL)
        << "【未通过】短时发布后工作集增加 " << (after - before) << " 字节";

    const double cpu0 = processCpuSeconds();                 // 这段开始前已经用掉的 CPU
    const double wall0 = wallSeconds();
    std::atomic<int> busy(0);
    simfw::EventBus load;
    load.subscribe<Tick>("acc/cpu", [&](const Tick &) { busy.fetch_add(1); });
    for (int i = 0; i < 2000; ++i) {
        load.publish("acc/cpu", Tick());                     // 连续发布，看这一段占了多少 CPU
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((busy.load() < 2000) && (std::chrono::steady_clock::now() < deadline)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));  // 等到 2000 个回调都发生，最多 2 秒
    }
    const double cpu = processCpuSeconds() - cpu0;           // 这一段新用的 CPU 秒
    const double wall = wallSeconds() - wall0;               // 这一段过去的墙钟秒
    const double percent = wall > 0.0 ? (cpu / wall) * 100.0 : 100.0;  // 墙钟为 0 时当成 100%，避免除零
    EXPECT_LE(percent, 5.0) << "【未通过】发布期间进程 CPU 约 " << percent
                            << "%。协议要求事件总线不超过 5%。";
}

/**
 * @brief 订阅回调以常量引用接收数据。
 *
 * EventBus::subscribe 的回调类型是 std::function<void(const T &)>。
 * 这里用一个禁止拷贝、只允许移动的对象。如果接口改成按值传递，
 * 发布时的临时对象和回调里的常量引用不能同时成立，这条就编不过。
 */
TEST(AccPerf, CallbackTakesConstReference) {
    SCOPED_TRACE("订阅回调常量引用");
    struct MoveOnly {
        int n = 0;
        explicit MoveOnly(int v) : n(v) {}                   // 只能用一个整数来构造
        MoveOnly(const MoveOnly &) = delete;                 // 禁止拷贝
        MoveOnly &operator=(const MoveOnly &) = delete;
        MoveOnly(MoveOnly &&) = default;                     // 允许移动
        MoveOnly &operator=(MoveOnly &&) = default;
    };
    simfw::EventBus bus;
    int seen = -1;                                          // 回调还没来时是 -1
    bus.subscribe<MoveOnly>("acc/ref", [&](const MoveOnly &item) { seen = item.n; });  // 参数是常量引用
    bus.publish("acc/ref", MoveOnly(42));                   // 发布一个只能移动的临时对象
    bus.flush();
    EXPECT_EQ(seen, 42);                                    // 回调通过引用读到了 42
}

/**
 * @brief 事件分发处理能力大于每秒 20000 次。
 *
 * 逻辑时钟下尽快执行 20000 个空事件，再用墙钟秒去除，得到每秒次数。
 */
TEST(AccPerf, EventThroughput) {
    SCOPED_TRACE("事件分发处理能力");
    const double wall0 = wallSeconds();
    ASSERT_TRUE(acctest::beginNetwork("AcceptancePump", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;                    // 探针自己排 20000 个空事件
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 30.0));
    const double wall = wallSeconds() - wall0;
    const double rate = wall > 0.0 ? 20000.0 / wall : 0.0;  // 每秒多少次
    EXPECT_GT(rate, 20000.0) << "【未通过】约 " << rate << " 次/秒，墙钟 " << wall << " 秒";
}

/**
 * @brief 单次完整分发时延小于 1 毫秒。
 *
 * 仿真处理频率 100Hz 时，每个周期内全部事件的响应总耗时小于 5 毫秒。
 * 这里把同一仿真时刻上的 30 个空事件当作一个周期。耗时由探针在处理时记下。
 */
TEST(AccPerf, DispatchLatencyAtOneHundredHertz) {
    SCOPED_TRACE("单次分发时延和 100Hz 周期总耗时");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceCycle", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    long long singleUs = 0;                                  // 单次处理的最长微秒
    long long batchUs = 0;                                   // 整批 30 个的微秒
    {
        std::lock_guard<std::mutex> lock(models::g_acceptance.mu);  // 读探针记录时加锁
        singleUs = models::g_acceptance.singleMaxUs;
        batchUs = models::g_acceptance.batchUs;
    }
    EXPECT_LT(singleUs, 1000) << "【未通过】单次处理 " << singleUs << " 微秒";  // 1000 微秒就是 1 毫秒
    EXPECT_LT(batchUs, 5000) << "【未通过】一个周期内全部事件 " << batchUs << " 微秒";
}
