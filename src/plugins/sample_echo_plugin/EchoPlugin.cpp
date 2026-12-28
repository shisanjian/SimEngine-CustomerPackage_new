/**
 * @file EchoPlugin.cpp
 * @brief 示例控制插件 — 启动仿真 + 订阅状态通知
 *
 * 消息类型覆盖：
 *   1) 订阅 simapi::StateEvent
 *   2) 订阅 simapi::HeartbeatEvent
 *   3) 发布 simapi::EchoAckEvent
 *   4) 动态模块示例：ISimulationControl::createModule / deleteModule
 *      以及 CreateModuleEvent / DeleteModuleEvent（回执 ModuleOpResultEvent）
 *   5) injectAt（只有名字）与 injectData（带字段）成对；resume 后有字符串键值和二进制整包两条例子
 *
 * onStart 的示例顺序：startPaused(EmptyNetwork) 停在仿真时间 0
 * → 按 CombatScenario.ned 动态创建 commander / striker / target
 * → waitUntilModulesLoaded → resume 才开始跑事件。
 * 调用方不必自建线程。Wall 倍率演示在 resume 之后走 ctx.threadPool()。
 */

#include "EchoPlugin.h"

#include "simapi/SteerBlob.h"
#include "simdb/Crud.h"              // 宿主已经建好连接池，插件按结构体字段查询
#include "simrecord/IRecordQuery.h"  // 仿真结束后向记录插件查询，只打日志

