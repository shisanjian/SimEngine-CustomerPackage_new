/**
 * @file PoolDrop.cpp
 * @brief 占满默认线程池，再丢进还没开始的任务。卸载应丢掉这些未开始的任务。
 *
 * onStart 处在插件激活范围内，submit 时任务的归属是 hotplug.pooldrop。
 * 先交出去的任务立刻占住全部工人并睡约 2 秒；后面的计数任务只能排在队列里。
 * 卸载会丢掉队列里属于本插件的任务，再等正在睡的工人。计数任务不该再跑。
 * 归属为空的宿主任务不在此列，那个由测试程序自己提交。
 */

#define PROBE_ID "hotplug.pooldrop"

#include "ProbeManifest.h"
#include "ProbeReport.h"

#include <atomic>
#include <chrono>
#include <sstream>
#include <thread>

namespace probe {

namespace {
std::atomic<int> g_entered(0);
std::atomic<int> g_markers(0);
}

class PoolDropPlugin : public simfw::IPlugin {
public:
    virtual ~PoolDropPlugin(void) {}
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

    virtual simfw::Result onStart(void) override {
        simfw::ThreadPool &pool = ctx_->threadPool();
        const std::size_t workers = pool.threadCount();
        if (workers == 0) {
            return simfw::Result::error(simfw::Status::Failed, "线程池没有工人");
        }
        for (std::size_t i = 0; i < workers; ++i) {
            pool.submit([](void) {
                g_entered.fetch_add(1);
                std::this_thread::sleep_for(std::chrono::milliseconds(2000));
            });
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (static_cast<std::size_t>(g_entered.load()) < workers) {
            if (std::chrono::steady_clock::now() > deadline) {
                return simfw::Result::error(simfw::Status::Timeout, "工人没有全部进入占用任务");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        // 工人都在睡，这四次只会进队列。卸载时按插件 id 丢掉，不应再增加 g_markers。
        for (int i = 0; i < 4; ++i) {
            pool.submit([](void) { g_markers.fetch_add(1); });
        }
        state_ = simfw::PluginState::Running;
        return simfw::Result::success();
    }

    virtual simfw::Result onStop(void) override {
        state_ = simfw::PluginState::Stopped;
        return simfw::Result::success();
    }

    /** 写文件时，未开始的计数任务若没被丢掉，这里已经能看见 markers 大于 0。 */
    virtual simfw::Result onUnload(void) override {
        std::ostringstream body;
        body << "entered=" << g_entered.load() << "\nmarkers=" << g_markers.load() << "\n";
        writeReport(ctx_->hostDirectory() + "/pool_drop_report.txt", body.str());
        state_ = simfw::PluginState::Stopped;
        ctx_ = nullptr;
        return simfw::Result::success();
    }

private:
    PoolDropPlugin(void) : ctx_(nullptr), state_(simfw::PluginState::Discovered) {}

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

simfw::IPlugin *createPlugin(void) { return new PoolDropPlugin(); }
void destroyPlugin(simfw::IPlugin *plugin) { simfw::IPlugin *doomed = plugin; delete doomed; doomed = nullptr; }

}  // namespace probe

SIMFW_DECLARE_PLUGIN(probe::makeManifest, probe::createPlugin, probe::destroyPlugin)
