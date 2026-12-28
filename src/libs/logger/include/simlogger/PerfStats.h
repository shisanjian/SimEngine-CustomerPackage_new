#pragma once

/**
 * @file PerfStats.h
 * @brief 进程级性能计数。放在 logger DLL 里，是为了仿真、总线、录制、日志共用同一份原子变量。
 *
 * 仿真线程和总线线程只做原子加一。谁要看数字，谁在自己的线程上调 snapshot()。
 * 不要在热路径上分配字符串或写磁盘。
 */

#include "simlogger/Export.h"

#include <cstdint>

namespace simlogger {

/** @brief 某一时刻的计数拷贝。读到的各字段不一定来自同一条指令，够做周期采样。 */
struct PerfSnapshot {
    uint64_t eventsExecuted = 0;      ///< 已执行的仿真事件次数
    uint64_t handlerIsolated = 0;     ///< handleMessage 抛出后被隔离的次数
    uint64_t listenerIsolated = 0;    ///< EventBus 监听器抛出后被隔离的次数
    uint64_t busPublished = 0;        ///< EventBus::publish 次数
    uint64_t busQueueHighWater = 0;   ///< 总线待派发队列深度的历史峰值
    uint64_t logDropped = 0;          ///< 日志队列满而丢弃的条数
    uint64_t recordDropped = 0;       ///< 录制队列满而丢弃的帧数
    uint64_t recordBytes = 0;         ///< 录制文件已写出的字节数
};

/**
 * @brief 全部计数都是进程内原子量。reset() 只给测试把上一轮清掉。
 */
class SIMLOGGER_API PerfStats {
public:
    static void noteEventExecuted(void);                 ///< 仿真线程每执行一个事件加一
    static void noteHandlerIsolated(void);               ///< 事件处理器异常被隔离时加一
    static void noteListenerIsolated(void);              ///< 总线监听器异常被隔离时加一
    static void noteBusEnqueued(void);                   ///< publish 入队：发布次数和队列深度同时加
    static void noteBusDequeued(void);                   ///< 总线工作线程派发掉一条后队列深度减一
    static void noteLogDropped(void);                    ///< 日志没能进写队列
    static void noteRecordDropped(uint64_t count);   ///< 录制帧被丢弃
    static void noteRecordBytes(uint64_t count);     ///< 录制写线程实际写出的字节
    static PerfSnapshot snapshot(void);                  ///< 拷贝当前计数
    static void reset(void);                             ///< 全部归零，测试开始时调用
    static void setReportOnFinish(bool enabled);     ///< 仿真结束时是否把快照写进日志
    static void reportIfEnabled(void);                   ///< 开关打开时写一条 Info，然后把计数清零
};

}  // namespace simlogger
