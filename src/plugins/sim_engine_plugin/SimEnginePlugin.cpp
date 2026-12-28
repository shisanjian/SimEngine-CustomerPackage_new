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

namespace {

simengine::StateReason reasonForPublicState(simengine::SimulationState state) {
    switch (state) {
    case simengine::SimulationState::Initialized:
        return simengine::StateReason::Initialized;
    case simengine::SimulationState::Running:
        return simengine::StateReason::Running;
    case simengine::SimulationState::Paused:
        return simengine::StateReason::Paused;
    case simengine::SimulationState::Stopped:
        return simengine::StateReason::Stopped;
    case simengine::SimulationState::Error:
        return simengine::StateReason::Unknown;
    case simengine::SimulationState::Created:
        break;
    default:
        break;
    }
    return simengine::StateReason::None;
}

}  // namespace

/** @brief 构造插件，初始化成员并在引擎结束时发布状态事件。 */
SimEnginePlugin::SimEnginePlugin(void)
    : ctx_(nullptr), state_(simfw::PluginState::Discovered), subEchoAck_(), subClockMode_(),
      subCreateMod_(), subDeleteMod_(), subInjectData_(), subMonitorTick_() {
    engine_.setFinishedCallback([this](bool ok) {
        simlogger::PerfStats::reportIfEnabled();  // 开关关闭时什么都不做
        publishState(ok ? simengine::StateReason::SimEndOk : simengine::StateReason::SimEndFail);
    });
    engine_.setModuleOpCallback([this](bool ok, simapi::ModuleOp op, std::string path,
                                       simapi::ModuleOpError errKind, std::string err) {
        if (!(ctx_)) {
            return;
        }
        ctx_->eventBus().publish(simapi::ModuleOpResultEvent(
            ok, op, errKind, std::move(path), ok ? std::string() : std::move(err)));
    });
}

/** @brief 析构时调用 stop，确保仿真线程已结束。 */
SimEnginePlugin::~SimEnginePlugin(void) {
    stop();
}

/** @brief 将当前对外状态与原因码发布为 StateEvent。 */
void SimEnginePlugin::publishState(simengine::StateReason reason) {
    if (!(ctx_)) {
        return;
    }
    simapi::StateEvent ev(simulationState(), reason);
    ctx_->eventBus().publish(ev); // → topic() == "simengine/state"
}

/** @brief 发布一次心跳事件（携带节拍序号）。 */
void SimEnginePlugin::publishHeartbeat(uint64_t tick) {
    if (!(ctx_)) {
        return;
    }
    simapi::HeartbeatEvent hb(0.0, tick);
    ctx_->eventBus().publish(hb); // → "simengine/heartbeat"
}

/** @brief 装载阶段保存上下文并将状态标为 Loaded。 */
simfw::Result SimEnginePlugin::onLoad(simfw::IPluginContext &ctx) {
    ctx_ = &ctx;
    engine_.setEventBus(&ctx.eventBus());             // 录制只订这条仿真总线
    healthBeat_.bind(ctx, this->id());
    state_ = simfw::PluginState::Loaded;
    ctx_->logInfo("SimEnginePlugin loaded");
    return simfw::Result::success();
}

/** @brief 初始化时订阅 EchoAck，并发布 initialized 状态。 */
simfw::Result SimEnginePlugin::onInit(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState, "no context");
    }

    // 订阅 sample.echo 的回执（覆盖 EchoAckEvent：嵌套 + 常用容器）
    subEchoAck_ = ctx_->eventBus().subscribe<simapi::EchoAckEvent>(
        [this](const simapi::EchoAckEvent &ack) {
            if (!(ctx_)) {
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
            if ((ev.mode == simengine::ClockMode::Wall) && (ev.scale > 0.0)) {
                engine_.setRealtimeScale(ev.scale);
            } else {
                engine_.setClockMode(ev.mode);
            }
            publishState(ev.mode == simengine::ClockMode::Logical
                             ? simengine::StateReason::ClockLogical
                             : simengine::StateReason::ClockWall);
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
                const void *data = ev.bytes.empty() ? nullptr : ev.bytes.data();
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
            if (ctx_) {
                ctx_->logInfo("monitor_tick seq=" + std::to_string(ev.seq));
            }
            publishState(reasonForPublicState(simulationState()));
        });
    healthBeat_.setState(simfw::PluginState::Initialized);
    state_ = simfw::PluginState::Initialized;
    publishState(simengine::StateReason::Initialized);
    return simfw::Result::success();
}

