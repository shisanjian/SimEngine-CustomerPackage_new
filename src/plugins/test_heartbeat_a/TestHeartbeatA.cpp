/**
 * @file TestHeartbeatA.cpp
 * @brief 状态监控自测插件 A（id = "test.heartbeat.a"）实现 —— 恒在线样板。
 *
 * 全部逻辑只有“四步接入”那几行：挂节拍 → 每拍自动上报 Running；
 * 不建任何线程/定时器（节拍由 monitor.status 统一下发）。
 */

#include "TestHeartbeatA.h"

#include <cstddef>
#include <string>
#include <vector>

namespace testhb {

/** @brief 构造：初始为 Discovered。 */
TestHeartbeatA::TestHeartbeatA(void) {}

/** @brief 虚析构。 */
TestHeartbeatA::~TestHeartbeatA(void) {}

/** @brief 装载：保存上下文并 hb_.bind()。 */
simfw::Result TestHeartbeatA::onLoad(simfw::IPluginContext &ctx) {
    ctx_ = &ctx;
    state_ = simfw::PluginState::Loaded;
    hb_.bind(ctx, this->id());  // ② 绑定总线 + 自己的 id（与 plugins.json 必须完全一致）
    ctx_->logInfo("test.heartbeat.a：onLoad 完成（已 hb_.bind，id=test.heartbeat.a）");
    return simfw::Result::success();
}

/** @brief 初始化：attachToTick()，此后每拍自动上报。 */
simfw::Result TestHeartbeatA::onInit(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState,
                                    "test.heartbeat.a：onInit 之前没有 onLoad");
    }
    hb_.attachToTick(*ctx_);  // ③ 挂到监控统一节拍：此后每拍自动 beat(Running)
    hb_.setState(simfw::PluginState::Initialized);
    state_ = simfw::PluginState::Initialized;
    ctx_->logInfo("test.heartbeat.a：onInit 完成（已 attachToTick，等待监控节拍）");
    return simfw::Result::success();
}

/** @brief 启动：切到 Running 并打印已装载插件全集。 */
simfw::Result TestHeartbeatA::onStart(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState,
                                    "test.heartbeat.a：onStart 之前没有 onLoad");
    }
    hb_.setState(simfw::PluginState::Running);  // ④ 界定运行阶段（此后每拍带 Running）
    state_ = simfw::PluginState::Running;

    const std::vector<std::string> ids = ctx_->listLoadedPluginIds();
    std::string joined;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i != 0) {
            joined += ", ";
        }
        joined += ids[i];
    }
    ctx_->logInfo("test.heartbeat.a：onStart（恒发心跳；框架装载集 " +
                  std::to_string(ids.size()) + " 个：" + joined + "）");
    return simfw::Result::success();
}

/** @brief 停止：补发终态帧 Stopped（监控立即判 NormalStop）。 */
simfw::Result TestHeartbeatA::onStop(void) {
    hb_.beat(simfw::PluginState::Stopped);  // ⑤ 终态帧：只发一次，之后发送器静默
    state_ = simfw::PluginState::Stopped;
    if (ctx_) {
        ctx_->logInfo("test.heartbeat.a：onStop（已补发终态帧 Stopped）");
    }
    return simfw::Result::success();
}

/** @brief 卸载：退订节拍并清空上下文。 */
simfw::Result TestHeartbeatA::onUnload(void) {
    hb_.detachFromTick();  // 必须退订，否则总线回调打到已销毁对象
    state_ = simfw::PluginState::Stopped;
    ctx_ = nullptr;
    return simfw::Result::success();
}

namespace {

/** @brief 构造并返回本插件的静态清单信息。 */
const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest m;
    m.id = "test.heartbeat.a";
    m.name = "状态监控自测插件 A（恒在线）";
    m.version = "0.1.0";
    m.description = "挂监控统一节拍恒发心跳，作为健康表的在线对照行";
    m.abiVersion = simfw::kPluginAbiVersion;
#if defined(_WIN32)
    m.os = "windows";
#else
    m.os = "linux";
#endif
    m.arch = simfw::hostArch();
#if defined(__clang__)
    m.compiler = "mingw-clang";
#elif defined(__GNUC__)
    m.compiler = "gcc";
#else
    m.compiler = "unknown";
#endif
#ifdef NDEBUG
    m.buildType = "Release";
#else
    m.buildType = "Debug";
#endif
    m.dependencies = nullptr;  // 不依赖其它插件
    m.dependencyCount = 0;
    return &m;
}

/** @brief 工厂：创建 TestHeartbeatA 实例。 */
simfw::IPlugin *createPlugin(void) {
    return new TestHeartbeatA();
}

/** @brief 工厂：销毁插件实例。 */
void destroyPlugin(simfw::IPlugin *p) {
    simfw::IPlugin *doomed = p;
    delete doomed;
    doomed = nullptr;
}

}  // namespace

}  // namespace testhb

SIMFW_DECLARE_PLUGIN(testhb::makeManifest, testhb::createPlugin, testhb::destroyPlugin)
