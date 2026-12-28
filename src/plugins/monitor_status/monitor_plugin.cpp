/**
 * @file monitor_plugin.cpp
 * @brief 状态监控插件实现（唯一源文件；声明见 monitor_plugin.h）。
 *
 * 四个核心能力：initialize / detectLocal / detectPeer / report。
 * 运行模型：事件回调（刷新）+ watchdog 线程（周期超时判定 + 统一节拍）+ 翻转即时上报。
 * 依赖：框架**已有**接口（IPlugin / IPluginContext / EventBus / PluginState），无需改框架。
 * 调试日志：可选，内联在本文件中（环境变量 SIMENGINE_DEBUG_LOG 或 cfg.debugLog 开启）。
 */

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS     // 允许使用 fopen/getenv（必须在 CRT 头之前）
#endif

#include "monitor_plugin.h"   // 本插件声明（内含 monitor_api.h：协议/主题/发送器/表工具）
#include "simapi/BusEvents.h" // StateEvent：simengine.core 的 publishState 发到 simengine/state

#include <simfw/MiniJson.h>   // 框架级极简 JSON：读 <hostDir>/config/monitor.json

#include <chrono>
#include <cstdint>
#include <sstream>
#include <utility>



/**
 * @file DebugLog.h
 * @brief 调试日志工具（只写文件，不弹窗；header-only，跨平台）。
 *
 * 设计：
 *   - 调试开关（环境变量优先）：
 *       ① 环境变量 SIMENGINE_DEBUG_LOG = 1/0
 *          （兼容旧名 SIMENGINE_DEBUG_CONSOLE，两者都读；新名优先）
 *       ② 代码/配置项（如 MonitorConfig.debugLog：1=开启、0=关闭）
 *   - 调试函数：
 *       start(tag)        打开调试日志文件（幂等；写一行头信息）
 *       stop()            关闭日志文件
 *       line(text)        写一行
 *       printf(fmt, args...)  格式化写一行（未开启时零开销）
 *       active()          当前是否已开启
 *       envFlag()         -1=环境变量未设置；0=显式关闭；1=显式开启
 *       logPath()         当前日志文件路径（未开启时为空）
 *
 * 日志位置：%TEMP%\<tag>.debug_<pid>.log（tag 为空时为 simengine.debug_<pid>.log）
 *   Windows 下以 FILE_SHARE_READ 打开，便于任意编辑器/`Get-Content -Wait` 实时查看；
 *   启动前的头信息行会记录 tag 与 pid，便于多实例区分。
 *
 * 安全阀：单个日志文件写入上限 16MB，超出后自动停止写入（并写一行提示）。
 * 需要整体禁用时定义宏 SIMAPI_NO_DEBUG_LOG（全部变为空操作）。
 */

// ===========================================================================
// 调试日志（内联精简版；只写文件、不弹窗）
//   开关：环境变量 SIMENGINE_DEBUG_LOG=1/0（兼容旧名 SIMENGINE_DEBUG_CONSOLE，新名优先）
//         > MonitorConfig::debugLog
//   路径：%TEMP%\<tag>.debug_<pid>.log（tag 为空时用 simengine）
//   上限：单文件 16MB，超出停止写入；定义 SIMAPI_NO_DEBUG_LOG 可整体关闭（空操作）
// ===========================================================================
#if !defined(SIMAPI_NO_DEBUG_LOG)
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sstream>

namespace simapi {

/** @brief 调试日志（静态单例）：start/stop/active/line/printf/envFlag/logPath。 */
class DebugLog {
public:
    /** @brief 打开日志文件（幂等）。@return 是否处于开启状态。 */
    static bool start(const std::string &tag = std::string()) {
        std::lock_guard<std::mutex> lock(mu());
        if (s().active) {
            return true;
        }
        const std::string name = tag.empty() ? std::string("simengine") : tag;
        s().path = tempDir() + separator() + name + ".debug_" + pidStr() + ".log";
        s().fp = std::fopen(s().path.c_str(), "wb");
        if (!(s().fp)) {
            s().path.clear();
            return false;
        }
        s().active = true;
        s().bytes = 0;
        writeLocked("# debug log start tag=" + name + " pid=" + pidStr());
        return true;
    }

    /** @brief 关闭日志文件（幂等；文件保留供事后查看）。 */
    static void stop(void) {
        std::lock_guard<std::mutex> lock(mu());
        if (!(s().active)) {
            return;
        }
        writeLocked("# debug log stop");
        (void)std::fclose(s().fp);
        s().fp = nullptr;
        s().active = false;
    }

    /** @brief 当前是否已开启。 */
    static bool active(void) { return s().active; }

    /** @brief 写一行（未开启时空操作）。 */
    static void line(const std::string &text) {
        if (!(s().active)) {
            return;
        }
        std::lock_guard<std::mutex> lock(mu());
        writeLocked(text);
    }

    /** @brief 格式化写一行（未开启时零开销）。 */
    template <typename... Args>
    static void printf(const char *fmt, Args... args) {
        if (!(s().active)) {
            return;
        }
        char buf[512];
        (void)std::snprintf(buf, sizeof(buf), fmt, args...);
        line(std::string(buf));
    }

    /**
     * @brief 环境变量开关。
     * @return -1=未设置；0=显式关闭；1=显式开启（新名优先，兼容旧名）
     */
    static int envFlag(void) {
        const int v = parseFlag(readEnv("SIMENGINE_DEBUG_LOG"));
        if (v >= 0) {
            return v;
        }
        return parseFlag(readEnv("SIMENGINE_DEBUG_CONSOLE"));
    }

    /** @brief 当前日志文件路径（未开启时为空）。 */
    static std::string logPath(void) { return s().active ? s().path : std::string(); }

private:
    struct State {
        std::atomic<bool> active{false};
        std::FILE *fp = nullptr;
        std::string path;
        std::size_t bytes = 0;
    };
    static State &s(void) {
        static State st;
        return st;
    }
    static std::mutex &mu(void) {
        static std::mutex m;
        return m;
    }
    static void writeLocked(const std::string &text) {
        if ((!(s().fp)) || (s().bytes >= kMaxBytes)) {
            return;                                  // 未开启或已达上限
        }
        const std::string all = text + "\n";
        s().bytes += all.size();
        (void)std::fwrite(all.data(), 1, all.size(), s().fp);
        (void)std::fflush(s().fp);                         // 边跑边看
    }
    static std::string readEnv(const char *name) {
        const char *v = std::getenv(name);
        return v ? std::string(v) : std::string();
    }
    static int parseFlag(const std::string &v) {
        if (v.empty()) {
            return -1;
        }
        return ((v == "0") || (v == "false") || (v == "off")) ? 0  : 1;
    }
    static std::string separator(void) {
#ifdef _WIN32
        return std::string("\\");
#else
        return std::string("/");
#endif
    }
    static std::string tempDir(void) {
#ifdef _WIN32
        char buf[MAX_PATH] = {0};
        const DWORD n = GetTempPathA(MAX_PATH, buf);
        std::string d = (n > 0) ? std::string(buf, n) : std::string(".");
        while ((!(d.empty())) && ((d[d.size() - 1] == '\\') || (d[d.size() - 1] == '/'))) {
            d.erase(d.size() - 1);
        }
        return d;
#else
        const char *t = std::getenv("TMPDIR");
        return t ? std::string(t) : std::string("/tmp");
#endif
    }
    static std::string pidStr(void) {
        std::ostringstream oss;
#ifdef _WIN32
        oss << static_cast<unsigned long>(GetCurrentProcessId());
#else
        oss << static_cast<unsigned long>(::getpid());
#endif
        return oss.str();
    }
    static const std::size_t kMaxBytes = 16U * 1024U * 1024U;  ///< 单文件上限
};

}  // namespace simapi

/** @brief 调试日志便捷宏（未开启时零开销）。 */
#define SIMAPI_DEBUG(...) (::simapi::DebugLog::printf(__VA_ARGS__))

#else  // SIMAPI_NO_DEBUG_LOG：整体空操作

namespace simapi {

/** @brief 调试日志空实现（定义 SIMAPI_NO_DEBUG_LOG 时启用）。 */
class DebugLog {
public:
    static bool start(const std::string & = std::string()) { return false; }
    static void stop(void) {}
    static bool active(void) { return false; }
    static void line(const std::string &) {}
    template <typename... Args>
    static void printf(const char *, Args...) {}
    static int envFlag(void) { return -1; }
    static std::string logPath(void) { return std::string(); }
};

}  // namespace simapi

#define SIMAPI_DEBUG(...) ((void)0)

#endif

