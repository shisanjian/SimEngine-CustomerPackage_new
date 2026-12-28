/**
 * @file EventTests.cpp
 * @brief 验收协议 1.1 事件管理。
 *
 * 六条用例对应：定义和注册、队列与暂停复位、一次性和周期、异常后继续调度、
 * 取消和结束清理、查询未执行事件和异常。
 * 这里的调度走仿真未来事件集。主题发布订阅在 pubsub 那一组，不在这里重复。
 * 仿真时间用逻辑时钟，事件之间会直接跳到下一件，所以整组通常不到一秒就跑完。
 */

#include "EngineSession.h"  // 启动验收网络、等待暂停或结束、拷贝事件记录
#include "LoggerGuard.h"    // 进程退出前先关日志，避免退不出来

#include <gtest/gtest.h>  // TEST、ASSERT_*、EXPECT_*、SCOPED_TRACE

#include <string>  // 事件名字
#include <vector>  // 一轮仿真里执行过的名字和时间

namespace {

/**
 * @brief 名单里有没有某个事件名字。
 * @param names 已经执行过的事件名字，按实际执行顺序。
 * @param want 要找的名字。
 * @return 至少出现一次返回 true。
 */
bool namesContain(const std::vector<std::string> &names, const std::string &want) {
    for (std::size_t i = 0; i < names.size(); ++i) {  // 从头到尾看每一个名字
        if (names[i] == want) {
            return true;                              // 找到了就不用再看后面的
        }
    }
    return false;                                     // 整份名单都没有
}

/**
 * @brief 统计某个事件名字出现了几次。
 * @param names 已经执行过的事件名字。
 * @param want 要计数的名字。
 * @return 出现次数。一次都没有就是 0。
 */
int countName(const std::vector<std::string> &names, const std::string &want) {
    int n = 0;                                        // 从 0 开始数
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == want) {
            ++n;                                      // 名字相同就加一
        }
    }
    return n;
}

}  // namespace

/**
 * @brief 事件可以登记，也可以在执行前取消。
 *
 * 协议要求能定义事件标识、类型、数据和调度参数，注册后能被调用，注销后不再触发。
 * 这里的标识是消息名，调度参数是到达时刻和优先级。取消指定名字等于注销还没执行的那一次。
 */
TEST(AccEvent, DefineRegisterAndCancel) {
    SCOPED_TRACE("事件定义与响应注册");  // 失败时在报告里带上这一句，方便对上协议条目
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceQuery", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;            // 启动查询网络；失败就停，并打印原因
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));  // 网络在时刻 0 会自己暂停
    simengine::SimulationEngine &engine = acctest::engineHolder().engine;  // 后面的查询和取消都用它
    const std::string path = acctest::modulePath();  // 探针模块的全路径，取消事件时要指明是谁的
    ASSERT_FALSE(path.empty());                      // 路径为空说明模块还没初始化，不能继续

    const int before = engine.pendingEventCount();   // 取消前还在队列里的数量
    EXPECT_GE(before, 3);                            // dropMe、sameHigh、sameLow 这时都应还在
    const int cancelled = engine.cancelEvents(path, "dropMe");  // 按名字取消还没执行的 dropMe
    EXPECT_EQ(cancelled, 1);                         // 应正好取消 1 条
    EXPECT_EQ(engine.pendingEventCount(), before - 1);  // 队列应少了这一条

    ASSERT_TRUE(engine.resume());                    // 从暂停处继续
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0)) << engine.lastError();  // 等到这场跑完
    std::vector<std::string> names;
    acctest::copyTrace(&names, nullptr);             // 只拷贝执行过的名字，不需要时间
    EXPECT_EQ(countName(names, "dropMe"), 0);        // 被取消的事件不应再执行
    EXPECT_EQ(countName(names, "sameHigh"), 1);      // 没被取消的高优先级事件应执行 1 次
    EXPECT_EQ(countName(names, "sameLow"), 1);       // 没被取消的低优先级事件应执行 1 次
}

/**
 * @brief 队列按仿真时刻排序，暂停不推进，复位后按初始配置重建。
 *
 * 协议要求乱序提交后按触发时刻升序；同一时刻按约定规则。这里的约定是优先级数值小的先执行。
 * 暂停期间仿真时间不变。复位会停掉这场，并按同一网络重新排队。
 */
