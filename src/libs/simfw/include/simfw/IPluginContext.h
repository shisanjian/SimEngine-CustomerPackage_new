#pragma once

/**
 * @file IPluginContext.h
 * @brief 宿主交给插件的“工具箱”
 */

#include "simfw/EventBus.h"
#include "simfw/Status.h"
#include "simfw/ThreadPool.h"

#include <string>
#include <vector>

namespace simfw {

class IPlugin; ///< 前置声明：插件接口

/** @brief 宿主向插件提供的服务上下文接口。 */
class IPluginContext {
public:
    /** @brief 虚析构。 */
    virtual ~IPluginContext(void) {}

    /** @brief 进程内事件总线（eventpp；插件互相通信）。 */
    virtual EventBus &eventBus(void) = 0;

    /** @brief 进程默认线程池（全程序共用）。插件轮询/耗时计算用 submit，不要自己 new std::thread。 */
    virtual ThreadPool &threadPool(void) = 0;

    /** @brief 信息日志。实现转入 SimLogger，插件也可直接用 SIM_INFO。 */
    virtual void logInfo(const std::string &message) = 0;
    /** @brief 警告日志。实现转入 SimLogger。 */
    virtual void logWarn(const std::string &message) = 0;
    /** @brief 错误日志。实现转入 SimLogger。 */
    virtual void logError(const std::string &message) = 0;

    /** @brief 按 id 查找已装载插件实例。 */
    virtual IPlugin *findPlugin(const std::string &pluginId) = 0;
    /** @brief 返回宿主工作目录（产物根）。 */
    virtual std::string hostDirectory(void) const = 0;
    /** @brief 返回宿主命令行参数个数。 */
    virtual int hostArgc(void) const = 0;
    /** @brief 返回宿主命令行参数数组。 */
    virtual char **hostArgv(void) const = 0;
    /**
     * @brief 已经装载进管理器的插件 id，按 id 字典序。
     * 在 onStart 里调用，能看到这一批全部插件，包括自己。
     * onLoad、onInit 期间，自己和排在后面的插件还没登记。
     */
    virtual std::vector<std::string> listLoadedPluginIds(void) const = 0;
};

}  // namespace simfw
