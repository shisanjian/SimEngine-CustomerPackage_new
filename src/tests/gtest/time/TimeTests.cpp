/**
 * @file TimeTests.cpp
 * @brief 验收协议 1.3 时间管理。
 *
 * 检查统一仿真时钟、固定步长、启动暂停继续停止复位、按时间戳排序，以及切换运行倍率。
 * 仿真时间用秒。1 毫秒在时刻上要能分开。更细的内部刻度不写进断言。
 */

#include "EngineSession.h"  // 启动网络、等待结束、拷贝事件时刻
#include "LoggerGuard.h"    // 进程退出前先关日志

#include <gtest/gtest.h>

#include <chrono>   // 暂停期间在墙上睡一小段
#include <string>   // 事件名字
#include <thread>   // sleep_for
#include <vector>   // 事件名单和时刻

namespace {

/**
 * @brief 统计某个事件名字出现了几次。
 * @param names 已经执行过的事件名字。
 * @param want 要计数的名字。
 * @return 出现次数。
 */
int countName(const std::vector<std::string> &names, const std::string &want) {
    int n = 0;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == want) {
            ++n;
        }
    }
    return n;
}

}  // namespace

/**
 * @brief 两个模块读到的仿真时间一致，正常推进时时间不倒退。
 *
 * 复位会把时间拉回起点，那条在后面的启停用例里检查，不放在这里。
 */
TEST(AccTime, UnifiedClockDoesNotGoBackward) {
    SCOPED_TRACE("统一时钟驱动");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceClock", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;             // 这个网络里左右两个模块各有一条同时刻事件
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    std::vector<std::string> names;
    std::vector<double> times;
    acctest::copyTrace(&names, &times);
    ASSERT_EQ(times.size(), 2U);                      // 两个模块各执行了一次
    EXPECT_NE(names[0], names[1]);                    // 两条记录来自不同模块，名字不应相同
    EXPECT_NEAR(times[0], times[1], 1e-9);            // 两边读到的仿真秒应相同
    EXPECT_NEAR(times[0], 0.010, 1e-6);               // 都发生在 10 毫秒
    for (std::size_t i = 1; i < times.size(); ++i) {
        EXPECT_GE(times[i] + 1e-12, times[i - 1]);    // 后一条不能早于前一条
    }
}

/**
 * @brief 固定间隔事件和插在中间的离散事件都按自己的仿真时刻执行。
 */
TEST(AccTime, FixedStepAndMixedEvents) {
    SCOPED_TRACE("固定步长与混合时序");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceStep", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;             // 每 10 毫秒一条 tick，25 毫秒另有一条 disc
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    std::vector<std::string> names;
    std::vector<double> times;
    acctest::copyTrace(&names, &times);
    ASSERT_EQ(names.size(), 6U);                      // 5 条 tick 加 1 条 disc
    EXPECT_EQ(names[0], "tick");                      // 10 毫秒
    EXPECT_EQ(names[1], "tick");                      // 20 毫秒
    EXPECT_EQ(names[2], "disc");                      // 25 毫秒插在 20 和 30 之间
    EXPECT_EQ(names[3], "tick");                      // 30 毫秒
    const double expectMs[6] = {0.010, 0.020, 0.025, 0.030, 0.040, 0.050};  // 六条的仿真秒
    for (int i = 0; i < 6; ++i) {
        EXPECT_NEAR(times[static_cast<std::size_t>(i)], expectMs[i], 1e-6)
            << names[static_cast<std::size_t>(i)];    // 第 i 条的时刻应对上表里的秒数
    }
    EXPECT_EQ(countName(names, "tick"), 5);           // 固定步长一共 5 次
    EXPECT_EQ(countName(names, "disc"), 1);           // 离散事件 1 次
}

/**
 * @brief 启动、暂停、继续、停止、复位。
 *
 * 暂停时仿真时间不变。继续后，已经完成的事件不重复执行。
 * 停止后，排在很远时刻的事件不再执行。复位后仿真时间回到起点，队列按初始配置重建。
 */
TEST(AccTime, StartPauseResumeStopReset) {
    SCOPED_TRACE("仿真启停与复位");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceQuery", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;             // 启动后会在时刻 0 暂停
    simengine::SimulationEngine &engine = acctest::engineHolder().engine;
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));
    const double frozen = engine.simTimeSec();        // 记下暂停时的仿真秒
    std::this_thread::sleep_for(std::chrono::milliseconds(40));  // 墙上过去 40 毫秒
    EXPECT_NEAR(engine.simTimeSec(), frozen, 1e-9);   // 仿真秒应停在原地
    const int pending = engine.pendingEventCount();
    EXPECT_GT(pending, 0);                            // 暂停时还有没做的事件
    ASSERT_TRUE(engine.resume());                     // 继续
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    std::vector<std::string> names;
    acctest::copyTrace(&names, nullptr);
    EXPECT_EQ(countName(names, "sameHigh"), 1);       // 继续后这条只执行一次，不会因为暂停重做

    ASSERT_TRUE(acctest::beginNetwork("AcceptanceStop", simengine::ClockMode::Logical, 1.0))
        << engine.lastError();                        // 这场排了一条 1000 秒后的 far
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));
    engine.requestStop();                             // 在 far 执行前停止
    engine.waitUntilIdle();
    acctest::copyTrace(&names, nullptr);
    EXPECT_EQ(countName(names, "far"), 0);            // far 没有执行
    EXPECT_FALSE(engine.isRunning());                 // 停止后不再处于运行

    ASSERT_TRUE(engine.restart("AcceptanceQuery", 0.0)) << engine.lastError();  // 按原网络从 0 重建
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));
    EXPECT_NEAR(engine.simTimeSec(), 0.0, 1e-6);      // 仿真时间回到起点
    EXPECT_GT(engine.pendingEventCount(), 0);         // 初始队列又排上了
    engine.requestStop();
    engine.waitUntilIdle();
}