TEST(AccEvent, QueueOrderPauseAndReset) {
    SCOPED_TRACE("事件队列与调度，含暂停和复位");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceOrder", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;            // 这个网络故意先登记晚的事件，再登记早的
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));  // 逻辑时钟会很快跑完四条
    std::vector<std::string> names;
    std::vector<double> times;
    acctest::copyTrace(&names, &times);              // 名字和仿真时刻按实际执行顺序对齐
    ASSERT_EQ(names.size(), 4U);                     // 应正好四条：early、high、low、late
    EXPECT_EQ(names[0], "early");                    // 最早的时刻先执行，尽管它后登记
    EXPECT_EQ(names[1], "high");                     // 同一时刻里，优先级数值小的在前
    EXPECT_EQ(names[2], "low");                      // 同一时刻里，优先级数值大的在后
    EXPECT_EQ(names[3], "late");                     // 最晚的时刻最后执行
    for (std::size_t i = 1; i < times.size(); ++i) {
        EXPECT_GE(times[i] + 1e-9, times[i - 1]);    // 后一条的仿真时刻不能早于前一条
    }

    ASSERT_TRUE(acctest::beginNetwork("AcceptanceQuery", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;            // 换到会在时刻 0 暂停的网络
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));
    simengine::SimulationEngine &engine = acctest::engineHolder().engine;
    const double frozen = engine.simTimeSec();       // 记下暂停时的仿真秒
    std::this_thread::sleep_for(std::chrono::milliseconds(60));  // 墙上睡 60 毫秒
    EXPECT_NEAR(engine.simTimeSec(), frozen, 1e-9);  // 暂停期间仿真时间不应往前走
    EXPECT_GT(engine.pendingEventCount(), 0);        // 暂停时队列里还应有没执行的事件

    // 复位：停掉这场，并按同一网络重新建立队列。暂停时排着的 dropMe 会再次出现。
    ASSERT_TRUE(engine.restart("AcceptanceQuery", 0.0)) << engine.lastError();
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));  // 重建后仍会在时刻 0 暂停
    EXPECT_NEAR(engine.simTimeSec(), 0.0, 1e-6);     // 仿真时间回到起点
    const std::vector<simengine::PendingEventInfo> again = engine.queryEvents(0.0, 1.0);  // 查第一秒内的待执行事件
    bool sawDrop = false;                            // 先假设没有看到 dropMe
    for (std::size_t i = 0; i < again.size(); ++i) {
        if (again[i].name == "dropMe") {
            sawDrop = true;                          // 复位后这条又被排进队列
        }
    }
    EXPECT_TRUE(sawDrop);
    engine.requestStop();                            // 请求结束，不让这场继续跑完
    engine.waitUntilIdle();                          // 等到工作线程收走
}

/**
 * @brief 指定时刻和相对延时的一次性事件只执行一次；周期事件取消后不再排后续。
 */
TEST(AccEvent, OnceAndPeriodic) {
    SCOPED_TRACE("一次性与周期性调度");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceOnce", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    std::vector<std::string> names;
    std::vector<double> times;
    acctest::copyTrace(&names, &times);
    ASSERT_EQ(names.size(), 2U);                     // 只有 abs 和 rel 两条
    EXPECT_EQ(countName(names, "abs"), 1);           // 指定时刻的事件只出现一次
    EXPECT_EQ(countName(names, "rel"), 1);           // 相对延时的事件只出现一次
    double absT = -1.0;                              // 先放一个不可能的时刻，表示还没找到
    double relT = -1.0;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == "abs") {
            absT = times[i];                         // 记下指定时刻那条的仿真秒
        }
        if (names[i] == "rel") {
            relT = times[i];                         // 记下相对延时那条的仿真秒
        }
    }
    EXPECT_NEAR(absT, 0.050, 1e-6);                  // 指定在 50 毫秒
    EXPECT_NEAR(relT, 0.020, 1e-6);                  // 相对当前时刻延后 20 毫秒

    ASSERT_TRUE(acctest::beginNetwork("AcceptancePeriod", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;            // 周期网络第一拍后会暂停
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));
    simengine::SimulationEngine &engine = acctest::engineHolder().engine;
    const std::string path = acctest::modulePath();
    EXPECT_EQ(engine.cancelEvents(path, "beat"), 1); // 取消已经排好的下一拍
    ASSERT_TRUE(engine.resume());
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0)) << engine.lastError();
    acctest::copyTrace(&names, &times);
    EXPECT_EQ(countName(names, "beat"), 1);          // 只执行了暂停前的那一拍
    EXPECT_NEAR(times.empty() ? -1.0 : times[0], 0.010, 1e-6);  // 那一拍在 10 毫秒
}

/**
 * @brief 某个事件处理失败要留下记录，后面的事件继续调度。
 */
