/**
 * @file RecordPlugin.cpp
 * @brief 外部模块过滤并记录仿真过程数据。插件本身只写日志。
 *
 * 数据从哪来：
 *   模型算出一拍位置、一次探测、一次发射成功、一次命中后，调用 publishFact。
 *   事件落到宿主 EventBus，主题分别是 Facts.h 里的四个 topic()。
 *
 * 本插件做什么：
 *   1. onInit 订阅这四种事实。
 *   2. 主题没在记录名单里打开的，直接丢掉。
 *   3. accept* 再滤掉不完整的条目。丢掉的只打日志，不进记录。
 *   4. 留下的调用 Recorder::note* 写入 .srec，同时留在内存里供查询。
 *   5. 其它插件通过 queryInterface(kRecordQueryIid) 按仿真时刻取出同一套结构体。
 *
 * 不订阅、不记录：EchoAck、心跳、插件私有数据。看到 StateEvent 只用来封文件和打日志。
 */

#include "RecordPlugin.h"

#include "simdb/Crud.h"
#include "simrecord/RecordQuery.h"
#include "simrecord/Recorder.h"

namespace sample {
namespace {

/** @brief 仿真时刻是否落在闭区间内。tEndSec < 0 表示没有上限。 */
bool inTimeRange(double simTimeSec, double tBeginSec, double tEndSec) {
    if (simTimeSec < tBeginSec) {
        return false;
    }
    if ((tEndSec >= 0.0) && (simTimeSec > tEndSec)) {
        return false;
    }
    return true;
}

/**
 * @brief 机动要不要留下。
 * 平台 ID 为空无法对上轨迹；已经摧毁的拍不再记，避免炸毁后的空位置进文件。
 * 返回 false 时 reason 写成日志里能看懂的原因。
 */
bool acceptManeuver(const simrecord::ManeuverFact &fact, const char **reason) {
    if (fact.platformId.empty()) {
        *reason = "平台 ID 为空";
        return false;
    }
    if (fact.alive == 0) {
        *reason = "平台已摧毁";
        return false;
    }
    return true;
}

/** @brief 探测要不要留下。雷达或目标对不上就不记。 */
bool acceptDetection(const simrecord::DetectionFact &fact, const char **reason) {
    if ((fact.radarPlatformId.empty()) || (fact.targetId.empty())) {
        *reason = "雷达或目标 ID 为空";
        return false;
    }
    return true;
}

/** @brief 只记录发射成功。导弹 ID 为空说明这条事实不完整。 */
bool acceptLaunch(const simrecord::LaunchFact &fact, const char **reason) {
    if (fact.missileId.empty()) {
        *reason = "导弹 ID 为空";
        return false;
    }
    return true;
}

/** @brief 命中必须能对上导弹和目标。 */
bool acceptHit(const simrecord::HitFact &fact, const char **reason) {
    if ((fact.missileId.empty()) || (fact.targetId.empty())) {
        *reason = "导弹或目标 ID 为空";
        return false;
    }
    return true;
}

struct CurrentUser {
    std::string name;
};

/**
 * @brief 记录插件使用数据库的例子。池子是宿主建的，本插件不调用 initialize 或 shutdown。
 * 字段登记在结构体上，这里不写 SQL。查询失败不阻止记录文件继续工作。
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

template <typename T>
std::vector<T> copyInRange(const std::vector<T> &src, double tBeginSec, double tEndSec) {
    std::vector<T> out;
    for (std::size_t i = 0; i < src.size(); ++i) {
        if (inTimeRange(src[i].simTimeSec, tBeginSec, tEndSec)) {
            out.push_back(src[i]);
        }
    }
    return out;
}

}  // namespace

RecordPlugin::RecordPlugin(void)
    : ctx_(nullptr),
      state_(simfw::PluginState::Discovered),
      ownsFile_(false),
      recordFile_(),
      subManeuver_(),
      subDetection_(),
      subLaunch_(),
      subHit_(),
      subState_() {}

RecordPlugin::~RecordPlugin(void) {
    seal();
}

simfw::Result RecordPlugin::onLoad(simfw::IPluginContext &ctx) {
    ctx_ = &ctx;
    healthBeat_.bind(ctx, this->id());
    state_ = simfw::PluginState::Loaded;
    ctx_->logInfo("SampleRecordPlugin 已装载。模型事实经总线进来，本插件过滤后写入记录");
    const std::string recordConfig = ctx_->hostDirectory() + "/config/record.json";
    if (!(simrecord::Recorder::instance().loadTopicConfig(recordConfig))) {
        ctx_->logInfo("记录主题配置未加载，默认不记录: " +
                      simrecord::Recorder::instance().lastError());
    } else {
        ctx_->logInfo("已加载记录主题配置: " + recordConfig);
    }
    logDatabaseUsage(*ctx_, "sample.record");
    return simfw::Result::success();
}

simfw::Result RecordPlugin::onInit(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState, "no context");
    }

    // 只订仿真过程的四种事实。回调在总线线程里过滤并入队，不在这里写盘。
    subManeuver_ = ctx_->eventBus().subscribe<simrecord::ManeuverFact>(
        [this](const simrecord::ManeuverFact &fact) { onManeuver(fact); });
    subDetection_ = ctx_->eventBus().subscribe<simrecord::DetectionFact>(
        [this](const simrecord::DetectionFact &fact) { onDetection(fact); });
    subLaunch_ = ctx_->eventBus().subscribe<simrecord::LaunchFact>(
        [this](const simrecord::LaunchFact &fact) { onLaunch(fact); });
    subHit_ = ctx_->eventBus().subscribe<simrecord::HitFact>(
        [this](const simrecord::HitFact &fact) { onHit(fact); });

    // 状态只用来知道仿真结束。这条消息本身不写入 .srec。
    subState_ = ctx_->eventBus().subscribe<simapi::StateEvent>(
        [this](const simapi::StateEvent &ev) { onEngineState(ev); });

    healthBeat_.attachToTick(*ctx_);
    healthBeat_.setState(simfw::PluginState::Initialized);
    state_ = simfw::PluginState::Initialized;
    ctx_->logInfo("SampleRecordPlugin 已订阅机动、探测、发射、命中");
    return simfw::Result::success();
}

simfw::Result RecordPlugin::onStart(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState, "no context");
    }

    // 引擎若已因 RecordLaunch 打开了文件，就往那个文件追加，避免同时开两个记录器。
    simrecord::Recorder &rec = simrecord::Recorder::instance();
    if (rec.recording()) {
        recordFile_ = rec.path();
        ownsFile_ = false;
        ctx_->logInfo("记录文件已由引擎打开，本插件只负责过滤后写入: " + recordFile_);
        healthBeat_.setState(simfw::PluginState::Running);
        state_ = simfw::PluginState::Running;
        return simfw::Result::success();
    }

    simrecord::RecordOptions opt;
    opt.scenario = "simulation";
    opt.topic = "仿真过程";
    opt.operatorName = "sample.record";
    const std::string dir = ctx_->hostDirectory() + "/records";
    opt.runStorePath = dir + "/runs.txt";
    const std::string path = simrecord::makeRecordFileName(dir, opt.topic, 0);
    if (!(rec.start(path, opt))) {
        ctx_->logError("打开记录文件失败: " + rec.lastError());
        return simfw::Result::error(simfw::Status::Failed, rec.lastError());
    }
    recordFile_ = path;
    ownsFile_ = true;
    healthBeat_.setState(simfw::PluginState::Running);
    state_ = simfw::PluginState::Running;
    ctx_->logInfo("开始记录仿真过程: " + recordFile_);
    return simfw::Result::success();
}

simfw::Result RecordPlugin::onStop(void) {
    seal();
    healthBeat_.beat(simfw::PluginState::Stopped);
    state_ = simfw::PluginState::Stopped;
    return simfw::Result::success();
}

simfw::Result RecordPlugin::onUnload(void) {
    if (ctx_) {
        if (subManeuver_.id != 0) {
            ctx_->eventBus().unsubscribe(simrecord::ManeuverFact::topic(), subManeuver_);
            subManeuver_ = simfw::EventBus::Handle();
        }
        if (subDetection_.id != 0) {
            ctx_->eventBus().unsubscribe(simrecord::DetectionFact::topic(), subDetection_);
            subDetection_ = simfw::EventBus::Handle();
        }
        if (subLaunch_.id != 0) {
            ctx_->eventBus().unsubscribe(simrecord::LaunchFact::topic(), subLaunch_);
            subLaunch_ = simfw::EventBus::Handle();
        }
        if (subHit_.id != 0) {
            ctx_->eventBus().unsubscribe(simrecord::HitFact::topic(), subHit_);
            subHit_ = simfw::EventBus::Handle();
        }
        if (subState_.id != 0) {
            ctx_->eventBus().unsubscribe(simapi::StateEvent::topic(), subState_);
            subState_ = simfw::EventBus::Handle();
        }
    }
    healthBeat_.detachFromTick();
    ctx_ = nullptr;
    return simfw::Result::success();
}

void *RecordPlugin::queryInterface(const char *iid) {
    if ((iid) && (std::string(iid) == simrecord::kRecordQueryIid)) {
        return static_cast<simrecord::IRecordQuery *>(this);
    }
    return nullptr;
}

std::vector<simrecord::ManeuverFact> RecordPlugin::maneuvers(double tBeginSec, double tEndSec) const {
    std::lock_guard<std::mutex> lock(mu_);
    return copyInRange(maneuvers_, tBeginSec, tEndSec);
}

std::vector<simrecord::DetectionFact> RecordPlugin::detections(double tBeginSec, double tEndSec) const {
    std::lock_guard<std::mutex> lock(mu_);
    return copyInRange(detections_, tBeginSec, tEndSec);
}

std::vector<simrecord::LaunchFact> RecordPlugin::launches(double tBeginSec, double tEndSec) const {
    std::lock_guard<std::mutex> lock(mu_);
    return copyInRange(launches_, tBeginSec, tEndSec);
}

std::vector<simrecord::HitFact> RecordPlugin::hits(double tBeginSec, double tEndSec) const {
    std::lock_guard<std::mutex> lock(mu_);
    return copyInRange(hits_, tBeginSec, tEndSec);
}

std::string RecordPlugin::recordFile(void) const {
    std::lock_guard<std::mutex> lock(mu_);
    return recordFile_;
}

void RecordPlugin::seal(void) {
    bool own = false;
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mu_);
        own = ownsFile_;
        ownsFile_ = false;                                 // 先占住，避免结束回调和 onStop 各关一次
        path = recordFile_;
    }
    if (!(own)) {
        return;
    }
    simrecord::Recorder::instance().stop();                // 写完索引和文件尾，之后可以用 queryEngineFile
    if (ctx_) {
        ctx_->logInfo("仿真过程记录已封口: " + path);
    }
}

void RecordPlugin::logQueryExample(void) {
    // 只使用进入函数时的那份指针。卸载线程会把 ctx_ 清成空，中途再读成员指针就会访问冲突。
    simfw::IPluginContext *ctx = ctx_;
    if (!(ctx)) {
        return;
    }
    // 查询接口返回的就是发布时的结构体。0 到不设上限 = 这场全部。
    const std::vector<simrecord::ManeuverFact> moves = maneuvers(0.0, -1.0);
    const std::vector<simrecord::DetectionFact> seen = detections(0.0, -1.0);
    const std::vector<simrecord::LaunchFact> fired = launches(0.0, -1.0);
    const std::vector<simrecord::HitFact> hits = this->hits(0.0, -1.0);
    ctx->logInfo("记录查询 机动=" + std::to_string(moves.size()) +
                 " 探测=" + std::to_string(seen.size()) +
                 " 发射=" + std::to_string(fired.size()) +
                 " 命中=" + std::to_string(hits.size()) +
                 " 文件=" + recordFile());

    // 文件封口之后，也可以按同一套结构体从 .srec 解出来。插件日志不在这个文件里。
    if ((recordFile_.empty()) || (ownsFile_)) {
        return;
    }
    std::vector<simrecord::StoredFrame> frames;
    std::string error;
    if (!(simrecord::queryEngineFile(recordFile_, simrecord::ManeuverFact::topic(), 0.0, -1.0, &frames,
                                    &error))) {
        ctx->logError("按文件查询机动失败: " + error);
        return;
    }
    std::size_t decoded = 0;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        simrecord::ManeuverFact fact;
        if (simrecord::decodeStoredManeuver(frames[i], &fact)) {
            ++decoded;
        }
    }
    ctx->logInfo("文件中的机动解出 " + std::to_string(decoded) + " 条，结构仍是 ManeuverFact");
}

void RecordPlugin::onManeuver(const simrecord::ManeuverFact &fact) {
    if (!(simrecord::Recorder::instance().topicEnabled(simrecord::ManeuverFact::topic()))) {
        return;
    }
    const char *reason = "";
    if (!(acceptManeuver(fact, &reason))) {
        if (ctx_) {
            ctx_->logInfo(std::string("过滤机动 ") + fact.platformId + " t=" +
                          std::to_string(fact.simTimeSec) + " 原因=" + reason);
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        maneuvers_.push_back(fact);
    }
    simrecord::Recorder::instance().noteManeuver(fact);   // 没在录制时立即返回
}

void RecordPlugin::onDetection(const simrecord::DetectionFact &fact) {
    if (!(simrecord::Recorder::instance().topicEnabled(simrecord::DetectionFact::topic()))) {
        return;
    }
    const char *reason = "";
    if (!(acceptDetection(fact, &reason))) {
        if (ctx_) {
            ctx_->logInfo(std::string("过滤探测 ") + fact.targetId + " 原因=" + reason);
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        detections_.push_back(fact);
    }
    simrecord::Recorder::instance().noteDetection(fact);
    if (ctx_) {
        ctx_->logInfo("记下探测 雷达=" + fact.radarPlatformId + " 目标=" + fact.targetId +
                      " t=" + std::to_string(fact.simTimeSec));
    }
}

void RecordPlugin::onLaunch(const simrecord::LaunchFact &fact) {
    if (!(simrecord::Recorder::instance().topicEnabled(simrecord::LaunchFact::topic()))) {
        return;
    }
    const char *reason = "";
    if (!(acceptLaunch(fact, &reason))) {
        if (ctx_) {
            ctx_->logInfo(std::string("过滤发射 原因=") + reason);
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        launches_.push_back(fact);
    }
    simrecord::Recorder::instance().noteLaunch(fact);
    if (ctx_) {
        ctx_->logInfo("记下发射 导弹=" + fact.missileId + " 目标=" + fact.targetId +
                      " t=" + std::to_string(fact.simTimeSec));
    }
}

void RecordPlugin::onHit(const simrecord::HitFact &fact) {
    if (!(simrecord::Recorder::instance().topicEnabled(simrecord::HitFact::topic()))) {
        return;
    }
    const char *reason = "";
    if (!(acceptHit(fact, &reason))) {
        if (ctx_) {
            ctx_->logInfo(std::string("过滤命中 原因=") + reason);
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        hits_.push_back(fact);
    }
    simrecord::Recorder::instance().noteHit(fact);
    if (ctx_) {
        ctx_->logInfo("记下命中 导弹=" + fact.missileId + " 目标=" + fact.targetId +
                      " t=" + std::to_string(fact.simTimeSec));
    }
}

void RecordPlugin::onEngineState(const simapi::StateEvent &ev) {
    if (!(ctx_)) {
        return;
    }
    // 插件侧看到引擎状态只写日志，不把 StateEvent 放进记录文件。
    ctx_->logInfo(std::string("记录插件看到状态 ") + simapi::stateReasonName(ev.message));
    if ((ev.message != simengine::StateReason::SimEndOk) && (ev.message != simengine::StateReason::SimEndFail)) {
        return;
    }
    seal();
    logQueryExample();
}

namespace {

const simfw::PluginDependency kDeps[1] = {
    {"simengine.core", "0.1.0", false}
};

const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest m;
    m.id = "sample.record";
    m.name = "示例记录插件";
    m.version = "0.1.0";
    m.description = "订阅仿真事实，过滤后写入记录，并提供查询";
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

simfw::IPlugin *createPlugin(void) {
    return new RecordPlugin();
}

void destroyPlugin(simfw::IPlugin *p) {
    simfw::IPlugin *doomed = p;
    delete doomed;
    doomed = nullptr;
}

}  // namespace

}  // namespace sample

SIMFW_DECLARE_PLUGIN(sample::makeManifest, sample::createPlugin, sample::destroyPlugin)