namespace monitor {

using simfw::PluginState;
using simapi::PluginHealthObjKind;
using simapi::PluginHealthReason;

/** 引擎状态行的固定 id。不随 publishState 的文案变化，避免每拍多出一行。 */
const char *kSimStateRowId = "simengine/state";

/**
 * @brief 把仿真状态收成健康表能带的插件状态。
 * 暂停仍算在线（表里没有 Paused）。停止、出错走和心跳终态帧一样的离线原因。
 */
PluginState pluginStateFromSim(simengine::SimulationState s) {
    switch (s) {
    case simengine::SimulationState::Created:
        return PluginState::Discovered;
    case simengine::SimulationState::Initialized:
        return PluginState::Initialized;
    case simengine::SimulationState::Running:  /* 共用分支 */
    case simengine::SimulationState::Paused:
        return PluginState::Running;
    case simengine::SimulationState::Stopped:
        return PluginState::Stopped;
    case simengine::SimulationState::Error:
        return PluginState::Faulted;
    default:
        break;
    }
    return PluginState::Discovered;
}
using std::chrono::steady_clock;
using std::chrono::system_clock;
using std::chrono::duration_cast;
using std::chrono::milliseconds;

// ===========================================================================
// 静态工具函数
// ===========================================================================

/** @brief 生成监督表内部 key：不同类别的对象 id 用 kind 前缀隔离，避免冲突。 */
std::string MonitorPlugin::keyOf(PluginHealthObjKind kind, const std::string &id) {
    std::ostringstream oss;
    oss << static_cast<int>(kind) << ":" << id;
    return oss.str();
}

/** @brief 判断 s 是否以 prefix 开头。 */
bool MonitorPlugin::startsWith(const std::string &s, const std::string &prefix) {
    return (s.size() >= prefix.size()) && 
           s.compare(0, prefix.size(), prefix) == 0;
}

/** @brief 两个 steady 时刻之间的毫秒数（b 不晚于 a 时返回 0）。 */
uint64_t MonitorPlugin::steadyMsBetween(const steady_clock::time_point &a,
                                        const steady_clock::time_point &b) {
    if (b <= a) {
        return 0;
    }
    return static_cast<uint64_t>(duration_cast<milliseconds>(b - a).count());
}

/** @brief 当前墙钟（自 epoch 起的毫秒），用于健康表 tableWallMs。 */
uint64_t MonitorPlugin::wallClockMs(void) {
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

/** @brief 内部监督行 → 上报用健康表行。 */
simapi::PluginHealthRow MonitorPlugin::toHealthRow(
    const MonitoredRow &r, const steady_clock::time_point &now) const {
    simapi::PluginHealthRow out;
    out.objId = r.id;
    out.kind = r.kind;
    out.online = !(r.offline);
    out.state = r.state;
    out.reason = r.reason;
    out.lastSeenAgeMs = r.everSeen ? steadyMsBetween(r.lastSeen, now) : 0;
    return out;
}

/**
 * @brief 往监督表添加“启动基线”行（不加锁版本；调用方须持有 mu_）。
 *
 * 基线行 everSeen=false：收到第一帧前一律不判离线（有 grace 宽限），
 * 超过 graceMs 仍未收到任何帧才会上报 NeverSeen。
 */
void MonitorPlugin::addBaselineLocked(PluginHealthObjKind kind, const std::string &id) {
    if (id.empty()) {
        return;                              // 空 id 不入表
    }
    if ((kind == PluginHealthObjKind::Plugin) && (id == this->id())) {
        return;                              // 不监控插件自身（避免给自己报 NeverSeen）
    }
    MonitoredRow &r = rows_[keyOf(kind, id)];
    r.kind = kind;
    r.id = id;
    r.everSeen = false;                      // 从未收到输入
    r.offline = false;
    r.reason = PluginHealthReason::Online;
    r.state = PluginState::Discovered;
    r.timeoutHits = 0;
}

/** @brief 添加基线行（加锁版本，供 initialize 等单个调用使用）。 */
void MonitorPlugin::addBaseline(PluginHealthObjKind kind, const std::string &id) {
    std::lock_guard<std::mutex> lock(mu_);
    addBaselineLocked(kind, id);
}

/**
 * @brief 按“调试开关”同步调试日志状态（幂等）。
 *
 * 取值优先级：环境变量 SIMENGINE_DEBUG_LOG（1/0）> cfg_.debugLog。
 *   1 → 打开调试日志文件；0 → 关闭调试日志文件。
 */
void MonitorPlugin::syncDebugLog(void) {
    const int env = simapi::DebugLog::envFlag();           // -1=未设置
    const int want = (env >= 0) ? env : (cfg_.debugLog != 0 ? 1 : 0);
    if (want == 1) {
        if (!(simapi::DebugLog::active())) {
            const bool ok = simapi::DebugLog::start(this->id());
            if (ctx_) {
                ctx_->logInfo(ok ? ("调试日志已开启：" + simapi::DebugLog::logPath())
                                 : "调试日志开启失败（已忽略，不影响监控）");
            }
        }
    } else {
        if (simapi::DebugLog::active()) {
            simapi::DebugLog::stop();
            if (ctx_) {
                ctx_->logInfo("调试日志已关闭");
            }
        }
    }
}

/** @brief 打印一行对象的状态翻转日志。 */
void MonitorPlugin::logRowChange(const MonitoredRow &r, const char *eventText) {
    if (!(ctx_)) {
        return;
    }
    std::string msg = std::string("监控 [") + eventText + "] " +
                      simapi::pluginHealthObjKindName(r.kind) + " " + r.id +
                      " offline=" + (r.offline ? "1" : "0") +
                      " reason=" + simapi::pluginHealthReasonName(r.reason);
    ctx_->logWarn(msg);
    SIMAPI_DEBUG("[flip] %s | %s %s offline=%d reason=%s", eventText,
                 simapi::pluginHealthObjKindName(r.kind), r.id.c_str(),
                 r.offline ? 1 : 0, simapi::pluginHealthReasonName(r.reason));
}

// ===========================================================================
// 构造 / 析构
// ===========================================================================

/** @brief 构造：生命周期状态为 Discovered。 */
MonitorPlugin::MonitorPlugin(void) : state_(simfw::PluginState::Discovered) {}

/** @brief 析构：确保 watchdog 线程已停，避免 DLL 卸载后线程仍在跑。 */
MonitorPlugin::~MonitorPlugin(void) {
    stopInternal();
    unsubscribeAll();
}

// ===========================================================================
// 插件生命周期（onLoad / onInit / onStart / onStop / onUnload）
// ===========================================================================

/** @brief 装载：保存宿主上下文。 */
simfw::Result MonitorPlugin::onLoad(simfw::IPluginContext &ctx) {
    ctx_ = &ctx;
    state_ = simfw::PluginState::Loaded;
    ctx_->logInfo("MonitorPlugin 已装载（状态监控：本端插件/显控/对端热备）");
    return simfw::Result::success();
}

/**
 * @brief 初始化：订阅三路输入事件。
 *
 *   ① PluginHeartbeatEvent：本端插件心跳（各插件经统一节拍自动上报）
 *   ② DisplayBeatEvent：显控报文（内部网络组件从网络收到后转发）
 *   ③ PeerHealthTableEvent：对端整表（内部网络组件转发）
 *
 * 注：本端插件“注册全集”**不走事件总线**（无主题）——由 refreshBaselineFromApi()
 *     直取框架 API ctx.listLoadedPluginIds()（插件管理器已内嵌在框架中）。
 */
simfw::Result MonitorPlugin::onInit(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState, "no context");
    }
    subHeartbeat_ = ctx_->eventBus().subscribe<simapi::PluginHeartbeatEvent>(
        [this](const simapi::PluginHeartbeatEvent &ev) { onLocalHeartbeat(ev); });
    subEngineState_ = ctx_->eventBus().subscribe<simapi::StateEvent>(
        [this](const simapi::StateEvent &ev) { onEngineState(ev); });
    subDisplayBeat_ = ctx_->eventBus().subscribe<simapi::DisplayBeatEvent>(
        [this](const simapi::DisplayBeatEvent &ev) { onDisplayBeat(ev); });
    subPeerTable_ = ctx_->eventBus().subscribe<simapi::PeerHealthTableEvent>(
        [this](const simapi::PeerHealthTableEvent &ev) { onPeerTable(ev); });
    subRouted_ = ctx_->eventBus().subscribe<simapi::RoutedHealthTable>(
        [this](const simapi::RoutedHealthTable &ev) { onRoutedHealthTable(ev); });
    state_ = simfw::PluginState::Initialized;
    ctx_->logInfo("MonitorPlugin 已订阅 心跳/显控/对端表/分向表 四路内部事件");
    return simfw::Result::success();
}

/**
 * @brief 启动：若尚未初始化，则按默认配置自动初始化（演示骨架）。
 *
 * 真实接入建议：在 onStart 之前调用 initialize(cfg) 传入现场参数；
 * 插件表来源为“配置预设 / CFG(plugins.json) / 框架 API 装载集”，见 initialize 注释；
 * 对外网络收发由“内部网络组件”负责，本插件不直接对接外部。
 */
simfw::Result MonitorPlugin::onStart(void) {
    state_ = simfw::PluginState::Running;
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState, "no context");
    }
    if (!(active_.load())) {
        ctx_->logInfo("MonitorPlugin 尚未初始化，按 config/monitor.json（缺失则内置默认）自动初始化");
        if (!(initialize(MonitorConfig()))) {
            return simfw::Result::error(simfw::Status::Failed, "initialize failed");
        }
    }
    return simfw::Result::success();
}

/** @brief 停止：停 watchdog 线程；总线退订与调试日志关闭放到 onUnload。 */
simfw::Result MonitorPlugin::onStop(void) {
    stopInternal();
    state_ = simfw::PluginState::Stopped;
    if (ctx_) {
        ctx_->logInfo("MonitorPlugin 已停止");
    }
    return simfw::Result::success();
}

