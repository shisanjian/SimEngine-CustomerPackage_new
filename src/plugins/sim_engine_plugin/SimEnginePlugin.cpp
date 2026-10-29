/**
 * @file SimEnginePlugin.cpp
 * @brief 仿真引擎插件 — eventpp 总线示例（发布 State/Heartbeat，订阅 EchoAck）
 */

#include "SimEnginePlugin.h"

#include "engine/EngineContext.h"
#include "simlogger/PerfStats.h"

#include <map>
#include <string>

namespace simengine_plugin {

/** 构造插件，初始化成员并在引擎结束时发布状态事件。 */
SimEnginePlugin::SimEnginePlugin()
    : ctx_(0), state_(simfw::PluginState::Discovered), subEchoAck_(), subClockMode_(),
      subCreateMod_(), subDeleteMod_(), subInjectData_(), subMonitorTick_() {
    engine_.setFinishedCallback([this](bool ok) {
        simlogger::PerfStats::reportIfEnabled();  // 开关关闭时什么都不做
        publishState(ok ? "sim_end_ok" : "sim_end_fail");
    });
    engine_.setModuleOpCallback([this](bool ok, std::string op, std::string path, std::string err) {
        if (!ctx_) {
            return;
        }
        ctx_->eventBus().publish(
            simapi::ModuleOpResultEvent(ok, std::move(op), std::move(path), ok ? "ok" : err));
    });
}

/** 析构时调用 stop，确保仿真线程已结束。 */
SimEnginePlugin::~SimEnginePlugin() {
    stop();
}

/** 将当前引擎状态与说明文案发布为 StateEvent。 */
void SimEnginePlugin::publishState(const char *msg) {
    if (!ctx_) {
        return;
    }
    simapi::StateEvent ev(toPublic(engine_.state()), msg ? msg : "");
    ctx_->eventBus().publish(ev); // → topic() == "simengine/state"
}

/** 发布一次心跳事件（携带节拍序号）。 */
void SimEnginePlugin::publishHeartbeat(unsigned long long tick) {
    if (!ctx_) {
        return;
    }
    simapi::HeartbeatEvent hb(0.0, tick);
    ctx_->eventBus().publish(hb); // → "simengine/heartbeat"
}

/** 装载阶段保存上下文并将状态标为 Loaded。 */
simfw::Result SimEnginePlugin::onLoad(simfw::IPluginContext &ctx) {
    ctx_ = &ctx;
    engine_.setEventBus(&ctx.eventBus());             // 录制只订这条仿真总线
    healthBeat_.bind(ctx, this->id());
    state_ = simfw::PluginState::Loaded;
    ctx_->logInfo("SimEnginePlugin loaded");
    return simfw::Result::success();
}

/** 初始化时订阅 EchoAck，并发布 initialized 状态。 */
simfw::Result SimEnginePlugin::onInit() {
    if (!ctx_) {
        return simfw::Result::error(simfw::Status::BadState, "no context");
    }

    // 订阅 sample.echo 的回执（覆盖 EchoAckEvent：嵌套 + 常用容器）
    subEchoAck_ = ctx_->eventBus().subscribe<simapi::EchoAckEvent>(
        [this](const simapi::EchoAckEvent &ack) {
            if (!ctx_) {
                return;
            }
            ctx_->logInfo(
                std::string("SimEngine received echo_ack text=") + ack.text +
                " ok=" + (ack.ok ? "1" : "0") +
                " code=" + std::to_string(ack.code) +
                " seq=" + std::to_string(static_cast<long long>(ack.seq)) +
                " primary=" + ack.primary.name +
                " targets=" + std::to_string(ack.targets.size()) +
                " tags=" + std::to_string(ack.tags.size()) +
                " metrics=" + std::to_string(ack.metrics.size()));
        });

    subClockMode_ = ctx_->eventBus().subscribe<simapi::ClockModeEvent>(
        [this](const simapi::ClockModeEvent &ev) {
            if (ev.mode == simengine::ClockMode::Wall && ev.scale > 0.0) {
                engine_.setRealtimeScale(ev.scale);
            } else {
                engine_.setClockMode(ev.mode);
            }
            publishState(ev.mode == simengine::ClockMode::Logical ? "clock_logical" : "clock_wall");
        });

    // 总线工作线程里直接调接口入队，不再另起线程。
    subCreateMod_ = ctx_->eventBus().subscribe<simapi::CreateModuleEvent>(
        [this](const simapi::CreateModuleEvent &ev) {
            engine_.createModule(ev.parentPath, ev.nedType, ev.instanceName, ev.params);
        });

    subDeleteMod_ = ctx_->eventBus().subscribe<simapi::DeleteModuleEvent>(
        [this](const simapi::DeleteModuleEvent &ev) { engine_.deleteModule(ev.modulePath); });

    subInjectData_ = ctx_->eventBus().subscribe<simapi::InjectDataEvent>(
        [this](const simapi::InjectDataEvent &ev) {
            if (ev.typeId != 0) {
                const void *data = ev.bytes.empty() ? 0 : ev.bytes.data();
                engine_.injectData(ev.modulePath, ev.msgName, ev.typeId, data, ev.bytes.size(),
                                   ev.simTimeSec);
            } else {
                engine_.injectData(ev.modulePath, ev.msgName, ev.fields, ev.simTimeSec);
            }
        });

    healthBeat_.attachToTick(*ctx_);
    // 监控每发一拍 simfw/monitor_tick，这里回一条 simengine/state。回调在总线线程。
    subMonitorTick_ = ctx_->eventBus().subscribe<simapi::MonitorTickEvent>(
        [this](const simapi::MonitorTickEvent &ev) {
            const std::string msg = "monitor_tick seq=" + std::to_string(ev.seq);
            publishState(msg.c_str());
        });
    healthBeat_.setState(simfw::PluginState::Initialized);
    state_ = simfw::PluginState::Initialized;
    publishState("initialized");
    return simfw::Result::success();
}

/** 插件启动时标记 Running 并发布状态。 */
simfw::Result SimEnginePlugin::onStart() {
    healthBeat_.setState(simfw::PluginState::Running);
    state_ = simfw::PluginState::Running;
    publishState("running");
    return simfw::Result::success();
}

/** 停止引擎并将插件状态标为 Stopped。 */
simfw::Result SimEnginePlugin::onStop() {
    engine_.stop();
    healthBeat_.beat(simfw::PluginState::Stopped);
    state_ = simfw::PluginState::Stopped;
    publishState("stopped");
    return simfw::Result::success();
}

/** 卸载时取消 EchoAck 订阅并清空上下文。 */
simfw::Result SimEnginePlugin::onUnload() {
    if (ctx_ && subEchoAck_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::EchoAckEvent::topic(), subEchoAck_);
        subEchoAck_ = simfw::EventBus::Handle();
    }
    if (ctx_ && subClockMode_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::ClockModeEvent::topic(), subClockMode_);
        subClockMode_ = simfw::EventBus::Handle();
    }
    if (ctx_ && subCreateMod_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::CreateModuleEvent::topic(), subCreateMod_);
        subCreateMod_ = simfw::EventBus::Handle();
    }
    if (ctx_ && subDeleteMod_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::DeleteModuleEvent::topic(), subDeleteMod_);
        subDeleteMod_ = simfw::EventBus::Handle();
    }
    if (ctx_ && subInjectData_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::InjectDataEvent::topic(), subInjectData_);
        subInjectData_ = simfw::EventBus::Handle();
    }
    if (ctx_ && subMonitorTick_.id != 0) {
        ctx_->eventBus().unsubscribe(simapi::MonitorTickEvent::topic(), subMonitorTick_);
        subMonitorTick_ = simfw::EventBus::Handle();
    }
    healthBeat_.detachFromTick();
    engine_.setEventBus(0);
    ctx_ = 0;
    return simfw::Result::success();
}

