/**
 * @file SimulationEngine.cpp
 * @brief 仿真引擎对外入口：初始化内核、加载 NED、启停/暂停/换场景。
 *
 * 真正碰 OMNeT++ 的是 OmnetAdapter；本文件负责线程、互斥锁和状态回调。
 * 工作线程跑 adapter_->run()，主线程通过 requestStop / pause 发控制信号。
 */

#include "engine/SimulationEngine.h"  // 本类声明：initialize / startAsync / stop 等

#include "simauth/AuthService.h"       // 认证开启时，启停要有会话
#include "simrecord/FactPublish.h"     // 把宿主总线交给模型，模型用它发布仿真事实
#include "simrecord/Recorder.h"        // 这次运行可选的记录文件
#include "simrecord/ReplayService.h"   // 运行中的回放请求，走另一条总线

#include <omnetpp.h>  // cStaticFlag：OMNeT++ 静态对象生命周期哨兵

#include <chrono>
#include <thread>

namespace simengine {  // 进入 simengine 命名空间，与头文件声明对应
namespace {  // 匿名命名空间：本文件私有的 OMNeT++ 静态哨兵
// OMNeT++ 要求进程内存在 cStaticFlag，用于判断静态对象析构阶段是否还允许碰内核
omnetpp::cStaticFlag g_omnetStaticFlag;  // 本翻译单元静态对象，进程退出时析构顺序靠它保护
}  // 匿名命名空间结束

/**
 * @brief 构造引擎：立刻 new 一个适配器，仿真线程尚未启动。
 */
SimulationEngine::SimulationEngine()  // 构造引擎并创建适配器
    : adapter_(new adapter::OmnetAdapter()),  // 拥有 OmnetAdapter，负责内核生命周期
      simThreadActive_(false),                // 工作线程尚未跑 run()，对外 isBusy() 为假
      recordBus_(0) {}                        // 还没有仿真总线；模型要等 setEventBus 之后才能发布事实

/**
 * @brief 析构：先停线程再关内核，避免 DLL 卸载后 OMNeT 仍在跑。
 */
SimulationEngine::~SimulationEngine() {  // 引擎销毁时确保线程与内核均已安全退出
    stop(true);  // true=join 工作线程后 shutdown 内核
}  // 析构结束

/**
 * @brief 启动 OMNeT++：执行 STARTUP、创建 MinimalEnv 与活动仿真。
 * @param argc 转给运行环境（本宿主通常为 0）
 * @param argv 转给运行环境（可为 nullptr）
 * @return 成功 true；失败时 ctx_.lastError 有原因
 */
bool SimulationEngine::initialize(int argc, char **argv) {  // 初始化 OMNeT++ 内核与运行环境
    std::lock_guard<std::mutex> lock(mu_);           // 与 start/stop 互斥，避免并发碰 adapter_
    return adapter_->initialize(argc, argv, ctx_);  // 真正创建 cSimulation；结果写入 ctx_
}  // initialize 结束

/**
 * @brief 加载指定目录下全部 NED（含 package 子目录）。
 * @param nedFolder 绝对或相对路径，例如 "models"
 */
bool SimulationEngine::loadModels(const std::string &nedFolder) {  // 加载 NED 模型目录
    std::lock_guard<std::mutex> lock(mu_);                 // 加载期间不允许同时 setupNetwork
    return adapter_->loadNedFolder(nedFolder, ctx_);      // 调 cSimulation::loadNedSourceFolder
}  // loadModels 结束

/**
 * @brief 已持锁时启动工作线程（供 startAsync 与 restart 共用）。
 * @param networkName 空则沿用 ctx_.networkName
 * @param timeLimitSec 仿真时间上限（秒）；<=0 表示不设上限
 * @return 线程已拉起为 true；已有线程或网络名为空则 false
 */
bool SimulationEngine::beginRunRecording(const std::string &scenarioName, const RecordLaunch &record) {
    if (!record.enabled) {                                  // 这次启动明确不录
        return true;
    }
    simrecord::Recorder &rec = simrecord::Recorder::instance();
    if (rec.recording()) {                                  // 关掉上一场还开着的文件，避免两场写进同一个文件
        rec.detach();
        rec.stop();
    }
    simrecord::RecordOptions opt;
    opt.scenario = scenarioName;
    opt.operatorName = record.operatorName;
    opt.topic = record.topic;
    const std::string dir = record.directory.empty() ? std::string("records") : record.directory;
    opt.runStorePath = record.runStorePath.empty() ? (dir + "/runs.txt") : record.runStorePath;
    const std::string path = simrecord::makeRecordFileName(dir, record.topic, 0);  // 墙钟时间戳 + 主题
    if (!rec.start(path, opt)) {
        ctx_.lastError = rec.lastError();
        return false;
    }
    // 不在这里订阅总线。模型把机动、探测、发射、命中 publish 出去，
    // 外部记录插件过滤后再 note* 写入上面这个文件。插件消息不进记录。
    activeRecordFile_ = path;
    return true;
}

void SimulationEngine::endRunRecording() {
    simrecord::Recorder &rec = simrecord::Recorder::instance();
    rec.detach();                                           // 这场结束，不再收总线消息
    rec.stop();                                             // 写完索引，文件只属于这场
}

bool SimulationEngine::startAsyncUnlocked(const std::string &networkName,  // 已持锁时启动工作线程
                                          double timeLimitSec,
                                          const RecordLaunch &record,
                                          bool holdAtZero) {  // true：run() 清暂停后再停，第一件事不取事件
    // 同一引擎同时只能有一个仿真线程
    if (worker_.joinable()) {                         // joinable=线程对象仍关联着未 join 的线程
        ctx_.lastError = "simulation already busy";  // 告诉调用方：先 stop 再 start
        return false;                                 // 不覆盖正在跑的 worker_
    }  // 已有工作线程在跑
    if (!simauth::AuthService::instance().allowActive(simauth::Action::StartStop)) {
        ctx_.lastError = "permission denied";        // 认证开启且当前会话不能启停
        return false;
    }
    clearEngineStopRequest();   // 清掉上一场留下的停止标志，否则 run() 立刻退出
    clearEnginePauseRequest();  // 同样清暂停标志，避免一上来就冻住

    const std::string net = networkName.empty() ? ctx_.networkName : networkName;  // 空串则用上次网络名
    if (net.empty()) {                          // 从未 load/start 过且调用方也没给名字
        ctx_.lastError = "network name is empty";  // 无法 setupNetwork
        return false;  // 网络名为空无法启动
    }  // 网络名有效
    if (!beginRunRecording(net, record)) {      // 要录制但文件打不开：这场仿真也不启动
        return false;
    }
    if (holdAtZero) {
        requestEngineHoldAtStart();             // 必须在线程进入 run() 之前置位
    } else {
        clearEngineHoldAtStart();               // 普通启动不要沿用上一次的“停在时间 0”
    }
    recordLaunch_ = record;                     // 启动成功后 restart 沿用这次的选择，并另开新文件
    const bool ownRecord = record.enabled;

    // 捕获 net/timeLimitSec 的拷贝；this 在 stop/join 前保持有效。
    // 必须先标成忙碌再创建线程。否则 startPaused 会在线程还没跑起来时
    // 看到 isBusy()==false，误判成“仿真已经结束，没停在时间 0”。
    simThreadActive_.store(true);
    try {
    worker_ = std::thread([this, net, timeLimitSec, ownRecord]() {  // 新线程：搭建网络并阻塞跑事件循环
        bool ok = false;                                 // 默认失败，setup 成功且未 Error 才改真
        if (adapter_->setupNetwork(net, timeLimitSec, ctx_)) {  // 找 NED network、callInitialize
            adapter_->run(ctx_);                         // 阻塞直到停止请求或时间上限/空队列结束
            ok = (ctx_.state != EngineState::Error);     // 异常路径会把 state 设成 Error
        }  // setupNetwork 失败则 ok 保持 false
        simThreadActive_.store(false);  // run 已返回，对外不再视为忙碌
        if (ownRecord) {
            endRunRecording();           // 先封上这场的文件，回调里就可以拿去回放
        }
        notifyFinished(ok);             // 锁外调用户回调，避免回调里再调引擎死锁
    });  // 工作线程 lambda 结束
    } catch (...) {
        simThreadActive_.store(false);
        clearEngineHoldAtStart();
        if (ownRecord) {
            endRunRecording();           // 线程没建起来，记录文件也不能一直开着
        }
        ctx_.lastError = "failed to start simulation thread";
        return false;
    }
    return true;  // 线程已创建；真正成败要等 notifyFinished 或 waitUntilIdle
}  // startAsyncUnlocked 结束

/**
 * @brief 对外异步启动：加锁后转 startAsyncUnlocked。默认不录制。
 */
bool SimulationEngine::startAsync(const std::string &networkName, double timeLimitSec) {  // 加锁后异步启动仿真
    RecordLaunch off;                                      // enabled = false，不写记录文件
    return startAsync(networkName, timeLimitSec, off);
}  // startAsync 结束

bool SimulationEngine::startAsync(const std::string &networkName, double timeLimitSec,
                                  const RecordLaunch &record) {
    std::lock_guard<std::mutex> lock(mu_);                 // 防止两个 startAsync 同时创建线程
    return startAsyncUnlocked(networkName, timeLimitSec, record, false);
}

/**
 * @brief 同步启动：异步拉起后 join，直到仿真结束才返回。
 */
bool SimulationEngine::start(const std::string &networkName, double timeLimitSec) {  // 同步启动并阻塞至仿真结束
    if (!startAsync(networkName, timeLimitSec)) {  // 拉不起线程（已忙或无名）则立刻失败
        return false;  // 异步启动失败
    }  // 线程已拉起
    waitUntilIdle();                               // 阻塞等到工作线程退出
    return ctx_.state != EngineState::Error;       // Error 表示 run 里捕获了异常
}  // start 结束

bool SimulationEngine::startPaused(const std::string &networkName, double timeLimitSec) {
    RecordLaunch off;
    return startPaused(networkName, timeLimitSec, off);
}

bool SimulationEngine::startPaused(const std::string &networkName, double timeLimitSec,
                                   const RecordLaunch &record) {
    if (!simauth::AuthService::instance().allowActive(simauth::Action::StartStop)) {
        ctx_.lastError = "permission denied";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!startAsyncUnlocked(networkName, timeLimitSec, record, true)) {
            clearEngineHoldAtStart();
            return false;
        }
    }
    // 搭网和 initialize 可能要几秒。这里等到主循环自己停住，并且仿真时间仍是 0。
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline) {
        if (ctx_.state == EngineState::Error) {
            return false;
        }
        if (!isBusy() && ctx_.state != EngineState::Paused) {
            if (ctx_.lastError.empty()) {
                ctx_.lastError = "仿真未能停在时间 0";
            }
            return false;
        }
        if (isPaused() && simTimeSec() <= 1e-9) {
            ctx_.lastError.clear();
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ctx_.lastError = "等待停在时间 0 超时";
    return false;
}

bool SimulationEngine::waitUntilModulesLoaded(int timeoutMs) {
    if (!isPaused()) {
        ctx_.lastError = "仿真未暂停，不能等待模型加载";
        return false;
    }
    const bool forever = timeoutMs <= 0;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 0);
    int stable = 0;                                         // 连续两次看到空队列，避开“刚入队还没 flush”
    while (forever || std::chrono::steady_clock::now() < deadline) {
        if (!isPaused()) {
            ctx_.lastError = "等待模型加载时仿真已离开暂停";
            return false;
        }
        if (adapter_ && adapter_->moduleOpsIdle()) {
            ++stable;
            if (stable >= 2) {
                ctx_.lastError.clear();
                return true;
            }
        } else {
            stable = 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ctx_.lastError = "等待模型加载超时";
    return false;
}

bool SimulationEngine::start(const std::string &networkName, double timeLimitSec,
                             const RecordLaunch &record) {
    if (!startAsync(networkName, timeLimitSec, record)) {
        return false;
    }
    waitUntilIdle();
    return ctx_.state != EngineState::Error;
}

/**
 * @brief 请求暂停：工作线程在事件边界 sleep，仿真时钟冻结。
 */
bool SimulationEngine::pause() {  // 请求暂停仿真事件循环
    if (!simauth::AuthService::instance().allowActive(simauth::Action::StartStop)) {
        ctx_.lastError = "permission denied";  // 没有启停权限
        return false;
    }
    if (!isBusy()) {                    // 没有工作线程就谈不上暂停
        ctx_.lastError = "not running";  // 记录未运行错误
        return false;  // 未在运行无法暂停
    }  // 工作线程正在跑
    adapter_->requestPause();           // 置全局暂停标志，run() 循环会看到
    return true;                        // 异步生效，不保证本函数返回时已 Paused
}  // pause 结束

/**
 * @brief 清除暂停标志，工作线程下一圈继续取事件。
 */
bool SimulationEngine::resume() {  // 清除暂停请求并恢复事件循环
    if (!simauth::AuthService::instance().allowActive(simauth::Action::StartStop)) {
        ctx_.lastError = "permission denied";  // 没有启停权限
        return false;
    }
    adapter_->resume();  // 清除全局暂停标志
    return true;         // 即使本来没暂停也 harmless
}  // resume 结束

/**
 * @brief 请求停止仿真循环（不 join、不关内核）。
 *
 * 若卡在暂停 sleep，必须先 resume，否则看不到停止标志。
 */
void SimulationEngine::requestStop() {  // 请求停止仿真循环但不 join
    if (!simauth::AuthService::instance().allowActive(simauth::Action::StartStop)) {
        ctx_.lastError = "permission denied";  // 没有启停权限时不发停止，避免误停别人的仿真
        return;
    }
    resume();  // 若卡在暂停 sleep，不 resume 则看不到停止标志
    if (adapter_) {  // 适配器仍有效
        adapter_->requestStop();  // 置全局停止标志，run() 的 while 退出
    } else {  // 适配器已销毁
        requestEngineStop();  // 适配器已空时仍置标志，避免悬挂
    }  // 停止标志已置位
}  // requestStop 结束

/**
 * @brief 等待工作线程结束：把 worker_ 移出后再 join，避免持锁死等。
 */
void SimulationEngine::waitUntilIdle() {  // 阻塞等待工作线程 join 完成
    std::thread t;  // 空线程对象，用来承接要 join 的那一个
    {  // 短锁作用域：仅搬运 worker_
        std::lock_guard<std::mutex> lock(mu_);  // 短锁：只保护 worker_ 搬家
        if (worker_.joinable()) {  // 工作线程仍可 join
            t = std::move(worker_);  // 移出后再 join，避免持锁等待工作线程
        }  // worker_ 已移出或原本不可 join
    }  // 短锁释放
    if (t.joinable()) {  // 有需要 join 的线程
        t.join();  // 等到 lambda 跑完 notifyFinished
    }  // join 完成或无需 join
}  // waitUntilIdle 结束

/**
 * @brief 停仿真：发停止、join，可选 shutdown 内核。
 * @param shutdownKernel true=delete cSimulation 并 SHUTDOWN；false=只拆网络便于 restart
 */
void SimulationEngine::stop(bool shutdownKernel) {  // 停止仿真并可选择关闭内核
    requestStop();                                  // 让 run() 退出
    waitUntilIdle();                                // join 工作线程
    std::lock_guard<std::mutex> lock(mu_);          // 此后独占 adapter_ / ctx_
    if (shutdownKernel && adapter_) {  // 调用方要求关闭内核且适配器存在
        adapter_->shutdown();                       // 删仿真对象、执行 CodeFragments::SHUTDOWN
    }  // 内核已关闭或无需关闭
    if (ctx_.state != EngineState::Error) {  // 非正常错误停机
        ctx_.state = EngineState::Stopped;          // 正常停机；Error 保持，便于上层读 lastError
    }  // Error 状态保持不变
}  // stop 结束

/**
 * @brief 不停内核、只换一场仿真：deleteNetwork 后重新 setup+run。
 * @param networkName 空则沿用当前网络名
 * @param timeLimitSec <0 则沿用上次上限
 */
bool SimulationEngine::restart(const std::string &networkName, double timeLimitSec) {  // 不停内核换场重跑
    const std::string net =  // 确定本次 restart 使用的网络名
        !networkName.empty() ? networkName : ctx_.networkName;  // 未指定则还跑同一 network
    const double limit = (timeLimitSec < 0.0) ? ctx_.timeLimitSec : timeLimitSec;  // <0=沿用

    // 不停内核：NED 仍在内存里，只需 deleteNetwork 后再 setupNetwork
    requestStop();      // 结束当前 run()
    waitUntilIdle();    // 确保旧线程已 join，worker_ 不再 joinable

    std::lock_guard<std::mutex> lock(mu_);  // 再开新线程
    return startAsyncUnlocked(net, limit, recordLaunch_, false);  // 新文件；录制选择沿用上次成功启动
}  // restart 结束

/**
 * @brief 换场景：必须给出新网络名，内部就是 restart。
 */
bool SimulationEngine::changeScenario(const std::string &networkName,  // 换场景必须给出新网络名
                                      double timeLimitSec) {  // 切换到新网络场景并重跑
    if (networkName.empty()) {                  // 换场景不允许空名（restart 允许沿用）
        ctx_.lastError = "network name is empty";  // 记录空网络名错误
        return false;  // 新场景名无效
    }  // 网络名有效
    return restart(networkName, timeLimitSec);  // 停当前场、按新 network 再跑
}  // changeScenario 结束

/**
 * @brief 运行中改仿真时间上限（秒）。<=0 视为“无上限”。
 */
bool SimulationEngine::setTimeLimit(double timeLimitSec) {  // 设置或更新仿真时间上限
    std::lock_guard<std::mutex> lock(mu_);  // 与 start/stop 互斥
    return adapter_->setTimeLimit(timeLimitSec, ctx_);  // 写入 ctx_ 并调内核 setSimulationTimeLimit
}  // setTimeLimit 结束

/**
 * @brief 墙钟倍率：1.0=1:1，2=两倍速。0 切到 Logical。
 */
bool SimulationEngine::setRealtimeScale(double scale) {  // 设置墙钟与仿真时间的对齐比例
    if (scale < 0.0) {  // 负数没有物理意义
        ctx_.lastError = "realtimeScale must be >= 0";  // 记录参数非法错误
        return false;  // 比例无效
    }  // 比例合法
    if (scale == 0.0) {  // 0 表示尽快跑
        return setClockMode(ClockMode::Logical);  // 改用 cSequentialScheduler
    }  // 正倍率
    ctx_.wallScale = scale;  // 记下，切回 Wall 时用
    ctx_.realtimeScale = scale;  // 当前倍率
    ctx_.clockMode = ClockMode::Wall;  // 使用 cRealTimeScheduler
    adapter_->applyClockMode(ctx_);  // 运行中重新锚定
    publishEngineClockHint(ctx_.clockMode, ctx_.realtimeScale);
    return true;  // 设置成功
}  // setRealtimeScale 结束

/** @brief Logical / Wall。 */
bool SimulationEngine::setClockMode(ClockMode mode) {  // 切换推进模式
    if (mode != ClockMode::Logical && mode != ClockMode::Wall) {  // 只保留两种
        ctx_.lastError = "unsupported ClockMode";  // 记录错误
        return false;  // 拒绝
    }  // 合法
    ctx_.clockMode = mode;  // 总调度器下一事件按此转发
    if (mode == ClockMode::Wall) {  // 实时
        if (ctx_.wallScale <= 0.0) {  // 尚未设过
            ctx_.wallScale = 1.0;  // 默认 1:1
        }  // 倍率有效
        ctx_.realtimeScale = ctx_.wallScale;  // 与官方 scaling 一致
    }  // Logical 不改 wallScale
    adapter_->applyClockMode(ctx_);  // 通知 cRealTimeScheduler
    publishEngineClockHint(ctx_.clockMode, ctx_.realtimeScale);
    return true;  // 切换成功
}  // setClockMode 结束

/** @return 当前 ClockMode。 */
ClockMode SimulationEngine::clockMode() const {  // 查询推进模式
    return ctx_.clockMode;  // Logical / Wall
}  // clockMode 结束

/** @return 当前 realtimeScale。 */
double SimulationEngine::realtimeScale() const {  // 查询实时倍率
    return ctx_.realtimeScale;  // Wall 倍率
}  // realtimeScale 结束

bool SimulationEngine::injectAt(const std::string &modulePath, const std::string &msgName,  // 注入事件
                                double simTimeSec) {  // 仿真线程写入 FES
    return adapter_->injectAt(modulePath, msgName, simTimeSec, ctx_);  // 入队
}  // injectAt 结束

bool SimulationEngine::injectData(const std::string &modulePath, const std::string &msgName,
                                  const std::map<std::string, std::string> &fields,
                                  double simTimeSec) {
    return adapter_ ? adapter_->injectData(modulePath, msgName, fields, simTimeSec, ctx_)
                    : false;
}

bool SimulationEngine::injectData(const std::string &modulePath, const std::string &msgName,
                                  std::uint32_t typeId, const void *data, std::size_t size,
                                  double simTimeSec) {
    return adapter_ ? adapter_->injectData(modulePath, msgName, typeId, data, size, simTimeSec, ctx_)
                    : false;
}

int SimulationEngine::pendingEventCount() const {
    return adapter_ ? adapter_->pendingEventCount() : 0;
}

bool SimulationEngine::peekNextEventTime(double *simTimeSec) const {
    return adapter_ ? adapter_->peekNextEventTime(simTimeSec) : false;
}

std::vector<PendingEventInfo> SimulationEngine::queryEvents(double tBeginSec, double tEndSec) {
    if (!adapter_) {
        return std::vector<PendingEventInfo>();
    }
    return adapter_->queryEvents(tBeginSec, tEndSec);
}

int SimulationEngine::cancelEvents(const std::string &modulePath, const std::string &msgName) {
    return adapter_ ? adapter_->cancelEvents(modulePath, msgName) : 0;
}

int SimulationEngine::isolatedHandlerFaults() const {
    return ctx_.isolatedHandlerFaults;
}

std::vector<ModuleInfo> SimulationEngine::listModules(const std::string &parentPath,
                                                      bool recursive) const {
    if (!adapter_) {
        return std::vector<ModuleInfo>();
    }
    return adapter_->listModules(parentPath, recursive);
}

bool SimulationEngine::moduleExists(const std::string &modulePath) const {
    return adapter_ ? adapter_->moduleExists(modulePath) : false;
}

bool SimulationEngine::getModuleInfo(const std::string &modulePath, ModuleInfo *out) const {
    return adapter_ ? adapter_->getModuleInfo(modulePath, out) : false;
}

bool SimulationEngine::createModule(const std::string &parentPath, const std::string &nedType,
                                    const std::string &instanceName,
                                    const std::map<std::string, std::string> &params) {
    return adapter_ ? adapter_->createModule(parentPath, nedType, instanceName, params, ctx_)
                    : false;
}

bool SimulationEngine::deleteModule(const std::string &modulePath) {
    return adapter_ ? adapter_->deleteModule(modulePath, ctx_) : false;
}

std::string SimulationEngine::lastCreatedModulePath() const {
    return ctx_.lastCreatedModulePath;
}

/** @return 最近一次写入 ctx_ 的引擎状态枚举。 */
EngineState SimulationEngine::state() const {  // 查询当前引擎状态
    return ctx_.state;  // 返回 Initialized / Running / Paused / Stopped / Error
}  // state 结束

/** @return 是否正处于 Running（不含暂停）。 */
bool SimulationEngine::isRunning() const {  // 判断是否处于 Running 状态
    return ctx_.state == EngineState::Running;  // 仅 Running 为真
}  // isRunning 结束

/** @return 状态已是 Paused，或暂停标志已置但循环尚未改 state。 */
bool SimulationEngine::isPaused() const {  // 判断是否处于暂停或暂停请求中
    return ctx_.state == EngineState::Paused || isEnginePauseRequested();  // 状态或标志任一为真
}  // isPaused 结束

/** @return 工作线程仍在 adapter_->run() 内。 */
bool SimulationEngine::isBusy() const {  // 判断工作线程是否仍在运行
    return simThreadActive_.load();  // 原子读，不必持 mu_
}  // isBusy 结束

/**
 * @brief 注册仿真结束回调；工作线程退出时在锁外调用。
 */
void SimulationEngine::setFinishedCallback(FinishedCallback cb) {  // 注册仿真结束回调函数
    std::lock_guard<std::mutex> lock(mu_);  // 保护 finishedCb_ 并发写入
    finishedCb_ = std::move(cb);  // 替换旧回调；传空则取消
}  // setFinishedCallback 结束

void SimulationEngine::setModuleOpCallback(ModuleOpCallback cb) {
    ctx_.onModuleOpDone = std::move(cb);
}

/**
 * @brief 拷贝回调后解锁再调用，避免用户代码重入引擎死锁。
 * @param ok 本场仿真是否未进入 Error
 */
void SimulationEngine::notifyFinished(bool ok) {  // 在锁外通知用户仿真已结束
    FinishedCallback cb;  // 局部副本，离开锁后再调
    {  // 短锁作用域：拷贝回调
        std::lock_guard<std::mutex> lock(mu_);  // 短锁拷贝回调
        cb = finishedCb_;  // 拷贝 function，锁外调用
    }  // 锁已释放
    if (cb) {  // 用户已注册回调
        cb(ok);  // 用户回调；此时 worker_ 即将结束、simThreadActive_ 已 false
    }  // 无回调则跳过
}  // notifyFinished 结束

/** @return 当前仿真时间（秒）；未初始化则为 0。 */
double SimulationEngine::simTimeSec() const {  // 查询当前仿真时间（秒）
    return adapter_ ? adapter_->simTimeSec() : 0.0;  // 转 SIMTIME_DBL(getSimTime())
}  // simTimeSec 结束

/** @return 当前已 setup 的 network 类型名。 */
std::string SimulationEngine::networkName() const {  // 返回当前网络名
    return ctx_.networkName;  // 拷贝上下文中记录的网络名
}  // networkName 结束

/** @return 上次 loadModels 的目录。 */
std::string SimulationEngine::nedFolder() const {  // 返回上次加载的 NED 目录
    return ctx_.nedFolder;  // 拷贝上下文中记录的路径
}  // nedFolder 结束

void SimulationEngine::setEventBus(simfw::EventBus *bus) {
    std::lock_guard<std::mutex> lock(mu_);
    recordBus_ = bus;                                   // 不拥有。卸载插件前要先停仿真
    simrecord::bindFactBus(bus);                        // 模型 publishFact 发到这条总线
}

bool SimulationEngine::requestReplay(const std::string &recordFile, double scale,
                                     double fromSimTimeSec) {
    return simrecord::ReplayService::instance().request(recordFile, scale, fromSimTimeSec);
}

void SimulationEngine::stopReplay() { simrecord::ReplayService::instance().stop(); }

bool SimulationEngine::isReplayPlaying() const {
    return simrecord::ReplayService::instance().playing();
}

std::string SimulationEngine::replayLastError() const {
    return simrecord::ReplayService::instance().lastError();
}

std::string SimulationEngine::activeRecordFile() const {
    std::lock_guard<std::mutex> lock(mu_);
    return activeRecordFile_;
}

bool SimulationEngine::pauseRecording() { return simrecord::Recorder::instance().pauseRecording(); }

bool SimulationEngine::resumeRecording() { return simrecord::Recorder::instance().resumeRecording(); }

bool SimulationEngine::isRecordingPaused() const {
    return simrecord::Recorder::instance().recordingPaused();
}

bool SimulationEngine::applyReplay(const ReplayChoice &choice) {
    if (!choice.enabled) {
        stopReplay();                                   // 只停回放线程，仿真工作线程不动
        return true;
    }
    if (choice.recordFile.empty()) {
        ctx_.lastError = "回放文件为空";
        return false;
    }
    if (!requestReplay(choice.recordFile, choice.scale, choice.fromSimTimeSec)) {
        ctx_.lastError = replayLastError();             // 仿真 lastError 里能看到打不开文件等原因
        return false;
    }
    return true;
}

}  // namespace simengine  // 结束 simengine 命名空间