/** @brief 卸载：取消总线订阅、关闭调试日志、清空上下文。 */
simfw::Result MonitorPlugin::onUnload(void) {
    unsubscribeAll();
    simapi::DebugLog::stop();          // 关闭调试日志文件
    ctx_ = nullptr;
    return simfw::Result::success();
}

/** @brief 取消三路输入事件订阅。 */
void MonitorPlugin::unsubscribeAll(void) {
    if (!(ctx_)) {
        return;
    }
    if (subHeartbeat_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::PluginHeartbeatEvent::topic(), subHeartbeat_);
        subHeartbeat_ = simfw::EventBus::Handle();
    }
    if (subEngineState_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::StateEvent::topic(), subEngineState_);
        subEngineState_ = simfw::EventBus::Handle();
    }
    if (subDisplayBeat_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::DisplayBeatEvent::topic(), subDisplayBeat_);
        subDisplayBeat_ = simfw::EventBus::Handle();
    }
    if (subPeerTable_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::PeerHealthTableEvent::topic(), subPeerTable_);
        subPeerTable_ = simfw::EventBus::Handle();
    }
    if (subRouted_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::RoutedHealthTable::topic(), subRouted_);
        subRouted_ = simfw::EventBus::Handle();
    }
}

// ===========================================================================
// ① 初始化
// ===========================================================================

/**
 * @brief 初始化监控：读配置（内置默认 ← config/monitor.json）→ 建表 → 订阅输入 → 起 watchdog。
 *
 * 可重复调用；重复调用先停掉上一轮 watchdog 线程再重建，保证干净。
 * 配置优先级：传入 cfg（默认值或调用方预置）→ 被 <hostDir>/config/monitor.json 里的键覆盖
 *            （插件自动初始化路径传的是全默认值，无法区分“显式设默认”与“没设”，故文件优先）。
 */
bool MonitorPlugin::initialize(const MonitorConfig &cfg) {
    stopInternal();                    // 幂等：停旧线程

    // ---- 0. 配置文件覆盖：<hostDirectory>/config/monitor.json ----
    MonitorConfig effective = cfg;
    applyConfigFile(&effective);       // 无文件/解析失败则保持 effective 不变

    // ---- 1. 保存配置、清空并重建监督表（同时复位插件表请求状态） ----
    {
        std::lock_guard<std::mutex> lock(mu_);
        cfg_ = effective;
        rows_.clear();
        startedAt_ = steady_clock::now();
        tableSeq_ = 0;
        tickSeq_ = 0;
    }

    // ---- 2. 取本端插件表（初始基线，两级兜底；无 C++ 回调注入）----
    //   ① cfg.presetLocalPluginIds（配置里写死的清单）
    //   ② CFG：读 <hostDirectory>/config/plugins.json（见 monitor_api.h §4）
    // 之后由 refreshBaselineFromApi() 从**框架 API**（装载全集）校正基线。
    std::vector<std::string> pluginIds = cfg_.presetLocalPluginIds;
    bool haveIds = !(pluginIds.empty());
    if ((!(haveIds)) && (ctx_)) {
        const std::string hostDir = ctx_->hostDirectory();
        if ((!(hostDir.empty())) && (simapi::loadPluginIdsFromConfig(hostDir, &pluginIds))) {
            haveIds = true;                    // ② CFG 兜底
            ctx_->logInfo("插件表初值来自 CFG(plugins.json)，共 " +
                          std::to_string(pluginIds.size()) + " 项");
        }
    }
    for (size_t i = 0; i < pluginIds.size(); ++i) {
        addBaseline(PluginHealthObjKind::Plugin, pluginIds[i]);
    }
    // ---- 3. 本端显控（0..N 个；来自 cfg_.displayIds，默认空） ----
    for (size_t i = 0; i < cfg_.displayIds.size(); ++i) {
        addBaseline(PluginHealthObjKind::Display, cfg_.displayIds[i]);
    }
    // 引擎状态行：publishState 的刷新源，超时走和插件心跳相同的 detectLocal。
    addBaseline(PluginHealthObjKind::Plugin, kSimStateRowId);

    // ---- 4. 置活动标志并启动 watchdog ----
    active_.store(true);
    stop_.store(false);
    watchdogThread_ = std::thread(&MonitorPlugin::watchdogLoop, this);

    if (ctx_) {
        std::ostringstream oss;
        oss << "监控初始化完成：本端插件=" << pluginIds.size()
            << " 显控=" << cfg_.displayIds.size()
            << "（自动登记=" << (cfg_.displayAutoRegister ? "on" : "off") << "）"
            << " 本端ID=" << cfg_.localHostId
            << " 去向[显控=" << (cfg_.emitToDisplay ? "on" : "off")
            << " 对端=" << (cfg_.emitToPeer ? "on" : "off")
            << " 对端监测=" << (cfg_.emitToPeerMonitor ? "on" : "off") << "]";
        ctx_->logInfo(oss.str());
    }
    syncDebugLog();                        // 按调试开关决定是否开启调试日志
    report();                              // 启动后立即发一次全量基线
    publishTick();                         // 立刻下发第一拍，让订阅方开始上报
    refreshBaselineFromApi();              // 框架 API 直取“装载全集”，建立/校正基线
    SIMAPI_DEBUG("[init] host=%s plugins=%lu displays=%lu interval=%lums",
                 cfg_.localHostId.c_str(),
                 static_cast<unsigned long>(pluginIds.size()),
                 static_cast<unsigned long>(cfg_.displayIds.size()),
                 static_cast<unsigned long>(cfg_.heartbeatIntervalMs));
    // ---- 5. 内建外部链路（主动连对端监测软件 / 可选监听对端连入） ----
    // 与既有链路**共用同一批主题**，不新增：
    //   发送 ← monitor/plugin_health_routed（targetRole == link.reportRole 的分片，见 onRoutedHealthTable）
    //   接收 → simfw/peer_health_table（见 onLinkTable，与 net.bridge 收到对端整表同一条路）
    {
        LinkConfig lc = cfg_.link;
        if (lc.hostId.empty()) {
            lc.hostId = cfg_.localHostId;      // 默认用本端 ID 自报身份（HELLO.name）
        }
        std::string linkErr;
        if (!(link_.start(lc, this, &linkErr))) {
            if (ctx_) {
                ctx_->logWarn("内建链路启动失败：" + linkErr + "（监控其余功能不受影响）");
            }
        }
    }
    return true;
}

// ===========================================================================
// watchdog：周期超时判定 + 周期全量上报
// ===========================================================================

/** @brief watchdog 主循环：每个 heartbeatIntervalMs 判定一次。 */
void MonitorPlugin::watchdogLoop(void) {
    const uint32_t periodMs =
        cfg_.heartbeatIntervalMs > 0 ? cfg_.heartbeatIntervalMs : 1000;
    uint64_t tick = 0;
    while (!(stop_.load())) {
        std::this_thread::sleep_for(milliseconds(periodMs));
        if (stop_.load()) {
            break;
        }
        syncDebugLog();                // 调试开关：1=开启日志，0=关闭日志
        bool changed = false;
        changed = (changed) || (detectLocal());      // ② 本端插件 + 显控超时判定
        changed = (changed) || (detectPeer());       // ③ 对端整表超时判定
        ++tick;
        const uint32_t every = cfg_.reportEveryTicks;
        if ((changed) || ((every > 0) && (tick % every == 0))) {
            report();                  // ④ 翻转即时 + 周期全量
        }
        publishTick();                 // ⑤ 下发本拍节拍，驱动下属插件上报

        // ⑥ 基线重查（框架 API）：每 baselineRefreshTicks 拍重取“装载全集”刷新基线，
        //    与“装载/卸载”跟手 —— 被卸载插件的行随之移除，新装载插件自动纳管。
        //    （原 T6 请求/等待/重发、T8 变更通知已删除：无总线往返，故无超时与重试。）
        if ((cfg_.baselineRefreshTicks > 0) && (tick % cfg_.baselineRefreshTicks == 0)) {
            refreshBaselineFromApi();
        }
    }
}

/**
 * @brief 下发一拍统一节拍（MonitorTickEvent）。
 *
 * 被监控插件通过 PluginHeartbeatSender::attachToTick() 订阅本事件，
 * 收到后自动上报心跳；插件因此无需自建定时器/线程。
 *
 * 注意：tick 与“超时判定/上报”共用同一条 watchdog 线程 ——
 * 时钟停则判定也停，因此本设计不会出现“时钟停摆却误报全员离线”。
 */
void MonitorPlugin::publishTick(void) {
    if ((!(active_.load())) || (!(ctx_))) {
        return;
    }
    ++tickSeq_;
    const uint64_t seq = tickSeq_;
    simapi::MonitorTickEvent ev(seq, wallClockMs());
    ctx_->eventBus().publish(ev);
    if ((cfg_.verbose) && (seq % 10 == 1)) {   // 降低日志噪音：每 10 拍提示一次
        ctx_->logInfo("已下发监控节拍 seq=" + std::to_string(seq));
    }
}

