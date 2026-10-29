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
    SimEnginePlugin();
    /** @brief 析构时确保停止仿真 */
    virtual ~SimEnginePlugin();

    /** @brief 返回插件唯一标识 */
    const char *id() const override { return "simengine.core"; }
    /** @brief 返回当前插件生命周期状态 */
    simfw::PluginState state() const override { return state_; }

    /** @brief 装载阶段：保存宿主上下文 */
    simfw::Result onLoad(simfw::IPluginContext &ctx) override;
    /** @brief 初始化：订阅 EchoAck / ClockMode 并发布初始状态 */
    simfw::Result onInit() override;
    /** @brief 启动：标记插件为 Running */
    simfw::Result onStart() override;
    /** @brief 停止：关闭引擎并更新状态 */
    simfw::Result onStop() override;
    /** @brief 卸载：取消订阅并清空上下文 */
    simfw::Result onUnload() override;
    /** @brief 按 IID 导出 ISimulationControl 接口 */
    void *queryInterface(const char *iid) override;

    /** @brief 初始化仿真内核 */
    bool initialize(int argc, char **argv) override;
    /** @brief 加载 NED 模型目录 */
    bool loadModels(const std::string &nedFolder) override;
    /** @brief 同步启动指定网络场景 */
    bool start(const std::string &networkName, double timeLimitSec) override;
    /** @brief 异步启动指定网络场景 */
    bool startAsync(const std::string &networkName, double timeLimitSec) override;
    /** @brief 暂停正在运行的仿真 */
    bool pause() override;
    /** @brief 从暂停状态恢复仿真 */
    bool resume() override;
    /** @brief 异步请求停止仿真 */
    void requestStop() override;
    /** @brief 停止仿真并等待结束 */
    void stop() override;
    /** @brief 阻塞等待仿真线程空闲 */
    void waitUntilIdle() override;
    /** @brief 重启当前或指定场景 */
    bool restart(const std::string &networkName, double timeLimitSec) override;
    /** @brief 切换到新场景并异步启动 */
    bool changeScenario(const std::string &networkName, double timeLimitSec) override;
    /** @brief 设置仿真时间上限 */
    bool setTimeLimit(double timeLimitSec) override;
    /** @brief 设置实时倍率 */
    bool setRealtimeScale(double scale) override;
    /** @brief 切换逻辑时钟 / 墙钟推进 */
    bool setClockMode(simengine::ClockMode mode) override;
    /** @brief 当前推进模式 */
    simengine::ClockMode clockMode() const override;
    /** @brief 当前实时倍率 */
    double realtimeScale() const override;
    /**
     * @brief 与 injectData 成对。injectAt 只有消息名；带字段用 injectData。
     * 说明和示例见 ISimulationControl.h 里 injectAt 的注释。
     */
    bool injectAt(const std::string &modulePath, const std::string &msgName,
                  double simTimeSec) override;
    /**
     * @brief 与 injectAt 成对。外部插件向模型传递键值数据。声明紧挨 injectAt。
     */
    bool injectData(const std::string &modulePath, const std::string &msgName,
                    const std::map<std::string, std::string> &fields,
                    double simTimeSec) override;
    /**
     * @brief 二进制重载。调用说明见 ISimulationControl 末尾的同名函数。
     */
    bool injectData(const std::string &modulePath, const std::string &msgName,
                    std::uint32_t typeId, const void *data, std::size_t size,
                    double simTimeSec) override;
    int pendingEventCount() const override;
    bool peekNextEventTime(double *simTimeSec) const override;
    std::vector<simengine::PendingEventInfo> queryEvents(double tBeginSec,
                                                         double tEndSec) override;
    int cancelEvents(const std::string &modulePath, const std::string &msgName) override;
    int isolatedHandlerFaults() const override;
    std::vector<simengine::ModuleInfo> listModules(const std::string &parentPath,
                                                   bool recursive) const override;
    bool moduleExists(const std::string &modulePath) const override;
    bool getModuleInfo(const std::string &modulePath, simengine::ModuleInfo *out) const override;
    bool createModule(const std::string &parentPath, const std::string &nedType,
                      const std::string &instanceName,
                      const std::map<std::string, std::string> &params) override;
    bool deleteModule(const std::string &modulePath) override;
    std::string lastCreatedModulePath() const override;
    /** @brief 查询对外仿真状态 */
    simengine::SimulationState simulationState() const override;
    /** @brief 是否正在运行 */
    bool isRunning() const override;
    /** @brief 是否处于暂停 */
    bool isPaused() const override;
    /** @brief 后台仿真线程是否仍忙 */
    bool isBusy() const override;
    /** @brief 当前仿真时间（秒） */
    double simTimeSec() const override;
    /** @brief 当前网络名称 */
    std::string networkName() const override;
    /** @brief 当前 NED 目录 */
    std::string nedFolder() const override;
    /** @brief 最近一次错误信息 */
    const std::string &lastError() const override;
    bool startAsync(const std::string &networkName, double timeLimitSec,
                    const simengine::RecordLaunch &record) override;
    bool start(const std::string &networkName, double timeLimitSec,
               const simengine::RecordLaunch &record) override;
    bool requestReplay(const std::string &recordFile, double scale,
                       double fromSimTimeSec) override;
    void stopReplay() override;
    bool isReplayPlaying() const override;
    std::string replayLastError() const override;
    std::string activeRecordFile() const override;
    bool pauseRecording() override;
    bool resumeRecording() override;
    bool isRecordingPaused() const override;
    bool applyReplay(const simengine::ReplayChoice &choice) override;
    /** @brief 搭网后停在仿真时间 0，不取事件。 */
    bool startPaused(const std::string &networkName, double timeLimitSec) override;
    bool startPaused(const std::string &networkName, double timeLimitSec,
                     const simengine::RecordLaunch &record) override;
    /** @brief 等到暂停期间入队的动态模块都创建或删除完。 */
    bool waitUntilModulesLoaded(int timeoutMs) override;

private:
    /** @brief 向总线发布 StateEvent */
    void publishState(const char *msg);
    /** @brief 向总线发布 HeartbeatEvent */
    void publishHeartbeat(unsigned long long tick);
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