#include <atomic>
#include <chrono>
#include <cstring>
#include <exception>
#include <map>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace sample {
namespace {

/** 判断给定路径在当前平台是否存在。 */
bool pathExists(const std::string &path) {
#if defined(_WIN32)
    const DWORD attrs = GetFileAttributesA(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES;
#else
    return access(path.c_str(), F_OK) == 0;
#endif
}

/** 在请求路径与产物根 config/ned 等常见位置间解析可用 NED 目录。 */
std::string resolveNedFolder(const std::string &requested, const std::string &hostDir) {
    std::string req = requested;
    if ((req.empty()) || (req == "models") || (req == "bin/models")) {
        req = "config/ned";
    }
    const std::string fromHost = hostDir + "/" + req;
    if (pathExists(fromHost)) {
        return fromHost;
    }
    if (pathExists(requested)) {
        return requested;
    }
    const std::string siblingNed = hostDir + "/config/ned";
    if (pathExists(siblingNed)) {
        return siblingNed;
    }
    const std::string inBin = hostDir + "/bin/models";
    if (pathExists(inBin)) {
        return inBin;
    }
    const std::string besideHost = hostDir + "/models";
    if (pathExists(besideHost)) {
        return besideHost;
    }
    return requested;
}

struct CurrentUser {
    std::string name;
};

/**
 * 插件使用数据库的例子。连接池由 SimHost 在装载插件之前建好。
 * 字段登记在结构体上，这里不写 SQL。查询失败不阻止插件装载。
 */
void logDatabaseUsage(simfw::IPluginContext &ctx, const char *pluginId) {
    simdb::Database &db = simdb::Database::instance();
    if (!(db.isAvailable())) {
        ctx.logInfo(std::string(pluginId) + " 数据库未就绪，跳过示例: " + db.lastError());
        return;
    }
    simdb::Table<CurrentUser> login = simdb::table<CurrentUser>("DUAL");
    login.column("USER", &CurrentUser::name);
    const simdb::Rows<CurrentUser> found = simdb::selectRows(db, login);
    if ((!(found.ok())) || (found.records.empty())) {
        ctx.logInfo(std::string(pluginId) + " 数据库示例查询失败: " + found.error);
        return;
    }
    ctx.logInfo(std::string(pluginId) + " 按结构体读到当前用户=" + found.records[0].name);
}

/** 判断状态文案是否表示仿真已结束或异步启动失败。 */
bool isTerminalStateMessage(simengine::StateReason reason) {
    return (reason == simengine::StateReason::SimEndOk) || 
           (reason == simengine::StateReason::SimEndFail) || 
           reason == simengine::StateReason::SimStartAsyncFail;
}

/**
 * 向 sample.record 查询这场仿真过程记录，结果写日志。
 * 查到的是 ManeuverFact 等发布结构体。本插件不写记录文件。
 */
void logRecordQuery(simfw::IPluginContext *ctx) {
    if (!(ctx)) {
        return;
    }
    simfw::IPlugin *plugin = ctx->findPlugin("sample.record");
    if (!(plugin)) {
        ctx->logInfo("未装载 sample.record，跳过记录查询");
        return;
    }
    void *raw = plugin->queryInterface(simrecord::kRecordQueryIid);
    simrecord::IRecordQuery *query = static_cast<simrecord::IRecordQuery *>(raw);
    if (!(query)) {
        ctx->logInfo("sample.record 没有查询接口");
        return;
    }
    // tEndSec < 0：不设上限，取出过滤后留下的全部事实。
    const std::vector<simrecord::ManeuverFact> moves = query->maneuvers(0.0, -1.0);
    const std::vector<simrecord::DetectionFact> seen = query->detections(0.0, -1.0);
    const std::vector<simrecord::LaunchFact> fired = query->launches(0.0, -1.0);
    const std::vector<simrecord::HitFact> hits = query->hits(0.0, -1.0);
    ctx->logInfo("Echo 查询记录 机动=" + std::to_string(moves.size()) +
                 " 探测=" + std::to_string(seen.size()) +
                 " 发射=" + std::to_string(fired.size()) +
                 " 命中=" + std::to_string(hits.size()) +
                 " 文件=" + query->recordFile());
}

/** 从 argv 解析 --clock=；未写该开关则不改 inOut。 */
bool parseClockModeArg(int argc, char **argv, simengine::ClockMode *inOut) {
    if ((!(argv)) || (!(inOut))) {
        return false;
    }
    bool found = false;
    for (int i = 1; i < argc; ++i) {
        if ((!(argv[i])) || (std::strncmp(argv[i], "--clock=", 8) != 0)) {
            continue;
        }
        const char *v = argv[i] + 8;
        if ((std::strcmp(v, "logical") == 0) || (std::strcmp(v, "0") == 0)) {
            *inOut = simengine::ClockMode::Logical;
            found = true;
        } else if ((std::strcmp(v, "wall") == 0) || (std::strcmp(v, "1") == 0)) {
            *inOut = simengine::ClockMode::Wall;
            found = true;
        } else {
            /* 其余情况保持原处理 */
        }
    }
    return found;
}

}  // namespace

/** 构造插件并初始化上下文与引擎指针。 */
EchoPlugin::EchoPlugin(void)
    : ctx_(nullptr),
      state_(simfw::PluginState::Discovered),
      engine_(nullptr),
      subState_(),
      subHeartbeat_(),
      scaleDemoStop_(false),
      subModuleOp_(),
      dynDemoStep_(0) {}

/** 虚析构：停掉倍率演示任务。 */
EchoPlugin::~EchoPlugin(void) {
    stopWallScaleDemo();
}

/** 装载时保存宿主上下文并将状态标为 Loaded。 */
simfw::Result EchoPlugin::onLoad(simfw::IPluginContext &ctx) {
    ctx_ = &ctx;
    healthBeat_.bind(ctx, this->id());
    state_ = simfw::PluginState::Loaded;
    ctx_->logInfo("SampleEchoPlugin 已装载（eventpp 总线示例）");
    logDatabaseUsage(*ctx_, "sample.echo");
    return simfw::Result::success();
}

/** 处理引擎状态：记日志、发回执；不驱动宿主退出。 */
void EchoPlugin::onEngineState(const simapi::StateEvent &ev) {
    if (ctx_) {
        ctx_->logInfo(std::string("EchoPlugin 收到 StateEvent: state=") +
                      simapi::simulationStateName(ev.state) + " msg=" +
                      simapi::stateReasonName(ev.message));
        // 发布回执：填充嵌套结构与常用容器示例
        simapi::EchoAckEvent ack;
        ack.ok = true;
        ack.code = 0;
        ack.seq = static_cast<int64_t>(ev.state);
        ack.score = 1.0F;
        ack.timestamp = 0.0;
        ack.severity = simapi::EchoSeverity::Info;
        ack.text = "ack-from-sample.echo";
        ack.primary = simapi::EchoTarget(
            1001, "primary-tgt", simapi::EchoVec3(1.0, 2.0, 3.0), true);
        ack.tags.push_back(1);
        ack.tags.push_back(2);
        ack.tags.push_back(3);
        ack.targets.push_back(ack.primary);
        ack.targets.push_back(simapi::EchoTarget(
            1002, "secondary-tgt", simapi::EchoVec3(4.0, 5.0, 6.0), false));
        ack.metrics["latency_ms"] = 1.5;
        ack.metrics["throughput"] = 42.0;
        ack.origin[0] = 10.0;
        ack.origin[1] = 20.0;
        ack.origin[2] = 30.0;
        ctx_->eventBus().publish(ack);
    }

    if ((isTerminalStateMessage(ev.message)) && (ctx_)) {
        ctx_->logInfo(
            std::string("EchoPlugin 观测到仿真终态（宿主继续运行，可再次 start/restart）: ") +
            simapi::stateReasonName(ev.message));
        logRecordQuery(ctx_);                              // 只打日志，不把插件数据写入记录
    }
}

/** 初始化时订阅 StateEvent 与 HeartbeatEvent。 */
simfw::Result EchoPlugin::onInit(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState, "no context");
    }

    // ---- 订阅全部引擎消息类型 ----
    subState_ = ctx_->eventBus().subscribe<simapi::StateEvent>(
        [this](const simapi::StateEvent &ev) { onEngineState(ev); });

    subHeartbeat_ = ctx_->eventBus().subscribe<simapi::HeartbeatEvent>(
        [this](const simapi::HeartbeatEvent &hb) {
            if (ctx_) {
                ctx_->logInfo("EchoPlugin 心跳 tick=" + std::to_string(hb.tick) +
                              " t=" + std::to_string(hb.simTimeSec));
            }
        });

    // 总线增删模块的回执（主题 simengine/module_op_result）
    subModuleOp_ = ctx_->eventBus().subscribe<simapi::ModuleOpResultEvent>(
        [this](const simapi::ModuleOpResultEvent &ev) { onModuleOpResult(ev); });

    healthBeat_.attachToTick(*ctx_);
    healthBeat_.setState(simfw::PluginState::Initialized);
    state_ = simfw::PluginState::Initialized;
    ctx_->logInfo("SampleEchoPlugin 已订阅 StateEvent + HeartbeatEvent + ModuleOpResultEvent");
    return simfw::Result::success();
}