/**
 * @brief 按时间戳升序执行。同一时间戳数值小的优先级先执行。早于当前时刻的事件改到当前时刻执行。
 */
TEST(AccTime, TimestampOrderAndEarlyEvent) {
    SCOPED_TRACE("事件时序处理");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceOrder", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    std::vector<std::string> names;
    std::vector<double> times;
    acctest::copyTrace(&names, &times);
    ASSERT_EQ(names.size(), 4U);
    EXPECT_EQ(names[0], "early");                     // 最早的时刻在最前
    EXPECT_EQ(names[1], "high");                      // 同一时刻，优先级数值小的在前
    EXPECT_EQ(names[2], "low");
    EXPECT_LT(times[0], times[1]);                    // early 早于 high
    EXPECT_NEAR(times[1], times[2], 1e-9);            // high 和 low 的仿真时刻相同

    ASSERT_TRUE(acctest::beginNetwork("AcceptanceQuery", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));  // 停在时刻 0，方便注入一条“过去”的事件
    simengine::SimulationEngine &engine = acctest::engineHolder().engine;
    const std::string path = acctest::modulePath();
    const double now = engine.simTimeSec();
    // 到达时刻写成现在之前。引擎应把它改到当前仿真时刻，而不是丢弃。
    ASSERT_TRUE(engine.injectAt(path, "fromPast", now - 1.0)) << engine.lastError();
    ASSERT_TRUE(engine.resume());
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    acctest::copyTrace(&names, &times);
    int pastAt = -1;                                  // 还没找到 fromPast 时用 -1
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == "fromPast") {
            pastAt = static_cast<int>(i);             // 记下它在执行名单里的位置
        }
    }
    ASSERT_GE(pastAt, 0);                             // 必须执行过，否则后面不能用这个下标
    EXPECT_GE(times[static_cast<std::size_t>(pastAt)], now - 1e-6);  // 执行时刻不能早于注入时的当前时刻
    EXPECT_LT(times[static_cast<std::size_t>(pastAt)], 0.005);        // 它应排在 5 毫秒那条之前
    EXPECT_EQ(countName(names, "dropMe"), 1);         // 原来的事件仍在，没有被这条注入挤掉
}

/**
 * @brief 可以设置正常、加速和减速。切换后不丢事件，时间戳顺序保持。
 *
 * 倍率是否贴近设定值放在性能组。这里只核对功能和事件没有被丢掉。
 */
TEST(AccTime, ScaleSwitchKeepsEvents) {
    SCOPED_TRACE("多速率仿真调度控制");
    simengine::SimulationEngine &engine = acctest::engineHolder().engine;
    ASSERT_TRUE(acctest::ensureEngine()) << acctest::engineHolder().error;  // 还没开网络也要先有内核
    EXPECT_FALSE(engine.setRealtimeScale(-1.0));     // 负数倍率应被拒绝
    EXPECT_TRUE(engine.setRealtimeScale(1.0));       // 1 倍是正常速度
    EXPECT_NEAR(engine.realtimeScale(), 1.0, 1e-9);
    EXPECT_TRUE(engine.setRealtimeScale(16.0));      // 16 倍是加速
    EXPECT_NEAR(engine.realtimeScale(), 16.0, 1e-9);
    EXPECT_TRUE(engine.setRealtimeScale(0.5));       // 0.5 倍是减速
    EXPECT_EQ(engine.clockMode(), simengine::ClockMode::Wall);  // 设倍率后时钟处于墙钟模式

    ASSERT_TRUE(acctest::beginNetwork("AcceptanceScaleSwitch", simengine::ClockMode::Wall, 1.0))
        << acctest::engineHolder().error;             // 先按 1 倍启动，第一拍后会暂停
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));
    ASSERT_TRUE(engine.setRealtimeScale(8.0));        // 暂停点改成 8 倍
    ASSERT_TRUE(engine.resume());
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    std::vector<std::string> names;
    std::vector<double> times;
    acctest::copyTrace(&names, &times);
    // 0.05 到 0.20 秒，每 0.05 秒一条，共 4 条。中途改倍率也不能少。
    EXPECT_EQ(countName(names, "scaleTick"), 4);
    for (std::size_t i = 1; i < times.size(); ++i) {
        EXPECT_GE(times[i] + 1e-9, times[i - 1]);     // 改倍率后时刻仍然不倒退
    }
}