// ===========================================================================
// 插件表基线（**框架 API 直取**：IPluginContext::listLoadedPluginIds）
//   原 T6 请求 / T7 应答 / T8 变更通知 三条总线路径已删除 —— 插件管理器
//   已内嵌在框架中，直取 API 即可：无 requestId、无重发、无超时、无乱序问题。
// ===========================================================================

/**
 * @brief 从框架 API 取本端“装载集”，刷新插件基线（替代原 T6/T7 总线请求）。
 *
 * 数据源（框架既有接口，插件侧可见）：
 *   - ctx_->listLoadedPluginIds()：宿主 PluginManager 的**装载集**（按 id 字典序，含自己），
 *     即“已 load 进管理器”的插件集合 —— 它是“运行集”的**超集**，绝不会漏监控对象；
 *   - ctx_->findPlugin(id) / IPlugin::state()：仅用于 verbose 日志快照，不参与在册判定。
 *
 * 为什么**不按 state 过滤**（重要）：
 *   ① 非 Running 的“稳态”在上游几乎不存在：清单装载是原子的（任一 onStart 失败即整体回滚），
 *      运行期卸载会直接把插件移出装载集；
 *   ② 框架对“插件内部故障”零感知 —— 插件崩溃/卡死后 state 仍是 Running，
 *      若以 state 判在线会给出**假在线**；
 *   ③ 因此口径定为：**在册 = 装载集全集**（全集建行，不丢对象），
 *      **健康 = 心跳(T5)/终态帧**（唯一能发现运行期故障的通道）。
 *
 * 刷新沿用 cfg_.authoritativeBaseline（默认权威：基线外的本端插件行被移除，
 * 卸载即消失）；仅影响 kind=Plugin 的行，不动显控与对端行。
 * 本函数同步完成、无总线往返、无超时/重发（原 tableRequestRetryTicks /
 * tableRequestMaxRetries 随之删除）。有变化时立即 report()。
 */
void MonitorPlugin::refreshBaselineFromApi(void) {
    if ((!(active_.load())) || (!(ctx_))) {
        return;
    }
    const std::vector<std::string> loaded = ctx_->listLoadedPluginIds();
    std::vector<std::string> working;
    working.reserve(loaded.size());
    std::string snapshot;
    for (std::size_t i = 0; i < loaded.size(); ++i) {
        const std::string &pid = loaded[i];
        if ((pid.empty()) || (pid == this->id())) {
            continue;                          // 跳过空 id 与自身（不监控自己）
        }
        working.push_back(pid);                // 全集建行（不做状态过滤，见上）
        if (cfg_.verbose) {
            simfw::IPlugin *p = ctx_->findPlugin(pid);
            snapshot += (snapshot.empty() ? "" : ",") + pid + "=" +
                        (p ? simfw::pluginStateToString(p->state()) : "no-instance");
        }
    }
    const bool changed = applyLocalPluginTable(working, cfg_.authoritativeBaseline);
    SIMAPI_DEBUG("[api ] loaded=%lu working=%lu changed=%d",
                 static_cast<unsigned long>(loaded.size()),
                 static_cast<unsigned long>(working.size()), changed ? 1 : 0);
    if ((cfg_.verbose) && (ctx_)) {
        ctx_->logInfo("基线重查（框架 API）：装载=" + std::to_string(loaded.size()) +
                      " 纳管=" + std::to_string(working.size()) +
                      (snapshot.empty() ? "" : (" [" + snapshot + "]")) +
                      (changed ? "（基线已更新）" : "（基线无变化）"));
    }
    if (changed) {
        report();                              // 基线变化立即上报
    }
}

/**
 * @brief 用“在册插件 id 全集”刷新本端插件行。
 *
 * authoritative=true（默认）：以全集为**权威** —— 删除不在全集中的本端插件行
 *   （插件卸载 → 该行从健康表消失，不留残留）；
 * authoritative=false：只新增缺失行，保留 preset/CFG 的“期望行”，
 *   这样“期望运行但没起来”的插件会继续以 NeverSeen/HeartbeatTimeout 暴露。
 * 仅影响 kind=Plugin 的行，不动显控（Display）与对端（Peer*）行。
 */
bool MonitorPlugin::applyLocalPluginTable(const std::vector<std::string> &pluginIds,
                                          bool authoritative) {
    bool changed = false;
    std::lock_guard<std::mutex> lock(mu_);

    // 1) 新增全集里存在、本端监督表里缺失的插件行
    for (std::size_t i = 0; i < pluginIds.size(); ++i) {
        const std::string &id = pluginIds[i];
        if ((id.empty()) || (id == this->id())) {
            continue;                         // 跳过空 id 与自身
        }
        if (rows_.find(keyOf(PluginHealthObjKind::Plugin, id)) == rows_.end()) {
            addBaselineLocked(PluginHealthObjKind::Plugin, id);
            changed = true;
        }
    }

    // 2) authoritative：删除全集里没有的本端插件行
    if (authoritative) {
        std::vector<std::string> deadKeys;
        for (std::map<std::string, MonitoredRow>::iterator it = rows_.begin();
             it != rows_.end(); ++it) {
            const MonitoredRow &r = it->second;
            if (r.kind != PluginHealthObjKind::Plugin) {
                continue;                     // 显控/对端行不受影响
            }
            if (r.id == kSimStateRowId) {
                continue;                     // 引擎状态行不是装载插件，不能被基线重查删掉
            }
            bool listed = false;
            for (std::size_t i = 0; i < pluginIds.size(); ++i) {
                if (pluginIds[i] == r.id) {
                    listed = true;
                    break;
                }
            }
            if (!(listed)) {
                deadKeys.push_back(it->first);
            }
        }
        for (std::size_t i = 0; i < deadKeys.size(); ++i) {
            rows_.erase(deadKeys[i]);
            changed = true;
        }
    }
    if (rows_.find(keyOf(PluginHealthObjKind::Plugin, kSimStateRowId)) == rows_.end()) {
        addBaselineLocked(PluginHealthObjKind::Plugin, kSimStateRowId);
        changed = true;
    }
    return changed;
}

/** @brief 停 watchdog 线程（幂等，可在任意阶段调用）。 */
void MonitorPlugin::stopInternal(void) {
    active_.store(false);
    stop_.store(true);
    if (watchdogThread_.joinable()) {
        watchdogThread_.join();
    }
    link_.stop();                          // 内建链路：关连接 + join 全部链路线程（幂等）
}

// ===========================================================================
// ② 自己状态检测：本端插件 + 显控（0..N，默认空；心跳型 1s/3s 判定）
// ===========================================================================

/**
 * @brief 本端侧超时判定（被 watchdog 周期调用）。
 *
 * 规则（与设计 v5.0 一致）：
 *   - 从未收到帧：超过 graceMs 才置 NeverSeen（启动宽限，不误杀）；
 *   - 已显式终态（Stopped/Faulted）：不再走超时，等新心跳唤醒；
 *   - 正常行：lastSeen 超 offlineTimeoutMs 且连续 debounceCount 拍命中 → HeartbeatTimeout。
 *
 * 收到帧的“刷新”在 onLocalHeartbeat / onDisplayBeat 中完成，这里是“判定”半边。
 * @return true=本轮发生翻转，调用方应随后上报
 */
bool MonitorPlugin::detectLocal(void) {
    if (!(active_.load())) {
        return false;
    }
    bool changed = false;
    const steady_clock::time_point now = steady_clock::now();

    std::lock_guard<std::mutex> lock(mu_);
    const uint64_t sinceStartMs = steadyMsBetween(startedAt_, now);
    for (std::map<std::string, MonitoredRow>::iterator it = rows_.begin();
         it != rows_.end(); ++it) {
        MonitoredRow &r = it->second;
        // 只处理本端插件与显控；peer 行由 detectPeer 负责
        if ((r.kind != PluginHealthObjKind::Plugin) && (r.kind != PluginHealthObjKind::Display)) {
            continue;
        }
        // ---- 从未收到任何帧：宽限过后报 NeverSeen（只翻转一次） ----
        if (!(r.everSeen)) {
            if (sinceStartMs >= cfg_.graceMs) {
                if ((!(r.offline)) || (r.reason != PluginHealthReason::NeverSeen)) {
                    r.offline = true;
                    r.reason = PluginHealthReason::NeverSeen;
                    changed = true;
                    logRowChange(r, "启动宽限超时，从未收到帧");
                }
            }
            continue;
        }
        // ---- 已显式终态：不再累计超时，等待新心跳恢复 ----
        if ((r.offline) && ((r.reason == PluginHealthReason::NormalStop) || (r.reason == PluginHealthReason::Faulted))) {
            continue;
        }
        // ---- 心跳型超时判定 ----
        const uint64_t idleMs = steadyMsBetween(r.lastSeen, now);
        if (idleMs >= cfg_.offlineTimeoutMs) {
            ++r.timeoutHits;
            if (r.timeoutHits >= cfg_.debounceCount) {
                if ((!(r.offline)) || (r.reason != PluginHealthReason::HeartbeatTimeout)) {
                    r.offline = true;
                    r.reason = PluginHealthReason::HeartbeatTimeout;
                    changed = true;
                    logRowChange(r, "心跳超时离线");
                }
            }
        } else {
            r.timeoutHits = 0;   // 仍在正常间隔内
        }
    }
    return changed;
}