/** 根据宿主命令行参数解析场景路径、网络名、时间上限与时钟模式。 */
void EchoPlugin::resolveScenario(std::string *nedFolder, std::string *networkName,
                                 double *timeLimitSec) const {
    *nedFolder = "config/ned";
    // 先搭空网络。CombatScenario.ned 里的三架飞机由 loadModelsThenRun 动态创建。
    *networkName = "simengine.scenarios.EmptyNetwork";
    *timeLimitSec = 0.0;

    const int argc = ctx_->hostArgc();
    char **argv = ctx_->hostArgv();
    int positional = 0;
    for (int i = 1; i < argc; ++i) {
        if ((!(argv)) || (!(argv[i])) || (argv[i][0] == '\0')) {
            continue;
        }
        if ((argv[i][0] == '-') && (argv[i][1] == '-')) {
            continue;
        }
        ++positional;
        if (positional == 1) {
            *nedFolder = argv[i];
        } else if (positional == 2) {
            *networkName = argv[i];
        } else if (positional == 3) {
            *timeLimitSec = std::stod(argv[i]);
        } else {
            /* 其余情况保持原处理 */
        }
    }

    *nedFolder = resolveNedFolder(*nedFolder, ctx_->hostDirectory());
}

/** 通过 findPlugin + queryInterface 取得仿真控制接口。 */
simengine::ISimulationControl *EchoPlugin::acquireEngine(void) const {
    simfw::IPlugin *enginePlugin = ctx_->findPlugin("simengine.core");
    if (!(enginePlugin)) {
        return nullptr;
    }
    return static_cast<simengine::ISimulationControl *>(
        enginePlugin->queryInterface(simengine::kSimulationControlIid));
}

/**
 * 异步拉起一场仿真，但先停在时间 0（不等待结束；宿主常驻）：
 * 1) 取得 ISimulationControl
 * 2) 解析场景参数并 initialize / loadModels（这里的 loadModels 是装 NED 文件，不是创建模块）
 * 3) startPaused：网络已搭好，仿真时间是 0，事件循环空转
 * 4) loadModelsThenRun：createModule 入队，等全部建完，再 resume
 */