/** 按 IID 返回本插件的 ISimulationControl 指针。 */
void *SimEnginePlugin::queryInterface(const char *iid) {
    if (iid && (std::string(iid) == simengine::kSimulationControlIid ||
                std::string(iid) == simengine::kSimulationControlIid210 ||
                std::string(iid) == simengine::kSimulationControlIid29 ||
                std::string(iid) == simengine::kSimulationControlIid28 ||
                std::string(iid) == simengine::kSimulationControlIid27 ||
                std::string(iid) == simengine::kSimulationControlIid26 ||
                std::string(iid) == simengine::kSimulationControlIid25)) {
        return static_cast<simengine::ISimulationControl *>(this);
    }
    return 0;
}

/** 将内部引擎状态枚举转换为对外公开状态。 */
simengine::SimulationState SimEnginePlugin::toPublic(simengine::EngineState s) {
    return static_cast<simengine::SimulationState>(static_cast<int>(s));
}

/** 初始化仿真内核并发布成功或失败状态。 */
bool SimEnginePlugin::initialize(int argc, char **argv) {
    const bool ok = engine_.initialize(argc, argv);
    publishState(ok ? "kernel_ready" : "kernel_failed");
    return ok;
}

/** 加载模型目录并发布加载结果状态。 */
bool SimEnginePlugin::loadModels(const std::string &nedFolder) {
    const bool ok = engine_.loadModels(nedFolder);
    publishState(ok ? "models_loaded" : "models_failed");
    return ok;
}

