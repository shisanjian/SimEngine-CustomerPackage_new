/**
 * @file PauseHost.cc
 * @brief 【动态模块示例 / 测试】PauseHost 只挂着仿真；DummySimple 记录被异步 create 时的路径和 tag。
 *
 * create/delete 不必 pause：入队后下一帧 takeNextEvent 前 flush。
 * PauseHost 预约一条很远的 keepAlive，避免 FES 空了主循环空转结束不了测试。
 */

#include "PauseHost.h"

using namespace omnetpp;

namespace models {

DummyDynControl g_dummyDyn;
Define_Module(PauseHost);
Define_Module(DummySimple);

void PauseHost::initialize(void) {
    g_dummyDyn = DummyDynControl();
    g_dummyDyn.hostPath = getFullPath();
    // 反复预约，避免 Logical 时钟瞬间把 FES 跑空（会 cTerminationException 结束）
    scheduleAt(simTime() + SimTime(1, SIMTIME_S), new cMessage("keepAlive"));
}

void PauseHost::handleMessage(cMessage *msg) {
    scheduleAt(simTime() + SimTime(1, SIMTIME_S), msg);
}

void DummySimple::initialize(void) {
    ++g_dummyDyn.created;
    g_dummyDyn.lastPath = getFullPath();
    if (hasPar("tag")) {
        g_dummyDyn.lastTag = par("tag").stdstringValue();
    }
}

void DummySimple::handleMessage(cMessage *msg) {
    {
        cMessage *doomedMsg = msg;
        delete doomedMsg;
        doomedMsg = nullptr;
    }
}

void DummySimple::finish(void) {
    ++g_dummyDyn.finished;
}

}  // namespace models
