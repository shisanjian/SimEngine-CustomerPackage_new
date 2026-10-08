/**
 * @file QueryProbe.cc
 * @brief pauseNow 触发引擎暂停；dropMe 应被 main cancel，只有 keepA/keepB 执行。
 */

#include "QueryProbe.h"

#include "engine/EngineContext.h"

using namespace omnetpp;

namespace models {

QueryProbeControl g_queryProbe;
Define_Module(QueryProbe);

void QueryProbe::initialize() {
    g_queryProbe.order.clear();
    g_queryProbe.finished = false;
    g_queryProbe.modulePath = getFullPath();

    scheduleAt(simTime(), new cMessage("pauseNow"));
    dropMe_ = new cMessage("dropMe");
    keepA_ = new cMessage("keepA");
    keepB_ = new cMessage("keepB");
    scheduleAt(simTime() + SimTime(1, SIMTIME_PS), dropMe_);
    scheduleAt(simTime() + SimTime(2, SIMTIME_PS), keepA_);
    scheduleAt(simTime() + SimTime(3, SIMTIME_PS), keepB_);
}

void QueryProbe::handleMessage(cMessage *msg) {
    const std::string name = msg->getName() ? msg->getName() : "";
    if (name == "pauseNow") {
        simengine::requestEnginePause();
        delete msg;
        return;
    }
    if (msg == dropMe_) {
        dropMe_ = nullptr;
    } else if (msg == keepA_) {
        keepA_ = nullptr;
    } else if (msg == keepB_) {
        keepB_ = nullptr;
    }
    g_queryProbe.order.push_back(name);
    delete msg;
    if (g_queryProbe.order.size() >= 2) {
        endSimulation();
    }
}

void QueryProbe::finish() {
    g_queryProbe.finished = true;
    if (dropMe_ && dropMe_->isScheduled()) {
        cancelAndDelete(dropMe_);
        dropMe_ = nullptr;
    } else if (dropMe_) {
        delete dropMe_;
        dropMe_ = nullptr;
    }
    if (keepA_ && keepA_->isScheduled()) {
        cancelAndDelete(keepA_);
        keepA_ = nullptr;
    } else if (keepA_) {
        delete keepA_;
        keepA_ = nullptr;
    }
    if (keepB_ && keepB_->isScheduled()) {
        cancelAndDelete(keepB_);
        keepB_ = nullptr;
    } else if (keepB_) {
        delete keepB_;
        keepB_ = nullptr;
    }
}

}  // namespace models