/** 同步启动仿真，并先发布启动与心跳事件。 */
bool SimEnginePlugin::start(const std::string &networkName, double timeLimitSec) {
    publishState("sim_start");
    publishHeartbeat(1);
    return engine_.start(networkName, timeLimitSec);
}

/** 异步启动仿真，失败时额外发布失败状态。 */
bool SimEnginePlugin::startAsync(const std::string &networkName, double timeLimitSec) {
    publishState("sim_start_async");
    publishHeartbeat(1);
    const bool ok = engine_.startAsync(networkName, timeLimitSec);
    if (!ok) {
        publishState("sim_start_async_fail");
    }
    return ok;
}

/** 暂停仿真，成功则发布 paused 状态。 */
bool SimEnginePlugin::pause() {
    const bool ok = engine_.pause();
    if (ok) {
        publishState("paused");
    }
    return ok;
}

/** 恢复仿真，成功则发布 resumed 状态。 */
bool SimEnginePlugin::resume() {
    const bool ok = engine_.resume();
    if (ok) {
        publishState("resumed");
    }
    return ok;
}

/** 向引擎发出停止请求并发布提示状态。 */
void SimEnginePlugin::requestStop() {
    engine_.requestStop();
    publishState("stop_requested");
}

/** 强制停止仿真并发布 stopped 状态。 */
void SimEnginePlugin::stop() {
    engine_.stop(true);
    publishState("stopped");
}

/** 阻塞等待仿真线程变为空闲。 */
void SimEnginePlugin::waitUntilIdle() {
    engine_.waitUntilIdle();
}

/** 重启场景并发布 restart 状态。 */
bool SimEnginePlugin::restart(const std::string &networkName, double timeLimitSec) {
    publishState("restart");
    return engine_.restart(networkName, timeLimitSec);
}

/** 切换场景并发布 change_scenario 状态。 */
bool SimEnginePlugin::changeScenario(const std::string &networkName, double timeLimitSec) {
    publishState("change_scenario");
    return engine_.changeScenario(networkName, timeLimitSec);
}

/** 转发设置仿真时间上限到引擎。 */
bool SimEnginePlugin::setTimeLimit(double timeLimitSec) {
    return engine_.setTimeLimit(timeLimitSec);
}

/** 转发设置实时倍率到引擎。 */
bool SimEnginePlugin::setRealtimeScale(double scale) {
    return engine_.setRealtimeScale(scale);
}

