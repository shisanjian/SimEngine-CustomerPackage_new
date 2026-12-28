/**
 * @file PoolBlock.cpp
 * @brief 线程池任务睡 5 秒。卸载等正在执行的任务，超过 3 秒应超时。
 *
 * 任务在 onStart 里提交，归属是本插件。lambda 不捕获 this。
 * 已经在跑的任务不会被 dropQueuedFor 丢掉，只能等。等不够就把插件放回列表。
 * 第二次卸载不再调用 onStop，等这次睡眠结束后才能真正卸下。
 */

#define PROBE_ID "hotplug.poolblock"

#include "ProbeManifest.h"
#include "ProbeReport.h"

#include <atomic>
#include <chrono>
#include <sstream>
#include <thread>

namespace probe {

namespace {
std::atomic<int> g_entered(0);
std::atomic<int> g_done(0);
std::atomic<int> g_stops(0);
}

class PoolBlockPlugin : public simfw::IPlugin {
public:
    virtual ~PoolBlockPlugin(void) {}
    virtual const char *id(void) const override { return PROBE_ID; }
    virtual simfw::PluginState state(void) const override { return state_; }
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override {
        ctx_ = &ctx;
        state_ = simfw::PluginState::Loaded;
        return simfw::Result::success();
    }

    virtual simfw::Result onInit(void) override {
        state_ = simfw::PluginState::Initialized;
        return simfw::Result::success();
    }

    /** 等到任务真正开始再返回，测试随后立刻卸载，不会把「还在队列里」误当成超时。 */
    virtual simfw::Result onStart(void) override {
        ctx_->threadPool().submit([](void) {
            g_entered.store(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(5000));
            g_done.store(1);
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (g_entered.load() == 0) {
            if (std::chrono::steady_clock::now() > deadline) {
                return simfw::Result::error(simfw::Status::Timeout, "线程池任务没有开始");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        state_ = simfw::PluginState::Running;
        return simfw::Result::success();
    }

    virtual simfw::Result onStop(void) override {
        g_stops.fetch_add(1);
        state_ = simfw::PluginState::Stopped;
        return simfw::Result::success();
    }

    virtual simfw::Result onUnload(void) override {
        std::ostringstream body;
        body << "stops=" << g_stops.load() << "\ndone=" << g_done.load() << "\n";
        writeReport(ctx_->hostDirectory() + "/pool_block_report.txt", body.str());
        state_ = simfw::PluginState::Stopped;
        ctx_ = nullptr;
        return simfw::Result::success();
    }

private:
    PoolBlockPlugin(void) : ctx_(nullptr), state_(simfw::PluginState::Discovered) {}

    simfw::IPluginContext *ctx_;
    simfw::PluginState state_;
    friend simfw::IPlugin *createPlugin(void);
};

extern "C" SIMFW_PLUGIN_API int hotplug_pool_entered(void) { return g_entered.load(); }
extern "C" SIMFW_PLUGIN_API int hotplug_pool_done(void) { return g_done.load(); }
extern "C" SIMFW_PLUGIN_API int hotplug_pool_stops(void) { return g_stops.load(); }

const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest manifest;
    fillCommon(&manifest);
    manifest.dependencies = nullptr;
    manifest.dependencyCount = 0;
    return &manifest;
}

simfw::IPlugin *createPlugin(void) { return new PoolBlockPlugin(); }
void destroyPlugin(simfw::IPlugin *plugin) { simfw::IPlugin *doomed = plugin; delete doomed; doomed = nullptr; }

}  // namespace probe

SIMFW_DECLARE_PLUGIN(probe::makeManifest, probe::createPlugin, probe::destroyPlugin)
