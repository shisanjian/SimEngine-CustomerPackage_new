#pragma once

/**
 * @file ISimulationControl.h
 * @brief 仿真引擎插件对外“遥控器”接口（运行期可随时控制）
 *
 * 公共协议头：src/include/simapi/。控制类插件：
 *   findPlugin("simengine.core")
 *   → queryInterface(kSimulationControlIid)
 *   → startAsync / pause / resume / stop / restart / changeScenario ...
 *
 * IID 版本 2.11：injectData 增加 typeId + 字节块重载，与字符串键值共存。
 * 2.10 及更早的 IID 仍可 queryInterface。
 */

#include "simfw/Status.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace simengine {

/** @brief 对外暴露的仿真状态（与内部 EngineState 数值对应；用于 StateEvent.state）。 */
enum class SimulationState {
    Created = 0,     /**< 已创建，尚未初始化 */
    Initialized = 1, /**< 已初始化，可加载模型 / 启动 */
    Running = 2,     /**< 正在运行 */
    Paused = 3,      /**< 已暂停 */
    Stopped = 4,     /**< 已停止 */
    Error = 5        /**< 出错 */
};

/**
 * @brief 引擎状态迁移的原因码（StateEvent.message 的类型）。
 *
 * 数值只追加、不重排、不复用。None=0 对应原来的空串，Unknown=255 只给回放读到的越界字节。
 * 日志文本用 simapi::stateReasonName()，逐字还原原来的 snake_case；None 还原为空串。
 * 失败细节不放进本枚举，走 lastError() 或 ModuleOpResultEvent.detail。
 */
enum class StateReason : std::uint8_t {
    None = 0,                /**< 无原因（原空串） */
    Initialized = 1,         /**< initialized */
    Running = 2,             /**< running */
    Paused = 3,              /**< paused */
    Resumed = 4,             /**< resumed */
    Stopped = 5,             /**< stopped */
    KernelReady = 6,         /**< kernel_ready */
    KernelFailed = 7,        /**< kernel_failed */
    ModelsLoaded = 8,        /**< models_loaded */
    ModelsFailed = 9,        /**< models_failed */
    SimEndOk = 10,           /**< sim_end_ok */
    SimEndFail = 11,         /**< sim_end_fail */
    ClockLogical = 12,       /**< clock_logical */
    ClockWall = 13,          /**< clock_wall */
    SimStart = 14,           /**< sim_start */
    SimStartAsync = 15,      /**< sim_start_async */
    SimStartAsyncFail = 16,  /**< sim_start_async_fail */
    StopRequested = 17,      /**< stop_requested */
    Restart = 18,            /**< restart */
    ChangeScenario = 19,     /**< change_scenario */
    SimStartPaused = 20,     /**< sim_start_paused */
    PausedAtZero = 21,       /**< paused_at_zero */
    SimStartPausedFail = 22, /**< sim_start_paused_fail */
    Unknown = 255            /**< 未知/越界（进程内不应产生；仅回放或跨版本出现） */
};

/**
 * @brief 仿真时间如何推进（模型里始终是 simTime() 离散事件）。
 *
 * Logical → cSequentialScheduler：尽快按时间戳推进，不等墙钟
 * Wall    → cRealTimeScheduler（TunableRealTimeScheduler）：每个事件对齐墙钟，默认 1:1
 *
 * Wall 下 takeNextEvent 会 usleep，直到墙钟追上该事件的仿真时刻。
 * 模型算得慢、落后墙钟时，调度器跳过睡眠去追赶，不拉长 simTime，也不丢事件。
 */
enum class ClockMode {
    Logical = 0,  /**< 按各模型 scheduleAt 的时间戳尽快推进 */
    Wall = 1      /**< cRealTimeScheduler：与墙钟同步，默认 1:1 */
};

/**
 * @brief FES 中一条尚未执行的事件（范围查询结果）。
 *
 * 查询/取消会碰到未来事件集：运行中请先 pause，避免与工作线程并发改堆。
 */
struct PendingEventInfo {
    double simTimeSec;     /**< 到达仿真时刻（秒） */
    int priority;          /**< schedulingPriority，越小越先 */
    std::string name;      /**< cMessage 名字 */
    std::string modulePath; /**< 到达模块 getFullPath()；非消息事件可为空 */
};

/**
 * @brief 网络树中一个模块（compound 或 simple）。
 */