/** 转发切换推进模式到引擎。 */
bool SimEnginePlugin::setClockMode(simengine::ClockMode mode) {
    const bool ok = engine_.setClockMode(mode);
    if (ok) {
        if (mode == simengine::ClockMode::Logical) {
            publishState("clock_logical");
        } else {
            publishState("clock_wall");
        }
    }
    return ok;
}

/** 查询当前推进模式。 */
simengine::ClockMode SimEnginePlugin::clockMode() const {
    return engine_.clockMode();
}

/** 查询当前实时倍率。 */
double SimEnginePlugin::realtimeScale() const {
    return engine_.realtimeScale();
}

/** 与 injectData 成对：只有消息名。 */
bool SimEnginePlugin::injectAt(const std::string &modulePath, const std::string &msgName,
                               double simTimeSec) {
    return engine_.injectAt(modulePath, msgName, simTimeSec);
}

/** 与 injectAt 成对：带字段，转给引擎入队。 */
bool SimEnginePlugin::injectData(const std::string &modulePath, const std::string &msgName,
                                 const std::map<std::string, std::string> &fields,
                                 double simTimeSec) {
    return engine_.injectData(modulePath, msgName, fields, simTimeSec);
}

bool SimEnginePlugin::injectData(const std::string &modulePath, const std::string &msgName,
                                 std::uint32_t typeId, const void *data, std::size_t size,
                                 double simTimeSec) {
    return engine_.injectData(modulePath, msgName, typeId, data, size, simTimeSec);
}

int SimEnginePlugin::pendingEventCount() const {
    return engine_.pendingEventCount();
}

bool SimEnginePlugin::peekNextEventTime(double *simTimeSec) const {
    return engine_.peekNextEventTime(simTimeSec);
}

std::vector<simengine::PendingEventInfo> SimEnginePlugin::queryEvents(double tBeginSec,
                                                                      double tEndSec) {
    return engine_.queryEvents(tBeginSec, tEndSec);
}

int SimEnginePlugin::cancelEvents(const std::string &modulePath, const std::string &msgName) {
    return engine_.cancelEvents(modulePath, msgName);
}

int SimEnginePlugin::isolatedHandlerFaults() const {
    return engine_.isolatedHandlerFaults();
}

std::vector<simengine::ModuleInfo> SimEnginePlugin::listModules(const std::string &parentPath,
                                                                bool recursive) const {
    return engine_.listModules(parentPath, recursive);
}

bool SimEnginePlugin::moduleExists(const std::string &modulePath) const {
    return engine_.moduleExists(modulePath);
}

bool SimEnginePlugin::getModuleInfo(const std::string &modulePath,
                                    simengine::ModuleInfo *out) const {
    return engine_.getModuleInfo(modulePath, out);
}

bool SimEnginePlugin::createModule(const std::string &parentPath, const std::string &nedType,
                                   const std::string &instanceName,
                                   const std::map<std::string, std::string> &params) {
    // 任意线程可调；内部入队，仿真线程 flush。调用方不必自建线程。
    return engine_.createModule(parentPath, nedType, instanceName, params);
}

bool SimEnginePlugin::deleteModule(const std::string &modulePath) {
    return engine_.deleteModule(modulePath);
}

std::string SimEnginePlugin::lastCreatedModulePath() const {
    return engine_.lastCreatedModulePath();
}

/** 查询并返回对外仿真状态。 */
simengine::SimulationState SimEnginePlugin::simulationState() const {
    return toPublic(engine_.state());
}

/** 查询引擎是否正在运行。 */
bool SimEnginePlugin::isRunning() const {
    return engine_.isRunning();
}

/** 查询引擎是否处于暂停。 */
bool SimEnginePlugin::isPaused() const {
    return engine_.isPaused();
}

/** 查询后台仿真线程是否仍忙。 */
bool SimEnginePlugin::isBusy() const {
    return engine_.isBusy();
}

/** 返回当前仿真时间（秒）。 */
double SimEnginePlugin::simTimeSec() const {
    return engine_.simTimeSec();
}

/** 返回当前网络名称。 */
std::string SimEnginePlugin::networkName() const {
    return engine_.networkName();
}