simfw::Result EchoPlugin::runSimulation(void) {
    try {
    // ---- 1. 拿到仿真控制接口（依赖 config/plugins.json 已加载 simengine.core）----
    engine_ = acquireEngine();
    if (!(engine_)) {
        return simfw::Result::error(
            simfw::Status::NotFound,
            "找不到 simengine.core 或未导出 ISimulationControl（请检查 config/plugins.json）");
    }

    // ---- 2. 从宿主命令行 / 默认值解析：NED 目录、网络名、仿真时间上限 ----
    std::string nedFolder;
    std::string networkName;
    double timeLimit = 0.0; // 0 表示不按时间截断（由场景自身结束条件决定）
    resolveScenario(&nedFolder, &networkName, &timeLimit);
    // 示例固定先启动空网络。命令行里的场景名不在这里实例化。
    // CombatScenario.ned 只提供三架飞机的参数，由后面的 createModule 创建。
    networkName = "simengine.scenarios.EmptyNetwork";

    ctx_->logInfo("======== SampleEchoPlugin 启动仿真（异步，不阻塞宿主） ========");
    ctx_->logInfo("  NED 目录 : " + nedFolder);
    ctx_->logInfo("  网络名称 : " + networkName);
    ctx_->logInfo("  时间上限 : " + std::to_string(timeLimit) + " s （0=持续）");

    // 时间推进模式（二选一：打开一行、注释另一行）
    // simengine::ClockMode clockMode = simengine::ClockMode::Logical;   // 1. 逻辑时间：按各模型离散事件尽快推进
    simengine::ClockMode clockMode = simengine::ClockMode::Wall;      // 2. 实时墙钟：cRealTimeScheduler，可 setRealtimeScale 加速
    parseClockModeArg(ctx_->hostArgc(), ctx_->hostArgv(), &clockMode);
    ctx_->logInfo(std::string("  时钟模式 : ") + simengine::clockModeName(clockMode));

    // ---- 3. 把宿主 argv 交给引擎 initialize ----
    const int argc = ctx_->hostArgc() > 0 ? ctx_->hostArgc() : 1;
    char fallbackArgv0[] = "SimHost";
    char *fallbackArgv0Ptr = fallbackArgv0;
    char **argv = ctx_->hostArgv() ? ctx_->hostArgv() : &fallbackArgv0Ptr;

    if (!(engine_->initialize(argc, argv))) {
        const std::string err = engine_->lastError();
        engine_ = nullptr;
        return simfw::Result::error(simfw::Status::Failed, "initialize 失败: " + err);
    }
    if (!(engine_->loadModels(nedFolder))) {
        const std::string err = engine_->lastError();
        engine_->stop();
        engine_ = nullptr;
        return simfw::Result::error(simfw::Status::Failed, "loadModels 失败: " + err);
    }
    if (!(engine_->setClockMode(clockMode))) {
        const std::string err = engine_->lastError();
        engine_->stop();
        engine_ = nullptr;
        return simfw::Result::error(simfw::Status::Failed, "setClockMode 失败: " + err);
    }
    if (clockMode == simengine::ClockMode::Wall) {
        if (!(engine_->setRealtimeScale(2.0))) {
            const std::string err = engine_->lastError();
            engine_->stop();
            engine_ = nullptr;
            return simfw::Result::error(simfw::Status::Failed, "setRealtimeScale(2) 失败: " + err);
        }
        ctx_->logInfo("  实时倍率 : 2 （启动 2 倍速；随后示例：直接 setRealtimeScale 与总线 ClockModeEvent）");
    }

    // ---- 4. 启动后立刻暂停。返回时仿真时间是 0，还没有执行任何事件 ----
    if (!(engine_->startPaused(networkName, timeLimit))) {
        const std::string err = engine_->lastError();
        ctx_->eventBus().publish(
            simapi::StateEvent(simengine::SimulationState::Error,
                               simengine::StateReason::SimStartPausedFail));
        engine_->stop();
        engine_ = nullptr;
        return simfw::Result::error(simfw::Status::Failed, "startPaused 失败: " + err);
    }
    ctx_->logInfo("已停在仿真时间 " + std::to_string(engine_->simTimeSec()) +
                  " 秒，isPaused=" + std::string(engine_->isPaused() ? "1" : "0"));

    // ---- 5. 在时间 0 动态加载模型，全部完成后再让事件循环跑起来 ----
    simfw::Result loaded = loadModelsThenRun();
    if (!(loaded.ok())) {
        engine_->stop();
        engine_ = nullptr;
        return loaded;
    }

    ctx_->logInfo("已 resume；EchoPlugin 继续接收 StateEvent，宿主保持运行");
    return simfw::Result::success();
    } catch (const std::exception &ex) {
        engine_ = nullptr;
        return simfw::Result::error(simfw::Status::Failed,
                                   std::string("启动仿真异常: ") + ex.what());
    }
}