struct ModuleInfo {
    std::string path;       /**< getFullPath()，如 CombatScenario.probe */
    std::string name;       /**< 实例名 */
    std::string nedType;    /**< NED 类型全名 */
    std::string parentPath; /**< 父模块路径；网络根的父为空 */
    int id;                 /**< OMNeT 模块 id */
    bool isSimple;          /**< true=simple，false=compound/network */

    ModuleInfo(void) : id(0), isSimple(false) {}
};

/** @brief 时钟模式可读名。 */
inline const char *clockModeName(ClockMode mode) {
    switch (mode) {
    case ClockMode::Logical:
        return "logical";
    case ClockMode::Wall:  /* 共用分支 */
    default:
        return "wall";
    }
}

/**
 * @brief 一次仿真要不要录制。enabled 为 false 时这次启动不写记录文件。
 * 每次启动各自生成一个文件，文件名带这次的墙钟时间戳和主题描述。
 */
struct RecordLaunch {
    bool enabled;              /**< true 才为这次运行打开新的记录文件 */
    std::string topic;         /**< 录制主题描述，写入文件名和运行摘要 */
    std::string directory;     /**< 记录目录，空则用 records */
    std::string operatorName;  /**< 写入运行摘要的操作者，可空 */
    std::string runStorePath;  /**< 运行摘要文件，空则用目录下的 runs.txt */

    RecordLaunch(void) : enabled(false), directory("records") {}
};

/**
 * @brief 仿真过程中要不要打开回放。enabled 为 false 时停掉当前回放，仿真继续。
 * 重发只走回放自己的总线，不进正在跑的仿真，也不写入当前这场的 .srec。
 */
struct ReplayChoice {
    bool enabled;             /**< true 才按 recordFile 开始回放 */
    std::string recordFile;   /**< 已经封口的 .srec。enabled 为 true 时不能为空 */
    double scale;             /**< <=0 尽快；>0 时墙钟秒 = 仿真秒 / scale */
    double fromSimTimeSec;    /**< <0 从文件开头；>=0 从该仿真秒开始 */

    ReplayChoice(void) : enabled(false), scale(0.0), fromSimTimeSec(-1.0) {}
};

/**
 * @brief 仿真控制接口。
 */
class ISimulationControl {
public:
    /** @brief 虚析构，供插件通过接口指针安全销毁 */
    virtual ~ISimulationControl(void) {}

    // -------- 准备 --------
    /** @brief 初始化仿真内核（传入宿主 argc/argv） */
    virtual bool initialize(int argc, char **argv) = 0;
    /** @brief 加载主 NED Root（典型为产物根下 config/ned；同时加载 config/scenarios） */
    virtual bool loadModels(const std::string &nedFolder) = 0;

    // -------- 启动 --------
    /**
     * @brief 同步启动（阻塞直到停止或出错）。
     * @param timeLimitSec <=0 表示不设仿真时间上限
     */
    virtual bool start(const std::string &networkName, double timeLimitSec) = 0;

    /**
     * @brief 异步启动（立即返回；仿真在后台线程跑）。
     * 运行中可用 pause/resume/requestStop/changeScenario 等控制。
     */
    virtual bool startAsync(const std::string &networkName, double timeLimitSec) = 0;

    // -------- 运行期控制 --------
    /** @brief 暂停（循环空转等待，仿真时间不再推进）。 */
    virtual bool pause(void) = 0;

    /** @brief 从暂停恢复。 */
    virtual bool resume(void) = 0;

    /** @brief 请求停止（异步置位；配合 waitUntilIdle / stop）。 */
    virtual void requestStop(void) = 0;

    /** @brief 请求停止并等待结束，必要时关闭内核。 */
    virtual void stop(void) = 0;

    /** @brief 阻塞直到仿真线程空闲（已停止或不在跑）。 */
    virtual void waitUntilIdle(void) = 0;

    /**
     * @brief 重启当前或指定场景（先停再异步开）。
     * @param networkName 空字符串表示沿用当前网络名
     * @param timeLimitSec <0 表示沿用当前时间上限；其它同 start
     */
    virtual bool restart(const std::string &networkName, double timeLimitSec) = 0;

    /**
     * @brief 切换场景（先停再按新网络异步启动）。
     * @param timeLimitSec <0 表示沿用当前时间上限
     */
    virtual bool changeScenario(const std::string &networkName, double timeLimitSec) = 0;

    /** @brief 运行中或下次启动设置仿真时间上限；<=0 表示不限制。 */
    virtual bool setTimeLimit(double timeLimitSec) = 0;