/** 返回当前 NED 目录。 */
std::string SimEnginePlugin::nedFolder() const {
    return engine_.nedFolder();
}

/** 返回引擎最近一次错误信息。 */
const std::string &SimEnginePlugin::lastError() const {
    return engine_.lastError();
}

bool SimEnginePlugin::startAsync(const std::string &networkName, double timeLimitSec,
                                 const simengine::RecordLaunch &record) {
    publishState("sim_start_async");
    publishHeartbeat(1);
    const bool ok = engine_.startAsync(networkName, timeLimitSec, record);
    if (!ok) {
        publishState("sim_start_async_fail");
    }
    return ok;
}

bool SimEnginePlugin::start(const std::string &networkName, double timeLimitSec,
                            const simengine::RecordLaunch &record) {
    publishState("sim_start");
    publishHeartbeat(1);
    return engine_.start(networkName, timeLimitSec, record);
}

bool SimEnginePlugin::requestReplay(const std::string &recordFile, double scale,
                                    double fromSimTimeSec) {
    return engine_.requestReplay(recordFile, scale, fromSimTimeSec);
}

void SimEnginePlugin::stopReplay() { engine_.stopReplay(); }

bool SimEnginePlugin::isReplayPlaying() const { return engine_.isReplayPlaying(); }

std::string SimEnginePlugin::replayLastError() const { return engine_.replayLastError(); }

std::string SimEnginePlugin::activeRecordFile() const { return engine_.activeRecordFile(); }

bool SimEnginePlugin::pauseRecording() { return engine_.pauseRecording(); }

bool SimEnginePlugin::resumeRecording() { return engine_.resumeRecording(); }

bool SimEnginePlugin::isRecordingPaused() const { return engine_.isRecordingPaused(); }

bool SimEnginePlugin::applyReplay(const simengine::ReplayChoice &choice) {
    return engine_.applyReplay(choice);                 // 仿真已 startAsync 之后也可以调
}

bool SimEnginePlugin::startPaused(const std::string &networkName, double timeLimitSec) {
    publishState("sim_start_paused");
    const bool ok = engine_.startPaused(networkName, timeLimitSec);
    if (ok) {
        publishState("paused_at_zero");
    } else {
        publishState("sim_start_paused_fail");
    }
    return ok;
}

bool SimEnginePlugin::startPaused(const std::string &networkName, double timeLimitSec,
                                  const simengine::RecordLaunch &record) {
    publishState("sim_start_paused");
    const bool ok = engine_.startPaused(networkName, timeLimitSec, record);
    if (ok) {
        publishState("paused_at_zero");
    } else {
        publishState("sim_start_paused_fail");
    }
    return ok;
}

bool SimEnginePlugin::waitUntilModulesLoaded(int timeoutMs) {
    return engine_.waitUntilModulesLoaded(timeoutMs);
}

namespace {

/** 构造并返回本插件的静态清单信息。 */
const simfw::PluginManifest *makeManifest() {
    static simfw::PluginManifest m;
    m.id = "simengine.core";
    m.name = "Simulation Engine Plugin";
    m.version = "0.1.0";
    m.description = "OMNeT++ embedded simulation engine";
    m.abiVersion = simfw::kPluginAbiVersion;
#if defined(_WIN32)
    m.os = "windows";
#else
    m.os = "linux";
#endif
    m.arch = "x86_64";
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
    m.dependencies = 0;
    m.dependencyCount = 0;
    return &m;
}

/** 工厂：创建 SimEnginePlugin 实例。 */
simfw::IPlugin *createPlugin() {
    return new SimEnginePlugin();
}

/** 工厂：销毁插件实例。 */
void destroyPlugin(simfw::IPlugin *p) {
    delete p;
}

}  // namespace

}  // namespace simengine_plugin

SIMFW_DECLARE_PLUGIN(simengine_plugin::makeManifest,
                     simengine_plugin::createPlugin,
                     simengine_plugin::destroyPlugin)