// ===========================================================================
// ③ 对端状态检测：对端热备整表（整表型判定）
// ===========================================================================

/**
 * @brief 对端整表超时判定（被 watchdog 周期调用）。
 *
 * 规则（用户确认的语义）：
 *   - 对端热备同步来的表若超过 peerTableTimeoutMs 未刷新，
 *     判定对端及其表内全部行离线（PeerTableTimeout）；
 *   - 表内各插件行在“对端在线期间”直接信任对端自报，不逐行超时；
 *   - 收到新表后由 onPeerTable 恢复。
 *
 * @return true=本轮发生翻转
 */
bool MonitorPlugin::detectPeer(void) {
    if (!(active_.load())) {
        return false;
    }
    bool changed = false;
    const steady_clock::time_point now = steady_clock::now();

    std::lock_guard<std::mutex> lock(mu_);
    const uint64_t sinceStartMs = steadyMsBetween(startedAt_, now);
    for (std::map<std::string, MonitoredRow>::iterator it = rows_.begin();
         it != rows_.end(); ++it) {
        MonitoredRow &hr = it->second;
        if (hr.kind != PluginHealthObjKind::PeerHost) {
            continue;
        }
        // ---- 从未收到过对端表：宽限后判对端离线（整表不可达） ----
        if (!(hr.everSeen)) {
            if (sinceStartMs >= cfg_.graceMs) {
                if ((!(hr.offline)) || (hr.reason != PluginHealthReason::PeerTableTimeout)) {
                    hr.offline = true;
                    hr.reason = PluginHealthReason::PeerTableTimeout;
                    changed = true;
                    logRowChange(hr, "对端整表从未收到(grace)");
                }
            }
            continue;
        }
        // ---- 整表超时：对端及其全部 peer 行一起判离线 ----
        const uint64_t idleMs = steadyMsBetween(hr.lastSeen, now);
        if (idleMs >= cfg_.peerTableTimeoutMs) {
            if ((!(hr.offline)) || (hr.reason != PluginHealthReason::PeerTableTimeout)) {
                changed = true;
                // 该对端派生出的所有行（PeerPlugin/PeerDisplay）一并离线
                for (std::map<std::string, MonitoredRow>::iterator jt = rows_.begin();
                     jt != rows_.end(); ++jt) {
                    MonitoredRow &pr = jt->second;
                    if (((pr.kind == PluginHealthObjKind::PeerPlugin) || (pr.kind == PluginHealthObjKind::PeerDisplay)) && (startsWith(pr.id, hr.id + "/"))) {
                        if (!(pr.offline)) {
                            pr.offline = true;
                            pr.reason = PluginHealthReason::PeerTableTimeout;
                        }
                    }
                }
                hr.offline = true;
                hr.reason = PluginHealthReason::PeerTableTimeout;
                logRowChange(hr, "对端整表超时离线");
            }
        }
        // 未超时：什么都不做。恢复由 onPeerTable 收到新表时驱动。
    }
    return changed;
}

// ===========================================================================
// 输入回调（总线）：本端插件心跳 / 显控报文 / 对端整表（后两者由内部网络组件转发）
// ===========================================================================

/**
 * @brief 收到本端插件心跳（eventpp 总线线程回调）。
 *
 * 只认监督表内的插件（表外插件心跳忽略并记日志）；
 * Stopped/Faulted 视为显式终态立即离线，其余状态视为在线。
 * 状态翻转会即时触发 report()。
 */
void MonitorPlugin::onLocalHeartbeat(const simapi::PluginHeartbeatEvent &ev) {
    if (!(active_.load())) {
        return;
    }
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        std::map<std::string, MonitoredRow>::iterator it =
            rows_.find(keyOf(PluginHealthObjKind::Plugin, ev.pluginId));
        if (it == rows_.end()) {
            // 表外插件：不加入监控（验收约定），仅提示
            if ((cfg_.verbose) && (ctx_)) {
                ctx_->logWarn("忽略表外插件心跳: " + ev.pluginId);
            }
            return;
        }
        MonitoredRow &r = it->second;
        const bool wasOffline = r.offline;
        const PluginHealthReason prevReason = r.reason;
        const PluginState prevState = r.state;

        r.everSeen = true;
        r.lastSeen = steady_clock::now();
        r.state = ev.state;
        r.timeoutHits = 0;

        if (ev.state == PluginState::Stopped) {
            r.offline = true;                       // 显式终态：正常停止
            r.reason = PluginHealthReason::NormalStop;
        } else if (ev.state == PluginState::Faulted) {
            r.offline = true;                       // 显式终态：出错
            r.reason = PluginHealthReason::Faulted;
        } else {
            r.offline = false;                      // Running/Initialized…=在线
            r.reason = PluginHealthReason::Online;
        }
        changed = (wasOffline != r.offline) || 
                  (prevReason != r.reason) || 
                  (prevState != r.state);
        if ((cfg_.verbose) && (changed)) {
            logRowChange(r, "心跳状态变化");
        }
    }
    SIMAPI_DEBUG("[hb  ] plugin=%s state=%d tickSeq=%lu online=%d changed=%d",
                 ev.pluginId.c_str(), static_cast<int>(ev.state),
                 static_cast<unsigned long>(ev.tickSeq),
                 changed ? 0 : 1, changed ? 1 : 0);   // 输出在锁外，避免拖住判定
    if (changed) {
        report();                                   // 翻转即发
    }
    // 卸载/终止信号：插件上报 Stopped/Faulted（即“停止/卸载前”的终态帧）后，
    // 立即从框架 API 重取一次“装载全集”（同步、无总线往返），
    // 该插件若已/即将移出装载集，其基线行随之消失；
    // 可用 cfg.resyncOnPluginStop = false 关闭。
    if ((cfg_.resyncOnPluginStop) && ((ev.state == PluginState::Stopped) || (ev.state == PluginState::Faulted))) {
        if ((cfg_.verbose) && (ctx_)) {
            ctx_->logInfo("插件终态帧触发基线重查：" + ev.pluginId +
                          (ev.state == PluginState::Stopped ? " 正常停止(Stopped)"
                                                            : " 出错(Faulted)"));
        }
        refreshBaselineFromApi();
    }
}

/**
 * @brief 收到 simengine.core 的 publishState（主题 simengine/state）。
 *
 * 固定刷新 id=simengine/state 这一行，不按文案拆行。在线/离线规则与 onLocalHeartbeat 相同：
 * 运行和暂停算在线，停止与出错算终态；超过 offlineTimeoutMs 且防抖命中由 detectLocal 判超时。
 * report() 会把这一行放进原始表和三路对外表。
 */
void MonitorPlugin::onEngineState(const simapi::StateEvent &ev) {
    if (!(active_.load())) {
        return;
    }
    const PluginState mapped = pluginStateFromSim(ev.state);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        const std::string key = keyOf(PluginHealthObjKind::Plugin, kSimStateRowId);
        if (rows_.find(key) == rows_.end()) {
            addBaselineLocked(PluginHealthObjKind::Plugin, kSimStateRowId);
        }
        MonitoredRow &r = rows_[key];
        const bool wasOffline = r.offline;
        const PluginHealthReason prevReason = r.reason;
        const PluginState prevState = r.state;

        r.everSeen = true;
        r.lastSeen = steady_clock::now();
        r.state = mapped;
        r.timeoutHits = 0;

        if (mapped == PluginState::Stopped) {
            r.offline = true;
            r.reason = PluginHealthReason::NormalStop;
        } else if (mapped == PluginState::Faulted) {
            r.offline = true;
            r.reason = PluginHealthReason::Faulted;
        } else {
            r.offline = false;
            r.reason = PluginHealthReason::Online;
        }
        changed = (wasOffline != r.offline) || 
                  (prevReason != r.reason) || 
                  (prevState != r.state);
        if ((cfg_.verbose) && (changed)) {
            logRowChange(r, "引擎状态变化");
        }
    }
    if (changed) {
        report();
    }
}

/**
 * @brief 收到显控报文（总线回调；由内部网络组件从网络收到后转发）。
 *
 * 显控与插件共用“心跳型”判定：这里只刷新，超时判定交给 detectLocal。
 * 基线外的显控：cfg_.displayAutoRegister=true（默认）时首次上报即动态登记一行
 *   （显控多为后起进程/可换 id，现场不必先改配置）；false=只认 cfg_.displayIds 基线，
 *   其余忽略并告警（严格白名单）。
 */