    /**
     * @brief 切换推进模式。可运行中改，下一事件生效。
     * Logical=cSequentialScheduler；Wall=cRealTimeScheduler。
     */
    virtual bool setClockMode(ClockMode mode) = 0;

    /** @brief 当前推进模式。 */
    virtual ClockMode clockMode(void) const = 0;

    /**
     * @brief 实时倍率（仅 Wall 有效）。1=1:1，2=两倍速，0.5=半速。
     * 传 0 视为切到 Logical。
     */
    virtual bool setRealtimeScale(double scale) = 0;

    /** @brief 当前实时倍率；Logical 时仍保留上次 Wall 倍率。 */
    virtual double realtimeScale(void) const = 0;

    /**
     * @brief injectAt / injectData：外部插件给模型投递消息（成对，请一起看）。
     *
     * injectAt：只有消息名，没有字段。仿真线程 new 一条普通 cMessage，模型只能看 getName()。
     * injectData：紧挨在下面。带字符串键值，仿真线程 new EngineInjectMessage。
     * 带数据请用 injectData，不要用 injectAt。
     *
     * 两条都是入队，任意线程可调，下一帧由仿真线程 scheduleAt。simTimeSec 早于当前时刻则改到现在。
     * 路径可以是 simple（EmptyNetwork.commander.core），也可以是平台外壳（EmptyNetwork.commander），
     * 外壳会投到里面的 core。
     *
     * 外部插件示例（EchoPlugin 在 resume 之后也调了一次）：
     * @code
     * std::map<std::string, std::string> fields;
     * fields["headingDegDelta"] = "30";   // 相对当前航向再转 30°
     * fields["speedMps"] = "220";
     * engine->injectData("EmptyNetwork.commander", "pluginSteer", fields,
     *                    engine->simTimeSec());
     * // 或发总线 InjectDataEvent，主题 simengine/inject_data，字段相同。
     * @endcode
     *
     * 模型解析示例（PlatformCore::applyPluginData / 组件 onInjectData）：
     * @code
     * EngineInjectMessage *inj = dynamic_cast<EngineInjectMessage *>(msg);
     * if (!inj) { ... }  // 不是插件数据
     * double deg = 0.0;
     * if (inj->fieldAsDouble("headingDegDelta", &deg)) {
     *     setHeadingDeg(headingDeg_ + deg);
     * }
     * if (inj->hasField("targetId")) {
     *     targetId_ = inj->field("targetId");
     * }
     * @endcode
     *
     * PlatformCore 已认识的键：latitude / longitude / altitudeM / headingDeg /
     * headingDegDelta / speedMps / alive / targetId / commandSuperior。
     * 其它模型覆盖 ComponentBase::onInjectData 自己读 fields()。这是改运行时状态，不是改 NED cPar。
     *
     * @param simTimeSec 到达仿真时刻；若早于当前 simTime 则改到现在
     */
    virtual bool injectAt(const std::string &modulePath, const std::string &msgName,
                          double simTimeSec) = 0;

    /**
     * @brief 与 injectAt 成对：带字段的投递。声明紧挨 injectAt。
     *
     * @param modulePath 目标模块全路径；平台外壳会投到 core
     * @param msgName    报文名字，日志/调试用，如 "pluginSteer"
     * @param fields     模型解释的键值。数字也写成字符串，如 "30"、"39.90"
     * @param simTimeSec 到达仿真时刻；早于当前时刻则改到现在
     *
     * 整包字节走本类末尾的同名重载（typeId + data + size），两条互不影响。
     */
    virtual bool injectData(const std::string &modulePath, const std::string &msgName,
                            const std::map<std::string, std::string> &fields,
                            double simTimeSec) = 0;

    /**
     * @brief 当前未来事件集中尚未执行的事件个数。
     * @note 运行中请先 pause。
     */
    virtual int pendingEventCount(void) const = 0;

    /**
     * @brief 下一件将执行事件的仿真时刻（秒）。
     * @param simTimeSec 非空时写入；队列空则不改并返回 false
     */
    virtual bool peekNextEventTime(double *simTimeSec) const = 0;

    /**
     * @brief 查询到达时刻落在 [tBeginSec, tEndSec] 内的未执行事件（闭区间）。
     * @note 内部会 FES sort，调用时请 pause。
     */
    virtual std::vector<PendingEventInfo> queryEvents(double tBeginSec,
                                                      double tEndSec) = 0;

