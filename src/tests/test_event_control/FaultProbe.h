#pragma once

/**
 * @file FaultProbe.h
 * @brief 【03-04】第 2 个事件抛异常，后续事件仍应执行。
 */

#include <omnetpp.h>
#include <string>
#include <vector>

namespace models {

struct FaultProbeControl {
    std::vector<std::string> order;
    bool finished;
    FaultProbeControl(void) : finished(false) {}
};

extern FaultProbeControl g_faultProbe;

class FaultProbe : public omnetpp::cSimpleModule {
public:
    virtual ~FaultProbe(void) {}
protected:
    virtual void initialize(void) override;
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    virtual void finish(void) override;
};

}  // namespace models
