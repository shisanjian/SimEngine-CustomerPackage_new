/**
 * @file HealthSinkPlugin.cpp
 * @brief 健康表显示插件（id = "test.health.sink"）实现。
 *
 * 数据流：monitor.status --publish(PluginHealthTable)--> 本插件总线回调（只拷贝）
 *         --> 渲染任务（宿主线程池，1s 一拍）--> config/logs/health_table.log
 *         --> 另一个控制台窗口 `Get-Content -Wait` 实时 tail。
 */

#include "HealthSinkPlugin.h"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <exception>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <direct.h>  // _mkdir
#include <process.h> // _getpid
#else
#include <sys/stat.h>  // mkdir
#include <sys/types.h>
#include <unistd.h>  // getpid
#endif

namespace healthsink {
namespace {

/** 渲染间隔（毫秒）：健康表由监控每秒发布一次，这里同频落盘。 */
constexpr unsigned kRenderIntervalMs = 1000;
/** 睡眠分片（毫秒）：分片睡，停止请求最多滞后这么久生效。 */
constexpr unsigned kSleepSliceMs = 50;
/** 每 N 拍打一次完整快照（避免只看变化行时看不出“当前全貌”）。 */
constexpr uint64_t kSnapshotEveryTicks = 5;
/** 超过这么久没收到健康表 → 打一行 WARN（例如 monitor.status 已停）。 */
constexpr uint64_t kStaleWarnMs = 3000;
/** 单文件上限（字节）：与监控调试日志同口径，超限截断重开。 */
constexpr std::streamoff kMaxLogBytes = 16 * 1024 * 1024;
/** 落盘文件相对产物根的路径。 */
constexpr const char *kLogRelPath = "/config/logs/health_table.log";

/** @brief 取当前进程号（只用于日志头展示）。 */
long currentPid(void) {
#if defined(_WIN32)
    return static_cast<long>(_getpid());
#else
    return static_cast<long>(getpid());
#endif
}

/** @brief 创建单层目录（已存在时忽略失败）。 */
void ensureDir(const std::string &path) {
    if (path.empty()) {
        return;
    }
#if defined(_WIN32)
    _mkdir(path.c_str());  // Windows：无权限位参数
#else
    mkdir(path.c_str(), 0755);  /* octal */
#endif
}

}  // namespace

/** @brief 构造：初始为 Discovered，渲染线程停止标志置位。 */
HealthSinkPlugin::HealthSinkPlugin(void) {}

/** @brief 虚析构（兜底停渲染线程并关文件）。 */
HealthSinkPlugin::~HealthSinkPlugin(void) {
    stopRenderLoop();
    closeLogFile();
}

/** @brief 装载：保存上下文并 hb_.bind()。 */
simfw::Result HealthSinkPlugin::onLoad(simfw::IPluginContext &ctx) {
    ctx_ = &ctx;
    state_ = simfw::PluginState::Loaded;
    hb_.bind(ctx, this->id());  // 四步接入②：绑定总线 + 自己的 id
    logPath_ = ctx.hostDirectory() + kLogRelPath;
    ctx_->logInfo("test.health.sink：onLoad 完成（输出文件 " + logPath_ + "）");
    return simfw::Result::success();
}

/** @brief 初始化：打开日志文件 + 订阅健康表 + 挂监控节拍。 */
simfw::Result HealthSinkPlugin::onInit(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState,
                                    "test.health.sink：onInit 之前没有 onLoad");
    }
    ensureLogDir();
    if (!(openLogFile(true))) {
        ctx_->logError("test.health.sink：无法打开输出文件 " + logPath_ +
                       "（目录是否存在/被占用？）");
    }

    subTable_ = ctx_->eventBus().subscribe<simapi::PluginHealthTable>(
        [this](const simapi::PluginHealthTable &t) { onHealthTable(t); });

    hb_.attachToTick(*ctx_);  // 本插件自己也上报心跳，否则表里自己那行会是 NeverSeen
    hb_.setState(simfw::PluginState::Initialized);
    state_ = simfw::PluginState::Initialized;
    ctx_->logInfo(std::string("test.health.sink：onInit 完成（已订阅 ") +
                  simapi::PluginHealthTable::topic() + "）");
    return simfw::Result::success();
}