/**
 * 空网络已经停在时间 0。按 config/scenarios/CombatScenario.ned 创建同样的三架飞机，再启动仿真。
 *
 * 和静态场景的对应关系：
 *   commander : CombatAircraft  → RED-CMD
 *   striker   : CombatAircraft  → RED-STK
 *   target    : CombatAircraft  → BLUE-TGT
 * 导弹仍不在这里创建，发射时由火控在网络根下动态生成 MissilePlatform。
 *
 * 顺序：三架都入队 → waitUntilModulesLoaded 等到仿真线程建完 → 核对路径 → resume。
 */
simfw::Result EchoPlugin::loadModelsThenRun(void) {
    if ((!(engine_)) || (!(ctx_))) {
        return simfw::Result::error(simfw::Status::BadState, "没有仿真控制接口");
    }
    if ((!(engine_->isPaused())) || (engine_->simTimeSec() > 1e-9)) {
        return simfw::Result::error(simfw::Status::BadState, "加载前仿真必须停在时间 0");
    }

    ctx_->logInfo("======== 空网络时间 0：按 CombatScenario 动态加载三架飞机 ========");

    // 类型用全名。parentPath 空 = 挂到空网络根上。实例名与 CombatScenario.ned 的 submodules 相同。
    const char *nedType = "simengine.platform.CombatAircraft";

    // ---- 红方指挥机，对应 commander ----
    std::map<std::string, std::string> commander;
    commander["platformId"] = "RED-CMD";
    commander["side"] = "red";
    commander["commandSuperior"] = "";       // 指挥链顶端
    commander["latitude"] = "39.90";
    commander["longitude"] = "116.40";
    commander["altitudeM"] = "9000";
    commander["headingDeg"] = "90";          // 向东
    commander["speedMps"] = "180";
    commander["moveInterval"] = "1s";
    commander["commRangeKm"] = "200";
    commander["radarRangeKm"] = "120";
    commander["magazine"] = "0";             // 自己不带弹
    commander["issueOrderTime"] = "3s";      // t=3 下令
    commander["orderSubordinate"] = "RED-STK";
    commander["orderTarget"] = "BLUE-TGT";
    if (!(engine_->createModule("", nedType, "commander", commander))) {
        return simfw::Result::error(simfw::Status::Failed,
                                   "指挥机入队失败: " + engine_->lastError());
    }

    // ---- 红方攻击机，对应 striker ----
    std::map<std::string, std::string> striker;
    striker["platformId"] = "RED-STK";
    striker["side"] = "red";
    striker["commandSuperior"] = "RED-CMD";
    striker["latitude"] = "39.92";
    striker["longitude"] = "116.42";
    striker["altitudeM"] = "8000";
    striker["headingDeg"] = "45";
    striker["speedMps"] = "250";
    striker["moveInterval"] = "1s";
    striker["commRangeKm"] = "150";
    striker["radarRangeKm"] = "80";
    striker["magazine"] = "1";
    striker["missileIdPrefix"] = "MSL-STK-";
    striker["missileSpeedMps"] = "800";
    striker["autoLaunchTime"] = "-1s";       // 不自动打，等交战命令
    striker["launchDelay"] = "2s";           // 接到命令后再等 2 秒，t=5 发射
    striker["issueOrderTime"] = "-1s";       // 自己不向下级下令
    if (!(engine_->createModule("", nedType, "striker", striker))) {
        return simfw::Result::error(simfw::Status::Failed,
                                   "攻击机入队失败: " + engine_->lastError());
    }

    // ---- 蓝方目标机，对应 target ----
    std::map<std::string, std::string> target;
    target["platformId"] = "BLUE-TGT";
    target["side"] = "blue";
    target["commandSuperior"] = "";
    target["latitude"] = "40.05";
    target["longitude"] = "116.55";
    target["altitudeM"] = "7000";
    target["headingDeg"] = "270";            // 向西，与红方相向
    target["speedMps"] = "200";
    target["moveInterval"] = "1s";
    target["commRangeKm"] = "150";
    target["radarRangeKm"] = "60";
    target["magazine"] = "0";
    target["issueOrderTime"] = "-1s";
    if (!(engine_->createModule("", nedType, "target", target))) {
        return simfw::Result::error(simfw::Status::Failed,
                                   "目标机入队失败: " + engine_->lastError());
    }

    // 暂停期间仿真时间保持 0。三架都在仿真线程里 buildInside + initialize 之后才返回。
    if (!(engine_->waitUntilModulesLoaded(10000))) {
        return simfw::Result::error(simfw::Status::Failed,
                                   "等待作战飞机加载失败: " + engine_->lastError());
    }

    const char *instances[3] = {"commander", "striker", "target"};
    for (int i = 0; i < 3; ++i) {
        const std::string path = std::string("EmptyNetwork.") + instances[i];
        if (!(engine_->moduleExists(path))) {
            return simfw::Result::error(simfw::Status::Failed,
                                       "网络上找不到 " + path + " ：" + engine_->lastError());
        }
        ctx_->logInfo("已加载 " + path);
    }
    ctx_->logInfo("三架飞机已与 CombatScenario 一致，仿真时间=" +
                  std::to_string(engine_->simTimeSec()));

    if (!(engine_->resume())) {
        return simfw::Result::error(simfw::Status::Failed, "resume 失败: " + engine_->lastError());
    }
    ctx_->logInfo("resume 完成，仿真从时间 0 开始运行");

    // ---- 外部插件向模型传数据（injectData，与 injectAt 成对）----
    // injectAt 只有消息名，模型看不见角度。要改航向/速度必须走 injectData。
    // 路径写平台外壳即可，引擎会投到 EmptyNetwork.commander.core。
    // 模型侧：PlatformCore::applyPluginData 用 fieldAsDouble("headingDegDelta") 解析。
    {
        std::map<std::string, std::string> fields;
        fields["headingDegDelta"] = "30";  // 相对当前航向再转 30°；绝对航向用 headingDeg
        fields["speedMps"] = "180";        // 数字也写成字符串
        if (!(engine_->injectData("EmptyNetwork.commander", "pluginSteer", fields,
                                 engine_->simTimeSec()))) {
            ctx_->logError(std::string("injectData 失败: ") + engine_->lastError());
        } else {
            ctx_->logInfo("injectData 示例：commander headingDegDelta=30 speedMps=180");
        }
        // 等价写法（总线，simengine.core 会转调 injectData）：
        // simapi::InjectDataEvent ev;
        // ev.modulePath = "EmptyNetwork.commander";
        // ev.msgName = "pluginSteer";
        // ev.fields["headingDegDelta"] = "30";
        // ev.simTimeSec = engine_->simTimeSec();
        // ctx_->eventBus().publish(ev);
    }

    {
        simapi::SteerBlob cmd;
        cmd.headingDegDelta = 15.0;
        cmd.speedMps = 200.0;
        cmd.samples[0] = 1.0;
        cmd.samples[1] = 2.0;
        cmd.samples[2] = 0.0;
        cmd.samples[3] = 0.0;
        cmd.sampleCount = 2;
        if (!(engine_->injectData("EmptyNetwork.commander", "pluginSteerBlob",
                                 simapi::kSteerBlobTypeId, &cmd, sizeof(cmd),
                                 engine_->simTimeSec()))) {
            ctx_->logError(std::string("injectData 二进制失败: ") + engine_->lastError());
        } else {
            ctx_->logInfo("injectData 二进制已入队 typeId=" +
                          std::to_string(simapi::kSteerBlobTypeId) +
                          " bytes=" + std::to_string(sizeof(cmd)));
        }

        simapi::InjectDataEvent blobEv;
        blobEv.modulePath = "EmptyNetwork.commander";
        blobEv.msgName = "pluginSteerBlob";
        blobEv.setPayload(simapi::kSteerBlobTypeId, &cmd, sizeof(cmd));
        blobEv.simTimeSec = engine_->simTimeSec();
        ctx_->eventBus().publish(blobEv);
        ctx_->logInfo("InjectDataEvent 二进制已发布 typeId=" +
                      std::to_string(blobEv.typeId) +
                      " bytes=" + std::to_string(blobEv.bytes.size()));
    }
    if (engine_->clockMode() == simengine::ClockMode::Wall) {
        startWallScaleDemo();
    }
    return simfw::Result::success();
}