void MonitorPlugin::onDisplayBeat(const simapi::DisplayBeatEvent &beat) {
    if ((!(active_.load())) || (beat.displayId.empty())) {
        return;
    }
    bool changed = false;
    bool created = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        const std::string key = keyOf(PluginHealthObjKind::Display, beat.displayId);
        std::map<std::string, MonitoredRow>::iterator it = rows_.find(key);
        if (it == rows_.end()) {
            if (!(cfg_.displayAutoRegister)) {
                if (ctx_) {
                    ctx_->logWarn("忽略基线外显控报文: " + beat.displayId +
                                  "（displayAutoRegister=false，请加入 monitor.json 的 displayIds）");
                }
                return;
            }
            MonitoredRow nr;
            nr.kind = PluginHealthObjKind::Display;
            nr.id = beat.displayId;
            it = rows_.insert(std::make_pair(key, nr)).first;
            created = true;
        }
        MonitoredRow &r = it->second;
        changed = r.offline;
        r.everSeen = true;
        r.lastSeen = steady_clock::now();
        r.offline = false;                          // 报文到达即在线
        r.reason = PluginHealthReason::Online;
        r.timeoutHits = 0;
        if ((cfg_.verbose) && (changed)) {
            logRowChange(r, "显控恢复在线");
        }
    }
    if ((created) && (ctx_)) {
        ctx_->logInfo("显控动态登记：" + beat.displayId +
                      "（基线外首次上报；如需固定清单请写入 monitor.json 的 displayIds）");
    }
    SIMAPI_DEBUG("[disp] %s online=1 changed=%d created=%d", beat.displayId.c_str(),
                 changed ? 1 : 0, created ? 1 : 0);
    if ((changed) || (created)) {
        report();                                   // 翻转/新增行即发
    }
}

/**
 * @brief 收到对端热备的整表同步（总线回调；由内部网络组件转发）。
 *
 * 处理：登记 PeerHost 行（刷新整表时刻）→ 重建该对端派生出的全部 peer 行，
 * 各行的 online/state/reason 信任对端自报（不逐行超时）。
 * 防回环：本函数只登记；Peer* 行的对外裁剪由本插件 reportRouted() 负责
 *         （给对端的表裁掉 Peer* 行），网络组件只按去向原样转发。
 */
void MonitorPlugin::onPeerTable(const simapi::PeerHealthTableEvent &ev) {
    if (!(active_.load())) {
        return;
    }
    const std::string host = ev.table.fromHostId;
    if (host.empty()) {
        if (ctx_) {
            ctx_->logWarn("收到对端表缺少 fromHostId，忽略");
        }
        return;
    }
    bool changed = false;
    const steady_clock::time_point now = steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(mu_);
        // ---- 1. PeerHost 行（整表代表）刷新 ----
        MonitoredRow &hr = rows_[keyOf(PluginHealthObjKind::PeerHost, host)];
        const bool hostWasOffline = hr.offline;
        hr.kind = PluginHealthObjKind::PeerHost;
        hr.id = host;
        hr.everSeen = true;
        hr.offline = false;
        hr.reason = PluginHealthReason::Online;
        hr.state = PluginState::Discovered;
        hr.lastSeen = now;
        hr.timeoutHits = 0;
        changed = hostWasOffline;

        // ---- 2. 删除该 host 旧的 peer 派生行（重建式同步） ----
        std::vector<std::string> deadKeys;
        for (std::map<std::string, MonitoredRow>::iterator it = rows_.begin();
             it != rows_.end(); ++it) {
            const MonitoredRow &r = it->second;
            if (((r.kind == PluginHealthObjKind::PeerPlugin) || (r.kind == PluginHealthObjKind::PeerDisplay)) && (startsWith(r.id, host + "/"))) {
                deadKeys.push_back(it->first);
            }
        }
        for (size_t i = 0; i < deadKeys.size(); ++i) {
            rows_.erase(deadKeys[i]);
        }

        // ---- 3. 按对端表内容重建 peer 行（信任对端自报） ----
        for (size_t i = 0; i < ev.table.rows.size(); ++i) {
            const simapi::PluginHealthRow &in = ev.table.rows[i];
            if (in.objId.empty()) {
                continue;
            }
            MonitoredRow nr;
            if (in.kind == PluginHealthObjKind::Plugin) {
                nr.kind = PluginHealthObjKind::PeerPlugin;
            } else if (in.kind == PluginHealthObjKind::Display) {
                nr.kind = PluginHealthObjKind::PeerDisplay;
            } else {
                continue;   // 对端表不应带 Peer* 行（防回环协议）；出现则跳过
            }
            nr.id = host + "/" + in.objId;
            nr.everSeen = true;                  // 随表存在
            nr.offline = !(in.online);             // 信任对端自报
            nr.state = in.state;
            nr.reason = in.reason;
            nr.lastSeen = now;                   // 仅展示用（不参与逐行超时）
            rows_[keyOf(nr.kind, nr.id)] = nr;
        }
        if ((cfg_.verbose) && (ctx_)) {
            ctx_->logInfo("收到对端表 host=" + host + " 行数=" +
                          std::to_string(ev.table.rows.size()));
        }
    }
    SIMAPI_DEBUG("[peer] host=%s rows=%lu changed=%d", host.c_str(),
                 static_cast<unsigned long>(ev.table.rows.size()), changed ? 1 : 0);
    if (changed) {
        report();                                // 对端恢复（翻转即发）
    }
}

// ===========================================================================
// 内建外部链路（MonitorLinkSink 回调 + 分向表投喂）
// ===========================================================================

/**
 * @brief 分向健康表回调：把“指定去向”的那一份**直接投喂**给内建链路。
 *
 * 为什么订阅而不是另组一份表：**同一条主题出口、同一份数据** —— 分向表本身就是
 * “要不要发、发哪一版”的唯一口径（见 reportRouted），内建链路只负责搬运
 * （与 net.bridge 的角色完全一致）。只有 targetRole == cfg_.link.reportRole
 * （默认 3 = 对端监测视图）时才投喂，避免同一份表重复发。
 */
void MonitorPlugin::onRoutedHealthTable(const simapi::RoutedHealthTable &routed) {
    if ((!(active_.load())) || (!(link_.running()))) {
        return;                              // 链路未启用：零开销
    }
    uint32_t want = simapi::kLinkRolePeerMonitor;
    {
        std::lock_guard<std::mutex> lock(mu_);
        want = cfg_.link.reportRole;
    }
    if (routed.targetRole != want) {
        return;                              // 不是内建链路的去向
    }
    link_.sendTable(routed.table);
}

/**
 * @brief 链路收到对端整表 → 注入 simfw/peer_health_table。
 *
 * 走总线而不是直接改 rows_：与 net.bridge 收到对端整表后的路径完全一致
 * （onPeerTable 负责建 PeerHost/PeerPlugin/PeerDisplay 行，并跳过对端表里的 Peer* 行防回环）。
 */
void MonitorPlugin::onLinkTable(const std::string &fromHostId,
                                const simapi::PluginHealthTable &table) {
    if ((!(active_.load())) || (!(ctx_))) {
        return;
    }
    simapi::PluginHealthTable payload = table;
    if (payload.fromHostId.empty()) {
        payload.fromHostId = fromHostId;     // 对端没填：用链路身份兜底
    }
    ctx_->eventBus().publish(simapi::PeerHealthTableEvent(payload));
}

/** @brief 链路握手完成 → 立即上报一拍，让新链路马上有数据（不必等下一个周期）。 */
void MonitorPlugin::onLinkUp(const std::string &name, bool outbound) {
    if (ctx_) {
        ctx_->logInfo(std::string("内建链路已建链（") + (outbound ? "主动连出" : "对端连入") +
                      "）：" + name + "，立即补发一拍分向表");
    }
    report();                                // → reportRouted → onRoutedHealthTable 投喂新链路
}

/** @brief 链路断开（重连由链路模块按指数退避自行安排，这里只记日志）。 */
void MonitorPlugin::onLinkDown(const std::string &name, bool outbound, const std::string &why) {
    if (ctx_) {
        ctx_->logWarn(std::string("内建链路断开（") + (outbound ? "主动连出" : "对端连入") +
                      "）：" + name + "，原因：" + why);
    }
}

/** @brief 链路日志：0=info 1=warn 2=error。 */
void MonitorPlugin::onLinkLog(int level, const std::string &msg) {
    if (!(ctx_)) {
        return;
    }
    if (level >= 1) {
        ctx_->logWarn("链路：" + msg);
    } else {
        ctx_->logInfo("链路：" + msg);
    }
}

// ===========================================================================
// ④ 状态上报：原始全量表 + 按去向整理表
// ===========================================================================

/**
 * @brief 组统一健康表并发布两路 Topic。
 *
 *   - 内容：全局视图（本端插件 + 显控 + 从对端同步来的 Peer* 行）；
 *   - 第 1 路 monitor/plugin_health：**原始全局视图**，给本端消费方（落盘 health_table.log、
 *     观测插件、自测脚本）；
 *   - 第 2 路 monitor/plugin_health_routed：**按去向整理版**（见 reportRouted()），
 *     对外的唯一出口；网络组件只按“连接角色 == targetRole”原样转发，自己不做裁剪。
 *
 * 调用时机：状态翻转（即时）与 watchdog 周期全量（cfg.reportEveryTicks）。
 */
void MonitorPlugin::report(void) {
    if ((!(active_.load())) || (!(ctx_))) {
        return;
    }
    simapi::PluginHealthTable all;      // 统一健康表（全局视图）
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!(active_.load())) {
            return;
        }
        const steady_clock::time_point now = steady_clock::now();
        all.fromHostId = cfg_.localHostId;
        ++tableSeq_;                             // 单调递增表序号
        all.tableSeq = tableSeq_;
        all.tableWallMs = wallClockMs();
        for (std::map<std::string, MonitoredRow>::iterator it = rows_.begin();
             it != rows_.end(); ++it) {
            all.rows.push_back(toHealthRow(it->second, now));
        }
    }
    // 第 1 路：原始全量表（发布后由总线 worker 线程异步分发）
    ctx_->eventBus().publish(all);
    SIMAPI_DEBUG("[rpt ] seq=%lu rows=%lu", static_cast<unsigned long>(all.tableSeq),
                 static_cast<unsigned long>(all.rows.size()));
    // 第 2 路：按去向整理版（本端显控 / 对端热备 / 对端监测）
    reportRouted(all);
}

