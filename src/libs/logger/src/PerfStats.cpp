/**
 * @file PerfStats.cpp
 * @brief 性能计数的唯一存储。本 cpp 编进 logger.dll，避免每个 DLL 各有一份副本。
 */

#include "simlogger/PerfStats.h"
#include "simlogger/SimLogger.h"

#include <atomic>

namespace simlogger {
namespace {

/**
 * @brief 仿真事件
 */
std::atomic<uint64_t> g_eventsExecuted(0);
/**
 * @brief 处理器隔离
 */
std::atomic<uint64_t> g_handlerIsolated(0);
/**
 * @brief 监听器隔离
 */
std::atomic<uint64_t> g_listenerIsolated(0);
/**
 * @brief 发布次数
 */
std::atomic<uint64_t> g_busPublished(0);
/**
 * @brief 当前未派发数量
 */
std::atomic<uint64_t> g_busDepth(0);
/**
 * @brief 深度峰值
 */
std::atomic<uint64_t> g_busHighWater(0);
/**
 * @brief 日志丢弃
 */
std::atomic<uint64_t> g_logDropped(0);
/**
 * @brief 录制丢弃
 */
std::atomic<uint64_t> g_recordDropped(0);
/**
 * @brief 录制字节
 */
std::atomic<uint64_t> g_recordBytes(0);
/**
 * @brief 仿真结束时是否写入日志
 */
std::atomic<bool> g_reportOnFinish(false);

/** @brief 把高水位抬到至少 value。并发时用比较交换，避免把较小的旧值写回去。 */
void raiseHighWater(uint64_t value) {
    uint64_t cur = g_busHighWater.load();
    while ((value > cur) && (!(g_busHighWater.compare_exchange_weak(cur, value)))) {
        // cur 已被别的线程更新，用新的 cur 再比一次
    }
}

}  // namespace

void PerfStats::noteEventExecuted(void) {
    g_eventsExecuted.fetch_add(1);
}

void PerfStats::noteHandlerIsolated(void) {
    g_handlerIsolated.fetch_add(1);
}

void PerfStats::noteListenerIsolated(void) {
    g_listenerIsolated.fetch_add(1);
}

void PerfStats::noteBusEnqueued(void) {
    g_busPublished.fetch_add(1);                         // 发布次数与是否还在队列里无关
    const uint64_t depth = g_busDepth.fetch_add(1) + 1;  // 加之前的值再加一，得到入队后的深度
    raiseHighWater(depth);
}

void PerfStats::noteBusDequeued(void) {
    uint64_t cur = g_busDepth.load();
    while ((cur > 0) && (!(g_busDepth.compare_exchange_weak(cur, cur - 1)))) {
        // 深度已经被别的派发改过，重新读再减，减到 0 为止
    }
}

void PerfStats::noteLogDropped(void) {
    g_logDropped.fetch_add(1);
}

void PerfStats::noteRecordDropped(uint64_t count) {
    g_recordDropped.fetch_add(count);
}

void PerfStats::noteRecordBytes(uint64_t count) {
    g_recordBytes.fetch_add(count);
}

PerfSnapshot PerfStats::snapshot(void) {
    PerfSnapshot snap;
    snap.eventsExecuted = g_eventsExecuted.load();
    snap.handlerIsolated = g_handlerIsolated.load();
    snap.listenerIsolated = g_listenerIsolated.load();
    snap.busPublished = g_busPublished.load();
    snap.busQueueHighWater = g_busHighWater.load();
    snap.logDropped = g_logDropped.load();
    snap.recordDropped = g_recordDropped.load();
    snap.recordBytes = g_recordBytes.load();
    return snap;
}

void PerfStats::setReportOnFinish(bool enabled) {
    g_reportOnFinish.store(enabled);
}

void PerfStats::reportIfEnabled(void) {
    if (!(g_reportOnFinish.load())) {
        return;                                          // 开关关闭：不写日志，也不清掉正在累加的计数
    }
    const PerfSnapshot snap = snapshot();                // 先取样，下面这条日志本身不计入本场
    SIM_INFO() << "性能统计"
               << " 事件=" << snap.eventsExecuted
               << " 模型异常隔离=" << snap.handlerIsolated
               << " 监听器异常隔离=" << snap.listenerIsolated
               << " 总线发布=" << snap.busPublished
               << " 总线积压峰值=" << snap.busQueueHighWater
               << " 日志丢弃=" << snap.logDropped
               << " 录制丢弃=" << snap.recordDropped
               << " 录制字节=" << snap.recordBytes;
    reset();                                             // 同一进程下一场从零再计
    SimLogger::instance().flush();                       // 结束回调返回前，这行已经进日志文件
}

void PerfStats::reset(void) {
    g_eventsExecuted.store(0);
    g_handlerIsolated.store(0);
    g_listenerIsolated.store(0);
    g_busPublished.store(0);
    g_busDepth.store(0);
    g_busHighWater.store(0);
    g_logDropped.store(0);
    g_recordDropped.store(0);
    g_recordBytes.store(0);
}

}  // namespace simlogger
