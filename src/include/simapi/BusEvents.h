#pragma once



/**

 * @file BusEvents.h

 * @brief 插件间通信的全部消息类型（普通 C++ 结构体，无序列化）

 *

 * 统一放在命名空间 simapi。每个类型提供静态 topic()，

 * 配合 EventBus::publish(msg) / subscribe<T>()。

 *

 * 当前消息类型一览：

 * - simapi::StateEvent（含 SimulationState 枚举）

 * - simapi::HeartbeatEvent

 * - simapi::HostQuitEvent（宿主退出）

 * - simapi::ClockModeEvent（切换逻辑/墙钟推进）
 * - simapi::PluginLoadRequest / PluginUnloadRequest / PluginOpResultEvent（运行期装卸插件）

 * - simapi::EchoAckEvent（含嵌套与常用容器示例）
 * - simapi::CreateModuleEvent / DeleteModuleEvent / InjectDataEvent / ModuleOpResultEvent（见 ModuleEvents.h）

 */



#include "simapi/ISimulationControl.h"
#include "simapi/ModuleEvents.h"



#include <cstdint>

#include <map>

#include <string>

#include <vector>



namespace simapi {



/** @brief 将仿真引擎状态枚举转为可读名称。 */

inline const char *simulationStateName(simengine::SimulationState state) {

    switch (state) {

    case simengine::SimulationState::Created:

        return "Created";

    case simengine::SimulationState::Initialized:

        return "Initialized";

    case simengine::SimulationState::Running:

        return "Running";

    case simengine::SimulationState::Paused:

        return "Paused";

    case simengine::SimulationState::Stopped:

        return "Stopped";

    case simengine::SimulationState::Error:

        return "Error";

    default:

        break;

    }

    return "Unknown";

}



/**
 * @brief 将状态原因码还原为改造前的字面量文本。
 *
 * None 返回空串。Unknown 与未列入的数值都返回 "unknown"。
 * 返回值指向静态字面量。
 */
inline const char *stateReasonName(simengine::StateReason reason) {
    switch (reason) {
    case simengine::StateReason::None:
        return "";
    case simengine::StateReason::Initialized:
        return "initialized";
    case simengine::StateReason::Running:
        return "running";
    case simengine::StateReason::Paused:
        return "paused";
    case simengine::StateReason::Resumed:
        return "resumed";
    case simengine::StateReason::Stopped:
        return "stopped";
    case simengine::StateReason::KernelReady:
        return "kernel_ready";
    case simengine::StateReason::KernelFailed:
        return "kernel_failed";
    case simengine::StateReason::ModelsLoaded:
        return "models_loaded";
    case simengine::StateReason::ModelsFailed:
        return "models_failed";
    case simengine::StateReason::SimEndOk:
        return "sim_end_ok";
    case simengine::StateReason::SimEndFail:
        return "sim_end_fail";
    case simengine::StateReason::ClockLogical:
        return "clock_logical";
    case simengine::StateReason::ClockWall:
        return "clock_wall";
    case simengine::StateReason::SimStart:
        return "sim_start";
    case simengine::StateReason::SimStartAsync:
        return "sim_start_async";
    case simengine::StateReason::SimStartAsyncFail:
        return "sim_start_async_fail";
    case simengine::StateReason::StopRequested:
        return "stop_requested";
    case simengine::StateReason::Restart:
        return "restart";
    case simengine::StateReason::ChangeScenario:
        return "change_scenario";
    case simengine::StateReason::SimStartPaused:
        return "sim_start_paused";
    case simengine::StateReason::PausedAtZero:
        return "paused_at_zero";
    case simengine::StateReason::SimStartPausedFail:
        return "sim_start_paused_fail";
    case simengine::StateReason::Unknown:
        return "unknown";
    default:
        break;
    }
    return "unknown";
}

/** @brief 引擎状态变化。主题：simengine/state */

struct StateEvent {

    simengine::SimulationState state; /**< 引擎当前生命周期/运行状态枚举 */
    /** @brief 状态原因码。日志文本用 stateReasonName()。 */
    simengine::StateReason message;



