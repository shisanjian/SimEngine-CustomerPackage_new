/**
 * @file DynDemoSimple.cc
 * @brief 【插件示例】动态模块：create 后 initialize 打印路径和 tag。
 *
 * Define_Module 注册到 simengine.dll。插件 createModule("…DynDemoSimple") 才能找到类型。
 * 用法见 EchoPlugin::startDynModuleDemo()（接口）与 CreateModuleEvent（总线）。
 * 调用方不必自建线程。
 */

#include "DynDemoSimple.h"

#include <iostream>

using namespace omnetpp;

namespace models {

Define_Module(DynDemoSimple);

void DynDemoSimple::initialize(void) {
    std::string tag;
    if (hasPar("tag")) {
        tag = par("tag").stdstringValue();
    }
    std::cout << "[DynDemoSimple] initialize 路径=" << getFullPath()
              << " tag=" << tag << std::endl;
}

void DynDemoSimple::handleMessage(cMessage *msg) {
    {
        cMessage *doomedMsg = msg;
        delete doomedMsg;
        doomedMsg = nullptr;
    }
}

void DynDemoSimple::finish(void) {
    std::cout << "[DynDemoSimple] finish 路径=" << getFullPath() << std::endl;
}

}  // namespace models
