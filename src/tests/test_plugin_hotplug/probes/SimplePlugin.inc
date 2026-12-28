/**
 * @file SimplePlugin.inc
 * @brief 没有额外行为的探针。每个动态库包含一次，靠宏区分 id 和依赖。
 *
 * 这类探针故意什么业务都不做。断言看的是框架的拒绝原因和列表变化，
 * 不看插件自己有没有打日志。
 *
 * 包含前必须定义 PROBE_ID。可选：
 *   PROBE_HAS_DEP        有则带上一个依赖
 *   PROBE_DEP_ID         依赖的插件 id
 *   PROBE_DEP_MIN        最低版本。单次 loadPlugin 只检查对方在不在，不比较版本
 *   PROBE_DEP_OPTIONAL   1 表示缺少也能装，并且不会挡住对方卸载
 *   PROBE_FAIL_INIT      有则 onInit 失败，并往宿主目录的 fail_init.log 追加一行
 *   PROBE_ABI / PROBE_BUILD / PROBE_VERSION
 */

#include "ProbeManifest.h"

#include <fstream>
#include <string>

#ifndef PROBE_DEP_ID
#define PROBE_DEP_ID ""
#endif
#ifndef PROBE_DEP_MIN
#define PROBE_DEP_MIN "0.1.0"
#endif
#ifndef PROBE_DEP_OPTIONAL
#define PROBE_DEP_OPTIONAL 0
#endif

namespace probe {

class SimplePlugin : public simfw::IPlugin {
public:
    virtual ~SimplePlugin(void) {}
    virtual const char *id(void) const override { return PROBE_ID; }
    virtual simfw::PluginState state(void) const override { return state_; }
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override {
        ctx_ = &ctx;
        state_ = simfw::PluginState::Loaded;
        return simfw::Result::success();
    }

    /**
     * 定义了 PROBE_FAIL_INIT 时故意失败。
     * 每次失败都写一行，测试用行数确认动态库被卸掉后又装进来了。
     * 若库一直留在进程里，第二次仍会进 onInit，所以还要看文件锁，不能只数行数。
     */
    virtual simfw::Result onInit(void) override {
#ifdef PROBE_FAIL_INIT
        if (ctx_) {
            const std::string path = ctx_->hostDirectory() + "/fail_init.log";
            std::ofstream out(path.c_str(), std::ios::app);
            out << "onInit\n";
        }
        state_ = simfw::PluginState::Faulted;
        return simfw::Result::error(simfw::Status::Failed,
                                    std::string(PROBE_ID) + " 初始化被拒绝");
#else
        state_ = simfw::PluginState::Initialized;
        return simfw::Result::success();
#endif
    }

    virtual simfw::Result onStart(void) override {
        state_ = simfw::PluginState::Running;
        return simfw::Result::success();
    }

    virtual simfw::Result onStop(void) override {
        state_ = simfw::PluginState::Stopped;
        return simfw::Result::success();
    }

    virtual simfw::Result onUnload(void) override {
        state_ = simfw::PluginState::Stopped;
        ctx_ = nullptr;
        return simfw::Result::success();
    }

private:
    simfw::IPluginContext *ctx_;
    simfw::PluginState state_;

    SimplePlugin(void) : ctx_(nullptr), state_(simfw::PluginState::Discovered) {}
    friend simfw::IPlugin *createPlugin(void);
};

const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginDependency dep;
    static simfw::PluginManifest manifest;
    fillCommon(&manifest);
#ifdef PROBE_HAS_DEP
    dep.id = PROBE_DEP_ID;
    dep.minVersion = PROBE_DEP_MIN;
    dep.optional = (PROBE_DEP_OPTIONAL != 0);
    manifest.dependencies = &dep;
    manifest.dependencyCount = 1;
#else
    manifest.dependencies = nullptr;
    manifest.dependencyCount = 0;
#endif
    return &manifest;
}

simfw::IPlugin *createPlugin(void) { return new SimplePlugin(); }

void destroyPlugin(simfw::IPlugin *plugin) { delete plugin; plugin = nullptr; }

}  // namespace probe

SIMFW_DECLARE_PLUGIN(probe::makeManifest, probe::createPlugin, probe::destroyPlugin)