    /** @brief 默认构造：Created，无原因 */

    StateEvent(void) : state(simengine::SimulationState::Created), message(simengine::StateReason::None) {}

    /** @brief 用状态枚举与原因码构造事件 */

    StateEvent(simengine::SimulationState s, simengine::StateReason reason)

        : state(s), message(reason) {}



    /** @brief 返回本事件在总线上的主题名 */

    static const char *topic(void) { return "simengine/state"; }

};

static_assert(sizeof(StateEvent) <= 8,
              "StateEvent 应为 4 字节状态加 1 字节原因码");



/** @brief 引擎心跳。主题：simengine/heartbeat */

struct HeartbeatEvent {

    double simTimeSec;       /**< 当前仿真时间（秒） */

    uint64_t tick; /**< 心跳计数 / 节拍序号 */



    /** @brief 默认构造：时间为 0，节拍为 0 */

    HeartbeatEvent(void) : simTimeSec(0.0), tick(0) {}

    /** @brief 用仿真时间与节拍构造心跳事件 */

    HeartbeatEvent(double t, uint64_t k) : simTimeSec(t), tick(k) {}



    /** @brief 返回本事件在总线上的主题名 */

    static const char *topic(void) { return "simengine/heartbeat"; }

};



/**

 * @brief 请求宿主退出事件循环。主题：simhost/quit

 *

 * 任意插件 publish 后，SimHost 结束主循环并 unloadAll。

 * Ctrl+C 也会发布本消息（统一退出路径）。

 */

struct HostQuitEvent {

    std::string reason; /**< 退出原因（可选） */



    /** @brief 默认构造 */

    HostQuitEvent(void) {}

    /** @brief 带原因构造 */

    explicit HostQuitEvent(std::string r) : reason(std::move(r)) {}



    /** @brief 返回本事件在总线上的主题名 */

    static const char *topic(void) { return "simhost/quit"; }

};



/**

 * @brief 请求切换仿真推进模式。主题：simengine/clock_mode

 *

 * 任意插件 publish 后，simengine.core 调用 setClockMode / setRealtimeScale。

 * scale>0 时同时作为墙钟倍率；scale<=0 表示沿用当前/默认倍率。

 */

struct ClockModeEvent {

    simengine::ClockMode mode; /**< Logical=尽快跑；Wall=对齐墙钟 */

    double scale;              /**< Wall 倍率；<=0 表示不改倍率 */



    /** @brief 默认构造：墙钟 1.0 */

    ClockModeEvent(void) : mode(simengine::ClockMode::Wall), scale(-1.0) {}

    /** @brief 只指定模式 */

    explicit ClockModeEvent(simengine::ClockMode m) : mode(m), scale(-1.0) {}

    /** @brief 指定模式与墙钟倍率 */

    ClockModeEvent(simengine::ClockMode m, double s) : mode(m), scale(s) {}



    /** @brief 返回本事件在总线上的主题名 */

    static const char *topic(void) { return "simengine/clock_mode"; }

};



// ---------------------------------------------------------------------------

// EchoAckEvent：演示总线消息里可用的常用 C++ 数据类型与嵌套结构

// ---------------------------------------------------------------------------



/** @brief 示例枚举（作用域枚举）。 */

enum class EchoSeverity {

    Info = 0,

    Warn = 1,

    Error = 2

};



/** @brief 三维坐标（嵌套结构体示例）。 */

struct EchoVec3 {

    double x; /**< X */

    double y; /**< Y */

    double z; /**< Z */



    /** @brief 默认构造为零向量。 */

    EchoVec3(void) : x(0.0), y(0.0), z(0.0) {}

    /** @brief 用三个分量构造。 */

    EchoVec3(double ax, double ay, double az) : x(ax), y(ay), z(az) {}

};



/** @brief 目标信息（再嵌套一层：内含 EchoVec3）。 */

struct EchoTarget {

    int32_t id;       /**< 目标 ID */

    std::string name; /**< 目标名称 */

