/**
 * @file main.cpp
 * @brief 性能快照：仿真事件计数、总线发布和高水位、监听器隔离。
 */

#include "simfw/EventBus.h"
#include "simlogger/PerfStats.h"
#include "simlogger/SimLogger.h"

#include <chrono>
#include <ctime>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

struct TickEvent {
    int n = 0;
    static const char *topic(void) { return "test/perf_tick"; }
};

int g_failed = 0;

void expect(bool cond, const char *what) {
    if (!(cond)) {
        std::cout << "失败: " << what << std::endl;
        ++g_failed;
    } else {
        std::cout << "通过: " << what << std::endl;
    }
}

std::string todayYmd(void) {
    const std::time_t now = std::time(nullptr);
    std::tm tm;
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    return std::string(buf);
}

void testReportSwitch(void) {
    simlogger::PerfStats::setReportOnFinish(false);
    simlogger::PerfStats::reset();
    simlogger::PerfStats::noteEventExecuted();
    simlogger::PerfStats::reportIfEnabled();
    expect(simlogger::PerfStats::snapshot().eventsExecuted == 1,
           "关闭时不写性能统计也不清零");

    simlogger::LoggerConfig cfg;
    cfg.logDirectory = "test_perf_report";
    cfg.consoleEnabled = false;
    cfg.fileEnabled = true;
    cfg.asyncEnabled = false;
    cfg.archiveDays = 0;
    cfg.purgeArchiveDays = 0;
    cfg.logPerfStats = true;
    simlogger::SimLogger::instance().initialize(cfg);
    simlogger::PerfStats::reset();
    simlogger::PerfStats::noteEventExecuted();
    simlogger::PerfStats::noteHandlerIsolated();
    simlogger::PerfStats::reportIfEnabled();
    expect(simlogger::PerfStats::snapshot().eventsExecuted == 0, "写完统计后计数清零");

    const std::string path = "test_perf_report/" + todayYmd() + "/runtime.log";
    std::ifstream in(path.c_str());
    std::string all;
    std::string line;
    while (std::getline(in, line)) {
        all += line;
    }
    expect(all.find("性能统计") != std::string::npos, "日志里有性能统计");
    expect(all.find("事件=1") != std::string::npos, "日志里的事件次数是 1");
    expect(all.find("模型异常隔离=1") != std::string::npos, "日志里的模型异常隔离是 1");
}

}  // namespace

int main(void) {
    testReportSwitch();
    simlogger::PerfStats::reset();                         // 清掉进程里可能已经有的计数
    simlogger::PerfStats::noteEventExecuted();
    simlogger::PerfStats::noteEventExecuted();
    simlogger::PerfStats::noteEventExecuted();
    simlogger::PerfStats::noteHandlerIsolated();
    simlogger::PerfStats::noteRecordDropped(2);
    simlogger::PerfStats::noteRecordBytes(100);

    simfw::EventBus bus;
    bus.pauseDispatch();                                   // 先积压，高水位才量得到
    bus.publish(TickEvent{1});
    bus.publish(TickEvent{2});
    bus.publish(TickEvent{3});
    bus.publish(TickEvent{4});
    const simlogger::PerfSnapshot piled = simlogger::PerfStats::snapshot();
    expect(piled.eventsExecuted == 3, "仿真事件计数为 3");
    expect(piled.handlerIsolated == 1, "处理器隔离计数为 1");
    expect(piled.busPublished >= 4, "总线发布次数至少 4");
    expect(piled.busQueueHighWater >= 4, "暂停派发时队列高水位至少 4");
    expect(piled.recordDropped == 2, "录制丢弃计数为 2");
    expect(piled.recordBytes == 100, "录制字节计数为 100");

    bus.subscribe<TickEvent>([](const TickEvent &event) {
        if (event.n == 1) {
            throw std::runtime_error("perf boom");         // 监听器自己不用再包 try
        }
    });
    bus.resumeDispatch();
    bus.publish(TickEvent{1});
    for (int i = 0; (i < 50) && (bus.isolatedListenerFaults() < 1); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const simlogger::PerfSnapshot after = simlogger::PerfStats::snapshot();
    expect(bus.isolatedListenerFaults() >= 1, "总线上的隔离次数至少 1");
    expect(after.listenerIsolated >= 1, "快照里的监听器隔离次数至少 1");

    simlogger::SimLogger::instance().shutdown();           // 隔离时写过错误日志，主线程关掉写线程
    if (g_failed == 0) {
        std::cout << "性能统计测试全部通过" << std::endl;
        return 0;
    }
    std::cout << "性能统计测试失败 " << g_failed << " 项" << std::endl;
    return 1;
}
