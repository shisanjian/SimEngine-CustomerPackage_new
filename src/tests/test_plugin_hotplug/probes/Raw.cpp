/**
 * @file Raw.cpp
 * @brief 在自己创建的线程里订阅。这条线程没有 PluginActivation，归属是空的。
 *
 * 框架只摘「生命周期或总线回调里登记」的订阅。这条订不上插件 id，
 * 卸载走到 onUnload 时它应该还在。onUnload 自己退掉，动态库才能安全释放。
 * 测试读报告里的 subs，确认退订前订阅数没有回到装载前。
 *
 * 回调不使用 this。线程在 onStart 里创建并 join，卸载时不会再有这条线程。
 */

#define PROBE_ID "hotplug.raw"

#include "ProbeEvents.h"
#include "ProbeManifest.h"
#include "ProbeReport.h"

#include "simfw/PluginScope.h"

#include <atomic>
#include <chrono>
#include <sstream>
#include <thread>

namespace probe {

namespace {
std::atomic<int> g_hits(0);
int g_ownerEmpty = 0;
simfw::EventBus *g_bus = nullptr;
simfw::EventBus::Handle g_sub;
}

class RawPlugin : public simfw::IPlugin {
public:
    virtual ~RawPlugin(void) {}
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

    /**
     * 新线程里 activePlugin() 应是空串。空串表示宿主，unsubscribePlugin 会跳过。
     * join 之后订阅已经挂上，随后 onStop / 框架退订都不会拆它。
     */
    virtual simfw::Result onStart(void) override {
        g_bus = &ctx_->eventBus();
        std::atomic<int> ready(0);
        std::thread worker([&ready](void) {
            if (simfw::activePlugin().empty()) {
                g_ownerEmpty = 1;
            }
            g_sub = g_bus->subscribe<hotplug::RawPing>([](const hotplug::RawPing &) {
                g_hits.fetch_add(1);
            });
            ready.store(1);
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (ready.load() == 0) {
            if (std::chrono::steady_clock::now() > deadline) {
                worker.join();
                return simfw::Result::error(simfw::Status::Timeout, "原始线程没有完成订阅");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        worker.join();
        state_ = simfw::PluginState::Running;
        return simfw::Result::success();
    }

    /** 故意不在这里退订，才能看见框架不会代劳。 */
    virtual simfw::Result onStop(void) override {
        state_ = simfw::PluginState::Stopped;
        return simfw::Result::success();
    }

    virtual simfw::Result onUnload(void) override {
        const int subs = ctx_->eventBus().subscriptionCount();
        std::ostringstream body;
        body << "hits=" << g_hits.load() << "\nownerEmpty=" << g_ownerEmpty << "\nsubs=" << subs
             << "\n";
        writeReport(ctx_->hostDirectory() + "/raw_report.txt", body.str());
        if ((g_bus) && (g_sub.id != 0)) {
            g_bus->unsubscribe(hotplug::RawPing::topic(), g_sub);
            g_sub = simfw::EventBus::Handle();
        }
        state_ = simfw::PluginState::Stopped;
        ctx_ = nullptr;
        return simfw::Result::success();
    }

private:
    RawPlugin(void) : ctx_(nullptr), state_(simfw::PluginState::Discovered) {}

    simfw::IPluginContext *ctx_;
    simfw::PluginState state_;
    friend simfw::IPlugin *createPlugin(void);
};

const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest manifest;
    fillCommon(&manifest);
    manifest.dependencies = nullptr;
    manifest.dependencyCount = 0;
    return &manifest;
}

simfw::IPlugin *createPlugin(void) { return new RawPlugin(); }
void destroyPlugin(simfw::IPlugin *plugin) { simfw::IPlugin *doomed = plugin; delete doomed; doomed = nullptr; }

}  // namespace probe

SIMFW_DECLARE_PLUGIN(probe::makeManifest, probe::createPlugin, probe::destroyPlugin)