bool EchoPlugin::pathEndsWith(const std::string &path, const char *name) const {
    if ((!(name)) || (name[0] == '\0')) {
        return false;
    }
    if (path == name) {
        return true;
    }
    const std::string suffix = std::string(".") + name;
    return (path.size() >= suffix.size()) && 
           path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
}

void EchoPlugin::onModuleOpResult(const simapi::ModuleOpResultEvent &ev) {
    if (ctx_) {
        ctx_->logInfo(std::string("示例[回执 ModuleOpResultEvent] op=") +
                      (ev.op == simapi::ModuleOp::Delete ? "delete" : "create") +
                      " ok=" + (ev.ok ? "1" : "0") + " path=" + ev.modulePath +
                      " detail=" + ev.detail);
    }
    const int step = dynDemoStep_.load();
    if ((step <= 0) || (!(ctx_))) {
        return;
    }

    if ((step == 1) && (ev.op == simapi::ModuleOp::Create)) {
        if ((!(ev.modulePath.empty())) && (!(pathEndsWith(ev.modulePath, "echoDynA")))) {
            return;
        }
        if ((ev.ok) && (engine_) && (!(ev.modulePath.empty()))) {
            const std::vector<simengine::ModuleInfo> listed = engine_->listModules("", true);
            ctx_->logInfo("示例[接口 listModules] 子树模块数=" + std::to_string(listed.size()));
            dynDemoStep_.store(2);
            engine_->deleteModule(ev.modulePath);
            ctx_->logInfo("示例[接口 deleteModule] 入队 path=" + ev.modulePath);
        } else {
            publishBusCreateB();
        }
        return;
    }
    if ((step == 2) && (ev.op == simapi::ModuleOp::Delete)) {
        if ((!(ev.modulePath.empty())) && (!(pathEndsWith(ev.modulePath, "echoDynA")))) {
            return;
        }
        publishBusCreateB();
        return;
    }
    if ((step == 3) && (ev.op == simapi::ModuleOp::Create)) {
        if ((!(ev.modulePath.empty())) && (!(pathEndsWith(ev.modulePath, "echoDynB")))) {
            return;
        }
        if ((ev.ok) && (!(ev.modulePath.empty()))) {
            dynDemoStep_.store(4);
            ctx_->eventBus().publish(simapi::DeleteModuleEvent(ev.modulePath));
            ctx_->logInfo("示例[总线 DeleteModuleEvent] 已 publish path=" + ev.modulePath);
        } else {
            dynDemoStep_.store(0);
            ctx_->logInfo("动态模块示例结束（未 pause、未自建线程）");
        }
        return;
    }
    if ((step == 4) && (ev.op == simapi::ModuleOp::Delete)) {
        if ((!(ev.modulePath.empty())) && (!(pathEndsWith(ev.modulePath, "echoDynB")))) {
            return;
        }
        dynDemoStep_.store(0);
        ctx_->logInfo("动态模块示例结束（未 pause、未自建线程）");
    }
}

