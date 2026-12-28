#pragma once  // 防止头文件重复包含

/**
 * @file LoadPump.h
 * @brief 【负载测试】cMessage 自消息泵模块声明。
 *
 * 本模块不模拟作战业务，只做一件事：把同一条 cMessage 反复 scheduleAt
 * 送进 OMNeT++ 未来事件集（FES），用来测量「仿真过程中处理 cMessage」的强度。
 *
 * 配套文件：
 *   LoadPump.cc                         —— 实现
 *   config/ned/tests/LoadPump.ned       —— simple 类型（包 simengine.tests）
 *   config/scenarios/LoadPumpScenario.ned —— network，给 SimulationEngine::start 用
 *
 * 控制方式：不走 omnetpp.ini。test_cmessage_load.exe 在 start 之前写全局
 * g_loadPump（目标次数 / 是否 1 秒模式），模块 initialize/handleMessage 读取。
 *
 * C++ 命名空间必须是 models，与 config/ned/package.ned 的 @namespace(models)
 * 以及 config/ned/tests/package.ned 一致，否则 NED 里的 simple LoadPump 找不到类。
 */

#include <omnetpp.h>  // cSimpleModule / cMessage / SimTime / endSimulation
#include <cstdint>    // std::uint64_t：事件计数可能超过 32 位 int

namespace models {  // 与 NED @namespace(models) 对齐

/**
 * @brief 宿主进程与 LoadPump 模块之间的控制块（同一进程、同一全局对象）。
 *
 * 仿真跑在 SimulationEngine 的工作线程里，测试 main 在启动前写入、结束后读取。
 * 不要在 handleMessage 高频路径里再加锁：本测试单线程泵事件，读写约定如下：
 *   - main 仅在 start() 之前写 targetCount / oneSecondMode，并把 handled 清零
 *   - 模块只在 handleMessage / finish 里改 handled
 */
struct LoadPumpControl {
    std::uint64_t targetCount;  ///< 固定次数模式：handleMessage 达到该值后 endSimulation()
    bool oneSecondMode;         ///< true=按墙钟跑满约 1 秒；false=按 targetCount 停
    std::uint64_t handled;      ///< 实际处理次数；finish() 写回，main 用来打印吞吐

    /** @brief 默认：10 万次、非 1 秒模式、计数为 0。 */
    LoadPumpControl(void) : targetCount(100000), oneSecondMode(false), handled(0) {}
};

/** @brief 进程内唯一控制块，定义在 LoadPump.cc。 */
extern LoadPumpControl g_loadPump;

/**
 * @brief 自消息泵：initialize 创建一条 cMessage，之后只重入 FES、不 new 新消息。
 *
 * 仿真生命周期：
 *   initialize()     —— 搭网后、跑事件前：new cMessage，scheduleAt(当前仿真时刻)
 *   handleMessage()  —— 每处理一次 +1；未到停条件则 scheduleAt(simTime()+1ps)
 *   finish()         —— 把 handled_ 写回 g_loadPump，并释放仍持有的消息
 *
 * 为何每次只加 1 皮秒：引擎 initialize 里 SimTime::setScaleExp(-12)，
 * 时间分辨率就是皮秒。用 0 延迟会堆在同一仿真时刻；用 1ps 既紧凑又让 FES 真正按时间排序。
 */
class LoadPump : public omnetpp::cSimpleModule {
public:
    virtual ~LoadPump(void) {}
protected:
    omnetpp::cMessage *tick_ = nullptr;  ///< 反复重用的自消息；删除后必须置空，避免 finish 二次释放
    std::uint64_t handled_ = 0;          ///< 本场仿真已处理次数（工作线程内）
    double wallStartSec_ = 0.0;          ///< initialize 时的墙钟秒，供 1 秒模式判断

    /** @brief 阶段 0 初始化：清计数、创建自消息并投入 FES。 */
    virtual void initialize(void) override;

    /**
     * @brief 处理一次自消息：计数，然后停机或再调度。
     * @param msg 本模块之前 scheduleAt 出去的那条 tick_（所有权在本函数）
     */
    virtual void handleMessage(omnetpp::cMessage *msg) override;

    /** @brief 仿真结束：回写统计并保证消息不再泄漏。 */
    virtual void finish(void) override;

    /** @brief 单调墙钟（秒）。不用 system_clock，避免校时把 1 秒测试拉长/缩短。 */
    static double wallNowSec(void);
};

}  // namespace models
