/**
 * @file FaultProbe.cc
 * @brief boom 抛异常；keepA / keepB 必须仍然进入 handleMessage。
 */

#include "FaultProbe.h"

#include <stdexcept>

using namespace omnetpp;

namespace models {

FaultProbeControl g_faultProbe;
Define_Module(FaultProbe);

void FaultProbe::initialize() {
    g_faultProbe.order.clear();
    g_faultProbe.finished = false;
    scheduleAt(simTime() + SimTime(1, SIMTIME_PS), new cMessage("boom"));
    scheduleAt(simTime() + SimTime(2, SIMTIME_PS), new cMessage("keepA"));
    scheduleAt(simTime() + SimTime(3, SIMTIME_PS), new cMessage("keepB"));
}

void FaultProbe::handleMessage(cMessage *msg) {
    const std::string name = msg->getName() ? msg->getName() : "";
    if (name == "boom") {
        delete msg;
        throw std::runtime_error("FaultProbe boom");
    }
    g_faultProbe.order.push_back(name);
    delete msg;
    if (g_faultProbe.order.size() >= 2) {
        endSimulation();
    }
}

void FaultProbe::finish() {
    g_faultProbe.finished = true;
}

}  // namespace models
