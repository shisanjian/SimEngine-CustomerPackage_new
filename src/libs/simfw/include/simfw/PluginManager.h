#pragma once

/**
 * @file PluginManager.h
 * @brief 插件管理器
 *
 *   setHostDirectory(...)
 *   setHostArguments(argc, argv)
 *   setPluginConfigPath(...)
 *   loadDirectory(".../plugins")
 *   unloadAll()
 *
 * 插件通信：ctx.eventBus()（eventpp EventQueue 封装）。
 */

#include "simfw/DynamicLibrary.h"
#include "simfw/EventBus.h"
#include "simfw/Export.h"
#include "simfw/IPlugin.h"
#include "simfw/IPluginContext.h"
#include "simfw/PluginLoadConfig.h"
#include "simfw/Status.h"
#include "simfw/Types.h"

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace simfw {

/**
 * @brief 已装载插件的标识、版本和依赖。
 * 这些字段在管理器里，不放进 IPlugin，避免改插件虚函数表。
 */
struct PluginInfo {
    std::string id;                              ///< 插件标识
    std::string name;                            ///< 显示名称
    std::string version;                         ///< 清单里的版本
    PluginState state = PluginState::Discovered; ///< 当前生命周期
    std::vector<PluginDependency> dependencies;  ///< 清单里的依赖，含最低版本
};

/** @brief 负责发现、校验、装载、启动与卸载插件。 */
class SIMFW_API PluginManager {
public:
    /** @brief 构造管理器并初始化内部上下文。 */
    PluginManager(void);
    /** @brief 析构时卸载全部已装载插件。 */
    ~PluginManager(void);

    /** @brief 设置宿主工作目录（产物根，用于查找配置等）。 */
    void setHostDirectory(const std::string &dir);
    /** @brief 设置宿主命令行参数，供插件查询。 */
    void setHostArguments(int argc, char **argv);
    /** @brief 指定 plugins.json 的优先路径。 */
    void setPluginConfigPath(const std::string &path);

    /** @brief 返回进程内事件总线。 */
    EventBus &eventBus(void) { return bus_; }

    /** @brief 打开插件 DLL 并校验清单，不真正装载实例。 */
    Result checkPlugin(const std::string &path, CheckReport *outReport);
    /** @brief 扫描目录下的插件动态库路径列表。 */
    Result discoverDirectory(const std::string &dir, std::vector<std::string> *outPaths);
    /** @brief 装载目录：自动查找配置或全量按依赖排序启动。 */
    Result loadDirectory(const std::string &dir);
    /** @brief 按给定装载清单装载并启动目录内插件。 */
    Result loadDirectory(const std::string &dir, const PluginLoadConfig &config);
    /** @brief 装载并启动单个插件文件。 */
    Result loadPlugin(const std::string &path);
    /** @brief 卸载指定 id 的插件（若仍被依赖则失败）。 */
    Result unloadPlugin(const std::string &pluginId);
    /** @brief 按相反启动顺序卸载全部插件。进程退出时会释放保留在进程里的动态库。 */
    Result unloadAll(void);

    /**
     * @brief 把一次运行期装载请求放进队列。只入队，不在调用线程里装。
     * 宿主主循环调用 drainHotplug() 时才真正 loadPlugin。
     */
    void enqueueLoad(std::uint64_t requestId, const std::string &path);
    /** @brief 把一次运行期卸载请求放进队列。 */
    void enqueueUnload(std::uint64_t requestId, const std::string &pluginId);
    /**
     * @brief 在宿主线程执行队列里的装载和卸载，并向总线发布 PluginOpResultEvent。
     * @return 本次处理的请求数
     */
    int drainHotplug(void);

    /** @brief 返回当前已启动插件 id 列表（按启动顺序）。 */
    std::vector<std::string> listPluginIds(void) const;
    /** @brief 返回已装载插件 id 列表（按 id 字典序），含尚未 onStart 的。 */
    std::vector<std::string> listLoadedPluginIds(void) const;
    /** @brief 查询指定插件的生命周期状态。 */
    PluginState pluginState(const std::string &pluginId) const;
    /** @brief 按 id 查找已装载插件实例指针。 */
    IPlugin *findPlugin(const std::string &pluginId) const;
    /**
     * @brief 查询已装载插件的版本、状态和依赖。
     * @return 插件不在列表里，或 out 为空时返回 false。
     */
    bool pluginInfo(const std::string &pluginId, PluginInfo *out) const;

private:
    /** @brief 单个已装载插件的运行时记录。 */
    struct LoadedPlugin {
        std::string path;                 ///< 动态库文件路径
        PluginManifest manifestCopy;      ///< 清单副本占位（当前主要用下方字段）
        std::string id;                   ///< 插件唯一 id
        std::string name;                 ///< 显示名称
        std::string version;              ///< 版本号字符串
        std::string compiler;             ///< 编译器标识
        std::string buildType;            ///< 构建类型
        std::vector<PluginDependency> deps; ///< 依赖列表
        std::unique_ptr<DynamicLibrary> lib; ///< 已打开的动态库
        IPlugin *instance;                ///< 插件实例指针
        SimfwCreateFn createFn;           ///< 创建函数指针，热卸载后用来再造实例
        SimfwDestroyFn destroyFn;         ///< 销毁函数指针
        bool keepMapped;                  ///< 真则卸载实例时不 FreeLibrary（仿真引擎）
        bool stopInvoked;                 ///< 已经调用过 onStop，超时后再卸不再调用
        PluginState state;                ///< 当前生命周期状态
        CheckReport lastReport;           ///< 最近一次清单检查报告

        /** @brief 默认构造为空/已发现状态。 */
        LoadedPlugin(void)
            : instance(nullptr), createFn(nullptr), destroyFn(nullptr), keepMapped(false), stopInvoked(false),
              state(PluginState::Discovered) {}
    };

    /** @brief IPluginContext 的宿主侧实现。 */
    class Context : public IPluginContext {
    public:
    virtual ~Context(void) {}
        /** @brief 绑定所属 PluginManager。 */
        explicit Context(PluginManager *owner) : owner_(owner) {}
        /** @brief 转发到管理器的事件总线。 */
        virtual EventBus &eventBus(void) override { return owner_->bus_; }
        /** @brief 转发到进程默认线程池。 */
        virtual ThreadPool &threadPool(void) override;
        /** @brief 信息日志，转入 SimLogger（文件 + 控制台）。 */
        virtual void logInfo(const std::string &message) override;
        /** @brief 警告日志，转入 SimLogger。 */
        virtual void logWarn(const std::string &message) override;
        /** @brief 错误日志，转入 SimLogger。 */
        virtual void logError(const std::string &message) override;
        /** @brief 按 id 查找已装载插件。 */
        virtual IPlugin *findPlugin(const std::string &pluginId) override;
        /** @brief 返回已装载插件 id。 */
        virtual std::vector<std::string> listLoadedPluginIds(void) const override;
        /** @brief 返回宿主目录。 */
        virtual std::string hostDirectory(void) const override { return owner_->hostDir_; }
        /** @brief 返回宿主 argc。 */
        virtual int hostArgc(void) const override { return owner_->hostArgc_; }
        /** @brief 返回宿主 argv。 */
        virtual char **hostArgv(void) const override { return owner_->hostArgv_; }

    private:
        PluginManager *owner_; ///< 所属插件管理器
    };

    /** @brief 校验插件清单是否与宿主兼容。 */
    Result validateManifest(const PluginManifest *m, const std::string &path,
                            CheckReport *report) const;
    /** @brief 解析启动顺序（配置序或依赖拓扑）。 */
    Result resolveLoadOrder(std::vector<std::string> *orderedIds,
                            const std::vector<std::string> *preferredOrder) const;
    /** @brief 打开动态库并读入清单，不创建实例。 */
    Result openPlugin(LoadedPlugin &lp);
    /** @brief 创建实例并调用 onLoad、onInit。调用前必须已经 openPlugin。 */
    Result activatePlugin(LoadedPlugin &lp);
    /** @brief 装载并初始化单个插件（不含 onStart）。 */
    Result loadOneUnlocked(LoadedPlugin &lp);
    /** @brief 调用插件 onStart 并置为 Running。 */
    Result startOne(LoadedPlugin &lp);
    /**
     * @brief 停止并卸载单个插件。
     * processExit 为真时，保留型插件执行释放回调并 detach；否则把动态库留在进程里供再装。
     * 普通插件总是 FreeLibrary。
     */
    Result stopUnloadOne(LoadedPlugin &lp, bool processExit);
    /** @brief 按约定路径查找并解析默认 plugins.json。 */
    Result findDefaultPluginConfig(const std::string &pluginsDir,
                                   PluginLoadConfig *out) const;
    /** @brief 将配置条目匹配到已装载插件 id。 */
    std::string matchConfiguredEntry(const std::string &entry) const;
    /** @brief 只打开路径列表并读清单，按依赖检查之前不调用 onInit。 */
    Result preparePaths(const std::vector<std::string> &paths, std::vector<std::string> *prepared);
    /** @brief 卸掉这次准备出来的插件。已经不在表里的跳过。 */
    void rollbackIds(const std::vector<std::string> &ids);
    /** @brief 按依赖顺序 onLoad、onInit。失败时卸掉 prepared。 */
    Result activateInOrder(const std::vector<std::string> &order,
                           const std::vector<std::string> &prepared);
    /** @brief 按给定顺序依次 onStart。 */
    Result startInOrder(const std::vector<std::string> &order);
    /** @brief 装载路径列表后按序启动。 */
    Result loadPathsAndStart(const std::vector<std::string> &paths,
                             const std::vector<std::string> *preferredOrder);

    /** @brief 比较语义化版本：have 是否 >= need。 */
    static bool versionGreaterEqual(const std::string &have, const std::string &need);
    /** @brief 返回宿主期望的编译器标识。 */
    static std::string expectedCompiler(void);
    /** @brief 返回宿主期望的构建类型。 */
    static std::string expectedBuildType(void);
    /** @brief 从路径取出文件名部分。 */
    static std::string fileBaseName(const std::string &path);
    /** @brief 返回字符串的小写副本。 */
    static std::string toLowerCopy(const std::string &s);

    /** @brief 已卸掉实例、但动态库仍映射着，供同一路径再创建实例。 */
    struct RetainedModule {
        std::string path;
        std::string id;
        std::unique_ptr<DynamicLibrary> lib;
        SimfwCreateFn createFn;
        SimfwDestroyFn destroyFn;
        RetainedModule(void) : createFn(nullptr), destroyFn(nullptr) {}
    };

    /** @brief 主线程尚未执行的一次装卸请求。 */
    struct HotplugJob {
        std::uint64_t requestId;
        bool unload;
        std::string argument;
        HotplugJob(void) : requestId(0), unload(false) {}
    };

    /** @brief 路径比较用：反斜杠改成斜杠，Windows 上再转成小写。 */
    static std::string normalizePath(const std::string &path);
    /** @brief 进程退出时，对仍留在内存里的保留型库做释放并 detach。 */
    void releaseRetained(void);

    EventBus bus_;              ///< 进程内事件总线
    Context ctx_;               ///< 交给插件的上下文实现
    std::string hostDir_;       ///< 宿主工作目录
    std::string pluginConfigPath_; ///< 用户指定的配置路径
    int hostArgc_;              ///< 宿主 argc
    char **hostArgv_;           ///< 宿主 argv
    mutable std::mutex pluginsMu_; ///< 保护 plugins_、loadOrder_、retainedByPath_
    std::map<std::string, std::unique_ptr<LoadedPlugin> > plugins_; ///< id → 已装载插件
    std::map<std::string, RetainedModule> retainedByPath_; ///< 归一化路径 → 仍映射的库
    std::vector<std::string> loadOrder_; ///< 已启动插件的顺序
    std::mutex hotplugMu_;      ///< 保护 hotplugJobs_
    std::vector<HotplugJob> hotplugJobs_; ///< 总线线程入队、宿主线程取出
};

}  // namespace simfw