/** @brief 启动：起渲染任务（心跳靠节拍自动上报）。 */
simfw::Result HealthSinkPlugin::onStart(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState,
                                    "test.health.sink：onStart 之前没有 onLoad");
    }
    hb_.setState(simfw::PluginState::Running);
    state_ = simfw::PluginState::Running;

    stop_.store(false);
    try {
        worker_ = ctx_->threadPool().submit([this](void) { renderLoop(); });
    } catch (const std::exception &ex) {
        stop_.store(true);
        ctx_->logError(std::string("test.health.sink：提交渲染任务失败: ") + ex.what());
        return simfw::Result::error(simfw::Status::Failed,
                                    "test.health.sink：无法启动渲染任务");
    }
    ctx_->logInfo("test.health.sink：onStart（渲染任务已提交，每 " +
                  std::to_string(kRenderIntervalMs) + " ms 落盘一次）");
    return simfw::Result::success();
}

/** @brief 停止：停渲染线程、写结束标记、补发终态帧。 */
simfw::Result HealthSinkPlugin::onStop(void) {
    stopRenderLoop();
    writeLine("=== sink stopped at " + nowText() + " ===");
    closeLogFile();
    hb_.beat(simfw::PluginState::Stopped);
    state_ = simfw::PluginState::Stopped;
    if (ctx_) {
        ctx_->logInfo("test.health.sink：onStop（渲染线程已退出，日志文件已关闭）");
    }
    return simfw::Result::success();
}

/** @brief 卸载：退订并清空上下文。 */
simfw::Result HealthSinkPlugin::onUnload(void) {
    stopRenderLoop();
    if ((ctx_) && (subTable_.id != 0)) {
        ctx_->eventBus().unsubscribe(simapi::PluginHealthTable::topic(), subTable_);
        subTable_ = simfw::EventBus::Handle();
    }
    hb_.detachFromTick();
    closeLogFile();
    state_ = simfw::PluginState::Stopped;
    ctx_ = nullptr;
    return simfw::Result::success();
}

/** @brief 总线回调：只拷贝数据 + 计数（不写文件，避免拖住总线线程）。 */
void HealthSinkPlugin::onHealthTable(const simapi::PluginHealthTable &table) {
    std::lock_guard<std::mutex> lock(mu_);
    table_ = table;
    haveTable_ = true;
    lastTableAt_ = std::chrono::steady_clock::now();
    ++tablesReceived_;
}

/** @brief 渲染循环（跑在宿主线程池）：每 kRenderIntervalMs 落盘一次。 */
void HealthSinkPlugin::renderLoop(void) {
    while (!(stop_.load())) {
        renderOnce();
        for (unsigned slept = 0; (slept < kRenderIntervalMs) && (!(stop_.load()));
             slept += kSleepSliceMs) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kSleepSliceMs));
        }
    }
}

