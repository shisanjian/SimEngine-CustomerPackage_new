#pragma once

/**
 * @file PauseHost.h
 * @brief 【动态模块示例 / 测试】PauseHost 把引擎停在 t=0；DummySimple 是被动态 create 的叶子。
 *
 * ---------------------------------------------------------------------------
 * 谁在什么进程里
 * ---------------------------------------------------------------------------
 * 这两个 simple 的 Define_Module 编进 test_module_dyn.exe，不进 libsimengine.dll。
 * 所以只能用本测试 exe 跑 DummyDynScenario；SimHost 里请用 DynDemoSimple
 * （src/models/samples，见 EchoPlugin::startDynModuleDemo）。
 *
 * PauseHost：场景静态子模块，只预约一条远期 keepAlive，让仿真保持 Running。
 *            不再 pause。create/delete 异步入队，下一帧 flush。
 * DummySimple：NED 里声明，但不出现在 DummyDynScenario 的 submodules 里；
 *              由 main 调用 createModule 挂到网络根下。
 */

#include <omnetpp.h>
#include <string>

namespace models {  // 必须与 config/ned/tests/package.ned 的 @namespace(models) 一致

/**
 * @brief 测试 main 与模块之间的共享结果（进程内全局）。
 *
 * DummySimple::initialize 写 created / lastPath / lastTag。
 * PauseHost 写 hostPath / paused。
 */
struct DummyDynControl {
    std::string hostPath;  ///< PauseHost 的 getFullPath()
    std::string lastPath;  ///< 最近一次 DummySimple initialize 的全路径
    std::string lastTag;   ///< 写入的 NED 参数 tag
    int created;           ///< DummySimple::initialize 次数
    int finished;          ///< DummySimple::finish 次数（deleteModule 不一定调用 finish）
    bool paused;           ///< 保留字段；本测试不再 pause

    DummyDynControl(void) : created(0), finished(0), paused(false) {}
};

extern DummyDynControl g_dummyDyn;

/** @brief 静态场景模块：第一条事件就请求引擎暂停。 */
class PauseHost : public omnetpp::cSimpleModule {
public:
    virtual ~PauseHost(void) {}
protected:
    virtual void initialize(void) override;
    virtual void handleMessage(omnetpp::cMessage *msg) override;
};

/**
 * @brief 被动态创建的 simple。
 *
 * NED：config/ned/tests/DummySimple.ned（simple DummySimple，参数 tag）。
 * createModule 的 params["tag"] 在 finalizeParameters 前写入，这里 initialize 能读到。
 */
class DummySimple : public omnetpp::cSimpleModule {
public:
    virtual ~DummySimple(void) {}
protected:
    virtual void initialize(void) override;
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    virtual void finish(void) override;
};

}  // namespace models
