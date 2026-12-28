/**
 * @file OmnetAdapter.cpp
 * @brief 把 SimulationEngine 的调用翻译成 OMNeT++ 内核操作。
 *
 * 负责：STARTUP、加载 NED、setupNetwork、离散事件主循环、暂停/停止、shutdown。
 * 无 GUI，运行环境是 MinimalEnv。
 */

#include "adapter/OmnetAdapter.h"  // 本类声明
#include "engine/Export.h"
#include "adapter/EngineClockSchedulers.h"
#include "adapter/MinimalEnv.h"    // 无 GUI 的 cEnvir：参数默认值、XML、日志打 stdout
#include "adapter/ModuleRuntime.h"
#include "platform/PlatformRegistry.h"

#include <omnetpp.h>  // cSimulation、cModuleType、SimTime、CodeFragments
#include "simlogger/PerfStats.h"  // 每执行一个事件记一次，异常隔离另计
#include "simlogger/SimLogger.h"
#include "simrecord/Recorder.h"   // 事件执行前把仿真时刻交给录制器

#include <algorithm>   // 范围查询结果按时刻排序
#include <chrono>      // 暂停时 sleep
#include <cstring>     // strlen：判断 .ned 后缀
#include <dirent.h>    // 扫描 NED 分类子目录
#include <exception>   // std::exception：捕获内核/模块抛出的异常写入 ctx_
#include <iostream>    // 停止/结束/错误时打中文日志
#include <map>
#include <memory>
#include <mutex>
#include <string>      // NED 路径拼接
#include <sys/stat.h>  // stat：判断目录
#include <thread>      // 暂停时 sleep 20ms
#include <vector>      // 子目录列表

using namespace omnetpp;  // 下文直接写 cSimulation、SimTime 等

namespace {
bool g_preserveRuntime = false;  // 热卸载时为真：拆掉这场仿真，但留下模块注册
bool g_startupDone = false;      // STARTUP 已经跑过，再次 initialize 不要再注册一遍
}  // namespace

extern "C" SIMENGINE_API void simengine_set_preserve_runtime(int on) {
    g_preserveRuntime = (on != 0);
}

extern "C" SIMENGINE_API void simengine_release_runtime(void) {
    g_preserveRuntime = false;
    if (!(g_startupDone)) {
        return;
    }
    CodeFragments::executeAll(CodeFragments::SHUTDOWN);
    g_startupDone = false;
}

