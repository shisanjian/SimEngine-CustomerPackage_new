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

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace simfw {

/** @brief 负责发现、校验、装载、启动与卸载插件。 */
class SIMFW_API PluginManager {
public:
    /** @brief 构造管理器并初始化内部上下文。 */
    PluginManager();
    /** @brief 析构时卸载全部已装载插件。 */
    ~PluginManager();

    /** @brief 设置宿主工作目录（产物根，用于查找配置等）。 */
    void setHostDirectory(const std::string &dir);
    /** @brief 设置宿主命令行参数，供插件查询。 */
    void setHostArguments(int argc, char **argv);
    /** @brief 指定 plugins.json 的优先路径。 */
    void setPluginConfigPath(const std::string &path);

    /** @brief 返回进程内事件总线。 */
    EventBus &eventBus() { return bus_; }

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
    /** @brief 按相反启动顺序卸载全部插件。 */
    Result unloadAll();

    /** @brief 返回当前已启动插件 id 列表（按启动顺序）。 */
    std::vector<std::string> listPluginIds() const;
    /** @brief 返回已装载插件 id 列表（按 id 字典序），含尚未 onStart 的。 */
    std::vector<std::string> listLoadedPluginIds() const;
    /** @brief 查询指定插件的生命周期状态。 */
    PluginState pluginState(const std::string &pluginId) const;
    /** @brief 按 id 查找已装载插件实例指针。 */
    IPlugin *findPlugin(const std::string &pluginId) const;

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
        SimfwDestroyFn destroyFn;         ///< 销毁函数指针
        PluginState state;                ///< 当前生命周期状态
        CheckReport lastReport;           ///< 最近一次清单检查报告

        /** @brief 默认构造为空/已发现状态。 */
        LoadedPlugin() : instance(0), destroyFn(0), state(PluginState::Discovered) {}
    };

    /** @brief IPluginContext 的宿主侧实现。 */
    class Context : public IPluginContext {
    public:
        /** @brief 绑定所属 PluginManager。 */
        explicit Context(PluginManager *owner) : owner_(owner) {}
        /** @brief 转发到管理器的事件总线。 */
        EventBus &eventBus() override { return owner_->bus_; }
        /** @brief 转发到进程默认线程池。 */
        ThreadPool &threadPool() override;
        /** @brief 信息日志，转入 SimLogger（文件 + 控制台）。 */
        void logInfo(const std::string &message) override;
        /** @brief 警告日志，转入 SimLogger。 */
        void logWarn(const std::string &message) override;
        /** @brief 错误日志，转入 SimLogger。 */
        void logError(const std::string &message) override;
        /** @brief 按 id 查找已装载插件。 */
        IPlugin *findPlugin(const std::string &pluginId) override;
        /** @brief 返回已装载插件 id。 */
        std::vector<std::string> listLoadedPluginIds() const override;
        /** @brief 返回宿主目录。 */
        std::string hostDirectory() const override { return owner_->hostDir_; }
        /** @brief 返回宿主 argc。 */
        int hostArgc() const override { return owner_->hostArgc_; }
        /** @brief 返回宿主 argv。 */
        char **hostArgv() const override { return owner_->hostArgv_; }

    private:
        PluginManager *owner_; ///< 所属插件管理器
    };

    /** @brief 校验插件清单是否与宿主兼容。 */
    Result validateManifest(const PluginManifest *m, const std::string &path,
                            CheckReport *report) const;
    /** @brief 解析启动顺序（配置序或依赖拓扑）。 */
    Result resolveLoadOrder(std::vector<std::string> *orderedIds,
                            const std::vector<std::string> *preferredOrder) const;
    /** @brief 装载并初始化单个插件（不含 onStart）。 */
    Result loadOneUnlocked(LoadedPlugin &lp);
    /** @brief 调用插件 onStart 并置为 Running。 */
    Result startOne(LoadedPlugin &lp);
    /** @brief 停止并卸载单个插件（detach 动态库）。 */
    Result stopUnloadOne(LoadedPlugin &lp);
    /** @brief 按约定路径查找并解析默认 plugins.json。 */
    Result findDefaultPluginConfig(const std::string &pluginsDir,
                                   PluginLoadConfig *out) const;
    /** @brief 将配置条目匹配到已装载插件 id。 */
    std::string matchConfiguredEntry(const std::string &entry) const;
    /** @brief 仅装载并初始化给定路径列表（不 start）。 */
    Result loadPathsOnly(const std::vector<std::string> &paths);
    /** @brief 按给定顺序依次 onStart。 */
    Result startInOrder(const std::vector<std::string> &order);
    /** @brief 装载路径列表后按序启动。 */
    Result loadPathsAndStart(const std::vector<std::string> &paths,
                             const std::vector<std::string> *preferredOrder);

    /** @brief 比较语义化版本：have 是否 >= need。 */
    static bool versionGreaterEqual(const std::string &have, const std::string &need);
    /** @brief 返回宿主期望的编译器标识。 */
    static std::string expectedCompiler();
    /** @brief 返回宿主期望的构建类型。 */
    static std::string expectedBuildType();
    /** @brief 从路径取出文件名部分。 */
    static std::string fileBaseName(const std::string &path);
    /** @brief 返回字符串的小写副本。 */
    static std::string toLowerCopy(const std::string &s);

    EventBus bus_;              ///< 进程内事件总线
    Context ctx_;               ///< 交给插件的上下文实现
    std::string hostDir_;       ///< 宿主工作目录
    std::string pluginConfigPath_; ///< 用户指定的配置路径
    int hostArgc_;              ///< 宿主 argc
    char **hostArgv_;           ///< 宿主 argv
    std::map<std::string, std::unique_ptr<LoadedPlugin> > plugins_; ///< id → 已装载插件
    std::vector<std::string> loadOrder_; ///< 已启动插件的顺序
};

}  // namespace simfw