void EchoPlugin::publishBusCreateB(void) {
    dynDemoStep_.store(3);
    if (!(ctx_)) {
        return;
    }
    simapi::CreateModuleEvent createEv;
    createEv.parentPath = "";
    createEv.nedType = "DynDemoSimple";
    createEv.instanceName = "echoDynB";
    createEv.params["tag"] = "from-bus";
    ctx_->eventBus().publish(createEv);
    ctx_->logInfo("示例[总线 CreateModuleEvent] 已 publish echoDynB");
}

/**
 * @brief 【示例】运行中动态增删 NED simple：只调接口，用回执回调串下一步。
 *
 * 不必 pause、不必自建线程。createModule / publish 立刻返回；仿真线程下一轮
 * takeNextEvent 前 flush。Wall 模式下 idle() 会打断 usleep。
 *
 * [A] ISimulationControl::createModule / deleteModule
 * [B] 总线 CreateModuleEvent / DeleteModuleEvent，回执 ModuleOpResultEvent
 */
void EchoPlugin::startDynModuleDemo(void) {
    dynDemoStep_.store(0);
    if ((!(engine_)) || (!(ctx_))) {
        return;
    }
    ctx_->logInfo("======== 动态模块示例：只调接口入队；回执回调串后续步骤 ========");

    dynDemoStep_.store(1);
    std::map<std::string, std::string> params;
    params["tag"] = "from-interface";
    const bool queued =
        engine_->createModule("", "simengine.samples.DynDemoSimple", "echoDynA", params);
    ctx_->logInfo(std::string("示例[接口 createModule] 入队=") + (queued ? "1" : "0"));
}

