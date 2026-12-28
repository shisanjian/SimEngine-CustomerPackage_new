#pragma once

/**
 * @file SimEnginePlugin.h
 * @brief 仿真引擎插件：IPlugin + ISimulationControl(2.5)
 *
 * 发布：StateEvent / HeartbeatEvent / ModuleOpResultEvent
 * 订阅：EchoAckEvent、ClockModeEvent、CreateModuleEvent、DeleteModuleEvent、InjectDataEvent
 */

#include "engine/SimulationEngine.h"
#include "simfw/EventBus.h"
#include "simfw/IPlugin.h"
#include "simapi/BusEvents.h"
#include "simapi/ISimulationControl.h"
#include "simapi/monitor_api.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace simengine_plugin {

class SimEnginePlugin : public simfw::IPlugin, public simengine::ISimulationControl {
public:
    /** @brief 构造插件并注册引擎结束回调 */
    SimEnginePlugin(void);
    /** @brief 析构时确保停止仿真 */
    virtual ~SimEnginePlugin(void);

    /** @brief 返回插件唯一标识 */
    virtual const char *id(void) const override { return "simengine.core"; }
    /** @brief 返回当前插件生命周期状态 */
    virtual simfw::PluginState state(void) const override { return state_; }

    /** @brief 装载阶段：保存宿主上下文 */
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override;
    /** @brief 初始化：订阅 EchoAck / ClockMode 并发布初始状态 */
    virtual simfw::Result onInit(void) override;
    /** @brief 启动：标记插件为 Running */
    virtual simfw::Result onStart(void) override;
    /** @brief 停止：关闭引擎并更新状态 */
    virtual simfw::Result onStop(void) override;
    /** @brief 卸载：取消订阅并清空上下文 */
    virtual simfw::Result onUnload(void) override;
    /** @brief 按 IID 导出 ISimulationControl 接口 */
    virtual void *queryInterface(const char *iid) override;