    EchoVec3 pos;     /**< 位置 */

    bool active;      /**< 是否有效 */



    /** @brief 默认构造。 */

    EchoTarget(void) : id(0), active(false) {}

    /** @brief 用字段构造目标。 */

    EchoTarget(int32_t i, std::string n, EchoVec3 p, bool a)

        : id(i), name(std::move(n)), pos(p), active(a) {}

};



/**

 * @brief 示例插件回执。主题：sample/echo_ack

 *

 * 字段覆盖常用数据类型示例（可按需删减）：

 * - 标量：bool / 整型 / 浮点 / 枚举 / string

 * - 嵌套：EchoTarget、EchoVec3

 * - 容器：vector、map、定长数组

 */

struct EchoAckEvent {

    bool ok;               /**< 是否成功 */

    int32_t code;          /**< 业务码 */

    int64_t seq;           /**< 序号 */

    float score;           /**< 单精度分数 */

    double timestamp;      /**< 时间戳（秒） */

    EchoSeverity severity; /**< 枚举 */

    std::string text;      /**< 文本 */



    EchoTarget primary; /**< 主目标（内含 EchoVec3） */



    std::vector<int32_t> tags;             /**< 整型列表 */

    std::vector<EchoTarget> targets;       /**< 结构体列表 */

    std::map<std::string, double> metrics; /**< 字符串→浮点映射 */

    double origin[3];                      /**< 定长数组示例 [x,y,z] */



    /** @brief 默认构造：标量归零，容器为空。 */

    EchoAckEvent(void)

        : ok(false),

          code(0),

          seq(0),

          score(0.0F),

          timestamp(0.0),

          severity(EchoSeverity::Info) {

        origin[0] = origin[1] = origin[2] = 0.0;

    }



    /** @brief 仅填文本的便捷构造（其余字段为默认值）。 */

    explicit EchoAckEvent(std::string t) : EchoAckEvent() { text = std::move(t); }



    /** @brief 返回本事件在总线上的主题名 */

    static const char *topic(void) { return "sample/echo_ack"; }

};

/**
 * @brief 请求宿主在主线程装载一个插件。主题：simhost/plugin_load
 *
 * 总线回调里只入队。SimHost 主循环调用 PluginManager::drainHotplug() 时才真正装载。
 */
struct PluginLoadRequest {
    std::uint64_t requestId; /**< 调用方自己的请求号，结果事件原样带回 */
    std::string path;        /**< 插件动态库路径 */

    PluginLoadRequest(void) : requestId(0) {}
    PluginLoadRequest(std::uint64_t id, std::string pluginPath)
        : requestId(id), path(std::move(pluginPath)) {}

    static const char *topic(void) { return "simhost/plugin_load"; }
};

/**
 * @brief 请求宿主在主线程卸载一个插件。主题：simhost/plugin_unload
 */
struct PluginUnloadRequest {
    std::uint64_t requestId; /**< 调用方自己的请求号 */
    std::string pluginId;    /**< 插件 id，例如 simengine.core */

    PluginUnloadRequest(void) : requestId(0) {}
    PluginUnloadRequest(std::uint64_t id, std::string plugin)
        : requestId(id), pluginId(std::move(plugin)) {}

    static const char *topic(void) { return "simhost/plugin_unload"; }
};

/**
 * @brief 一次运行期装载或卸载的结果。主题：simhost/plugin_op_result
 *
 * 成功和失败都会发。status 与 simfw::Status 的数值一致。
 */
struct PluginOpResultEvent {
    std::uint64_t requestId; /**< 对应请求号 */
    std::string action;      /**< "load" 或 "unload" */
    bool ok;                 /**< 是否成功 */
    int status;              /**< simfw::Status 的整数值 */
    std::string message;     /**< 给人看的说明 */
    std::string summary;     /**< 和 message 相同，留给界面摘要 */

    PluginOpResultEvent(void) : requestId(0), ok(false), status(0) {}

    static const char *topic(void) { return "simhost/plugin_op_result"; }
};

}  // namespace simapi