/**
 * @brief 把一张“原始全局视图”按去向整理并发布到 monitor/plugin_health_routed。
 *
 * 为什么放在监控侧：**“给谁发、发哪一版”本身就是判定结果**。放在这里过滤口径只有一处
 * （网络组件零业务逻辑：换链路、加角色都不用改桥）。
 *
 * 三个去向：
 *   kLinkRoleDisplay     本端显控：全局视图（本端行 + Peer\* 行，显控要看完整拓扑）；
 *   kLinkRolePeer        对端热备：**裁掉全部 Peer\* 行** —— 那些行本来就是从对端收来的，
 *                        回传会让对端把自家表当成别人的表（M→S→M 假在线）；
 *   kLinkRolePeerMonitor 对端监测软件：全局视图（只观察、不回灌）。
 *
 * 表头（fromHostId / tableSeq / tableWallMs）三份一致，仅 rows 可能不同，便于按 seq 对齐；
 * 只发布 cfg_.emitTo* 打开的方向。
 */
void MonitorPlugin::reportRouted(const simapi::PluginHealthTable &all) {
    if (!(ctx_)) {
        return;
    }
    struct Target {
        uint32_t role;      ///< 目标链路角色
        bool enabled;       ///< cfg_.emitTo* 开关
        bool stripPeer;     ///< true=裁掉 Peer* 行（防回环）
    };
    const Target targets[3] = {
        {simapi::kLinkRoleDisplay,     cfg_.emitToDisplay,     false},
        {simapi::kLinkRolePeer,        cfg_.emitToPeer,        true },
        {simapi::kLinkRolePeerMonitor, cfg_.emitToPeerMonitor, false}
    };

    for (std::size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {
        if (!(targets[i].enabled)) {
            continue;                       // 该去向按配置不发
        }
        simapi::PluginHealthTable routed = all;      // 表头照抄（同 seq / 同墙钟）
        std::size_t dropped = 0;
        if (targets[i].stripPeer) {
            std::vector<simapi::PluginHealthRow> kept;
            kept.reserve(routed.rows.size());
            for (std::size_t k = 0; k < routed.rows.size(); ++k) {
                if (isPeerRow(routed.rows[k].kind)) {
                    ++dropped;                    // 对端行不回传（防回环）
                    continue;
                }
                kept.push_back(routed.rows[k]);
            }
            routed.rows.swap(kept);
        }
        ctx_->eventBus().publish(simapi::RoutedHealthTable(targets[i].role, routed));
        if ((dropped != 0) || (cfg_.verbose)) {
            std::ostringstream oss;
            oss << "分向健康表 → " << roleText(targets[i].role)
                << "（role=" << targets[i].role << "，rows=" << routed.rows.size();
            if (dropped != 0) {
                oss << "，已裁掉对端行 " << dropped;
            }
            oss << "）";
            ctx_->logInfo(oss.str());
        }
        SIMAPI_DEBUG("[routed] role=%lu rows=%lu dropped=%lu",
                     static_cast<unsigned long>(targets[i].role),
                     static_cast<unsigned long>(routed.rows.size()),
                     static_cast<unsigned long>(dropped));
    }
}

/** @brief 判断某行是否为“从对端收到的信息”（kind=Peer*）。 */
bool MonitorPlugin::isPeerRow(simapi::PluginHealthObjKind kind) {
    return (kind == PluginHealthObjKind::PeerHost) || (kind == PluginHealthObjKind::PeerPlugin) || 
           kind == PluginHealthObjKind::PeerDisplay;
}

/** @brief 链路角色的可读名（日志用）。 */
const char *MonitorPlugin::roleText(uint32_t role) {
    switch (role) {
    case simapi::kLinkRoleDisplay:
        return "本端显控";
    case simapi::kLinkRolePeer:
        return "对端热备";
    case simapi::kLinkRolePeerMonitor:
        return "对端监测";
    default:
        return "未知角色";
    }
}

/**
 * @brief 用 <hostDir>/config/monitor.json 覆盖配置（内置默认 ← 文件）。
 *
 * 与 netbridge.json 同一约定与容错风格：读不到/解析失败不致命（用内置默认继续跑），
 * 字段类型不符保持默认，数值越界退回保守值并在日志里说明。
 */
void MonitorPlugin::applyConfigFile(MonitorConfig *cfg) const {
    if ((cfg == nullptr) || (ctx_ == nullptr)) {
        return;
    }
    const std::string hostDir = ctx_->hostDirectory();
    if (hostDir.empty()) {
        return;   // 无宿主目录（例如单测直连）：直接用传入值
    }
    const char *rel[4] = {"/config/monitor.json", "\\config\\monitor.json", "/monitor.json",
                         "\\monitor.json"};
    simfw::json::Value root;
    std::string path;
    std::string parseErr;
    bool ok = false;
    for (std::size_t i = 0; i < sizeof(rel) / sizeof(rel[0]); ++i) {
        path = hostDir + rel[i];
        if (simfw::json::loadFile(path, &root, &parseErr)) {
            ok = true;
            break;
        }
    }
    if (!(ok)) {
        ctx_->logInfo("未找到 monitor.json（已用内置默认值：本端ID=" + cfg->localHostId +
                      "，显控自动登记=" + (cfg->displayAutoRegister ? "on" : "off") + "）");
        return;
    }
    if (!(root.isObj())) {
        ctx_->logWarn("monitor.json 根节点不是对象，已用内置默认值：" + path);
        return;
    }

    // ---- 逐字段覆盖（类型不符则保持默认） ----
    const simfw::json::Value *v = nullptr;
    v = root.find("localHostId");
    if ((v != nullptr) && (v->isStr()) && (!(v->str.empty()))) {
        cfg->localHostId = v->str;
    }
    v = root.find("displayIds");
    if ((v != nullptr) && (v->isArr())) {
        cfg->displayIds = v->asStringList();
    }
    v = root.find("displayAutoRegister");
    if ((v != nullptr) && (v->isBool())) {
        cfg->displayAutoRegister = v->b;
    }
    v = root.find("emitToDisplay");
    if ((v != nullptr) && (v->isBool())) {
        cfg->emitToDisplay = v->b;
    }
    v = root.find("emitToPeer");
    if ((v != nullptr) && (v->isBool())) {
        cfg->emitToPeer = v->b;
    }
    v = root.find("emitToPeerMonitor");
    if ((v != nullptr) && (v->isBool())) {
        cfg->emitToPeerMonitor = v->b;
    }
    v = root.find("heartbeatIntervalMs");
    if ((v != nullptr) && (v->isNum())) {
        cfg->heartbeatIntervalMs = static_cast<uint32_t>(v->asInt(cfg->heartbeatIntervalMs));
    }
    v = root.find("offlineTimeoutMs");
    if ((v != nullptr) && (v->isNum())) {
        cfg->offlineTimeoutMs = static_cast<uint32_t>(v->asInt(cfg->offlineTimeoutMs));
    }
    v = root.find("debounceCount");
    if ((v != nullptr) && (v->isNum())) {
        cfg->debounceCount = static_cast<int32_t>(v->asInt(cfg->debounceCount));
    }
    v = root.find("graceMs");
    if ((v != nullptr) && (v->isNum())) {
        cfg->graceMs = static_cast<uint32_t>(v->asInt(cfg->graceMs));
    }
    v = root.find("peerTableTimeoutMs");
    if ((v != nullptr) && (v->isNum())) {
        cfg->peerTableTimeoutMs = static_cast<uint32_t>(v->asInt(cfg->peerTableTimeoutMs));
    }
    v = root.find("reportEveryTicks");
    if ((v != nullptr) && (v->isNum())) {
        cfg->reportEveryTicks = static_cast<uint32_t>(v->asInt(cfg->reportEveryTicks));
    }
    v = root.find("baselineRefreshTicks");
    if ((v != nullptr) && (v->isNum())) {
        cfg->baselineRefreshTicks = static_cast<uint32_t>(v->asInt(cfg->baselineRefreshTicks));
    }
    v = root.find("authoritativeBaseline");
    if ((v != nullptr) && (v->isBool())) {
        cfg->authoritativeBaseline = v->b;
    }
    v = root.find("resyncOnPluginStop");
    if ((v != nullptr) && (v->isBool())) {
        cfg->resyncOnPluginStop = v->b;
    }
    v = root.find("debugLog");
    if ((v != nullptr) && (v->isNum())) {
        cfg->debugLog = static_cast<int>(v->asInt(cfg->debugLog));
    }
    v = root.find("verbose");
    if ((v != nullptr) && (v->isBool())) {
        cfg->verbose = v->b;
    }

    // ---- 内建外部链路（link 段；缺省全关 ＝ 只由 net.bridge 转发，行为与接入前一致） ----
    // 发送内容取“分向表”里 targetRole == link.reportRole 的那一份（默认 3 = 对端监测视图），
    // 接收到的对端表注入 simfw/peer_health_table —— 与既有链路**共用主题，不新增主题**。
    const simfw::json::Value *link = root.find("link");
    if ((link != nullptr) && (link->isObj())) {
        const simfw::json::Value *lv = nullptr;
        lv = link->find("enabled");
        if ((lv != nullptr) && (lv->isBool())) {
            cfg->link.enabled = lv->b;
        }
        lv = link->find("hostId");
        if ((lv != nullptr) && (lv->isStr()) && (!(lv->str.empty()))) {
            cfg->link.hostId = lv->str;      // 留空则由 initialize() 用 localHostId 兜底
        }
        lv = link->find("listenHost");
        if ((lv != nullptr) && (lv->isStr()) && (!(lv->str.empty()))) {
            cfg->link.listenHost = lv->str;
        }
        lv = link->find("listenPort");
        if ((lv != nullptr) && (lv->isNum())) {
            cfg->link.listenPort = static_cast<int>(lv->asInt(cfg->link.listenPort));
        }
        lv = link->find("reportRole");
        if ((lv != nullptr) && (lv->isNum())) {
            cfg->link.reportRole = static_cast<uint32_t>(lv->asInt(cfg->link.reportRole));
        }
        lv = link->find("stripPeerRows");
        if ((lv != nullptr) && (lv->isBool())) {
            cfg->link.stripPeerRows = lv->b;
        }
        lv = link->find("connectTimeoutMs");
        if ((lv != nullptr) && (lv->isNum())) {
            cfg->link.connectTimeoutMs = static_cast<int>(lv->asInt(cfg->link.connectTimeoutMs));
        }
        lv = link->find("helloTimeoutMs");
        if ((lv != nullptr) && (lv->isNum())) {
            cfg->link.helloTimeoutMs = static_cast<int>(lv->asInt(cfg->link.helloTimeoutMs));
        }
        lv = link->find("idleTimeoutMs");
        if ((lv != nullptr) && (lv->isNum())) {
            cfg->link.idleTimeoutMs = static_cast<int>(lv->asInt(cfg->link.idleTimeoutMs));
        }
        lv = link->find("pingIntervalMs");
        if ((lv != nullptr) && (lv->isNum())) {
            cfg->link.pingIntervalMs = static_cast<int>(lv->asInt(cfg->link.pingIntervalMs));
        }
        lv = link->find("reconnectMs");
        if ((lv != nullptr) && (lv->isNum())) {
            cfg->link.reconnectMs = static_cast<int>(lv->asInt(cfg->link.reconnectMs));
        }
        lv = link->find("maxBackoffMs");
        if ((lv != nullptr) && (lv->isNum())) {
            cfg->link.maxBackoffMs = static_cast<int>(lv->asInt(cfg->link.maxBackoffMs));
        }
        lv = link->find("maxLinks");
        if ((lv != nullptr) && (lv->isNum())) {
            cfg->link.maxLinks = static_cast<int>(lv->asInt(cfg->link.maxLinks));
        }
        lv = link->find("peers");
        if ((lv != nullptr) && (lv->isArr())) {
            cfg->link.peers.clear();
            for (std::size_t i = 0; i < lv->arr.size(); ++i) {
                const simfw::json::Value &e = lv->arr[i];
                if (!(e.isObj())) {
                    continue;
                }
                LinkPeerConfig p;
                const simfw::json::Value *pv = nullptr;
                pv = e.find("id");
                if ((pv != nullptr) && (pv->isStr())) {
                    p.id = pv->str;
                }
                pv = e.find("host");
                if ((pv != nullptr) && (pv->isStr())) {
                    p.host = pv->str;
                }
                pv = e.find("port");
                if ((pv != nullptr) && (pv->isNum())) {
                    p.port = static_cast<int>(pv->asInt(0));
                }
                cfg->link.peers.push_back(p);   // host/port 合法性由链路模块启动时校验并提示
            }
        }
    }

    // ---- 越界纠正（保守值；并记录提示，不让配置把监控弄死） ----
    std::string warn;
    if (cfg->heartbeatIntervalMs < 100) {
        warn += " heartbeatIntervalMs 过小→100;";
        cfg->heartbeatIntervalMs = 100;
    }
    if (cfg->offlineTimeoutMs <= cfg->heartbeatIntervalMs) {
        warn += " offlineTimeoutMs 不大于心跳间隔→3×心跳;";
        cfg->offlineTimeoutMs = cfg->heartbeatIntervalMs * 3;
    }
    if (cfg->debounceCount < 0) {
        warn += " debounceCount 为负→0;";
        cfg->debounceCount = 0;
    }
    if (cfg->peerTableTimeoutMs < 1000) {
        warn += " peerTableTimeoutMs 过小→1000;";
        cfg->peerTableTimeoutMs = 1000;
    }
    if (cfg->graceMs < cfg->offlineTimeoutMs) {
        warn += " graceMs 小于离线阈值→2×离线阈值;";
        cfg->graceMs = cfg->offlineTimeoutMs * 2;
    }
    // 内建链路参数（越界退回保守值；链路模块运行期还有自己的兜底）
    if ((cfg->link.listenPort < 0) || (cfg->link.listenPort > 65535)) {
        warn += " link.listenPort 越界→0（不监听）;";
        cfg->link.listenPort = 0;
    }
    if (cfg->link.connectTimeoutMs < 200) {
        warn += " link.connectTimeoutMs 过小→3000;";
        cfg->link.connectTimeoutMs = 3000;
    }
    if (cfg->link.helloTimeoutMs < 500) {
        warn += " link.helloTimeoutMs 过小→3000;";
        cfg->link.helloTimeoutMs = 3000;
    }
    if (cfg->link.idleTimeoutMs < cfg->link.helloTimeoutMs * 2) {
        warn += " link.idleTimeoutMs 过小→2×helloTimeoutMs;";
        cfg->link.idleTimeoutMs = cfg->link.helloTimeoutMs * 2;
    }
    if (cfg->link.pingIntervalMs < 200) {
        warn += " link.pingIntervalMs 过小→1000;";
        cfg->link.pingIntervalMs = 1000;
    }
    if (cfg->link.reconnectMs < 200) {
        warn += " link.reconnectMs 过小→2000;";
        cfg->link.reconnectMs = 2000;
    }
    if (cfg->link.maxBackoffMs < cfg->link.reconnectMs) {
        warn += " link.maxBackoffMs 小于 reconnectMs→4×reconnectMs;";
        cfg->link.maxBackoffMs = cfg->link.reconnectMs * 4;
    }
    if ((cfg->link.maxLinks <= 0) || (cfg->link.maxLinks > 64)) {
        warn += " link.maxLinks 越界→8;";
        cfg->link.maxLinks = 8;
    }

    std::ostringstream oss;
    oss << "monitor.json 已加载：" << path << "（本端ID=" << cfg->localHostId
        << " 显控基线=" << cfg->displayIds.size()
        << " 自动登记=" << (cfg->displayAutoRegister ? "on" : "off")
        << " 去向[显控=" << (cfg->emitToDisplay ? "on" : "off")
        << " 对端=" << (cfg->emitToPeer ? "on" : "off")
        << " 对端监测=" << (cfg->emitToPeerMonitor ? "on" : "off") << "]"
        << " 内建链路=" << (cfg->link.enabled ? "on" : "off")
        << "（监听=" << cfg->link.listenPort << "，主动连=" << cfg->link.peers.size()
        << "，上报去向=" << cfg->link.reportRole << "））";
    ctx_->logInfo(oss.str());
    if (!(warn.empty())) {
        ctx_->logWarn("monitor.json 配置已纠正：" + warn);
    }
}

// ===========================================================================
// 插件清单与工厂（DLL 导出三件套）
// ===========================================================================

namespace {

/** @brief 构造并返回本插件的静态清单信息。 */
const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest m;
    m.id = "monitor.status";
    m.name = "状态监控插件";
    m.version = "0.1.0";
    m.description = "监控本端插件/显控/对端热备；翻转+周期上报统一健康表；内建链路可主动投喂对端监测";
    m.abiVersion = simfw::kPluginAbiVersion;
#if defined(_WIN32)
    m.os = "windows";
#else
    m.os = "linux";
#endif
    m.arch = simfw::hostArch();
#if defined(__clang__)
    m.compiler = "mingw-clang";
#elif defined(__GNUC__)
    m.compiler = "gcc";
#else
    m.compiler = "unknown";
#endif
#ifdef NDEBUG
    m.buildType = "Release";
#else
    m.buildType = "Debug";
#endif
    m.dependencies = nullptr;      // 无强依赖；装载顺序由 plugins.json 决定
    m.dependencyCount = 0;
    return &m;
}

/** @brief 工厂：创建监控插件实例。 */
simfw::IPlugin *createPlugin(void) {
    return new MonitorPlugin();
}

/** @brief 工厂：销毁插件实例。 */
void destroyPlugin(simfw::IPlugin *p) {
    simfw::IPlugin *doomed = p;
    delete doomed;
    doomed = nullptr;
}

}  // namespace

}  // namespace monitor

SIMFW_DECLARE_PLUGIN(monitor::makeManifest, monitor::createPlugin, monitor::destroyPlugin)