    /** @brief 初始化仿真内核 */
    virtual bool initialize(int argc, char **argv) override;
    /** @brief 加载 NED 模型目录 */
    virtual bool loadModels(const std::string &nedFolder) override;
    /** @brief 同步启动指定网络场景 */
    virtual bool start(const std::string &networkName, double timeLimitSec) override;
    /** @brief 异步启动指定网络场景 */
    virtual bool startAsync(const std::string &networkName, double timeLimitSec) override;
    /** @brief 暂停正在运行的仿真 */
    virtual bool pause(void) override;
    /** @brief 从暂停状态恢复仿真 */
    virtual bool resume(void) override;
    /** @brief 异步请求停止仿真 */
    virtual void requestStop(void) override;
    /** @brief 停止仿真并等待结束 */
    virtual void stop(void) override;
    /** @brief 阻塞等待仿真线程空闲 */
    virtual void waitUntilIdle(void) override;
    /** @brief 重启当前或指定场景 */
    virtual bool restart(const std::string &networkName, double timeLimitSec) override;
    /** @brief 切换到新场景并异步启动 */
    virtual bool changeScenario(const std::string &networkName, double timeLimitSec) override;
    /** @brief 设置仿真时间上限 */
    virtual bool setTimeLimit(double timeLimitSec) override;
    /** @brief 设置实时倍率 */
    virtual bool setRealtimeScale(double scale) override;
    /** @brief 切换逻辑时钟 / 墙钟推进 */
    virtual bool setClockMode(simengine::ClockMode mode) override;
    /** @brief 当前推进模式 */
    virtual simengine::ClockMode clockMode(void) const override;
    /** @brief 当前实时倍率 */
    virtual double realtimeScale(void) const override;
    /**
     * @brief 与 injectData 成对。injectAt 只有消息名；带字段用 injectData。
     * 说明和示例见 ISimulationControl.h 里 injectAt 的注释。
     */
    virtual bool injectAt(const std::string &modulePath, const std::string &msgName,
                  double simTimeSec) override;
    /**
     * @brief 与 injectAt 成对。外部插件向模型传递键值数据。声明紧挨 injectAt。
     */
    virtual bool injectData(const std::string &modulePath, const std::string &msgName,
                    const std::map<std::string, std::string> &fields,
                    double simTimeSec) override;
    /**
     * @brief 二进制重载。调用说明见 ISimulationControl 末尾的同名函数。
     */
    virtual bool injectData(const std::string &modulePath, const std::string &msgName,
                    std::uint32_t typeId, const void *data, std::size_t size,
                    double simTimeSec) override;
    virtual int pendingEventCount(void) const override;
    virtual bool peekNextEventTime(double *simTimeSec) const override;
    virtual std::vector<simengine::PendingEventInfo> queryEvents(double tBeginSec,
                                                         double tEndSec) override;
    virtual int cancelEvents(const std::string &modulePath, const std::string &msgName) override;
    virtual int isolatedHandlerFaults(void) const override;
    virtual std::vector<simengine::ModuleInfo> listModules(const std::string &parentPath,
                                                   bool recursive) const override;
    virtual bool moduleExists(const std::string &modulePath) const override;
    virtual bool getModuleInfo(const std::string &modulePath, simengine::ModuleInfo *out) const override;
    virtual bool createModule(const std::string &parentPath, const std::string &nedType,
                      const std::string &instanceName,
                      const std::map<std::string, std::string> &params) override;
    virtual bool deleteModule(const std::string &modulePath) override;
    virtual std::string lastCreatedModulePath(void) const override;
    /** @brief 查询对外仿真状态 */
    virtual simengine::SimulationState simulationState(void) const override;
    /** @brief 是否正在运行 */
    virtual bool isRunning(void) const override;
    /** @brief 是否处于暂停 */
    virtual bool isPaused(void) const override;
    /** @brief 后台仿真线程是否仍忙 */
    virtual bool isBusy(void) const override;
    /** @brief 当前仿真时间（秒） */
    virtual double simTimeSec(void) const override;
    /** @brief 当前网络名称 */
    virtual std::string networkName(void) const override;
    /** @brief 当前 NED 目录 */
    virtual std::string nedFolder(void) const override;
    /** @brief 最近一次错误信息 */
    virtual const std::string &lastError(void) const override;
    virtual bool startAsync(const std::string &networkName, double timeLimitSec,
                    const simengine::RecordLaunch &record) override;
    virtual bool start(const std::string &networkName, double timeLimitSec,
               const simengine::RecordLaunch &record) override;
    virtual bool requestReplay(const std::string &recordFile, double scale,
                       double fromSimTimeSec) override;
    virtual void stopReplay(void) override;
    virtual bool isReplayPlaying(void) const override;
    virtual std::string replayLastError(void) const override;
    virtual std::string activeRecordFile(void) const override;
    virtual bool pauseRecording(void) override;
    virtual bool resumeRecording(void) override;
    virtual bool isRecordingPaused(void) const override;
    virtual bool applyReplay(const simengine::ReplayChoice &choice) override;
    /** @brief 搭网后停在仿真时间 0，不取事件。 */
    virtual bool startPaused(const std::string &networkName, double timeLimitSec) override;
    virtual bool startPaused(const std::string &networkName, double timeLimitSec,
                     const simengine::RecordLaunch &record) override;
    /** @brief 等到暂停期间入队的动态模块都创建或删除完。 */
    virtual bool waitUntilModulesLoaded(int timeoutMs) override;

private:
    /** @brief 向总线发布 StateEvent */
    void publishState(simengine::StateReason reason);
    /** @brief 向总线发布 HeartbeatEvent */
    void publishHeartbeat(uint64_t tick);
    /** @brief 将内部 EngineState 转为对外 SimulationState */
    static simengine::SimulationState toPublic(simengine::EngineState s);

    simfw::IPluginContext *ctx_;           /**< 宿主插件上下文指针 */
    simfw::PluginState state_;             /**< 插件生命周期状态 */
    simengine::SimulationEngine engine_;   /**< 内嵌仿真引擎实例 */
    simfw::EventBus::Handle subEchoAck_;   /**< EchoAckEvent 订阅句柄 */
    simfw::EventBus::Handle subClockMode_; /**< ClockModeEvent 订阅句柄 */
    simfw::EventBus::Handle subCreateMod_; /**< CreateModuleEvent 订阅句柄 */
    simfw::EventBus::Handle subDeleteMod_; /**< DeleteModuleEvent 订阅句柄 */
    simfw::EventBus::Handle subInjectData_; /**< InjectDataEvent 订阅句柄 */
    simfw::EventBus::Handle subMonitorTick_; /**< 监控节拍 simfw/monitor_tick */
    simapi::PluginHeartbeatSender healthBeat_; /**< 状态监控心跳，id=simengine.core */
};

}  // namespace simengine_plugin