/** @brief 单拍渲染：算差异 → 写变化行/摘要行/周期全表快照。 */
void HealthSinkPlugin::renderOnce(void) {
    ++tick_;

    simapi::PluginHealthTable table;  // 本拍要渲染的表（锁内拷出，锁外做 I/O）
    bool have = false;
    uint64_t received = 0;
    uint64_t ageMs = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        have = haveTable_;
        received = tablesReceived_;
        if (have) {
            table = table_;
            ageMs = steadyMsSince(lastTableAt_);
        }
    }

    if ((!(out_.is_open())) && (!(openLogFile(false)))) {
        return;  // 文件暂不可用（被删/被占）：丢弃本拍，下一拍再试
    }
    if (out_.tellp() >= kMaxLogBytes) {
        openLogFile(true);  // 单文件上限：截断重写，避免长时间演示把盘写满
    }

    const std::string stamp = nowText();
    if (!(have)) {
        writeLine("[" + stamp + "] waiting for health table on " +
                  simapi::PluginHealthTable::topic() + " ...");
        return;
    }
    if (ageMs > kStaleWarnMs) {
        writeLine("[" + stamp + "] WARN no health table for " + std::to_string(ageMs) +
                  " ms (monitor.status stopped?)");
    }
    if (!(printedFirstTable_)) {
        printedFirstTable_ = true;
        writeLine("[" + stamp + "] first health table received: fromHostId=" +
                  table.fromHostId + " rows=" + std::to_string(table.rows.size()) +
                  " (tables=" + std::to_string(received) + ")");
    }

    // 行视图 → 单行文本（online/reason/state）
    const auto fmt = [](const RowView &v) -> std::string {
        return std::string("online=") + (v.online ? "1" : "0") +
               " reason=" + simapi::pluginHealthReasonName(v.reason) +
               " state=" + simfw::pluginStateToString(v.state);
    };

    // ---- 本拍行集合（按 objId 有序）与在线计数 ----
    std::map<std::string, RowView> cur;
    std::size_t onlineCount = 0;
    for (std::size_t i = 0; i < table.rows.size(); ++i) {
        const simapi::PluginHealthRow &r = table.rows[i];
        RowView v;
        v.kind = r.kind;
        v.online = r.online;
        v.state = r.state;
        v.reason = r.reason;
        v.ageMs = r.lastSeenAgeMs;
        cur[r.objId] = v;
        if (r.online) {
            ++onlineCount;
        }
    }

    // ---- 与上一拍比对：新增 / 状态变化 / 消失 ----
    std::size_t newCount = 0;
    std::size_t chgCount = 0;
    std::size_t delCount = 0;
    for (std::map<std::string, RowView>::const_iterator it = cur.begin(); it != cur.end();
         ++it) {
        const std::map<std::string, RowView>::const_iterator prev = lastRows_.find(it->first);
        if (prev == lastRows_.end()) {
            writeLine("  NEW " + padRight(it->first, 26) + fmt(it->second));
            ++newCount;
            continue;
        }
        if ((prev->second.online != it->second.online) || (prev->second.reason != it->second.reason) || (prev->second.state != it->second.state)) {
            writeLine("  CHG " + padRight(it->first, 26) + "online " +
                      (prev->second.online ? "1" : "0") + "->" +
                      (it->second.online ? "1" : "0") + "  reason " +
                      simapi::pluginHealthReasonName(prev->second.reason) + "->" +
                      simapi::pluginHealthReasonName(it->second.reason) + "  state " +
                      simfw::pluginStateToString(prev->second.state) + "->" +
                      simfw::pluginStateToString(it->second.state));
            ++chgCount;
        }
    }
    for (std::map<std::string, RowView>::const_iterator it = lastRows_.begin();
         it != lastRows_.end(); ++it) {
        if (cur.find(it->first) == cur.end()) {
            writeLine("  DEL " + it->first);
            ++delCount;
        }
    }

    writeLine("[" + stamp + "] seq=" + std::to_string(table.tableSeq) +
              " rows=" + std::to_string(cur.size()) +
              " online=" + std::to_string(onlineCount) +
              " offline=" + std::to_string(cur.size() - onlineCount) +
              " new=" + std::to_string(newCount) + " chg=" + std::to_string(chgCount) +
              " del=" + std::to_string(delCount));

    // ---- 有变化时、或每 kSnapshotEveryTicks 拍，附带一份全表快照 ----
    const std::size_t changed = newCount + chgCount + delCount;
    if ((changed != 0) || ((tick_ % kSnapshotEveryTicks) == 0)) {
        writeLine("--- snapshot (rows=" + std::to_string(cur.size()) + ") ---");
        for (std::map<std::string, RowView>::const_iterator it = cur.begin(); it != cur.end();
             ++it) {
            const RowView &v = it->second;
            writeLine("  " + padRight(simapi::pluginHealthObjKindName(v.kind), 12) +
                      padRight(it->first, 26) + fmt(v) +
                      " age=" + std::to_string(v.ageMs) + "ms");
        }
    }

    lastRows_ = cur;
}

/** @brief 通知渲染循环退出并等它真正结束（幂等）。 */
void HealthSinkPlugin::stopRenderLoop(void) {
    stop_.store(true);
    if (worker_.valid()) {
        worker_.wait();  // 等线程真正结束：避免它在插件析构后还访问成员/写文件
        worker_ = std::future<void>();
    }
}

