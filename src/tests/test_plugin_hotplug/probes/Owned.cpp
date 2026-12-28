/**
 * @file Owned.cpp
 * @brief 在 onInit 里订阅。这条订阅发生在插件激活范围内，卸载时框架应摘掉。
 *
 * 回调只改静态计数，不把插件对象交给别的线程。
 * 测试在卸载前发一次消息确认回调活着；卸载后再发，只能进宿主自己的订阅。
 */

#define PROBE_ID "hotplug.owned"

#include "ProbeEvents.h"
#include "ProbeManifest.h"
#include "ProbeReport.h"

#include <atomic>
#include <sstream>
#include <string>

namespace probe {

namespace {
std::atomic<int> g_hits(0);
std::atomic<int> g_stops(0);
}

class OwnedPlugin : public simfw::IPlugin {
public:
    virtual ~OwnedPlugin(void) {}
    virtual const char *id(void) const override { return PROBE_ID; }
    virtual simfw::PluginState state(void) const override { return state_; }
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override {
        ctx_ = &ctx;
        state_ = simfw::PluginState::Loaded;
        return simfw::Result::success();
    }

    /** 此时当前线程已经标成本插件，subscribe 会把这条订阅记在 hotplug.owned 名下。 */
    virtual simfw::Result onInit(void) override {
        sub_ = ctx_->eventBus().subscribe<hotplug::Ping>([](const hotplug::Ping &) {
            g_hits.fetch_add(1);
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

    /**
     * 进到这里时，框架应已经按插件 id 退过订。
     * subs 是这一刻总线上还挂着的订阅数，测试拿它和装载前的宿主订阅数比较。
     * 若框架没摘掉，这里再退一次，避免动态库释放后回调还留在总线上。
     */
    virtual simfw::Result onUnload(void) override {
        const int subs = ctx_->eventBus().subscriptionCount();
        std::ostringstream body;
        body << "hits=" << g_hits.load() << "\nstops=" << g_stops.load() << "\nsubs=" << subs
             << "\n";
        writeReport(ctx_->hostDirectory() + "/owned_report.txt", body.str());
        if (sub_.id != 0) {
            ctx_->eventBus().unsubscribe(hotplug::Ping::topic(), sub_);
            sub_ = simfw::EventBus::Handle();
        }
        state_ = simfw::PluginState::Stopped;
        ctx_ = nullptr;
        return simfw::Result::success();
    }

private:
    OwnedPlugin(void) : ctx_(nullptr), state_(simfw::PluginState::Discovered), sub_() {}

    simfw::IPluginContext *ctx_;
    simfw::PluginState state_;
    simfw::EventBus::Handle sub_;
    friend simfw::IPlugin *createPlugin(void);
};

const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest manifest;
    fillCommon(&manifest);
    manifest.dependencies = nullptr;
    manifest.dependencyCount = 0;
    return &manifest;
}

simfw::IPlugin *createPlugin(void) { return new OwnedPlugin(); }
void destroyPlugin(simfw::IPlugin *plugin) { simfw::IPlugin *doomed = plugin; delete doomed; doomed = nullptr; }

}  // namespace probe

SIMFW_DECLARE_PLUGIN(probe::makeManifest, probe::createPlugin, probe::destroyPlugin)
