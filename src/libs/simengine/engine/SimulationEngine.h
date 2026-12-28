#pragma once

/**
 * @file SimulationEngine.h
 * @brief simengine.dll 的核心类：把 OMNeT++ 嵌进后台线程，供插件遥控。
 *
 * 调用顺序（EchoPlugin 就是这样）：
 *   initialize(argc,argv) → loadModels(ned目录) → startAsync(网络名, 时间上限)
 * 运行中：pause / resume / requestStop / changeScenario
 * 结束：requestStop → waitUntilIdle → stop
 *
 * 本类加锁保护 adapter_ 与 worker_；真正碰 OMNeT 内核的是 OmnetAdapter。
 */

#include "adapter/OmnetAdapter.h"
#include "engine/EngineContext.h"
#include "engine/Export.h"
#include "simapi/ISimulationControl.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace simfw {
class EventBus;
}

namespace simengine {

class SIMENGINE_API SimulationEngine {
public:
    /**
     * @brief 后台仿真线程结束时回调。
     * @param ok true=非 Error 结束（含时间上限、用户停止）；false=主循环抛错
     * @note 在工作线程里调用，不要在回调里再锁本引擎做重活。
     */
    using FinishedCallback = std::function<void(bool ok)>;

    /** @brief 构造：创建 OmnetAdapter，仿真线程尚未启动。 */
    SimulationEngine(void);
    /** @brief 析构：stop(true) 停线程并关闭 OMNeT 内核。 */
    ~SimulationEngine(void);

    /**
     * @brief 初始化 OMNeT 内核、时间分辨率、无 GUI 的 MinimalEnv。
     * @param argc 宿主 argc（可转给环境）
     * @param argv 宿主 argv
     * @return 失败时 ctx_.lastError 有原因
     */
    bool initialize(int argc, char **argv);

    /**
     * @brief 加载并解析一个 NED 源目录（含 package.ned 与各 .ned）。
     * @param nedFolder 如 config/ned（产物根下，与 bin 同级）
     */
    bool loadModels(const std::string &nedFolder);

    /**
     * @brief 阻塞启动：内部 startAsync 再 waitUntilIdle，直到仿真结束才返回。
     * @param networkName NED 网络全名或短名，如 simengine.scenarios.RadarScenario
     * @param timeLimitSec 仿真秒上限；0 表示不截断
     */
    bool start(const std::string &networkName, double timeLimitSec = 0.0);

    /** @brief 同步启动，并按 record 决定这次运行要不要单独开一个记录文件。 */
    bool start(const std::string &networkName, double timeLimitSec, const RecordLaunch &record);

    /**
     * @brief 异步启动：立刻返回，离散事件在 worker_ 线程跑。
     * @param networkName 空字符串则沿用 ctx_.networkName
     * @param timeLimitSec 传给 setupNetwork 的上限
     */
    bool startAsync(const std::string &networkName, double timeLimitSec = 0.0);

    /**
     * @brief 异步启动。record.enabled 时用时间戳和主题新建记录文件，这场结束时关掉。
     * 不录制时沿用两参数版本的行为。
     */
    bool startAsync(const std::string &networkName, double timeLimitSec, const RecordLaunch &record);

    /**
     * @brief 模型发布仿真事实用的总线，应是仿真宿主那条。回放不要传这条。
     * 外部记录插件订阅这条总线上的机动、探测、发射、命中。
     */
    void setEventBus(simfw::EventBus *bus);

    /** @brief 运行中请求回放。重发在回放自己的总线上，不碰本引擎的事件循环。 */
    bool requestReplay(const std::string &recordFile, double scale, double fromSimTimeSec);
    void stopReplay(void);
    bool isReplayPlaying(void) const;
    std::string replayLastError(void) const;
    std::string activeRecordFile(void) const;
    bool pauseRecording(void);
    bool resumeRecording(void);
    bool isRecordingPaused(void) const;
    /** @brief 仿真线程在跑时也可以调用。关回放不调用 requestStop。 */
    bool applyReplay(const ReplayChoice &choice);

    /**
     * @brief 异步搭网后停在仿真时间 0。返回时 isPaused 且 simTimeSec 为 0。
     * 动态加载用 createModule，全部完成用 waitUntilModulesLoaded，再 resume 才取事件。
     */
    bool startPaused(const std::string &networkName, double timeLimitSec);
    bool startPaused(const std::string &networkName, double timeLimitSec, const RecordLaunch &record);

    /**
     * @brief 等到已入队的动态创建/删除做完。仿真必须处于暂停。
     * timeoutMs <= 0 一直等；否则最多等这么多毫秒。
     */
    bool waitUntilModulesLoaded(int timeoutMs);

    /** @brief 请求暂停。未在跑时返回 false 并写 lastError。 */
    bool pause(void);
    /** @brief 清除暂停请求，主循环继续取事件。 */
    bool resume(void);
    /** @brief 非阻塞请求停止：先 resume 以免卡在暂停，再置停止标志。 */
    void requestStop(void);

    /**
     * @brief 停仿真线程并可选关闭内核。
     * @param shutdownKernel true：之后必须重新 initialize；false：可再 setupNetwork（restart 用）
     */
    void stop(bool shutdownKernel = true);

    /** @brief 阻塞直到 worker_ join 完成（或本来就没有线程）。 */
    void waitUntilIdle(void);

    /**
     * @brief 软停止（不关内核）后按原/新网络再 startAsync。
     * @param networkName 空=沿用当前网络名
     * @param timeLimitSec <0=沿用当前上限；其它同 start
     */
    bool restart(const std::string &networkName = std::string(),
                 double timeLimitSec = -1.0);