/** @brief 插件启动时标记 Running 并发布状态。 */
simfw::Result SimEnginePlugin::onStart(void) {
    healthBeat_.setState(simfw::PluginState::Running);
    state_ = simfw::PluginState::Running;
    publishState(simengine::StateReason::Running);
    return simfw::Result::success();
}

/** @brief 停止引擎并将插件状态标为 Stopped。 */
simfw::Result SimEnginePlugin::onStop(void) {
    // 先留着 OMNeT 全局注册，再拆掉这场仿真。同一个进程里才能再装上本插件。
    simengine_set_preserve_runtime(1);
    engine_.stop();
    healthBeat_.beat(simfw::PluginState::Stopped);
    state_ = simfw::PluginState::Stopped;
    publishState(simengine::StateReason::Stopped);
    return simfw::Result::success();
}

/** @brief 卸载时取消 EchoAck 订阅并清空上下文。 */
simfw::Result SimEnginePlugin::onUnload(void) {
    if ((ctx_) && (subEchoAck_.id != 0)) {
        ctx_->eventBus().unsubscribe(simapi::EchoAckEvent::topic(), subEchoAck_);
        subEchoAck_ = simfw::EventBus::Handle();
    }
    if ((ctx_) && (subClockMode_.id != 0)) {
        ctx_->eventBus().unsubscribe(simapi::ClockModeEvent::topic(), subClockMode_);
        subClockMode_ = simfw::EventBus::Handle();
    }
    if ((ctx_) && (subCreateMod_.id != 0)) {
        ctx_->eventBus().unsubscribe(simapi::CreateModuleEvent::topic(), subCreateMod_);
        subCreateMod_ = simfw::EventBus::Handle();
    }
    if ((ctx_) && (subDeleteMod_.id != 0)) {
        ctx_->eventBus().unsubscribe(simapi::DeleteModuleEvent::topic(), subDeleteMod_);
        subDeleteMod_ = simfw::EventBus::Handle();
    }
    if ((ctx_) && (subInjectData_.id != 0)) {
        ctx_->eventBus().unsubscribe(simapi::InjectDataEvent::topic(), subInjectData_);
        subInjectData_ = simfw::EventBus::Handle();
    }
    if ((ctx_) && (subMonitorTick_.id != 0)) {
        ctx_->eventBus().unsubscribe(simapi::MonitorTickEvent::topic(), subMonitorTick_);
        subMonitorTick_ = simfw::EventBus::Handle();
    }
    healthBeat_.detachFromTick();
    engine_.setEventBus(nullptr);
    ctx_ = nullptr;
    return simfw::Result::success();
}

/** @brief 按 IID 返回本插件的 ISimulationControl 指针。 */
void *SimEnginePlugin::queryInterface(const char *iid) {
    if ((iid) && ((std::string(iid) == simengine::kSimulationControlIid) || (std::string(iid) == simengine::kSimulationControlIid210) || (std::string(iid) == simengine::kSimulationControlIid29) || (std::string(iid) == simengine::kSimulationControlIid28) || (std::string(iid) == simengine::kSimulationControlIid27) || (std::string(iid) == simengine::kSimulationControlIid26) || (std::string(iid) == simengine::kSimulationControlIid25))) {
        return static_cast<simengine::ISimulationControl *>(this);
    }
    return nullptr;
}

/** @brief 将内部引擎状态枚举转换为对外公开状态。 */
simengine::SimulationState SimEnginePlugin::toPublic(simengine::EngineState s) {
    return static_cast<simengine::SimulationState>(static_cast<int>(s));
}

/** @brief 初始化仿真内核并发布成功或失败状态。 */
bool SimEnginePlugin::initialize(int argc, char **argv) {
    const bool ok = engine_.initialize(argc, argv);
    publishState(ok ? simengine::StateReason::KernelReady : simengine::StateReason::KernelFailed);
    return ok;
}

/** @brief 加载模型目录并发布加载结果状态。 */
bool SimEnginePlugin::loadModels(const std::string &nedFolder) {
    const bool ok = engine_.loadModels(nedFolder);
    publishState(ok ? simengine::StateReason::ModelsLoaded : simengine::StateReason::ModelsFailed);
    return ok;
}

/** @brief 同步启动仿真，并先发布启动与心跳事件。 */
bool SimEnginePlugin::start(const std::string &networkName, double timeLimitSec) {
    publishState(simengine::StateReason::SimStart);
    publishHeartbeat(1);
    return engine_.start(networkName, timeLimitSec);
}

