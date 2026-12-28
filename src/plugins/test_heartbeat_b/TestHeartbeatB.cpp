/**
 * @file TestHeartbeatB.cpp
 * @brief 状态监控自测插件 B（id = "test.heartbeat.b"）实现 —— 周期断联演示。
 *
 * 心跳由**插件自己的线程**驱动（宿主线程池任务），不依赖监控节拍：
 *   正常段每秒 hb_.beat()；静默段一帧不发 —— 监控据此把该行翻成离线，
 *   恢复上报后又翻回在线，整套“采集 → 判定 → 上报”链路就能在健康表上看出来。
 */

#include "TestHeartbeatB.h"

#include <chrono>
#include <exception>
#include <string>
#include <thread>

namespace testhb {
namespace {

/** 断联周期（秒）：每隔这么久演示一次“断联→恢复”。 */
constexpr unsigned kCycleSec = 10;
/** 周期内静默时长（秒）：此窗口内完全不发心跳。 */
constexpr unsigned kSilentSec = 5;
/** 正常段心跳间隔（毫秒）。 */
constexpr unsigned kBeatIntervalMs = 1000;
/** 睡眠分片（毫秒）：分片睡，停止请求最多滞后这么久生效。 */
constexpr unsigned kSleepSliceMs = 50;

}  // namespace

/** @brief 构造：初始为 Discovered，停止标志置位。 */
TestHeartbeatB::TestHeartbeatB(void) {}

/** @brief 虚析构（兜底停线程）。 */
TestHeartbeatB::~TestHeartbeatB(void) {
    stopHeartbeatLoop();  // 兜底：即使宿主漏调 onStop/onUnload 也不会留下野线程
}

/** @brief 装载：保存上下文并 hb_.bind()。 */
simfw::Result TestHeartbeatB::onLoad(simfw::IPluginContext &ctx) {
    ctx_ = &ctx;
    state_ = simfw::PluginState::Loaded;
    hb_.bind(ctx, this->id());  // 绑定总线 + 自己的 id（与 plugins.json 必须完全一致）
    ctx_->logInfo("test.heartbeat.b：onLoad 完成（已 hb_.bind，id=test.heartbeat.b）");
    return simfw::Result::success();
}

/** @brief 初始化：不发首帧（首帧在 onStart，避免宽限期内被误判）。 */
simfw::Result TestHeartbeatB::onInit(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState,
                                    "test.heartbeat.b：onInit 之前没有 onLoad");
    }
    // 注意：本插件**不**调用 hb_.attachToTick()，心跳完全由自有线程驱动。
    hb_.setState(simfw::PluginState::Initialized);
    state_ = simfw::PluginState::Initialized;
    ctx_->logInfo("test.heartbeat.b：onInit 完成（不挂监控节拍，改用自有线程心跳）");
    return simfw::Result::success();
}

/** @brief 启动：发首帧 + 提交心跳循环任务。 */
simfw::Result TestHeartbeatB::onStart(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState,
                                    "test.heartbeat.b：onStart 之前没有 onLoad");
    }
    hb_.setState(simfw::PluginState::Running);
    state_ = simfw::PluginState::Running;
    hb_.beat();  // 首帧必发：让监控立刻“见过”本插件，避免启动宽限期内被判 NeverSeen

    stop_.store(false);
    try {
        worker_ = ctx_->threadPool().submit([this](void) { heartbeatLoop(); });
    } catch (const std::exception &ex) {
        stop_.store(true);
        ctx_->logError(std::string("test.heartbeat.b：提交心跳任务失败: ") + ex.what());
        return simfw::Result::error(simfw::Status::Failed,
                                    "test.heartbeat.b：无法启动心跳循环");
    }

    ctx_->logInfo("test.heartbeat.b：onStart（自有线程自主心跳；每 " +
                  std::to_string(kCycleSec) + "s 周期中静默 " +
                  std::to_string(kSilentSec) + "s）");
    return simfw::Result::success();
}

/** @brief 停止：先停心跳线程，再补发终态帧。 */
simfw::Result TestHeartbeatB::onStop(void) {
    stopHeartbeatLoop();                      // 先停线程：之后不会再有自动帧
    hb_.beat(simfw::PluginState::Stopped);    // 终态帧：监控立即判 NormalStop
    state_ = simfw::PluginState::Stopped;
    if (ctx_) {
        ctx_->logInfo("test.heartbeat.b：onStop（心跳线程已退出，已补发终态帧 Stopped）");
    }
    return simfw::Result::success();
}

/** @brief 卸载：兜底停线程并清空上下文。 */
simfw::Result TestHeartbeatB::onUnload(void) {
    stopHeartbeatLoop();
    state_ = simfw::PluginState::Stopped;
    ctx_ = nullptr;
    return simfw::Result::success();
}

/** @brief 心跳循环（跑在宿主线程池）：正常段 beat()，静默段什么都不发。 */
void TestHeartbeatB::heartbeatLoop(void) {
    unsigned beatIndex = 0;
    while (!(stop_.load())) {
        simfw::IPluginContext *ctx = ctx_;
        const unsigned phase = beatIndex % kCycleSec;
        const bool silent = phase >= (kCycleSec - kSilentSec);

        if (!(silent)) {
            if ((phase == 0) && (beatIndex != 0) && (ctx)) {
                ctx->logInfo("test.heartbeat.b：恢复心跳上报（模拟故障恢复）");
            }
            hb_.beat();  // 正常段：每秒一条（tickSeq 保持 0 —— 本插件不响应节拍）
        } else if ((phase == (kCycleSec - kSilentSec)) && (ctx)) {
            ctx->logWarn("test.heartbeat.b：进入静默窗口 " + std::to_string(kSilentSec) +
                         "s（模拟断联，暂停心跳）");
        } else {
            /* 其余情况保持原处理 */
        }

        ++beatIndex;
        for (unsigned slept = 0; (slept < kBeatIntervalMs) && (!(stop_.load()));
             slept += kSleepSliceMs) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kSleepSliceMs));
        }
    }
}

/** @brief 通知心跳循环退出并等它真正结束（幂等）。 */
void TestHeartbeatB::stopHeartbeatLoop(void) {
    stop_.store(true);
    if (worker_.valid()) {
        worker_.wait();  // 等线程真正结束：避免它在插件析构后还访问成员
        worker_ = std::future<void>();
    }
}

namespace {

/** @brief 构造并返回本插件的静态清单信息。 */
const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest m;
    m.id = "test.heartbeat.b";
    m.name = "状态监控自测插件 B（周期断联）";
    m.version = "0.1.0";
    m.description = "自有线程自主心跳，周期静默以演示 HeartbeatTimeout 与恢复";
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

/** @brief 工厂：创建 TestHeartbeatB 实例。 */
simfw::IPlugin *createPlugin(void) {
    return new TestHeartbeatB();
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
