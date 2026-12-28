/**
 * @file BusBlock.cpp
 * @brief 总线回调睡 5 秒。卸载最多等 3 秒，应超时并把插件留在列表里。
 *
 * 回调由总线后台线程执行。测试不要 flush 这条消息，否则回调跑在测试线程上，
 * 卸载看不到「后台正在执行」。
 *
 * onStop 必须马上返回。它和这条回调重叠：回调只碰静态变量，不碰 this。
 * 超时之后框架不会再次调用 onStop。
 */

#define PROBE_ID "hotplug.busblock"

#include "ProbeEvents.h"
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

class BusBlockPlugin : public simfw::IPlugin {
public:
    virtual ~BusBlockPlugin(void) {}
    virtual const char *id(void) const override { return PROBE_ID; }
    virtual simfw::PluginState state(void) const override { return state_; }
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override {
        ctx_ = &ctx;
        state_ = simfw::PluginState::Loaded;
        return simfw::Result::success();
    }

    virtual simfw::Result onInit(void) override {
        ctx_->eventBus().subscribe<hotplug::Block>([](const hotplug::Block &) {
            g_entered.store(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(5000));
            g_done.store(1);
        });
        state_ = simfw::PluginState::Initialized;
        return simfw::Result::success();
    }

    virtual simfw::Result onStart(void) override {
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
        writeReport(ctx_->hostDirectory() + "/bus_block_report.txt", body.str());
        state_ = simfw::PluginState::Stopped;
        ctx_ = nullptr;
        return simfw::Result::success();
    }

private:
    BusBlockPlugin(void) : ctx_(nullptr), state_(simfw::PluginState::Discovered) {}

    simfw::IPluginContext *ctx_;
    simfw::PluginState state_;
    friend simfw::IPlugin *createPlugin(void);
};

/** 超时期间实例还在，测试用这两个符号观察回调和 onStop，不必等卸载结束。 */
extern "C" SIMFW_PLUGIN_API int hotplug_bus_entered(void) { return g_entered.load(); }
extern "C" SIMFW_PLUGIN_API int hotplug_bus_done(void) { return g_done.load(); }
extern "C" SIMFW_PLUGIN_API int hotplug_bus_stops(void) { return g_stops.load(); }

const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest manifest;
    fillCommon(&manifest);
    manifest.dependencies = nullptr;
    manifest.dependencyCount = 0;
    return &manifest;
}

simfw::IPlugin *createPlugin(void) { return new BusBlockPlugin(); }
void destroyPlugin(simfw::IPlugin *plugin) { simfw::IPlugin *doomed = plugin; delete doomed; doomed = nullptr; }

}  // namespace probe

SIMFW_DECLARE_PLUGIN(probe::makeManifest, probe::createPlugin, probe::destroyPlugin)
