#pragma once



/**

 * @file EchoPlugin.h

 * @brief 示例控制插件 — 启动一场仿真并订阅状态；不阻塞、不决定宿主退出

 *

 * 订阅：StateEvent、HeartbeatEvent

 * 发布：EchoAckEvent

 * 引擎启停/重启也可由其它持有 ISimulationControl 的插件完成。

 */



#include "simfw/EventBus.h"

#include "simfw/IPlugin.h"

#include "simapi/BusEvents.h"

#include "simapi/ISimulationControl.h"

#include "simapi/monitor_api.h"

#include <atomic>
#include <future>
#include <string>



namespace sample {



class EchoPlugin : public simfw::IPlugin {

public:

    /** @brief 构造示例控制插件 */

    EchoPlugin(void);

    /** @brief 虚析构 */

    virtual ~EchoPlugin(void);



    /** @brief 返回插件唯一标识 */

    virtual const char *id(void) const override { return "sample.echo"; }

    /** @brief 返回当前插件生命周期状态 */

    virtual simfw::PluginState state(void) const override { return state_; }



    /** @brief 装载阶段：保存宿主上下文 */

    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override;

    /** @brief 初始化：订阅引擎 State / Heartbeat 事件 */

    virtual simfw::Result onInit(void) override;

    /** @brief 启动：先停在时间 0，加载示例模型后再让仿真跑起来 */

    virtual simfw::Result onStart(void) override;

    /** @brief 停止：宿主卸载时请求引擎停机 */

    virtual simfw::Result onStop(void) override;

    /** @brief 卸载：取消总线订阅并清空上下文 */

    virtual simfw::Result onUnload(void) override;



private:

    /** @brief 处理引擎状态事件并发布回执 */

    void onEngineState(const simapi::StateEvent &ev);

    /** @brief 从宿主参数解析 NED 目录、网络名与时间上限 */

    void resolveScenario(std::string *nedFolder, std::string *networkName,

                         double *timeLimitSec) const;

    /** @brief 查找 simengine.core 并取得 ISimulationControl */

    simengine::ISimulationControl *acquireEngine(void) const;

    /** @brief 初始化、加载 NED，并停在仿真时间 0 */

    simfw::Result runSimulation(void);

    /**
     * @brief 【示例】空网络停在时间 0 时，按 CombatScenario.ned 动态创建三架飞机，再 resume。
     * 必须在 startPaused(EmptyNetwork) 成功之后调用。
     * resume 之后有 injectData 示例：给 commander 传 headingDegDelta / speedMps。
     */
    simfw::Result loadModelsThenRun(void);

    /** @brief Wall 示例：运行中交替用 setRealtimeScale 与总线 ClockModeEvent 切倍率 */

    void startWallScaleDemo(void);

    /** @brief 停止倍率演示任务（宿主线程池） */

    void stopWallScaleDemo(void);

    /**
     * @brief 【动态模块示例】只调 ISimulationControl::createModule；后续由回执回调串起来。
     * 调用方不必 new 线程。
     */
    void startDynModuleDemo(void);
    void onModuleOpResult(const simapi::ModuleOpResultEvent &ev);
    void publishBusCreateB(void);
    bool pathEndsWith(const std::string &path, const char *name) const;



    simfw::IPluginContext *ctx_;                 /**< 宿主插件上下文指针 */

    simfw::PluginState state_;                   /**< 插件生命周期状态 */

    simengine::ISimulationControl *engine_;      /**< 已取得的仿真控制接口 */



    simfw::EventBus::Handle subState_;           /**< StateEvent 订阅句柄 */

    simfw::EventBus::Handle subHeartbeat_;       /**< HeartbeatEvent 订阅句柄 */

    std::atomic<bool> scaleDemoStop_;            /**< 通知倍率演示退出 */

    std::future<void> scaleDemoFut_;             /**< Wall 倍率演示：宿主线程池任务 */

    simfw::EventBus::Handle subModuleOp_;        /**< ModuleOpResultEvent：增删回执 */

    std::atomic<int> dynDemoStep_;               /**< 0=关 1=createA 2=delA 3=createB 4=delB */

    simapi::PluginHeartbeatSender healthBeat_;   /**< 状态监控心跳，id=sample.echo */

};



}  // namespace sample


