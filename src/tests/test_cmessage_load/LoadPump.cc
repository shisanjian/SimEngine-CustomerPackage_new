/**
 * @file LoadPump.cc
 * @brief 【负载测试】自消息泵实现：同一条 cMessage 反复进入未来事件集（FES）。
 *
 * 测量的是仿真内核路径，不是业务逻辑：
 *   new cMessage（仅一次）→ scheduleAt → takeNextEvent → executeEvent
 *   → handleMessage → scheduleAt → …
 *
 * 本 .cc 编进 test_cmessage_load.exe（不是 libsimengine.dll）。
 * Define_Module 把类注册到本进程的 OMNeT++ 类型表，NED simple LoadPump 才能实例化。
 * 因此必须用本测试 exe 启动 LoadPumpScenario；用 SimHost 启动会因 exe 里没有本模块而失败。
 */

#include "LoadPump.h"  // LoadPump / LoadPumpControl / g_loadPump

#include <chrono>  // std::chrono::steady_clock：墙钟 1 秒模式

using namespace omnetpp;  // cMessage、simTime、SimTime、endSimulation、Define_Module

namespace models {  // 与头文件、NED @namespace(models) 一致

LoadPumpControl g_loadPump;  // 测试 main 与模块共享的控制块（定义点）
/**
 * @brief 注册给 NED：simple LoadPump ↔ models::LoadPump
 */
Define_Module(LoadPump);

/**
 * @brief 取单调时钟的秒值，用作 1 秒模式的墙钟起点/比较。
 * @return 从时钟纪元起算的秒（double），两次相减即墙钟间隔
 */
double LoadPump::wallNowSec(void) {
    using Clock = std::chrono::steady_clock;  // 不受系统校时影响
    // time_since_epoch 转秒；只用于差值，绝对值无业务含义
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

/**
 * @brief 搭网完成后、第一件事件之前调用。
 *
 * 必须在这里创建消息：handleMessage 里再 new 会把「消息分配」算进负载，
 * 本测试要突出 FES 调度本身，所以整场仿真只 new 一次。
 */
void LoadPump::initialize(void) {
    handled_ = 0;                         // 本场从 0 开始（同一进程会跑两场：固定次数 + 1 秒）
    g_loadPump.handled = 0;               // 防止 main 读到上一场残留
    tick_ = new cMessage("loadPumpTick"); // 名字仅便于调试/日志，不参与计时
    wallStartSec_ = wallNowSec();         // 1 秒模式从 initialize 结束、即将跑事件时起算
    scheduleAt(simTime(), tick_);         // 当前仿真时刻立刻排进 FES，尽快进入 handleMessage
}

/**
 * @brief 每从 FES 取出本模块的自消息就进来一次。
 *
 * 停机条件二选一（由 main 事先写好 g_loadPump）：
 *   - 固定次数：handled_ 达到 targetCount
 *   - 1 秒模式：墙钟已过去 >= 1.0 秒
 * 停机时 delete 消息并 endSimulation()。不要 stop(true) 关内核——那是 main 在全部测试结束后才做。
 */
void LoadPump::handleMessage(cMessage *msg) {
    ++handled_;  // 先计数：停机那一次也算一次有效处理
    // 固定次数模式：oneSecondMode==false 且达到目标
    const bool stopByCount = (!(g_loadPump.oneSecondMode)) && (handled_ >= g_loadPump.targetCount);
    // 1 秒模式：用墙钟而不是仿真时间（Logical 下 10 万次仿真时间只有 100 纳秒量级）
    const bool stopByTime = (g_loadPump.oneSecondMode) && (wallNowSec() - wallStartSec_ >= 1.0);
    if ((stopByCount) || (stopByTime)) {
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;          // 本事件所有权在本函数，停机后不再 schedule，必须 delete
            doomedMsg = nullptr;
        }
        tick_ = nullptr;     // 告知 finish()：不要再 cancelAndDelete
        endSimulation();     // 抛 cTerminationException，OmnetAdapter::run 视为正常结束并 callFinish
        return;              // 不再把消息投回 FES
    }
    // 引擎时间分辨率是皮秒（OmnetAdapter::initialize 里 setScaleExp(-12)）
    // 每次 +1ps：FES 按时间排序仍生效，又尽量压低「空转等待」
    scheduleAt(simTime() + SimTime(1, SIMTIME_PS), msg);
}

/**
 * @brief 正常结束（含 endSimulation）时由内核调用。
 *
 * 把本场次数写回 g_loadPump，供 main 打印。若异常路径没走到 handleMessage 的 delete，
 * 这里负责把仍在 FES 或仅被模块持有的 tick_ 释放掉。
 */
void LoadPump::finish(void) {
    g_loadPump.handled = handled_;  // main 在 waitUntilIdle 返回后读取
    if ((tick_) && (tick_->isScheduled())) {
        cancelAndDelete(tick_);  // 还在 FES 里：必须先取消再删，不能直接 delete
        tick_ = nullptr;
    } else if (tick_) {
        delete tick_;  // 未调度、仅模块持有（本测试正常路径一般走不到）
        tick_ = nullptr;
    } else {
        /* 其余情况保持原处理 */
    }
}

}  // namespace models
