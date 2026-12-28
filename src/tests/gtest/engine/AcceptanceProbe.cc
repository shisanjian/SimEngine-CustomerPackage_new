/**
 * @file AcceptanceProbe.cc
 * @brief 按 NED 参数把协议里的调度场景落到未来事件集上。
 *
 * 测试线程不直接碰 OMNeT。需要暂停时，本模块调用 requestEnginePause，
 * 测试线程看到 isPaused 后再查询、取消或改倍率。
 * 这个类只编进验收测试程序，不进产品库。
 */

#include "AcceptanceProbe.h"       // 类声明和进程内的记录结构

#include "engine/EngineContext.h"  // requestEnginePause，让测试线程能看到暂停

#include <chrono>      // 量单次处理和一批事件花了多少微秒
#include <stdexcept>   // boom 事件故意抛出的异常

using namespace omnetpp;  // cMessage、simTime、scheduleAt、SimTime

namespace models {

/** @brief 测试线程和仿真线程共用的记录。仿真线程写，测试线程在暂停或结束后读。 */
AcceptanceTrace g_acceptance;

/** @brief 向 OMNeT 注册这个简单模块，NED 里才能按类名创建它。 */
Define_Module(AcceptanceProbe);

/**
 * @brief 记下一次已经执行的事件。
 * @param name 消息名，例如 "early"。
 * @param simTimeSec 执行时的仿真秒。
 */
void AcceptanceProbe::record(const std::string &name, double simTimeSec) {
    std::lock_guard<std::mutex> lock(g_acceptance.mu);  // 测试线程可能同时在拷贝
    g_acceptance.names.push_back(name);                 // 按实际执行顺序追加
    g_acceptance.times.push_back(simTimeSec);           // 和名字一一对应
}

/**
 * @brief 如果这次处理更慢，就更新单次最长耗时。
 * @param micros 这一次 handleMessage 用掉的墙钟微秒。
 */
void AcceptanceProbe::noteHandleTime(long long micros) {
    std::lock_guard<std::mutex> lock(g_acceptance.mu);
    if (micros > g_acceptance.singleMaxUs) {
        g_acceptance.singleMaxUs = micros;              // 只保留最大的一次
    }
}

/**
 * @brief 模块创建后、事件开始前调用。按 mode 参数把这一场要的事件排进未来事件集。
 */
void AcceptanceProbe::initialize(void) {
    mode_ = par("mode").stdstringValue();               // 场景名，由 NED 参数决定
    durationSec_ = par("durationSec").doubleValue();    // 倍率场景跑到这个仿真秒就停
    switchScale_ = par("switchScale").boolValue();      // 为真时第一拍后暂停，让测试改倍率
    beats_ = 0;                                         // 周期场景已经执行的拍数
    cycleLeft_ = 0;                                     // 同一时刻还剩几条没处理
    scalePaused_ = false;                               // 倍率场景是否已经请求过暂停
    periodic_ = nullptr;                                // 下一条周期消息，取消时要能找到它
    batchStarted_ = false;                              // 同一时刻的第一批是否已经开始计时
    {
        std::lock_guard<std::mutex> lock(g_acceptance.mu);
        // 一场新的网络会清掉上一场的记录。两个子模块时，后初始化的会把先记下的路径覆盖掉。
        // clock 场景用两个模块，路径只保留先初始化的那一个，时间比对不依赖路径。
        if ((mode_ != "clock") || (g_acceptance.modulePath.empty())) {
            g_acceptance.names.clear();
            g_acceptance.times.clear();
            g_acceptance.boomCount = 0;
            g_acceptance.pumpCount = 0;
            g_acceptance.singleMaxUs = 0;
            g_acceptance.batchUs = 0;
            g_acceptance.finished = false;
            g_acceptance.modulePath = getFullPath();    // 测试取消或注入事件时用这条路径
        }
    }

    // 查询和停止场景都在时间 0 先暂停，让测试有机会看队列。
    if ((mode_ == "query") || (mode_ == "stop")) {
        scheduleAt(simTime(), new cMessage("pauseNow"));  // 排到当前时刻，一运行就会进处理函数
    }
    if (mode_ == "query") {
        scheduleAt(simTime() + SimTime(5, SIMTIME_MS), new cMessage("dropMe"));  // 5 毫秒，可被取消
        cMessage *high = new cMessage("sameHigh");
        high->setSchedulingPriority(-10);               // 数值小的先执行
        scheduleAt(simTime() + SimTime(8, SIMTIME_MS), high);
        cMessage *low = new cMessage("sameLow");
        low->setSchedulingPriority(10);                 // 和 high 同一时刻，但排在后面
        scheduleAt(simTime() + SimTime(8, SIMTIME_MS), low);
        return;                                         // 这个场景的事件已经排完
    }
    if (mode_ == "stop") {
        // 很远的事件。停止后不应再执行。
        scheduleAt(simTime() + SimTime(1000, SIMTIME_S), new cMessage("far"));
        return;
    }
    if (mode_ == "order") {
        // 故意先登记晚的，再登记早的，用来核对未来事件集按时间而不是按提交顺序弹出。
        scheduleAt(SimTime(40, SIMTIME_MS), new cMessage("late"));
        scheduleAt(SimTime(10, SIMTIME_MS), new cMessage("early"));
        cMessage *high = new cMessage("high");
        high->setSchedulingPriority(-10);
        scheduleAt(SimTime(20, SIMTIME_MS), high);
        cMessage *low = new cMessage("low");
        low->setSchedulingPriority(10);
        scheduleAt(SimTime(20, SIMTIME_MS), low);       // 和 high 同一时刻
        return;
    }
    if (mode_ == "once") {
        scheduleAt(SimTime(50, SIMTIME_MS), new cMessage("abs"));              // 指定仿真时刻
        scheduleAt(simTime() + SimTime(20, SIMTIME_MS), new cMessage("rel"));  // 相对当前时刻延后
        return;
    }
    if (mode_ == "period") {
        periodic_ = new cMessage("beat");
        scheduleAt(simTime() + SimTime(10, SIMTIME_MS), periodic_);  // 第一拍在 10 毫秒
        return;
    }
    if (mode_ == "fault") {
        scheduleAt(simTime() + SimTime(1, SIMTIME_MS), new cMessage("boom"));  // 先抛错
        scheduleAt(simTime() + SimTime(2, SIMTIME_MS), new cMessage("keep"));  // 抛错后仍应执行
        return;
    }
    if (mode_ == "step") {
        // 固定 10 毫秒一步，中间夹一条 25 毫秒的离散事件。
        for (int ms = 10; ms <= 50; ms += 10) {
            scheduleAt(SimTime(ms, SIMTIME_MS), new cMessage("tick"));
        }
        scheduleAt(SimTime(25, SIMTIME_MS), new cMessage("disc"));
        return;
    }
    if (mode_ == "millis") {
        scheduleAt(SimTime(1, SIMTIME_MS), new cMessage("ms1"));  // 1 毫秒
        scheduleAt(SimTime(2, SIMTIME_MS), new cMessage("ms2"));  // 再隔 1 毫秒
        return;
    }
    if (mode_ == "clock") {
        scheduleAt(SimTime(10, SIMTIME_MS), new cMessage(getFullPath().c_str()));  // 用模块路径当名字，两边不同
        return;
    }
    if (mode_ == "scale") {
        scheduleAt(SimTime(50, SIMTIME_MS), new cMessage("scaleTick"));  // 第一拍，后面的拍在处理函数里续排
        return;
    }
    if (mode_ == "pump") {
        scheduleAt(simTime() + SimTime(1, SIMTIME_US), new cMessage("pump"));  // 只先排一条，处理时再排下一条
        return;
    }
    if (mode_ == "cycle") {
        // 同一个仿真时刻上的一批事件，用来量一个处理周期里的总耗时。
        cycleLeft_ = 30;
        for (int i = 0; i < cycleLeft_; ++i) {
            scheduleAt(SimTime(10, SIMTIME_MS), new cMessage("cycle"));  // 30 条都在 10 毫秒
        }
    }
}

/**
 * @brief 一条事件到达时调用。按消息名分支，做记录、暂停、抛错或继续排下一条。
 * @param msg OMNeT 交来的消息。本函数负责 delete，除非它就是还要继续用的周期消息。
 */
void AcceptanceProbe::handleMessage(cMessage *msg) {
    const auto t0 = std::chrono::steady_clock::now();          // 这一次处理的起点，用来算微秒
    const std::string name = msg->getName() ? msg->getName() : "";  // 空名字当成空串，避免后面比较崩溃
    const double now = SIMTIME_DBL(simTime());                 // 当前仿真秒

    if (name == "pauseNow") {
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;                                            // 这条只为了触发暂停，用完即删
            doomedMsg = nullptr;
        }
        simengine::requestEnginePause();                      // 通知引擎暂停，测试线程会看到 isPaused
        return;
    }
    if (name == "boom") {
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;                                            // 先删消息，再抛错，避免异常路径泄漏
            doomedMsg = nullptr;
        }
        {
            std::lock_guard<std::mutex> lock(g_acceptance.mu);
            g_acceptance.boomCount += 1;                       // 记下抛了一次
        }
        // 引擎会隔离这次异常并继续后面的事件。异常文案供测试查询。
        throw std::runtime_error("验收探针：处理失败");
    }
    if (name == "beat") {
        if (msg == periodic_) {
            periodic_ = nullptr;                               // 这条已经到达，不再是“未来的那一条”
        }
        record(name, now);
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;
            doomedMsg = nullptr;
        }
        beats_ += 1;
        // 第一拍之后暂停，让测试取消后续调度。测试不取消时，最多再排到第五拍。
        if (beats_ < 5) {
            periodic_ = new cMessage("beat");
            scheduleAt(simTime() + SimTime(10, SIMTIME_MS), periodic_);  // 再过 10 毫秒
        }
        if (beats_ == 1) {
            simengine::requestEnginePause();                  // 只在第一拍后暂停一次
            return;
        }
        if (beats_ >= 5) {
            endSimulation();                                  // 五拍都做完就结束这场
        }
        return;
    }
    if (name == "pump") {
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;
            doomedMsg = nullptr;
        }
        int count = 0;
        {
            std::lock_guard<std::mutex> lock(g_acceptance.mu);
            g_acceptance.pumpCount += 1;
            count = g_acceptance.pumpCount;                   // 拷出来，出了锁再判断
        }
        // 两万次就停。每次只向前 1 微秒，逻辑时钟会尽快跑完。
        if (count >= 20000) {
            endSimulation();
        } else {
            scheduleAt(simTime() + SimTime(1, SIMTIME_US), new cMessage("pump"));
        }
        return;
    }
    if (name == "scaleTick") {
        record(name, now);
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;
            doomedMsg = nullptr;
        }
        const double next = now + 0.05;                       // 下一拍的仿真秒
        if (next <= durationSec_ + 1e-9) {
            scheduleAt(simTime() + SimTime(50, SIMTIME_MS), new cMessage("scaleTick"));
        } else {
            endSimulation();                                  // 超过设定时长就不再排
        }
        // 第一拍排好下一拍之后暂停，测试在暂停点改倍率，再看后续事件是否还在。
        if ((switchScale_) && (!(scalePaused_))) {
            scalePaused_ = true;                             // 只暂停一次
            simengine::requestEnginePause();
        }
        return;
    }
    if (name == "cycle") {
        if (!(batchStarted_)) {
            batchStart_ = t0;                                // 这一批的第一件作为总耗时起点
            batchStarted_ = true;
        }
        record(name, now);
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;
            doomedMsg = nullptr;
        }
        cycleLeft_ -= 1;                                     // 还剩几件
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
        noteHandleTime(static_cast<long long>(us));          // 更新单次最长
        if (cycleLeft_ <= 0) {
            const auto batch = std::chrono::duration_cast<std::chrono::microseconds>(
                                   std::chrono::steady_clock::now() - batchStart_)
                                   .count();
            std::lock_guard<std::mutex> lock(g_acceptance.mu);
            g_acceptance.batchUs = static_cast<long long>(batch);  // 整批墙钟微秒
            endSimulation();
        }
        return;
    }

    record(name, now);                                       // 其余名字只记录然后结束或继续
    {
        cMessage *doomedMsg = msg;
        delete doomedMsg;
        doomedMsg = nullptr;
    }
    std::size_t n = 0;
    {
        std::lock_guard<std::mutex> lock(g_acceptance.mu);
        n = g_acceptance.names.size();                       // 到目前为止记了几条
    }
    // 这些场景的事件个数是固定的，到齐就结束，避免逻辑时钟把空队列一直空转。
    if ((mode_ == "order") && (n >= 4)) {
        endSimulation();
    } else if ((mode_ == "once") && (n >= 2)) {
        endSimulation();
    } else if ((mode_ == "fault") && (name == "keep")) {
        endSimulation();                                     // keep 到了，说明抛错后的事件也跑了
    } else if ((mode_ == "step") && (n >= 6)) {
        endSimulation();
    } else if ((mode_ == "millis") && (n >= 2)) {
        endSimulation();
    } else if ((mode_ == "clock") && (n >= 2)) {
        endSimulation();                                     // 两个模块都记下了
    } else if ((mode_ == "query") && (name == "sameLow")) {
        endSimulation();                                     // 查询场景的最后一条
    } else {
        /* 其余情况保持原处理 */
    }
}

/**
 * @brief 仿真结束时调用。取消还没到的周期消息，并标记录已结束。
 */
void AcceptanceProbe::finish(void) {
    if (periodic_) {
        if (periodic_->isScheduled()) {
            cancelAndDelete(periodic_);                      // 还在未来事件集里，要取消再删除
        } else {
            delete periodic_;                                // 没排上，直接删除
            periodic_ = nullptr;
        }
        periodic_ = nullptr;
    }
    std::lock_guard<std::mutex> lock(g_acceptance.mu);
    g_acceptance.finished = true;                           // 测试可以据此知道收尾已经走过
}

}  // namespace models
