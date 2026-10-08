#pragma once

/**
 * @file EngineContext.h
 * @brief 仿真引擎共享状态 + 停止/暂停请求标志。
 *
 * 停止/暂停标志实现在 EngineContext.cpp（simengine.dll 内一份），
 * 测试 exe / 插件里的模型必须走这些导出函数，不能各自再有一份 static。
 */

#include "engine/Export.h"
#include "simapi/ISimulationControl.h"

#include <atomic>
#include <functional>
#include <string>

namespace simengine {

enum class EngineState {
    Created = 0,      ///< 对象已构造，尚未 initialize
    Initialized = 1,  ///< OMNeT 内核与 MinimalEnv 已就绪，可 loadModels / start
    Running = 2,      ///< 离散事件主循环正在 executeEvent
    Paused = 3,       ///< 主循环空转等待，仿真时钟不推进
    Stopped = 4,      ///< 正常结束或用户停止，网络已拆除
    Error = 5         ///< 搭网/跑事件/finish 出错，lastError 有文案
};

struct EngineContext {
    EngineState state = EngineState::Created; ///< 当前阶段
    std::string networkName;                  ///< 最近一次 setupNetwork 成功的 NED network 名
    std::string nedFolder;                    ///< loadNedFolder 成功时的目录
    double timeLimitSec = 0.0;                ///< 仿真时间上限（秒）；<=0 表示不截断
    ClockMode clockMode = ClockMode::Logical; ///< Logical / Wall
    double realtimeScale = 1.0;               ///< Wall 倍率
    double wallScale = 1.0;                   ///< 切回 Wall 时恢复的倍率
    std::string lastError;                    ///< 最近失败原因
    int isolatedHandlerFaults = 0;            ///< 本场 handleMessage 异常被隔离的次数
    std::string lastHandlerFault;             ///< 最近一次被隔离的异常文案
    std::string lastCreatedModulePath;        ///< 最近一次动态创建成功的模块全路径
    /** @brief 仿真线程 flush 完一次 create/delete 后调用（可空）。 */
    std::function<void(bool ok, std::string op, std::string path, std::string err)> onModuleOpDone;
};

SIMENGINE_API std::atomic<bool> &engineStopRequested();
SIMENGINE_API std::atomic<bool> &enginePauseRequested();
SIMENGINE_API void requestEngineStop();
SIMENGINE_API void clearEngineStopRequest();
SIMENGINE_API bool isEngineStopRequested();
SIMENGINE_API void requestEnginePause();
SIMENGINE_API void clearEnginePauseRequest();
SIMENGINE_API bool isEnginePauseRequested();
/** @brief startPaused 置位。run() 清掉普通暂停标志之后再读它，保证第一件事就是停在时间 0。 */
SIMENGINE_API void requestEngineHoldAtStart();
SIMENGINE_API void clearEngineHoldAtStart();
SIMENGINE_API bool consumeEngineHoldAtStart();
/** @brief 有待 flush 的 inject/模块操作：打断 Wall 的 waitUntil。 */
SIMENGINE_API std::atomic<bool> &engineFlushRequested();
SIMENGINE_API void requestEngineFlush();
SIMENGINE_API void clearEngineFlushRequest();
SIMENGINE_API bool isEngineFlushRequested();
SIMENGINE_API std::atomic<int> &engineClockModeNow();
SIMENGINE_API std::atomic<double> &engineRealtimeScaleNow();
SIMENGINE_API void publishEngineClockHint(ClockMode mode, double realtimeScale);

}  // namespace simengine