/** @brief 异步启动仿真，失败时额外发布失败状态。 */
bool SimEnginePlugin::startAsync(const std::string &networkName, double timeLimitSec) {
    publishState(simengine::StateReason::SimStartAsync);
    publishHeartbeat(1);
    const bool ok = engine_.startAsync(networkName, timeLimitSec);
    if (!(ok)) {
        publishState(simengine::StateReason::SimStartAsyncFail);
    }
    return ok;
}

/** @brief 暂停仿真，成功则发布 paused 状态。 */
bool SimEnginePlugin::pause(void) {
    const bool ok = engine_.pause();
    if (ok) {
        publishState(simengine::StateReason::Paused);
    }
    return ok;
}

/** @brief 恢复仿真，成功则发布 resumed 状态。 */
bool SimEnginePlugin::resume(void) {
    const bool ok = engine_.resume();
    if (ok) {
        publishState(simengine::StateReason::Resumed);
    }
    return ok;
}

/** @brief 向引擎发出停止请求并发布提示状态。 */
void SimEnginePlugin::requestStop(void) {
    engine_.requestStop();
    publishState(simengine::StateReason::StopRequested);
}

/** @brief 强制停止仿真并发布 stopped 状态。 */
void SimEnginePlugin::stop(void) {
    engine_.stop(true);
    publishState(simengine::StateReason::Stopped);
}

/** @brief 阻塞等待仿真线程变为空闲。 */
void SimEnginePlugin::waitUntilIdle(void) {
    engine_.waitUntilIdle();
}

/** @brief 重启场景并发布 restart 状态。 */
bool SimEnginePlugin::restart(const std::string &networkName, double timeLimitSec) {
    publishState(simengine::StateReason::Restart);
    return engine_.restart(networkName, timeLimitSec);
}

/** @brief 切换场景并发布 change_scenario 状态。 */
bool SimEnginePlugin::changeScenario(const std::string &networkName, double timeLimitSec) {
    publishState(simengine::StateReason::ChangeScenario);
    return engine_.changeScenario(networkName, timeLimitSec);
}

/** @brief 转发设置仿真时间上限到引擎。 */
bool SimEnginePlugin::setTimeLimit(double timeLimitSec) {
    return engine_.setTimeLimit(timeLimitSec);
}

/** @brief 转发设置实时倍率到引擎。 */
bool SimEnginePlugin::setRealtimeScale(double scale) {
    return engine_.setRealtimeScale(scale);
}

/** @brief 转发切换推进模式到引擎。 */
bool SimEnginePlugin::setClockMode(simengine::ClockMode mode) {
    const bool ok = engine_.setClockMode(mode);
    if (ok) {
        if (mode == simengine::ClockMode::Logical) {
            publishState(simengine::StateReason::ClockLogical);
        } else {
            publishState(simengine::StateReason::ClockWall);
        }
    }
    return ok;
}

/** @brief 查询当前推进模式。 */
simengine::ClockMode SimEnginePlugin::clockMode(void) const {
    return engine_.clockMode();
}

/** @brief 查询当前实时倍率。 */
double SimEnginePlugin::realtimeScale(void) const {
    return engine_.realtimeScale();
}

/** @brief 与 injectData 成对：只有消息名。 */
bool SimEnginePlugin::injectAt(const std::string &modulePath, const std::string &msgName,
                               double simTimeSec) {
    return engine_.injectAt(modulePath, msgName, simTimeSec);
}

/** @brief 与 injectAt 成对：带字段，转给引擎入队。 */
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

