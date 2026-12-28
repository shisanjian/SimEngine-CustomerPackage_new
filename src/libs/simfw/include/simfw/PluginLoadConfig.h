#pragma once

/**
 * @file PluginLoadConfig.h
 * @brief 插件装载清单配置（选哪些插件、按什么顺序）
 *
 * 配置文件默认名：plugins.json（JSON 格式）
 *
 * 查找顺序（由 PluginManager::loadDirectory 执行）：
 *   1) setPluginConfigPath() 指定的路径
 *   2) <hostDir>/config/plugins.json   ← 固定约定（hostDir=产物根，与 bin 同级）
 *   3) <pluginsDir>/plugins.json       ← 兼容旧布局
 *   4) <hostDir>/plugins.json          ← 兼容旧布局
 *
 * 运行时布局：
 *   <root>/bin/SimHost.exe ...
 *   <root>/config/plugins.json
 *
 * 若找不到配置文件，或文件里没有有效启用条目：
 *   → 装载目录内全部插件，顺序由依赖关系自动拓扑排序。
 *
 * 若配置文件有效：
 *   → 只保留清单中 enabled=true 的插件，并按数组先后顺序 onStart
 *   → 依赖必须排在被依赖者前面（例如先 simengine.core，再 sample.echo）
 *
 * 仓库源文件：config/plugins.json
 */

#include "simfw/Export.h"
#include "simfw/Status.h"

#include <string>
#include <vector>

namespace simfw {

/** @brief 解析后的装载清单。 */
struct PluginLoadConfig {
    std::vector<std::string> entries; ///< 按期望装载顺序排列的条目（id 或 DLL 名）
    std::string sourcePath;           ///< 来自哪个文件；未使用配置时为空

    /** @brief 是否已有有效启用条目。 */
    bool hasEntries(void) const { return !(entries.empty()); }
};

/**
 * @brief 从 JSON 文件解析装载清单。
 * @param path 配置文件路径（通常为 plugins.json）
 * @param out  输出；失败时不一定清空
 */
SIMFW_API Result loadPluginLoadConfigFile(const std::string &path, PluginLoadConfig *out);

}  // namespace simfw
