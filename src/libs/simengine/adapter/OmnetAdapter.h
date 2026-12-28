#pragma once

/**
 * @file OmnetAdapter.h
 * @brief OMNeT++ 内核适配：加载 NED、搭网、跑离散事件循环、停内核。
 *
 * 业务/插件不要直接 new cSimulation。一律经 SimulationEngine → 本类。
 * initialize 里换上 MinimalEnv（无 GUI、无 omnetpp.ini）。
 */

#include "engine/EngineContext.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace omnetpp {
class cSimulation;
class cEnvir;
}

namespace simengine {
namespace adapter {

class OmnetAdapter {
public:
    OmnetAdapter(void);
    ~OmnetAdapter(void);

    OmnetAdapter(const OmnetAdapter &) = delete;
    OmnetAdapter &operator=(const OmnetAdapter &) = delete;

    /**
     * @brief STARTUP 片段、皮秒时间分辨率、创建 MinimalEnv + cSimulation。
     * @param argc 转给 cEnvir
     * @param argv 转给 cEnvir
     * @param ctx  成功则 state=Initialized
     */
    bool initialize(int argc, char **argv, EngineContext &ctx);

    /**
     * @brief 加载主 NED Root（整棵 config/ned 一次），并附带场景/测试/插件 Root。
     * @param folder 主模型根；成功则写入 nedFolder
     */
    bool loadNedFolder(const std::string &folder, EngineContext &ctx);

    /**
     * @brief 按网络名实例化拓扑、可选时间上限、callInitialize。
     * @param networkName 如 simengine.scenarios.CombatScenario（短名 CombatScenario 亦可）
     * @param timeLimitSec >0 才 setSimulationTimeLimit
     * @param ctx 成功则写入 networkName / timeLimitSec
     */
    bool setupNetwork(const std::string &networkName, double timeLimitSec, EngineContext &ctx);

    /**
     * @brief 阻塞跑事件：调度器 takeNextEvent → executeEvent。
     * Logical / Wall 由 EngineScheduler 转发。
     */
    bool run(EngineContext &ctx);

    /** @brief 置位全局停止标志，run() 下一圈退出。 */
    void requestStop(void);
    /** @brief 置位暂停：run() 不再取事件，sleep 等待。 */
    void requestPause(void);
    /** @brief 清暂停标志并让实时调度器重新锚定。 */
    void resume(void);

    /** @brief 把 ctx 的 ClockMode / 倍率同步到官方调度器。 */
    void applyClockMode(EngineContext &ctx);
    /** @brief 与 injectData 成对：只入队消息名。 */
    bool injectAt(const std::string &modulePath, const std::string &msgName, double simTimeSec,
                  EngineContext &ctx);
    /** @brief 与 injectAt 成对：入队消息名和字符串键值。 */
    bool injectData(const std::string &modulePath, const std::string &msgName,
                    const std::map<std::string, std::string> &fields, double simTimeSec,
                    EngineContext &ctx);
    /**
     * @brief 二进制重载：入队前把 data 的 size 个字节拷进队列。
     * typeId 为 0 时 size 必须为 0；typeId 非 0 时 size 必须大于 0。
     */
    bool injectData(const std::string &modulePath, const std::string &msgName,
                    std::uint32_t typeId, const void *data, std::size_t size, double simTimeSec,
                    EngineContext &ctx);

    int pendingEventCount(void) const;
    bool peekNextEventTime(double *simTimeSec) const;
    std::vector<PendingEventInfo> queryEvents(double tBeginSec, double tEndSec);
    int cancelEvents(const std::string &modulePath, const std::string &msgName);

    std::vector<ModuleInfo> listModules(const std::string &parentPath, bool recursive) const;
    bool moduleExists(const std::string &modulePath) const;
    bool getModuleInfo(const std::string &modulePath, ModuleInfo *out) const;
    bool createModule(const std::string &parentPath, const std::string &nedType,
                      const std::string &instanceName, const std::map<std::string, std::string> &params,
                      EngineContext &ctx);
    bool deleteModule(const std::string &modulePath, EngineContext &ctx);

    /**
     * @brief 改仿真时间上限。
     * @param timeLimitSec >0 设上限；<=0 设为 SimTime::getMaxTime() 近似无上限
     */
    bool setTimeLimit(double timeLimitSec, EngineContext &ctx);

    /** @brief 删 cSimulation、执行 SHUTDOWN。之后必须重新 initialize。 */
    void shutdown(void);

    /** @brief 当前仿真时间秒；未就绪返回 0。 */
    double simTimeSec(void) const;

    /** @brief 动态创建/删除队列为空，且仿真线程没正在执行这一批。调度器未就绪时视为空。 */
    bool moduleOpsIdle(void);

private:
    bool ready_ = false;                  ///< initialize 成功且尚未 shutdown
    omnetpp::cSimulation *sim_ = nullptr; ///< 本类 new/delete 的活动仿真
    class EngineScheduler *scheduler_ = nullptr; ///< 由 cSimulation 拥有
};

}  // namespace adapter
}  // namespace simengine