    /**
     * @brief 取消尚未执行的自消息。
     * @param modulePath 到达模块全路径；空字符串表示不限模块
     * @param msgName    消息名；空字符串表示该范围内全部
     * @return 取消条数。只 cancelEvent，不 delete（模块成员指针仍有效，finish 里再 cancelAndDelete）
     * @note 运行中请先 pause。
     */
    virtual int cancelEvents(const std::string &modulePath, const std::string &msgName) = 0;

    /**
     * @brief 本场仿真中已被隔离的 handleMessage 异常次数（不停止后续事件）。
     */
    virtual int isolatedHandlerFaults(void) const = 0;

    /**
     * @brief 列出 parent 下的子模块。parentPath 空=网络根。
     * @param recursive true=整棵子树
     * @note 运行中请先 pause。
     */
    virtual std::vector<ModuleInfo> listModules(const std::string &parentPath,
                                                bool recursive) const = 0;

    /** @brief 路径（getFullPath）是否存在。 */
    virtual bool moduleExists(const std::string &modulePath) const = 0;

    /**
     * @brief 查单个模块。找不到返回 false，不改 *out。
     */
    virtual bool getModuleInfo(const std::string &modulePath, ModuleInfo *out) const = 0;

    /**
     * @brief 运行中在 parent 下 create NED 类型实例（compound 会 buildInside）。
     * @param parentPath 空=网络根
     * @param instanceName 空则自动 dyn_N
     * @param params finalizeParameters 前写入；键为 NED 参数名
     * @return 已入队为 true（尚未创建）；调度器未就绪为 false（见 lastError）
     *
     * 调用方不必 pause、也不必自建线程。任意线程可调用；内部入队，仿真线程下一帧 flush。
     * 成功后 lastCreatedModulePath() 才有路径；失败见 lastError。
     * 结果也可订阅 ModuleOpResultEvent（总线工作线程回调）。
     */
    virtual bool createModule(const std::string &parentPath, const std::string &nedType,
                              const std::string &instanceName,
                              const std::map<std::string, std::string> &params) = 0;

    /**
     * @brief 删除模块（递归）。不能删网络根。
     * 同样入队，下一帧 flush。调用方不必自建线程。返回值含义同 createModule。
     */
    virtual bool deleteModule(const std::string &modulePath) = 0;

    /** @brief 最近一次 create 在仿真线程 flush 成功后的全路径；尚未成功则为空。 */
    virtual std::string lastCreatedModulePath(void) const = 0;

    // -------- 查询 --------
    /** @brief 返回当前对外仿真状态 */
    virtual SimulationState simulationState(void) const = 0;
    /** @brief 是否正在运行（未暂停） */
    virtual bool isRunning(void) const = 0;
    /** @brief 是否处于暂停 */
    virtual bool isPaused(void) const = 0;
    /** @brief 后台仿真线程仍在 */
    virtual bool isBusy(void) const = 0;
    /** @brief 当前仿真时间（秒） */
    virtual double simTimeSec(void) const = 0;
    /** @brief 当前网络 / 场景名 */
    virtual std::string networkName(void) const = 0;
    /** @brief 当前 NED 模型目录 */
    virtual std::string nedFolder(void) const = 0;
    /** @brief 最近一次错误信息 */
    virtual const std::string &lastError(void) const = 0;

    /**
     * @brief 异步启动，并按 record 决定这次运行要不要单独录制。
     * 录制文件只收这场仿真写进来的事实。回放不写进这个文件。
     */
    virtual bool startAsync(const std::string &networkName, double timeLimitSec,
                            const RecordLaunch &record) = 0;

    /** @brief 同步启动，录制选项同 startAsync 的三参数版本。 */
    virtual bool start(const std::string &networkName, double timeLimitSec,
                       const RecordLaunch &record) = 0;

    /**
     * @brief 仿真运行过程中请求回放一个记录文件。
     * 重发到回放自己的总线，不进入仿真事件队列，也不写入当前录制。
     * @param scale <=0 尽快重发；>0 时墙钟秒 = 仿真秒 / scale
     * @param fromSimTimeSec <0 从文件开头；>=0 从该仿真秒开始
     */
    virtual bool requestReplay(const std::string &recordFile, double scale,
                               double fromSimTimeSec) = 0;

    /** @brief 结束当前回放。不影响正在跑的仿真。 */
    virtual void stopReplay(void) = 0;

