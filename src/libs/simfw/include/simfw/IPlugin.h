#pragma once

/**
 * @file IPlugin.h
 * @brief 插件必须实现的接口 + DLL 导出约定
 *
 * 调用顺序：onLoad → onInit → onStart
 * 卸载：onStop → onUnload
 *
 * 通信：在 onInit 里 ctx.eventBus().subscribe<MsgType>(...)；
 *       发布用 ctx.eventBus().publish(msg)；
 *       消息类型见 simapi/BusEvents.h。
 */

#include "simfw/Export.h"
#include "simfw/IPluginContext.h"
#include "simfw/Status.h"
#include "simfw/Types.h"

namespace simfw {

/** @brief 插件生命周期接口，每个插件 DLL 实现一份。 */
class IPlugin {
public:
    /** @brief 虚析构，确保通过基类指针正确销毁。 */
    virtual ~IPlugin(void) {}

    /** @brief 返回插件唯一 id。 */
    virtual const char *id(void) const = 0;
    /** @brief 返回当前生命周期状态。 */
    virtual PluginState state(void) const = 0;

    /** @brief 装载阶段：接收宿主上下文。 */
    virtual Result onLoad(IPluginContext &ctx) = 0;
    /** @brief 初始化阶段：可订阅事件、保存句柄。 */
    virtual Result onInit(void) = 0;
    /** @brief 启动阶段：开始正式工作。 */
    virtual Result onStart(void) = 0;
    /** @brief 停止阶段：停止工作但仍可清理资源。 */
    virtual Result onStop(void) = 0;
    /** @brief 卸载阶段：最终清理。 */
    virtual Result onUnload(void) = 0;

    /** @brief 按接口 id 查询扩展接口；默认不支持返回空。 */
    virtual void *queryInterface(const char *iid) {
        (void)iid;
        return nullptr;
    }
};

extern "C" {
/** @brief 导出函数类型：返回插件清单指针。 */
typedef const PluginManifest *(*SimfwManifestFn)(void);
/** @brief 导出函数类型：创建插件实例。 */
typedef IPlugin *(*SimfwCreateFn)(void);
/** @brief 导出函数类型：销毁插件实例。 */
typedef void (*SimfwDestroyFn)(IPlugin *);
}

}  // namespace simfw

/** @brief 在插件 DLL 中展开三个必需导出入口（清单/创建/销毁）。 */
#define SIMFW_DECLARE_PLUGIN(ManifestFn, CreateFn, DestroyFn)                 \
    extern "C" {                                                              \
    SIMFW_PLUGIN_API const simfw::PluginManifest *simfw_plugin_manifest(void) {   \
        return (ManifestFn)();                                                \
    }                                                                         \
    SIMFW_PLUGIN_API simfw::IPlugin *simfw_create_plugin(void) {                  \
        return (CreateFn)();                                                  \
    }                                                                         \
    SIMFW_PLUGIN_API void simfw_destroy_plugin(simfw::IPlugin *p) {           \
        (DestroyFn)(p);                                                       \
    }                                                                         \
    }