    /**
     * @brief 换场景：校验网络名非空后走 restart。
     * @param networkName 新的 NED network 名
     * @param timeLimitSec <0 沿用上限
     */
    bool changeScenario(const std::string &networkName, double timeLimitSec = -1.0);

    /**
     * @brief 设置仿真时间上限（可在运行中改）。
     * @param timeLimitSec <=0 表示尽量取消上限
     */
    bool setTimeLimit(double timeLimitSec);

    /**
     * @brief 实时倍率。1=墙钟同步；0=尽快跑。可运行中改，下一事件生效。
     * @param scale 必须 >= 0
     */
    bool setRealtimeScale(double scale);

    /**
     * @brief 逻辑 / 墙钟。可运行中改。
     */
    bool setClockMode(ClockMode mode);

    /** @brief 当前 ClockMode。 */
    ClockMode clockMode(void) const;

    /** @brief 当前 realtimeScale。 */
    double realtimeScale(void) const;

    /**
     * @brief 与 injectData 成对。injectAt 只有消息名；带字段用 injectData。
     * 插件用法、模型解析见 ISimulationControl.h 中 injectAt 的注释。
     */
    bool injectAt(const std::string &modulePath, const std::string &msgName, double simTimeSec);
    /**
     * @brief 与 injectAt 成对。向已有模块投递字符串键值，仿真线程写入 EngineInjectMessage。
     */
    bool injectData(const std::string &modulePath, const std::string &msgName,
                    const std::map<std::string, std::string> &fields, double simTimeSec);
    /**
     * @brief 二进制重载。说明、结构体限制和调用示例见 ISimulationControl 末尾的同名函数。
     */
    bool injectData(const std::string &modulePath, const std::string &msgName,
                    std::uint32_t typeId, const void *data, std::size_t size, double simTimeSec);

    int pendingEventCount(void) const;
    bool peekNextEventTime(double *simTimeSec) const;
    std::vector<PendingEventInfo> queryEvents(double tBeginSec, double tEndSec);
    int cancelEvents(const std::string &modulePath, const std::string &msgName);
    int isolatedHandlerFaults(void) const;

    std::vector<ModuleInfo> listModules(const std::string &parentPath, bool recursive) const;
    bool moduleExists(const std::string &modulePath) const;
    bool getModuleInfo(const std::string &modulePath, ModuleInfo *out) const;
    bool createModule(const std::string &parentPath, const std::string &nedType,
                      const std::string &instanceName,
                      const std::map<std::string, std::string> &params);
    bool deleteModule(const std::string &modulePath);
    std::string lastCreatedModulePath(void) const;

    using ModuleOpCallback = std::function<void(bool ok, simapi::ModuleOp op, std::string path,
                                                simapi::ModuleOpError errKind, std::string err)>;
    /** @brief 仿真线程 flush 完 create/delete 后回调（可空）。 */
    void setModuleOpCallback(ModuleOpCallback cb);

    /** @brief 注册仿真结束回调；传入空 function 则清空。 */
    void setFinishedCallback(FinishedCallback cb);

    /** @brief 当前 EngineState。 */
    EngineState state(void) const;
    /** @brief 是否正在 Running（未暂停）。 */
    bool isRunning(void) const;
    /** @brief 状态为 Paused，或暂停标志已置位。 */
    bool isPaused(void) const;
    /** @brief 后台线程仍在 run() 里。 */
    bool isBusy(void) const;
    /** @brief 当前仿真时间（秒）；内核未就绪则为 0。 */
    double simTimeSec(void) const;
    /** @brief 当前/最近网络名。 */
    std::string networkName(void) const;
    /** @brief 已加载的 NED 目录。 */
    std::string nedFolder(void) const;
    /** @brief 只读上下文（插件查询状态时用）。 */
    const EngineContext &context(void) const { return ctx_; }
    /** @brief 最近一次错误字符串。 */
    const std::string &lastError(void) const { return ctx_.lastError; }

private:
    /**
     * @brief 调用方必须已持有 mu_。创建 worker_ 跑 setupNetwork + run。
     * @return 已有 joinable 线程或网络名为空时 false
     */
    bool startAsyncUnlocked(const std::string &networkName, double timeLimitSec,
                            const RecordLaunch &record, bool holdAtZero);
    bool beginRunRecording(const std::string &scenarioName, const RecordLaunch &record);
    void endRunRecording(void);

    /** @brief 拷贝回调后在锁外调用，避免死锁。 */
    void notifyFinished(bool ok);

    EngineContext ctx_;                               ///< 共享运行上下文
    std::unique_ptr<adapter::OmnetAdapter> adapter_;  ///< OMNeT 内核封装
    mutable std::mutex mu_;                           ///< 保护 adapter_ / worker_ / finishedCb_
    std::thread worker_;                              ///< 仿真工作线程
    std::atomic<bool> simThreadActive_{false};        ///< run() 期间为 true
    FinishedCallback finishedCb_;                     ///< 可为空
    simfw::EventBus *recordBus_;                      ///< 模型发布事实的仿真总线；不拥有
    RecordLaunch recordLaunch_;                       ///< 最近一次成功启动时的录制选择，restart 沿用
    std::string activeRecordFile_;                    ///< 最近一次这场仿真打开的记录文件
};

}  // namespace simengine

/**
 * @brief 运行期卸下仿真引擎插件时调用。
 * 为 1 时，随后的 stop(true) 只拆掉这场仿真，不执行 OMNeT 的 SHUTDOWN，
 * 模块注册还在，同一个进程里可以再 initialize。
 * 进程退出前要调用 simengine_release_runtime()。
 */
extern "C" SIMENGINE_API void simengine_set_preserve_runtime(int on);

/** @brief 进程退出时执行一次 OMNeT SHUTDOWN。重复调用没有额外效果。 */
extern "C" SIMENGINE_API void simengine_release_runtime(void);
