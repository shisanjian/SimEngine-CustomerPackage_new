/**
 * @file Requester.cpp
 * @brief 插件侧只能发总线请求，不能调用 loadPlugin。
 *
 * onStart 读取宿主目录里的 next_load.txt，发布 PluginLoadRequest。
 * 路径放在文件里，而不是环境变量：Windows 上 SetEnvironmentVariable
 * 改不到 C 运行库的 getenv，插件会读到空。
 * 请求号固定为 42，测试靠它核对结果事件。
 * 真正装载要等宿主线程 drainHotplug。本函数返回时，目标插件还没装上。
 */

#define PROBE_ID "hotplug.requester"

#include "ProbeManifest.h"

#include "simapi/BusEvents.h"

#include <fstream>
#include <string>

namespace probe {

class RequesterPlugin : public simfw::IPlugin {
public:
    virtual ~RequesterPlugin(void) {}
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
        const std::string pathFile = ctx_->hostDirectory() + "/next_load.txt";
        std::ifstream in(pathFile.c_str());
        std::string path;
        std::getline(in, path);
        if ((!(path.empty())) && (path[path.size() - 1] == '\r')) {
            path.erase(path.size() - 1);
        }
        if (path.empty()) {
            return simfw::Result::error(simfw::Status::InvalidArgument, "没有 next_load.txt");
        }
        // 只发布。宿主若已订阅 simhost/plugin_load，回调里只应入队。
        ctx_->eventBus().publish(simapi::PluginLoadRequest(42, path));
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
    RequesterPlugin(void) : ctx_(nullptr), state_(simfw::PluginState::Discovered) {}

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

simfw::IPlugin *createPlugin(void) { return new RequesterPlugin(); }
void destroyPlugin(simfw::IPlugin *plugin) { simfw::IPlugin *doomed = plugin; delete doomed; doomed = nullptr; }

}  // namespace probe

SIMFW_DECLARE_PLUGIN(probe::makeManifest, probe::createPlugin, probe::destroyPlugin)
