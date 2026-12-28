#pragma once

/**
 * @file PluginScope.h
 * @brief 当前线程正在执行哪个插件。订阅和线程池任务按这个 id 归属。
 */

#include "simfw/Export.h"

#include <string>

namespace simfw {

/** @brief 读当前线程的插件 id。空串表示宿主自己，不随某个插件一起卸。 */
SIMFW_API std::string activePlugin(void);

/** @brief 设置当前线程的插件 id。空串表示离开插件代码。 */
SIMFW_API void setActivePlugin(const std::string &pluginId);

/**
 * @brief 进入一段插件代码，离开时恢复原来的 id。
 * 可以嵌套。总线回调和 onLoad/onInit/onStart/onStop/onUnload 都用它。
 */
class SIMFW_API PluginActivation {
public:
    explicit PluginActivation(const std::string &pluginId);
    ~PluginActivation(void);

private:
    std::string previous_;
    PluginActivation(const PluginActivation &);
    PluginActivation &operator=(const PluginActivation &);
};

}  // namespace simfw