/** @brief 确保 `<hostDir>/config/logs` 目录存在（已存在时忽略失败）。 */
void HealthSinkPlugin::ensureLogDir(void) const {
    const std::string dir = ctx_ ? ctx_->hostDirectory() : std::string();
    if (dir.empty()) {
        return;
    }
    ensureDir(dir + "/config");
    ensureDir(dir + "/config/logs");
}

/** @brief 打开日志文件；truncate=true 表示轮转重写（截断）。 */
bool HealthSinkPlugin::openLogFile(bool truncate) {
    closeLogFile();
    const std::ios::openmode mode = (std::ios::out) | (std::ios::binary) |
                                    (truncate ? std::ios::trunc : std::ios::app);
    out_.open(logPath_.c_str(), mode);
    if (!(out_.is_open())) {
        return false;
    }
    if (truncate) {
        writeLine("=== health table sink | id=test.health.sink | pid=" +
                  std::to_string(currentPid()) + " | start=" + nowText() + " ===");
        writeLine(std::string("=== topic=") + simapi::PluginHealthTable::topic() +
                  " | file=" + logPath_ + " ===");
    } else {
        writeLine("=== log reopened at " + nowText() + " ===");
    }
    return true;
}

/** @brief 写一行（自动补 CRLF）；文件不可用时静默丢弃。 */
void HealthSinkPlugin::writeLine(const std::string &line) {
    if (!(out_.is_open())) {
        return;
    }
    out_ << line << "\r\n";
    out_.flush();  // 每行都刷：另一个窗口 tail 才能“实时”看到
}

/** @brief 关闭日志文件。 */
void HealthSinkPlugin::closeLogFile(void) {
    if (out_.is_open()) {
        out_.flush();
        out_.close();
    }
}

/** @brief 当前本地时间文本：`YYYY-MM-DD HH:MM:SS`。 */
std::string HealthSinkPlugin::nowText(void) {
    const std::time_t sec = std::time(nullptr);
    std::tm localTime = std::tm();  // 未填字段清零，避免垃圾进输出
#if defined(_WIN32)
    localtime_s(&localTime, &sec);  // MSVCRT / MinGW 安全版本
#else
    localtime_r(&sec, &localTime);  // POSIX 可重入版本，避免静态缓冲竞态
#endif
    char buf[32];
    (void)std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                  localTime.tm_year + 1900, localTime.tm_mon + 1, localTime.tm_mday,
                  localTime.tm_hour, localTime.tm_min, localTime.tm_sec);
    return std::string(buf);
}

/** @brief 右补空格到指定宽度（表内容纯 ASCII，按字节宽度即可）。 */
std::string HealthSinkPlugin::padRight(const std::string &s, std::size_t width) {
    if (s.size() >= width) {
        return s;
    }
    return s + std::string(width - s.size(), ' ');
}

/** @brief 相对 now 的毫秒数（t 为零值时为 0）。 */
uint64_t HealthSinkPlugin::steadyMsSince(const std::chrono::steady_clock::time_point &t) {
    if (t.time_since_epoch().count() == 0) {
        return 0;
    }
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t).count());
}

namespace {

/** 构造并返回本插件的静态清单信息。 */
const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest m;
    m.id = "test.health.sink";
    m.name = "状态监控自测插件（健康表显示）";
    m.version = "0.1.0";
    m.description = "订阅健康表并实时落盘，供另一窗口 tail 查看";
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
    m.dependencies = nullptr;  // 不依赖其它插件（监控晚于本插件装载，改走订阅）
    m.dependencyCount = 0;
    return &m;
}

/** 工厂：创建 HealthSinkPlugin 实例。 */
simfw::IPlugin *createPlugin(void) {
    return new HealthSinkPlugin();
}

/** 工厂：销毁插件实例。 */
void destroyPlugin(simfw::IPlugin *p) {
    simfw::IPlugin *doomed = p;
    delete doomed;
    doomed = nullptr;
}

}  // namespace

}  // namespace healthsink

SIMFW_DECLARE_PLUGIN(healthsink::makeManifest, healthsink::createPlugin,
                     healthsink::destroyPlugin)
