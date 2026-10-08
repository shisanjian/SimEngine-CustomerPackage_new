#pragma once

/**
 * @file QueryProbe.h
 * @brief 【03-03】第一条事件暂停，供 main 查 FES / 取消 dropMe。
 */

#include <omnetpp.h>
#include <string>
#include <vector>

namespace models {

struct QueryProbeControl {
    std::string modulePath;
    std::vector<std::string> order;
    bool finished;
    QueryProbeControl() : finished(false) {}
};

extern QueryProbeControl g_queryProbe;

class QueryProbe : public omnetpp::cSimpleModule {
protected:
    omnetpp::cMessage *dropMe_ = nullptr;
    omnetpp::cMessage *keepA_ = nullptr;
    omnetpp::cMessage *keepB_ = nullptr;

    void initialize() override;
    void handleMessage(omnetpp::cMessage *msg) override;
    void finish() override;
};

}  // namespace models