    /** @brief 回放线程是否还在重发。 */
    virtual bool isReplayPlaying(void) const = 0;

    /** @brief 最近一次回放失败原因。成功请求后为空。 */
    virtual std::string replayLastError(void) const = 0;

    /** @brief 最近一次由仿真启动打开的记录文件。这次没开录制时保留上一场的路径。 */
    virtual std::string activeRecordFile(void) const = 0;

    /**
     * @brief 仿真跑着时暂停往这场记录文件里追加。仿真本身不暂停。
     * 插件自己的数据不走这个接口。
     */
    virtual bool pauseRecording(void) = 0;

    /** @brief 继续往当前这场的同一个记录文件追加。 */
    virtual bool resumeRecording(void) = 0;

    /** @brief 当前这场录制是否处于暂停追加。 */
    virtual bool isRecordingPaused(void) const = 0;

    /**
     * @brief 仿真运行过程中选择开或关回放。
     * 不暂停仿真，不停止当前录制。enabled 为 false 时只结束回放。
     */
    virtual bool applyReplay(const ReplayChoice &choice) = 0;

    /**
     * @brief 搭建网络后立刻停住，仿真时间保持 0，不执行任何事件。
     * 返回 true 时 isPaused() 为真，simTimeSec() 为 0。
     * 之后用 createModule / deleteModule 动态加载模型，再 waitUntilModulesLoaded，最后 resume 才开始跑。
     * @param timeLimitSec <=0 表示不设仿真时间上限；上限在 resume 之后才生效
     */
    virtual bool startPaused(const std::string &networkName, double timeLimitSec) = 0;

    /**
     * @brief 同 startPaused，并按 record 决定这次停在时间 0 的场要不要录制。
     * 暂停期间入队的模型事实，要等 resume 之后模型真正推进才会写进来。
     */
    virtual bool startPaused(const std::string &networkName, double timeLimitSec,
                             const RecordLaunch &record) = 0;

    /**
     * @brief 阻塞到已入队的动态创建/删除都在仿真线程里做完。
     * 调用时仿真必须停着，这样等待期间仿真时间不会往前走。
     * @param timeoutMs <=0 一直等到做完；>0 为最长等待毫秒
     * @return 队列已空为 true。超时或当前没停在暂停上为 false，原因见 lastError
     */
    virtual bool waitUntilModulesLoaded(int timeoutMs) = 0;

    /**
     * @brief injectData 的二进制重载，与字符串键值版共存。声明在虚表末尾。
     *
     * 返回前把 data 的 size 个字节拷进队列。msgName 只用于日志，格式由 typeId 区分。
     * 调用见 EchoPlugin，接收见 PlatformCore::applyPluginData，结构体见 SteerBlob.h。
     *
     * @param modulePath 目标模块全路径；平台外壳会投到 core
     * @param msgName    报文名字，只用于日志。空串时仿真线程记成 "pluginData"
     * @param typeId     格式编号。0 只能配空包；非 0 必须带与该编号对应的结构体字节
     * @param data       结构体首地址。size 为 0 时可以为 nullptr
     * @param size       字节数，一般写 sizeof(结构体)
     * @param simTimeSec 到达仿真时刻；早于当前时刻则改到现在
     * @return 已入队为 true。调度器未就绪、data 为空但 size 大于 0、
     *         typeId 为 0 但 size 不为 0、typeId 非 0 但 size 为 0 时为 false，原因见 lastError
     */
    virtual bool injectData(const std::string &modulePath, const std::string &msgName,
                            std::uint32_t typeId, const void *data, std::size_t size,
                            double simTimeSec) = 0;
};

/** @brief queryInterface 接口 ID（2.11：injectData 增加 typeId + 字节块重载）。 */
static const char *kSimulationControlIid = "simengine.ISimulationControl/2.11";

/** @brief 旧 IID 仍然返回同一个接口指针。新方法加在虚表末尾。 */
static const char *kSimulationControlIid210 = "simengine.ISimulationControl/2.10";
static const char *kSimulationControlIid29 = "simengine.ISimulationControl/2.9";
static const char *kSimulationControlIid28 = "simengine.ISimulationControl/2.8";
static const char *kSimulationControlIid27 = "simengine.ISimulationControl/2.7";
static const char *kSimulationControlIid26 = "simengine.ISimulationControl/2.6";
static const char *kSimulationControlIid25 = "simengine.ISimulationControl/2.5";

}  // namespace simengine