/** Wall 示例：按仿真时刻切倍率。偶数步直接调接口，奇数步发总线消息。任务跑在宿主线程池。 */
void EchoPlugin::startWallScaleDemo(void) {
    stopWallScaleDemo();
    scaleDemoStop_.store(false);
    if (!(ctx_)) {
        return;
    }
    try {
        scaleDemoFut_ = ctx_->threadPool().submit([this](void) {
            // 两种写法交错：direct = ISimulationControl::setRealtimeScale
            //               bus    = publish ClockModeEvent，simengine.core 订阅后同样调 setRealtimeScale
            const double atSim[4] = {4.0, 8.0, 12.0, 16.0};
            const double scales[4] = {4.0, 8.0, 16.0, 1.0};
            const bool useBus[4] = {false, true, false, true};
            const int n = 4;
            int i = 0;
            while ((!(scaleDemoStop_.load())) && (i < n)) {
                simengine::ISimulationControl *eng = engine_;
                if (!(eng)) {
                    break;
                }
                if ((eng->isBusy()) && (eng->simTimeSec() + 1e-9 >= atSim[i])) {
                    const double s = scales[i];
                    if (useBus[i]) {
                        if (ctx_) {
                            ctx_->logInfo("示例[总线 ClockModeEvent]：仿真 t≈" +
                                          std::to_string(atSim[i]) + " s 切换 x" +
                                          std::to_string(static_cast<int>(s)));
                            ctx_->eventBus().publish(
                                simapi::ClockModeEvent(simengine::ClockMode::Wall, s));
                        }
                    } else {
                        if (ctx_) {
                            ctx_->logInfo("示例[直接 setRealtimeScale]：仿真 t≈" +
                                          std::to_string(atSim[i]) + " s 切换 x" +
                                          std::to_string(static_cast<int>(s)));
                        }
                        eng->setRealtimeScale(s);
                    }
                    ++i;
                    continue;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        });
    } catch (const std::exception &ex) {
        ctx_->logError(std::string("倍率演示提交线程池失败: ") + ex.what());
    }
}

void EchoPlugin::stopWallScaleDemo(void) {
    scaleDemoStop_.store(true);
    if (scaleDemoFut_.valid()) {
        scaleDemoFut_.wait();
        scaleDemoFut_ = std::future<void>();
    }
}

/** 插件启动：标记 Running，异步拉起仿真后立即返回。 */
simfw::Result EchoPlugin::onStart(void) {
    healthBeat_.setState(simfw::PluginState::Running);
    state_ = simfw::PluginState::Running;
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState, "no context");
    }
    ctx_->logInfo("SampleEchoPlugin onStart：启动仿真并订阅状态（宿主常驻）");
    simfw::Result r = runSimulation();
    if (!(r.ok())) {
        ctx_->logError(r.message);
        return r;
    }
    return simfw::Result::success();
}

/** 宿主卸载本插件时停引擎；正常仿真结束不必走这里。 */
simfw::Result EchoPlugin::onStop(void) {
    dynDemoStep_.store(0);
    stopWallScaleDemo();
    if (engine_) {
        engine_->requestStop();
        engine_->waitUntilIdle();
        engine_->stop();
        engine_ = nullptr;
    }
    healthBeat_.beat(simfw::PluginState::Stopped);
    state_ = simfw::PluginState::Stopped;
    return simfw::Result::success();
}

/** 卸载时取消 State / Heartbeat 订阅并清空上下文。 */
simfw::Result EchoPlugin::onUnload(void) {
    if (ctx_) {
        if (subState_.id != 0) {
            ctx_->eventBus().unsubscribe(simapi::StateEvent::topic(), subState_);
            subState_ = simfw::EventBus::Handle();
        }
        if (subHeartbeat_.id != 0) {
            ctx_->eventBus().unsubscribe(simapi::HeartbeatEvent::topic(), subHeartbeat_);
            subHeartbeat_ = simfw::EventBus::Handle();
        }
        if (subModuleOp_.id != 0) {
            ctx_->eventBus().unsubscribe(simapi::ModuleOpResultEvent::topic(), subModuleOp_);
            subModuleOp_ = simfw::EventBus::Handle();
        }
    }
    healthBeat_.detachFromTick();
    ctx_ = nullptr;
    return simfw::Result::success();
}

namespace {

/** 本插件声明的依赖列表（需要 simengine.core）。 */
const simfw::PluginDependency kDeps[1] = {
    {"simengine.core", "0.1.0", false}
};

/** 构造并返回本插件的静态清单信息。 */
const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest m;
    m.id = "sample.echo";
    m.name = "示例回声 / 场景控制插件";
    m.version = "0.1.0";
    m.description = "eventpp 订阅引擎事件并驱动仿真场景";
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
    m.dependencies = kDeps;
    m.dependencyCount = 1;
    return &m;
}

/** 工厂：创建 EchoPlugin 实例。 */
simfw::IPlugin *createPlugin(void) {
    return new EchoPlugin();
}

/** 工厂：销毁插件实例。 */
void destroyPlugin(simfw::IPlugin *p) {
    simfw::IPlugin *doomed = p;
    delete doomed;
    doomed = nullptr;
}

}  // namespace

}  // namespace sample

SIMFW_DECLARE_PLUGIN(sample::makeManifest, sample::createPlugin, sample::destroyPlugin)
