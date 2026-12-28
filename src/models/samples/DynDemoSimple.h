#pragma once

/**
 * @file DynDemoSimple.h
 * @brief 【插件示例】可在运行中被 createModule / CreateModuleEvent 挂上的最小 simple。
 *
 * 编进 libsimengine.dll，SimHost 与任意插件都能实例化。
 * 测试 exe 里另有 DummySimple（Define_Module 在测试进程），不要和本类搞混。
 */

#include <omnetpp.h>

namespace models {

class DynDemoSimple : public omnetpp::cSimpleModule {
public:
    virtual ~DynDemoSimple(void) {}
protected:
    /** @brief 动态 create 之后内核会调这里；读 NED 参数 tag 打一行日志。 */
    virtual void initialize(void) override;
    /** @brief 本示例不处理业务消息；若被 injectAt 到，直接释放。 */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /** @brief 仿真结束或父模块拆除时调用（deleteModule 不一定走 finish）。 */
    virtual void finish(void) override;
};

}  // namespace models