TEST(AccEvent, FaultIsRecordedAndSchedulingContinues) {
    SCOPED_TRACE("事件执行与异常处理");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceFault", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;            // 先执行会抛错的 boom，再执行 keep
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    simengine::SimulationEngine &engine = acctest::engineHolder().engine;
    std::vector<std::string> names;
    acctest::copyTrace(&names, nullptr);
    EXPECT_EQ(countName(names, "keep"), 1);          // boom 抛错之后，keep 仍然执行了
    EXPECT_GE(engine.isolatedHandlerFaults(), 1);    // 至少隔离了一次处理失败
    EXPECT_NE(engine.context().lastHandlerFault.find("验收探针"), std::string::npos)
        << engine.context().lastHandlerFault;        // 记录里应有探针抛出的那句说明
    EXPECT_NE(engine.state(), simengine::EngineState::Error);  // 单次处理失败不应把整场标成错误状态
}

/**
 * @brief 取消尚未执行的事件后不再执行；仿真结束时待执行事件已经清空。
 */
TEST(AccEvent, CancelAndCleanupAtEnd) {
    SCOPED_TRACE("事件取消与清理");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceOrder", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));  // 四条都执行完
    EXPECT_EQ(acctest::engineHolder().engine.pendingEventCount(), 0);  // 结束后队列应为空

    ASSERT_TRUE(acctest::beginNetwork("AcceptanceStop", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;            // 这个网络会暂停，并排一条很远的 far
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));
    simengine::SimulationEngine &engine = acctest::engineHolder().engine;
    const std::vector<simengine::PendingEventInfo> pending = engine.queryEvents(0.0, 2000.0);  // 查今后 2000 秒
    bool sawFar = false;
    for (std::size_t i = 0; i < pending.size(); ++i) {
        if (pending[i].name == "far") {
            sawFar = true;                           // 停止前，这条远事件还在队列里
        }
    }
    EXPECT_TRUE(sawFar);
    engine.requestStop();                            // 请求停止，far 不应再执行
    engine.waitUntilIdle();
    std::vector<std::string> names;
    acctest::copyTrace(&names, nullptr);
    EXPECT_FALSE(namesContain(names, "far"));        // 执行记录里没有 far
    EXPECT_EQ(engine.pendingEventCount(), 0);        // 停止后队列也已清空
}

/**
 * @brief 暂停后能查到尚未执行的事件，也能查到异常记录。
 */
TEST(AccEvent, QueryPendingAndFaults) {
    SCOPED_TRACE("事件状态监控");
    ASSERT_TRUE(acctest::beginNetwork("AcceptanceQuery", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;
    ASSERT_TRUE(acctest::waitUntil(acctest::pausedPred, 5.0));
    simengine::SimulationEngine &engine = acctest::engineHolder().engine;
    const int count = engine.pendingEventCount();    // 待执行数量
    double nextT = -1.0;                             // 下一条的仿真时刻，先放一个无效值
    EXPECT_TRUE(engine.peekNextEventTime(&nextT));   // 应能看到下一条
    const std::vector<simengine::PendingEventInfo> range = engine.queryEvents(0.0, 1.0);  // 第一秒内的全部
    EXPECT_EQ(static_cast<int>(range.size()), count);  // 查询结果的条数应和计数相同
    EXPECT_NEAR(nextT, 0.005, 1e-6);                 // 下一条在 5 毫秒

    bool ordered = true;                             // 先假设查询结果已经排好序
    for (std::size_t i = 1; i < range.size(); ++i) {
        if (range[i].simTimeSec + 1e-12 < range[i - 1].simTimeSec) {
            ordered = false;                         // 后一条的时刻更早，顺序错了
        }
        if ((range[i].simTimeSec == range[i - 1].simTimeSec) && (range[i].priority < range[i - 1].priority)) {
            ordered = false;                         // 同一时刻应是数值小的排在前面
        }
    }
    EXPECT_TRUE(ordered);
    engine.requestStop();
    engine.waitUntilIdle();

    ASSERT_TRUE(acctest::beginNetwork("AcceptanceFault", simengine::ClockMode::Logical, 1.0))
        << acctest::engineHolder().error;            // 再跑一场会抛错的网络
    ASSERT_TRUE(acctest::waitUntil(acctest::idlePred, 5.0));
    EXPECT_GE(acctest::engineHolder().engine.isolatedHandlerFaults(), 1);  // 能查到隔离过的异常次数
    EXPECT_FALSE(acctest::engineHolder().engine.context().lastHandlerFault.empty());  // 最近一次异常文字不是空的
}