namespace simengine {  // 进入 simengine 命名空间
namespace adapter {  // 进入 adapter 子命名空间，封装 OMNeT++ 适配层

namespace {

/**
 * @brief stat 判断是否为目录
 */
bool pathIsDir(const std::string &p) {
    struct stat st;
    if (stat(p.c_str(), &st) != 0) {
        return false;
    }
    return ((st.st_mode) & (S_IFDIR)) != 0;
}

/**
 * @brief 不区分大小写的 .ned
 */
bool isNedFileName(const char *name) {
    const size_t n = std::strlen(name);
    if (n < 4) {
        return false;
    }
    const char *e = name + (n - 4);
    return (e[0] == '.') && ((e[1] == 'n') || (e[1] == 'N')) && ((e[2] == 'e') || (e[2] == 'E')) && 
           ((e[3] == 'd') || (e[3] == 'D'));
}

std::string parentDir(const std::string &p) {
    const std::string::size_type slash = p.find_last_of("/\\");
    if (slash == std::string::npos) {
        return ".";
    }
    if (slash == 0) {
        return p.substr(0, 1);
    }
    return p.substr(0, slash);
}

std::string joinPath(const std::string &a, const std::string &b) {
    if (a.empty()) {
        return b;
    }
    const char last = a[a.size() - 1];
    if ((last == '/') || (last == '\\')) {
        return a + b;
    }
    return a + "/" + b;
}

std::string baseName(const std::string &p) {
    const std::string::size_type slash = p.find_last_of("/\\");
    return (slash == std::string::npos) ? p : p.substr(slash + 1);
}

std::vector<std::string> listDirEntries(const std::string &folder, bool wantDirs) {
    std::vector<std::string> out;
    DIR *d = opendir(folder.c_str());
    if (!(d)) {
        return out;
    }
    while (1) {
        const dirent *e = readdir(d);
        if (e == nullptr) {
            break;
        }
        if ((e->d_name[0] == '.') && ((e->d_name[1] == '\0') || ((e->d_name[1] == '.') && (e->d_name[2] == '\0')))) {
            continue;
        }
        const std::string p = joinPath(folder, e->d_name);
        const bool dir = pathIsDir(p);
        if (wantDirs == dir) {
            out.push_back(p);
        }
    }
    closedir(d);
    return out;
}

bool dirHasNedFile(const std::string &folder) {
    for (const std::string &p : listDirEntries(folder, false)) {
        if (isNedFileName(baseName(p).c_str())) {
            return true;
        }
    }
    return false;
}

bool treeHasNedFile(const std::string &folder) {
    if (dirHasNedFile(folder)) {
        return true;
    }
    for (const std::string &sub : listDirEntries(folder, true)) {
        if (treeHasNedFile(sub)) {
            return true;
        }
    }
    return false;
}

void addUnique(std::vector<std::string> *out, const std::string &p) {
    for (const std::string &e : *out) {
        if (e == p) {
            return;
        }
    }
    out->push_back(p);
}

int loadOneNedRoot(const std::string &folder) {
    if ((!(pathIsDir(folder))) || (!(treeHasNedFile(folder)))) {
        return 0;
    }
    return cSimulation::loadNedSourceFolder(folder.c_str());
}

void collectPluginNedRoots(const std::string &pluginsDir, std::vector<std::string> *out) {
    if (!(pathIsDir(pluginsDir))) {
        return;
    }
    for (const std::string &plug : listDirEntries(pluginsDir, true)) {
        const std::string ned = joinPath(plug, "ned");
        if ((pathIsDir(ned)) && (treeHasNedFile(ned))) {
            addUnique(out, ned);
        }
    }
}

/**
 * @brief 主模型：一次加载 config/ned（子目录=simengine.* 包）。
 * 场景 / 测试 / 插件 NED 才是额外 Root，不把 platform/sensors 当独立 Root。
 */
int loadProjectNedRoots(const std::string &mainFolder) {
    int n = loadOneNedRoot(mainFolder);
    if (baseName(mainFolder) != "ned") {
        return n;
    }
    const std::string parent = parentDir(mainFolder);
    n += loadOneNedRoot(joinPath(parent, "scenarios"));
    n += loadOneNedRoot(joinPath(parent, "tests/ned"));
    std::vector<std::string> pluginRoots;
    collectPluginNedRoots(joinPath(parent, "plugins"), &pluginRoots);
    const std::string productRoot = parentDir(parent);
    collectPluginNedRoots(joinPath(productRoot, "bin/plugins"), &pluginRoots);
    collectPluginNedRoots(joinPath(productRoot, "plugins"), &pluginRoots);
    for (const std::string &r : pluginRoots) {
        n += loadOneNedRoot(r);
    }
    return n;
}

/** @brief 全名优先；短名则试 simengine.scenarios.Xxx（兼容命令行 CombatScenario）。 */
cModuleType *findNetworkType(const std::string &networkName) {
    cModuleType *type = cModuleType::find(networkName.c_str());
    if (type) {
        return type;
    }
    if (networkName.find('.') == std::string::npos) {
        type = cModuleType::find(("simengine.scenarios." + networkName).c_str());
        if (type) {
            return type;
        }
        return cModuleType::find(("scenarios." + networkName).c_str());
    }
    const auto dot = networkName.rfind('.');
    if ((dot == std::string::npos) || (dot + 1 >= networkName.size())) {
        return nullptr;
    }
    return cModuleType::find(("simengine.scenarios." + networkName.substr(dot + 1)).c_str());
}

}  // namespace

/** 默认构造：sim_ 为空、ready_ 为假，需先 initialize。 */
/**
 * @brief 默认构造，成员按类内初始化
 */
OmnetAdapter::OmnetAdapter(void) = default;

/**
 * @brief 析构时 shutdown，防止 DLL 卸载后内核对象泄漏。
 * 析构时确保内核资源释放
 */
OmnetAdapter::~OmnetAdapter(void) {
    shutdown();  // 幂等：未 initialize 则立刻返回
}  // 析构结束

/**
 * @brief 执行 STARTUP、创建 MinimalEnv 与活动仿真对象。
 * @param argc / argv 转给 cNullEnvir（本宿主通常不用命令行）
 * @param ctx 成功则 state=Initialized；失败则 Error + lastError
 * 启动 OMNeT++ 并创建仿真对象
 */
bool OmnetAdapter::initialize(int argc, char **argv, EngineContext &ctx) {
    try {  // 捕获初始化过程中的标准异常
        // 第一次才做全局注册和时间分辨率。热卸载后注册还在，再设一次刻度会抛错。
        if (!(g_startupDone)) {
            CodeFragments::executeAll(CodeFragments::STARTUP);  // 跑完所有 Define_Module 静态注册
            SimTime::setScaleExp(-12);                          // 必须在创建仿真前调用，且只能设一次
            g_startupDone = true;
        }

        // 运行环境：无 GUI；已支持 NED 的 xml()/xmldoc()（麒麟服务器同此路径）
        cEnvir *env = new MinimalEnv(argc, argv, new EmptyConfig());  // 所有权交给 cSimulation
        sim_ = new cSimulation("simulation", env);                    // 内核仿真对象
        scheduler_ = new EngineScheduler(&ctx);                       // Logical/Wall 转发
        sim_->setScheduler(scheduler_);                               // cSimulation 负责 delete
        cSimulation::setActiveSimulation(sim_);                       // 之后 getSimulation() 即此对象
        ready_ = true;                                                // 允许 loadNedFolder / setupNetwork
        ctx.state = EngineState::Initialized;                         // 通知上层：可以加载模型了
        return true;  // 初始化成功
    } catch (const std::exception &ex) {  // 初始化失败
        ctx.state = EngineState::Error;  // 初始化失败，上层不应再 start
        ctx.lastError = ex.what();       // 保存异常文案
        return false;  // 返回失败
    }  // try-catch 结束
}  // initialize 结束

/**
 * @brief 加载主 NED Root（整棵一次），并附带场景 / 测试 / 插件 Root。
 * @param folder 主模型根，如 <产物根>/config/ned；子目录是 package 不是 Root
 * 加载 NED 源文件目录
 */
bool OmnetAdapter::loadNedFolder(const std::string &folder, EngineContext &ctx) {
    if (!(ready_)) {  // 还没 initialize
        ctx.lastError = "OmnetAdapter not initialized";  // 记录未初始化错误
        ctx.state = EngineState::Error;  // 标记错误状态
        return false;  // 无法加载
    }  // 已初始化
    try {  // 捕获 NED 加载异常
        int loaded = loadProjectNedRoots(folder);
        // 热卸载没有 SHUTDOWN，上一轮的 NED 还在。找不到空网络才算真的没加载到。
        if ((loaded <= 0) && (findNetworkType("simengine.scenarios.EmptyNetwork") == nullptr)) {
            ctx.lastError = "No NED files in: " + folder;
            ctx.state = EngineState::Error;
            return false;
        }
        try {
            cSimulation::doneLoadingNedFiles();  // 解析完才能 cModuleType::find
        } catch (const std::exception &) {
            if (findNetworkType("simengine.scenarios.EmptyNetwork") == nullptr) {
                throw;
            }
        }
        ctx.nedFolder = folder;              // 记下路径，供引擎查询
        return true;  // 加载成功
    } catch (const std::exception &ex) {  // NED 加载失败
        if (findNetworkType("simengine.scenarios.EmptyNetwork") != nullptr) {
            ctx.nedFolder = folder;
            return true;  // 文件已经在加载器里，这场仿真可以直接用
        }
        ctx.lastError = ex.what();       // 语法错误或路径不存在
        ctx.state = EngineState::Error;  // 标记错误状态
        return false;  // 返回失败
    }  // try-catch 结束
}  // loadNedFolder 结束

/**
 * @brief 按网络名搭建拓扑、设时间上限并调用模块 initialize。
 * @param networkName 如 simengine.scenarios.CombatScenario（短名 CombatScenario 亦可）
 * @param timeLimitSec <=0 表示不设仿真时间上限
 * 实例化网络并调用模块 initialize
 */
bool OmnetAdapter::setupNetwork(const std::string &networkName, double timeLimitSec,  // 按网络名搭建拓扑
                                EngineContext &ctx) {
    if (!(ready_)) {  // 尚未 initialize
        ctx.lastError = "OmnetAdapter not initialized";  // 记录未初始化错误
        ctx.state = EngineState::Error;  // 标记错误状态
        return false;  // 无法搭建网络
    }  // 已初始化
    try {  // 捕获搭建网络过程中的异常
        // 按名称查找已加载的 network 类型
        cModuleType *networkType = findNetworkType(networkName);
        if (!(networkType)) {  // NED 没这个 network，或还没 loadNedFolder
            ctx.lastError = "No such network: " + networkName;  // 记录找不到网络错误
            ctx.state = EngineState::Error;  // 标记错误状态
            return false;  // 网络类型不存在
        }  // 找到 network 类型

        // 上一场没走到 deleteNetwork 时，系统模块还挂着。先拆掉再装，否则 OMNeT 拒绝设置新的顶层模块。
        if (getSimulation()->getSystemModule() != nullptr) {
            cModule *stale = getSimulation()->getSystemModule();
            const std::string staleName = stale ? stale->getFullName() : std::string("?");
            if (simlogger::SimLogger::instance().isInitialized()) {
                SIM_WARN(simlogger::LogCategory::Plugin)
                    << "[引擎] 检测到残留网络 \"" << staleName << "\"，先拆再建";
            } else {
                std::cout << "[引擎] 检测到残留网络 \"" << staleName << "\"，先拆再建" << std::endl;
            }
            getSimulation()->deleteNetwork();
            models::PlatformRegistry::instance().clear();
        }

        // 实例化网络拓扑
        getSimulation()->setupNetwork(networkType);  // 创建系统模块及全部子模块

        // timeLimitSec <= 0：不设仿真时间上限，持续运行直到外部停止
        if (timeLimitSec > 0.0) {  // 调用方指定了时间上限
            getSimulation()->setSimulationTimeLimit(SimTime(timeLimitSec));  // 到点抛 cTerminationException
        }  // 无上限则跳过

        // 调用各模块 initialize()
        getSimulation()->callInitialize();  // 分 stage 调 cSimpleModule::initialize
        ctx.networkName = networkName;      // 记下本场网络名，restart 可沿用
        ctx.timeLimitSec = timeLimitSec;    // 记下上限，setTimeLimit / restart 会用
        return true;  // 搭建成功
    } catch (const std::exception &ex) {  // setup 或 initialize 失败
        ctx.lastError = ex.what();  // initialize 里抛的 cRuntimeError 也会到这里
        ctx.state = EngineState::Error;  // 标记错误状态
        return false;  // 返回失败
    }  // try-catch 结束
}  // setupNetwork 结束

/**
 * @brief 阻塞执行离散事件主循环直至停止或正常结束。
 *
 * 推进节奏由 EngineScheduler 交给 cSequentialScheduler / cRealTimeScheduler。
 * 阻塞运行离散事件主循环
 */
bool OmnetAdapter::run(EngineContext &ctx) {
    if (!(ready_)) {  // 尚未 initialize
        ctx.lastError = "OmnetAdapter not initialized";  // 记录未初始化错误
        ctx.state = EngineState::Error;  // 标记错误状态
        return false;  // 无法运行
    }  // 已初始化

    clearEngineStopRequest();     // 本场开始前清停止，避免立刻退出
    clearEnginePauseRequest();    // 同样清暂停
    if (consumeEngineHoldAtStart()) {  // startPaused：清完之后再停，第一件事件不会被取走
        requestEnginePause();
    }
    publishEngineClockHint(ctx.clockMode, ctx.realtimeScale);  // 导引头等模型读当前倍率
    ctx.setState(EngineState::Running, StateReason::Running);  // 对外显示正在跑
    bool ok = true;               // 循环本身崩溃时改 false，跳过 callFinish
    bool stoppedByUser = false;   // 因 requestStop 退出则为 true，打一句中文日志
    ctx.isolatedHandlerFaults = 0;
    ctx.lastHandlerFault.clear();
    ctx.lastCreatedModulePath.clear();

    try {  // 主循环与收尾
        while (!(isEngineStopRequested())) {  // 主线程 requestStop 后本循环结束
            if (isEnginePauseRequested()) {  // 暂停：不取事件，仿真时间冻结
                ctx.setState(EngineState::Paused, StateReason::Paused);  // 值没变不再通知
                if (scheduler_) {
                    scheduler_->flushPending();  // 暂停期间仍执行动态建/删模块
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));  // 避免空转占满 CPU
                continue;  // 不 takeNextEvent
            }  // 未暂停
            if (ctx.state == EngineState::Paused) {  // 刚从暂停恢复
                ctx.setState(EngineState::Running, StateReason::Resumed);  // 改回 Running
                if (scheduler_) {  // 实时调度器需重新锚定墙钟
                    scheduler_->executionResumed();  // 对应 cRealTimeScheduler::executionResumed
                }  // 无调度器则跳过
            }  // 状态已是 Running

            cEvent *event = getSimulation()->takeNextEvent();  // 交给当前子调度器
            if (!(event)) {  // 用户停止 / 暂停打断 waitUntil
                if (isEngineStopRequested()) {  // 停止请求
                    break;  // 退出主循环
                }  // 暂停打断 waitUntil
                std::this_thread::sleep_for(std::chrono::milliseconds(10));  // 稍后再取
                continue;  // 继续循环
            }  // 取到有效事件

            std::string moduleName;
            cMessage *msg = dynamic_cast<cMessage *>(event);
            if ((msg) && (msg->getArrivalModule())) {
                moduleName = msg->getArrivalModule()->getFullPath();
            } else if (getSimulation()->getContextModule()) {
                moduleName = getSimulation()->getContextModule()->getFullPath();
            } else {
                /* 其余情况保持原处理 */
            }
            simlogger::SimLogger::instance().context().updateSimulation(
                SIMTIME_DBL(getSimulation()->getSimTime()),
                static_cast<uint64_t>(getSimulation()->getEventNumber()), moduleName);

            try {
                simlogger::PerfStats::noteEventExecuted();  // 取出并执行的事件，含随后被隔离的那一次
                simrecord::Recorder::instance().setSimTimeSec(SIMTIME_DBL(event->getArrivalTime()));
                getSimulation()->executeEvent(event);  // 调目标模块 handleMessage
                simlogger::SimLogger::instance().context().updateSimulation(
                    SIMTIME_DBL(getSimulation()->getSimTime()),
                    static_cast<uint64_t>(getSimulation()->getEventNumber()), moduleName);
            } catch (cTerminationException &) {
                throw;  // 时间上限 / endSimulation：仍当正常结束
            } catch (const std::exception &ex) {
                simlogger::PerfStats::noteHandlerIsolated();  // 本事件失败，后面的事件继续
                ++ctx.isolatedHandlerFaults;
                ctx.lastHandlerFault = ex.what();
                if (simlogger::SimLogger::instance().isInitialized()) {
                    SIM_ERROR(simlogger::LogCategory::Event)
                        << "事件处理器异常已隔离: t=" << getSimulation()->getSimTime()
                        << " 原因=" << ex.what();
                } else {
                    std::cout << "事件处理器异常已隔离: t=" << getSimulation()->getSimTime()
                              << " 原因=" << ex.what() << std::endl;
                }
                getSimulation()->setGlobalContext();  // 避免抛错后 context 残留
            }
        }  // 主循环因停止请求退出
        stoppedByUser = true;  // while 因停止标志退出，不是时间上限
        std::cout << "收到停止请求，当前仿真时间=" << getSimulation()->getSimTime()  // 打印停止时的仿真时间
                  << " 秒" << std::endl;  // 续写单位并换行
    } catch (cTerminationException &ex) {  // 正常终止（时间上限或 endSimulation）
        std::cout << "仿真正常结束: " << ex.what() << std::endl;  // 时间上限或模块 endSimulation
    } catch (const std::exception &ex) {  // 循环本身（非单事件）出错
        ok = false;                     // 下面不再 callFinish / deleteNetwork 的成功路径
        ctx.lastError = ex.what();  // 保存异常信息
        ctx.state = EngineState::Error;  // 标记错误状态
        std::cout << "错误: " << ex.what() << std::endl;  // 向控制台打印错误
    }  // try-catch 结束

