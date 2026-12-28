#pragma once

/**
 * @file EngineSession.h
 * @brief 让多条验收用例共用同一个仿真内核。
 *
 * 一个测试进程里只初始化一次 OMNeT。每条用例换一个网络名字重新开始。
 * NED 放在编译时给定的 ACC_DATA_DIR 下面的 ned 目录，不加载产品的 config/ned，
 * 避免和验收探针的包名撞在一起。
 */

#include "AcceptanceProbe.h"          // 探针记下的事件名字和时间
#include "engine/SimulationEngine.h"  // 被测的仿真引擎

#include <chrono>   // 等待截止时间
#include <mutex>    // 拷贝探针记录时加锁
#include <string>   // 错误原因和模块路径
#include <thread>   // 等待时每次睡几毫秒
#include <vector>   // 拷贝出来的事件名单

namespace acctest {

/**
 * @brief 进程里唯一的引擎，以及它有没有准备好。
 */
struct EngineHolder {
    simengine::SimulationEngine engine;  // 仿真内核。整个进程共用这一份
    bool ready = false;                  // true 表示 initialize 和加载 NED 都成功了
    std::string error;                   // 最近一次失败原因，断言失败时打印它
};

/**
 * @brief 取出进程内唯一的引擎持有者。
 * @return 第一次调用时创建，之后一直是同一个对象。
 */
inline EngineHolder &engineHolder(void) {
    static EngineHolder holder;  // 函数内静态对象，整个进程只有一份
    return holder;
}

/**
 * @brief 初始化内核并加载验收 NED。已经成功过就直接返回。
 * @return 内核可用时返回 true。失败时原因留在 holder.error。
 */
inline bool ensureEngine(void) {
    EngineHolder &holder = engineHolder();
    if (holder.ready) {                              // 前面的用例已经初始化过
        return true;
    }
    char arg0[10] = "acc_gtest";                       // 给内核一个程序名，验收用例不用真正的命令行
    char *argv[2] = {arg0, nullptr};                  // 参数到此结束
    if (!(holder.engine.initialize(1, argv))) {        // 创建嵌入式仿真环境
        holder.error = holder.engine.lastError();
        return false;
    }
    const std::string ned = std::string(ACC_DATA_DIR) + "/ned";  // 验收网络所在目录
    if (!(holder.engine.loadModels(ned))) {            // 读 NED，不读产品模型目录
        holder.error = holder.engine.lastError();
        return false;
    }
    holder.ready = true;                             // 后面的用例不用再初始化
    return true;
}

/**
 * @brief 反复询问引擎，直到条件成立或超时。
 * @param pred 条件函数。例如“已经暂停”或“已经空闲”。
 * @param seconds 最多等多少秒。
 * @return 条件在时限内成立返回 true，超时返回 false。
 */
inline bool waitUntil(bool (*pred)(simengine::SimulationEngine &), double seconds) {
    const auto deadline = std::chrono::steady_clock::now() +                         // 从现在起算的截止点
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(seconds));
    simengine::SimulationEngine &engine = engineHolder().engine;
    while (!(pred(engine))) {                                                          // 条件还没成立就继续等
        if (std::chrono::steady_clock::now() > deadline) {
            return false;                                                            // 超时
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));                   // 让出 5 毫秒，避免空转占满 CPU
    }
    return true;
}

/**
 * @brief 判断引擎是不是处于暂停。
 * @param engine 要询问的引擎。
 * @return 已暂停时返回 true。
 */
inline bool pausedPred(simengine::SimulationEngine &engine) { return engine.isPaused(); }

/**
 * @brief 判断引擎是不是已经没有正在跑的仿真。
 * @param engine 要询问的引擎。
 * @return 不忙时返回 true。逻辑时钟下，事件跑完就会变成不忙。
 */
inline bool idlePred(simengine::SimulationEngine &engine) { return !(engine.isBusy()); }

/**
 * @brief 清掉上一场探针记下的名字、时间和性能数字。
 *
 * 模块自己的 initialize 里还会再清一次。这里先清，避免测试在新网络启动前读到旧数据。
 */
inline void resetTrace(void) {
    std::lock_guard<std::mutex> lock(models::g_acceptance.mu);  // 仿真线程也可能在写这份记录
    models::g_acceptance.modulePath.clear();
    models::g_acceptance.names.clear();
    models::g_acceptance.times.clear();
    models::g_acceptance.boomCount = 0;
    models::g_acceptance.pumpCount = 0;
    models::g_acceptance.singleMaxUs = 0;
    models::g_acceptance.batchUs = 0;
    models::g_acceptance.finished = false;
}

/**
 * @brief 停掉上一场，再按指定时钟启动一个网络。
 * @param network NED 里的网络名字，例如 "AcceptanceQuery"。
 * @param mode Logical 表示尽快跑完仿真时间；Wall 表示按墙钟和倍率推进。
 * @param scale 墙钟倍率。逻辑时钟时这个参数不使用。
 * @return 网络已经开始异步运行时返回 true。
 */
inline bool beginNetwork(const char *network, simengine::ClockMode mode, double scale) {
    if (!(ensureEngine())) {                               // 内核还没准备好就先准备
        return false;
    }
    simengine::SimulationEngine &engine = engineHolder().engine;
    // 上一场结束时，工作线程已经退出，isBusy() 会变成 false，
    // 但线程对象还没被收走。这时再 startAsync 会报 simulation already busy。
    // 所以每场开始前都请求停止，并等到线程收走。这里不修改 SimulationEngine。
    engine.requestStop();
    engine.waitUntilIdle();
    resetTrace();                                        // 清掉上一场的事件记录
    if (mode == simengine::ClockMode::Wall) {            // 墙钟模式要先设倍率
        if (!(engine.setRealtimeScale(scale))) {
            engineHolder().error = engine.lastError();
            return false;
        }
    } else if (!(engine.setClockMode(simengine::ClockMode::Logical))) {  // 逻辑时钟尽快推进
        engineHolder().error = engine.lastError();
        return false;
    } else {
        /* 其余情况保持原处理 */
    }
    if (!(engine.startAsync(network, 0.0))) {              // 0.0 表示不另加时间上限，由网络自己结束
        engineHolder().error = engine.lastError();
        return false;
    }
    return true;
}

/**
 * @brief 把探针记下的事件名字和时间拷贝出来。
 * @param names 不为空时写入事件名字。不需要名字时传空指针。
 * @param times 不为空时写入对应的仿真秒。不需要时间时传空指针。
 */
inline void copyTrace(std::vector<std::string> *names, std::vector<double> *times) {
    std::lock_guard<std::mutex> lock(models::g_acceptance.mu);  // 拷贝期间仿真线程不能同时改
    if (names) {
        *names = models::g_acceptance.names;
    }
    if (times) {
        *times = models::g_acceptance.times;
    }
}

/**
 * @brief 读取探针模块的全路径。
 * @return 路径字符串。还没有模块初始化时为空，取消事件和注入事件都需要它。
 */
inline std::string modulePath(void) {
    std::lock_guard<std::mutex> lock(models::g_acceptance.mu);
    return models::g_acceptance.modulePath;
}

}  // namespace acctest
