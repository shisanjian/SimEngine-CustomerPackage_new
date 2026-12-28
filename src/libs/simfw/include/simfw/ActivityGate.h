#pragma once

/**
 * @file ActivityGate.h
 * @brief 可选的活动标记。仿真引擎和回放都不再占用它。
 *
 * 仿真、录制、回放可以同时进行：回放使用自己的事件总线，
 * 录制只接收这场仿真写入的事实。本类留给仍想自己做互斥的调用方。
 */

#include "simfw/Export.h"

namespace simfw {

/** @brief 当前占着因果输出的活动。Idle 表示两边都没在跑。 */
enum class Activity {
    Idle = 0,         ///< 没有仿真，也没有回放
    Simulating = 1,   ///< 仿真线程正在跑 OMNeT
    Replaying = 2     ///< 回放线程正在按记录 publish
};

/**
 * @brief 进程内一把互斥闸。tryAcquire 只有在 Idle 时成功。
 * release 必须传入当初 acquire 的同一种活动，避免回放把仿真的占用清掉。
 */
class SIMFW_API ActivityGate {
public:
    static bool tryAcquire(Activity activity);  ///< 从空闲切到该活动；已被占用则 false
    static void release(Activity activity);     ///< 仅当当前就是该活动时才放回空闲
    static Activity current(void);                  ///< 读取当前占用者
};

}  // namespace simfw
