/**
 * @file PriorityProbe.cc
 * @brief 【优先级测试】同一时刻按 setSchedulingPriority 排序；同优先级 FIFO。
 *
 * 本 .cc 编进 test_cmessage_priority.exe。Define_Module 登记到本进程类型表。
 */

#include "PriorityProbe.h"

#include "simapi/EventPriority.h"

using namespace omnetpp;

namespace models {

PriorityProbeControl g_priorityProbe;
Define_Module(PriorityProbe);

void PriorityProbe::scheduleNamed(simtime_t when, const char *name, int priority) {
    cMessage *msg = new cMessage(name);
    msg->setSchedulingPriority(static_cast<short>(priority));
    scheduleAt(when, msg);
}

void PriorityProbe::initialize(void) {
    g_priorityProbe.order.clear();
    g_priorityProbe.finished = false;

    // 同一仿真时刻：入队顺序故意与期望弹出顺序相反
    const simtime_t tMix = simTime() + SimTime(1, SIMTIME_PS);
    scheduleNamed(tMix, "low", simapi::EventPriority::Low);
    scheduleNamed(tMix, "high", simapi::EventPriority::High);
    scheduleNamed(tMix, "mid", simapi::EventPriority::Normal);

    // 更晚一个皮秒：同优先级，应按插入顺序
    const simtime_t tFifo = simTime() + SimTime(2, SIMTIME_PS);
    scheduleNamed(tFifo, "fifoA", simapi::EventPriority::Normal);
    scheduleNamed(tFifo, "fifoB", simapi::EventPriority::Normal);
    scheduleNamed(tFifo, "fifoC", simapi::EventPriority::Normal);
}

void PriorityProbe::handleMessage(cMessage *msg) {
    g_priorityProbe.order.push_back(msg->getName());
    {
        cMessage *doomedMsg = msg;
        delete doomedMsg;
        doomedMsg = nullptr;
    }
    if (g_priorityProbe.order.size() >= 6) {
        endSimulation();
    }
}

void PriorityProbe::finish(void) {
    g_priorityProbe.finished = true;
}

}  // namespace models