int SimEnginePlugin::pendingEventCount(void) const {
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

int SimEnginePlugin::isolatedHandlerFaults(void) const {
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

std::string SimEnginePlugin::lastCreatedModulePath(void) const {
    return engine_.lastCreatedModulePath();
}

/** @brief 查询并返回对外仿真状态。 */
simengine::SimulationState SimEnginePlugin::simulationState(void) const {
    if (simengine::isEnginePauseRequested()) {
        return simengine::SimulationState::Paused;
    }
    if (engine_.state() == simengine::EngineState::Paused) {
        return simengine::SimulationState::Running;
    }
    return toPublic(engine_.state());
}

/** @brief 查询引擎是否正在运行。 */
bool SimEnginePlugin::isRunning(void) const {
    return engine_.isRunning();
}

/** @brief 查询引擎是否处于暂停。 */
bool SimEnginePlugin::isPaused(void) const {
    return engine_.isPaused();
}

/** @brief 查询后台仿真线程是否仍忙。 */
bool SimEnginePlugin::isBusy(void) const {
    return engine_.isBusy();
}

/** @brief 返回当前仿真时间（秒）。 */
double SimEnginePlugin::simTimeSec(void) const {
    return engine_.simTimeSec();
}

/** @brief 返回当前网络名称。 */
std::string SimEnginePlugin::networkName(void) const {
    return engine_.networkName();
}

/** @brief 返回当前 NED 目录。 */
std::string SimEnginePlugin::nedFolder(void) const {
    return engine_.nedFolder();
}

/** @brief 返回引擎最近一次错误信息。 */
const std::string &SimEnginePlugin::lastError(void) const {
    return engine_.lastError();
}

bool SimEnginePlugin::startAsync(const std::string &networkName, double timeLimitSec,
                                 const simengine::RecordLaunch &record) {
    publishState(simengine::StateReason::SimStartAsync);
    publishHeartbeat(1);
    const bool ok = engine_.startAsync(networkName, timeLimitSec, record);
    if (!(ok)) {
        publishState(simengine::StateReason::SimStartAsyncFail);
    }
    return ok;
}

bool SimEnginePlugin::start(const std::string &networkName, double timeLimitSec,
                            const simengine::RecordLaunch &record) {
    publishState(simengine::StateReason::SimStart);
    publishHeartbeat(1);
    return engine_.start(networkName, timeLimitSec, record);
}

bool SimEnginePlugin::requestReplay(const std::string &recordFile, double scale,
                                    double fromSimTimeSec) {
    return engine_.requestReplay(recordFile, scale, fromSimTimeSec);
}

void SimEnginePlugin::stopReplay(void) { engine_.stopReplay(); }

bool SimEnginePlugin::isReplayPlaying(void) const { return engine_.isReplayPlaying(); }

std::string SimEnginePlugin::replayLastError(void) const { return engine_.replayLastError(); }

std::string SimEnginePlugin::activeRecordFile(void) const { return engine_.activeRecordFile(); }

bool SimEnginePlugin::pauseRecording(void) { return engine_.pauseRecording(); }

bool SimEnginePlugin::resumeRecording(void) { return engine_.resumeRecording(); }

bool SimEnginePlugin::isRecordingPaused(void) const { return engine_.isRecordingPaused(); }

bool SimEnginePlugin::applyReplay(const simengine::ReplayChoice &choice) {
    return engine_.applyReplay(choice);                 // 仿真已 startAsync 之后也可以调
}

bool SimEnginePlugin::startPaused(const std::string &networkName, double timeLimitSec) {
    publishState(simengine::StateReason::SimStartPaused);
    const bool ok = engine_.startPaused(networkName, timeLimitSec);
    if (ok) {
        publishState(simengine::StateReason::PausedAtZero);
    } else {
        publishState(simengine::StateReason::SimStartPausedFail);
    }
    return ok;
}

bool SimEnginePlugin::startPaused(const std::string &networkName, double timeLimitSec,
                                  const simengine::RecordLaunch &record) {
    publishState(simengine::StateReason::SimStartPaused);
    const bool ok = engine_.startPaused(networkName, timeLimitSec, record);
    if (ok) {
        publishState(simengine::StateReason::PausedAtZero);
    } else {
        publishState(simengine::StateReason::SimStartPausedFail);
    }
    return ok;
}

bool SimEnginePlugin::waitUntilModulesLoaded(int timeoutMs) {
    return engine_.waitUntilModulesLoaded(timeoutMs);
}

namespace {

/** @brief 构造并返回本插件的静态清单信息。 */
const simfw::PluginManifest *makeManifest(void) {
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
    m.dependencies = nullptr;
    m.dependencyCount = 0;
    return &m;
}

/** @brief 工厂：创建 SimEnginePlugin 实例。 */
simfw::IPlugin *createPlugin(void) {
    return new SimEnginePlugin();
}

/** @brief 工厂：销毁插件实例。 */
void destroyPlugin(simfw::IPlugin *p) {
    simfw::IPlugin *doomed = p;
    delete doomed;
    doomed = nullptr;
}

}  // namespace

}  // namespace simengine_plugin

SIMFW_DECLARE_PLUGIN(simengine_plugin::makeManifest,
                     simengine_plugin::createPlugin,
                     simengine_plugin::destroyPlugin)

extern "C" SIMFW_PLUGIN_API int simfw_plugin_keep_mapped(void) {
    return 1;
}

extern "C" SIMFW_PLUGIN_API void simfw_plugin_release_runtime(void) {
    simengine_release_runtime();
}