    if (ok) {  // 未发生运行异常
        try {  // 正常收尾：finish 与拆网
            // 调用各模块 finish()，然后拆除网络
            getSimulation()->callFinish();  // 各模块打印统计、从名册注销
        } catch (const std::exception &ex) {  // finish 阶段失败
            ctx.lastError = ex.what();  // 保存异常信息
            ctx.state = EngineState::Error;  // 标记错误状态
            return false;  // 网络可能半拆，交给上层 stop(shutdown)
        }  // finish 成功
        getSimulation()->deleteNetwork();  // 删除系统模块树（含动态导弹）
        ctx.state = EngineState::Stopped;  // 标记已停止
        if (stoppedByUser) {  // 用户主动停止
            std::cout << "仿真引擎已按用户请求停止。" << std::endl;  // 打印用户停止提示
        }  // 非用户停止则静默
    }  // ok 为 false 则跳过收尾
    return ok;  // true=正常结束或用户停止；false=Error
}  // run 结束

/**
 * @brief 置位全局停止请求标志。
 * 请求停止事件循环
 */
void OmnetAdapter::requestStop(void) {
    requestEngineStop();  // EngineContext.h 里的原子标志，run() while 读取
}  // requestStop 结束

/**
 * @brief 置位全局暂停请求标志。
 * 请求暂停事件循环
 */
void OmnetAdapter::requestPause(void) {
    requestEnginePause();  // 置位全局暂停标志
}  // requestPause 结束

/**
 * @brief 清除全局暂停请求标志。
 * 清除暂停请求
 */
void OmnetAdapter::resume(void) {
    clearEnginePauseRequest();  // 下一圈 while 不再 sleep
    if (scheduler_) {  // 实时模式需把当前 simTime 钉回墙钟
        scheduler_->executionResumed();  // cRealTimeScheduler::executionResumed
    }  // 无调度器则只清标志
}  // resume 结束

/**
 * @brief 把 ClockMode 同步到子调度器
 */
void OmnetAdapter::applyClockMode(EngineContext & /*ctx*/) {
    if (scheduler_) {  // 已安装 EngineScheduler
        scheduler_->onClockChanged();  // 改倍率并重新锚定
    }  // 尚未 initialize 则下次 startRun 会读 ctx
}  // applyClockMode 结束

/**
 * @brief 由仿真线程写入 FES
 */
bool OmnetAdapter::injectAt(const std::string &modulePath, const std::string &msgName,  // 注入事件
                            double simTimeSec, EngineContext &ctx) {
    if (!(scheduler_)) {  // 内核未就绪
        ctx.lastError = "OmnetAdapter not initialized";  // 记录错误
        return false;  // 无法注入
    }  // 调度器可用
    PendingInject inj;  // 排队，避免跨线程直接改 FES
    inj.modulePath = modulePath;  // 目标 simple 模块路径
    inj.msgName = msgName;        // 自消息名
    inj.simTimeSec = simTimeSec;  // 到达仿真时刻
    scheduler_->queueInject(std::move(inj));  // takeNextEvent 前 flush
    return true;  // 已入队
}  // injectAt 结束

bool OmnetAdapter::injectData(const std::string &modulePath, const std::string &msgName,
                              const std::map<std::string, std::string> &fields, double simTimeSec,
                              EngineContext &ctx) {
    if (!(scheduler_)) {
        ctx.lastError = "OmnetAdapter not initialized";
        return false;
    }
    PendingInject inj;
    inj.modulePath = modulePath;
    inj.msgName = msgName;
    inj.simTimeSec = simTimeSec;
    inj.fields = fields;
    inj.withPayload = true;
    scheduler_->queueInject(std::move(inj));
    return true;
}

bool OmnetAdapter::injectData(const std::string &modulePath, const std::string &msgName,
                              std::uint32_t typeId, const void *data, std::size_t size,
                              double simTimeSec, EngineContext &ctx) {
    if (!(scheduler_)) {
        ctx.lastError = "OmnetAdapter not initialized";
        return false;
    }
    if ((size > 0) && (!(data))) {
        ctx.lastError = "injectData blob: data is null";
        return false;
    }
    if ((typeId == 0) && (size != 0)) {
        ctx.lastError = "injectData blob: typeId 0 requires empty payload";
        return false;
    }
    if ((typeId != 0) && (size == 0)) {
        ctx.lastError = "injectData blob: typeId requires payload bytes";
        return false;
    }
    PendingInject inj;
    inj.modulePath = modulePath;
    inj.msgName = msgName;
    inj.simTimeSec = simTimeSec;
    inj.typeId = typeId;
    inj.withPayload = true;
    inj.binary = true;
    if (size > 0) {
        const std::uint8_t *begin = static_cast<const std::uint8_t *>(data);
        inj.bytes.assign(begin, begin + size);
    }
    scheduler_->queueInject(std::move(inj));
    return true;
}

namespace {

PendingEventInfo describeEvent(cEvent *ev) {
    PendingEventInfo info;
    info.simTimeSec = 0.0;
    info.priority = 0;
    if (!(ev)) {
        return info;
    }
    info.simTimeSec = SIMTIME_DBL(ev->getArrivalTime());
    info.priority = ev->getSchedulingPriority();
    if (ev->getName()) {
        info.name = ev->getName();
    }
    cMessage *msg = dynamic_cast<cMessage *>(ev);
    if (msg) {
        cModule *mod = msg->getArrivalModule();
        if (mod) {
            info.modulePath = mod->getFullPath();
        }
    }
    return info;
}

}  // namespace

int OmnetAdapter::pendingEventCount(void) const {
    if ((!(ready_)) || (!(getSimulation())) || (!(getSimulation()->getFES()))) {
        return 0;
    }
    return getSimulation()->getFES()->getLength();
}

bool OmnetAdapter::peekNextEventTime(double *simTimeSec) const {
    if ((!(simTimeSec)) || (!(ready_)) || (!(getSimulation())) || (!(getSimulation()->getFES()))) {
        return false;
    }
    cEvent *ev = getSimulation()->getFES()->peekFirst();
    if (!(ev)) {
        return false;
    }
    *simTimeSec = SIMTIME_DBL(ev->getArrivalTime());
    return true;
}

std::vector<PendingEventInfo> OmnetAdapter::queryEvents(double tBeginSec, double tEndSec) {
    std::vector<PendingEventInfo> out;
    if ((!(ready_)) || (!(getSimulation())) || (!(getSimulation()->getFES()))) {
        return out;
    }
    cFutureEventSet *fes = getSimulation()->getFES();
    const int n = fes->getLength();
    for (int i = 0; i < n; ++i) {
        cEvent *ev = fes->get(i);
        if (!(ev)) {
            continue;
        }
        const double t = SIMTIME_DBL(ev->getArrivalTime());
        if ((t < tBeginSec) || (t > tEndSec)) {
            continue;
        }
        out.push_back(describeEvent(ev));
    }
    std::sort(out.begin(), out.end(), [](const PendingEventInfo &a, const PendingEventInfo &b) {
        if (a.simTimeSec != b.simTimeSec) {
            return a.simTimeSec < b.simTimeSec;
        }
        if (a.priority != b.priority) {
            return a.priority < b.priority;
        }
        return a.name < b.name;
    });
    return out;
}

int OmnetAdapter::cancelEvents(const std::string &modulePath, const std::string &msgName) {
    if ((!(ready_)) || (!(getSimulation())) || (!(getSimulation()->getFES()))) {
        return 0;
    }
    cFutureEventSet *fes = getSimulation()->getFES();
    fes->sort();
    std::vector<cMessage *> victims;
    const int n = fes->getLength();
    for (int i = 0; i < n; ++i) {
        cMessage *msg = dynamic_cast<cMessage *>(fes->get(i));
        if ((!(msg)) || (!(msg->isScheduled()))) {
            continue;
        }
        if ((!(msgName.empty())) && (msgName != (msg->getName() ? msg->getName() : ""))) {
            continue;
        }
        cModule *mod = msg->getArrivalModule();
        if (!(modulePath.empty())) {
            if ((!(mod)) || (modulePath != mod->getFullPath())) {
                continue;
            }
        }
        victims.push_back(msg);
    }
    int cancelled = 0;
    for (cMessage *msg : victims) {
        cSimpleModule *simple = dynamic_cast<cSimpleModule *>(msg->getArrivalModule());
        if (!(simple)) {
            continue;
        }
        getSimulation()->setContext(simple);
        simple->cancelEvent(msg);  // 移出 FES，不 delete
        getSimulation()->setGlobalContext();
        ++cancelled;
    }
    return cancelled;
}

std::vector<ModuleInfo> OmnetAdapter::listModules(const std::string &parentPath,
                                                  bool recursive) const {
    std::vector<ModuleInfo> out;
    if ((!(ready_)) || (!(getSimulation()))) {
        return out;
    }
    cModule *parent = findParentModule(getSimulation(), parentPath);
    if (!(parent)) {
        return out;
    }
    collectSubmodules(parent, recursive, &out);
    return out;
}

bool OmnetAdapter::moduleExists(const std::string &modulePath) const {
    if ((!(ready_)) || (!(getSimulation())) || (modulePath.empty())) {
        return false;
    }
    return getSimulation()->findModuleByPath(modulePath.c_str()) != nullptr;
}

bool OmnetAdapter::getModuleInfo(const std::string &modulePath, ModuleInfo *out) const {
    if ((!(out)) || (!(ready_)) || (!(getSimulation()))) {
        return false;
    }
    cModule *mod = getSimulation()->findModuleByPath(modulePath.c_str());
    if (!(mod)) {
        return false;
    }
    fillModuleInfo(mod, out);
    return true;
}

bool OmnetAdapter::createModule(const std::string &parentPath, const std::string &nedType,
                                const std::string &instanceName,
                                const std::map<std::string, std::string> &params,
                                EngineContext &ctx) {
    if (!(scheduler_)) {
        ctx.lastError = "OmnetAdapter not initialized";
        return false;
    }
    PendingModuleOp op;
    op.isCreate = true;
    op.parentPath = parentPath;
    op.nedType = nedType;
    op.instanceName = instanceName;
    op.params = params;
    scheduler_->queueModuleOp(std::move(op));  // 调用方不必起线程；仿真线程下一帧 flush
    return true;
}

bool OmnetAdapter::deleteModule(const std::string &modulePath, EngineContext &ctx) {
    if (!(scheduler_)) {
        ctx.lastError = "OmnetAdapter not initialized";
        return false;
    }
    PendingModuleOp op;
    op.isCreate = false;
    op.modulePath = modulePath;
    scheduler_->queueModuleOp(std::move(op));
    return true;
}

/**
 * @brief 更新上下文并设置内核仿真时间上限。
 * @param timeLimitSec >0 设上限；<=0 用 SimTime 最大值近似“清除”
 * 设置仿真时间上限
 */
bool OmnetAdapter::setTimeLimit(double timeLimitSec, EngineContext &ctx) {
    ctx.timeLimitSec = timeLimitSec;  // 先记在上下文，restart 会用
    if ((!(ready_)) || (!(getSimulation()))) {  // 尚未 setup 网络
        return true;  // 尚未 setup 也算成功：下次 setupNetwork 会读 ctx_.timeLimitSec
    }  // 仿真对象已就绪
    try {  // 调用内核设置上限
        if (timeLimitSec > 0.0) {  // 设有限上限
            getSimulation()->setSimulationTimeLimit(SimTime(timeLimitSec));  // 运行中改上限
        } else {  // 清除上限
            // 无上限：设一个极大值近似“清除”
            getSimulation()->setSimulationTimeLimit(SimTime::getMaxTime());  // 用最大 SimTime 近似无上限
        }  // 上限已更新
        return true;  // 设置成功
    } catch (const std::exception &ex) {  // 内核拒绝设置
        ctx.lastError = ex.what();  // 保存异常信息
        return false;  // 设置失败
    }  // try-catch 结束
}  // setTimeLimit 结束

/**
 * @brief 停止活动仿真、删除对象并执行 SHUTDOWN。
 *
 * 幂等：未 initialize 或已经 shutdown 则直接返回。
 * 关闭内核并释放仿真对象
 */
void OmnetAdapter::shutdown(void) {
    requestEngineStop();          // 若 run 仍在转，让它尽快退出
    clearEnginePauseRequest();    // 别卡在暂停 sleep
    if (!(ready_)) {  // 从未 initialize 或已 shutdown
        return;                   // 从未 initialize，或已经 shutdown 过
    }  // 需要执行 shutdown
    // deleteNetwork 要求对象仍是活动仿真；析构要求它已经不是活动仿真。
    cSimulation *dying = sim_;
    sim_ = nullptr;
    scheduler_ = nullptr;
    try {
        if (dying != nullptr) {
            if (dying->getSystemModule() != nullptr) {
                dying->deleteNetwork();
            }
            cSimulation::setActiveSimulation(nullptr);
            delete dying;
            dying = nullptr;
        }
    } catch (const std::exception &ex) {
        if (simlogger::SimLogger::instance().isInitialized()) {
            SIM_ERROR(simlogger::LogCategory::Event)
                << "关闭内核时仍抛异常（已吞，继续 SHUTDOWN）: " << ex.what();
        } else {
            std::cout << "关闭内核时仍抛异常（已吞，继续 SHUTDOWN）: " << ex.what() << std::endl;
        }
        cSimulation::setActiveSimulation(nullptr);
    }
    // 热卸载要在同一个进程里再 initialize，不能在这里拆掉模块注册。
    // 进程退出时由 simengine_release_runtime() 做这一次 SHUTDOWN。
    if ((!(g_preserveRuntime)) && (g_startupDone)) {
        CodeFragments::executeAll(CodeFragments::SHUTDOWN);  // 与 STARTUP 配对
        g_startupDone = false;
    }
    ready_ = false;                 // 再 start 必须重新 initialize
}  // shutdown 结束

/**
 * @brief 返回当前仿真时间（秒），未就绪时为 0。
 * 查询当前仿真时间（秒）
 */
double OmnetAdapter::simTimeSec(void) const {
    if ((!(ready_)) || (!(getSimulation()))) {  // 尚未 initialize 或无活动仿真
        return 0.0;  // 尚未 initialize
    }  // 仿真对象可用
    return SIMTIME_DBL(getSimulation()->getSimTime());  // 转成 double 秒
}  // simTimeSec 结束

bool OmnetAdapter::moduleOpsIdle(void) {
    return (!(scheduler_)) || (scheduler_->moduleOpsIdle());
}

}  // namespace adapter  // 结束 adapter 命名空间
}  // namespace simengine  // 结束 simengine 命名空间
