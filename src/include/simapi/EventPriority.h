#pragma once

/**
 * @file EventPriority.h
 * @brief 事件优先级约定：数值越小越先处理。
 *
 * 与 OMNeT++ cEvent::setSchedulingPriority 一致：同一到达时刻（或总线队列里
 * 同时积压时），较小的整数先被取出。默认 0。
 *
 * cMessage / CombatMessage：scheduleAt / send 之前调用 setSchedulingPriority
 * 或 CombatMessage::setPriority。已挂在 FES 上时不要改。
 * EventBus：publish(msg, priority)；省略则等于 Normal。
 *
 * 优先级只打破「同一时刻 / 同时积压」的并列；更早的仿真时间、更早入队且
 * 优先级相同的事件，仍然更先处理（稳定 FIFO）。
 */

namespace simapi {

/**
 * @brief 常用优先级档位。可直接写任意 int；档位只是避免魔法数。
 *
 * 必须是编译期常量，以便当默认实参使用。取值落在 short 范围内，
 * 以便直接传给 OMNeT++ 的 setSchedulingPriority(short)。
 */
struct EventPriority {
    static const int Urgent = -100;  ///< 立刻处理：关停、故障、宿主退出
    static const int High = -10;     ///< 高于普通：交战命令、模式切换
    static const int Normal = 0;     ///< 缺省；与旧代码 publish(msg) 行为相同
    static const int Low = 10;       ///< 可延后：心跳、日志、统计
    static const int Idle = 100;     ///< 空闲时再做
};

}  // namespace simapi
