#pragma once

/**
 * @file Types.h
 * @brief 框架里常用的“小结构体 / 枚举”
 *
 * 把分散的数据类型集中放这里，头文件互相引用时更清晰。
 */

#include <cstdint>
#include <string>
#include <vector>

namespace simfw {

/**
 * @brief 插件 ABI 版本号。
 *
 * ABI = Application Binary Interface（二进制接口）。
 * 宿主与插件必须用同一套头文件“布局”，否则调用会乱套。
 * 若将来改了 IPlugin 虚函数表顺序，请把这个数字 +1。
 */
static const std::uint32_t kPluginAbiVersion = 3;

/**
 * @brief 插件生命周期状态（装载过程中会依次变化）。
 *
 * 典型顺序：
 *   Discovered → Checked → Loaded → Initialized → Running → Stopped
 * 出错时可能变成 Faulted。
 */
enum class PluginState {
    Discovered = 0, ///< 刚被扫描到（还没检查）
    Checked,        ///< 检查通过（版本/OS/编译器等 OK）
    Loaded,         ///< 动态库已装入，对象已创建
    Initialized,    ///< onInit 完成（可 subscribe / 保存句柄）
    Running,        ///< onStart 完成，正在运行
    Stopped,        ///< 已停止/已卸载
    Faulted         ///< 出错
};

/** @brief 状态转字符串，便于日志输出。 */
inline const char *pluginStateToString(PluginState s) {
    switch (s) {
    case PluginState::Discovered: return "Discovered";
    case PluginState::Checked: return "Checked";
    case PluginState::Loaded: return "Loaded";
    case PluginState::Initialized: return "Initialized";
    case PluginState::Running: return "Running";
    case PluginState::Stopped: return "Stopped";
    case PluginState::Faulted: return "Faulted";
    default:
        break;
    }
    return "Unknown";
}

/**
 * @brief 当前编译目标的 CPU 架构。
 *
 * 插件清单的 arch 与宿主校验共用这个结果。
 * 64 位 ARM 为 "aarch64"，32 位 ARM 为 "arm"，64 位 x86 为 "x86_64"。
 */
inline const char *hostArch(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "aarch64";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm";
#elif defined(__x86_64__) || defined(__amd64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__i386__) || defined(_M_IX86)
    return "x86";
#else
    return "unknown";
#endif
}

/**
 * @brief 插件依赖描述。
 *
 * 例如示例插件依赖仿真引擎：
 *   id = "simengine.core", minVersion = "0.1.0", optional = false
 * 装载时会先装依赖，再装自己（拓扑排序）。
 */
struct PluginDependency {
    std::string id;          ///< 依赖的插件 id
    std::string minVersion;  ///< 要求的最低版本，如 "0.1.0"
    bool optional;           ///< true=缺少也能继续；false=缺少则失败
};

/**
 * @brief 插件清单（元数据）。
 *
 * 每个插件 DLL 必须导出 simfw_plugin_manifest()，返回这份信息。
 * 宿主装载前会核对：操作系统、架构、编译器、构建类型、ABI 版本。
 *
 * 注意：这里的指针字段指向插件内部的静态字符串，不要 free。
 */
struct PluginManifest {
    const char *id;              ///< 唯一标识，如 "simengine.core"
    const char *name;            ///< 显示名称
    const char *version;         ///< 语义化版本，如 "0.1.0"
    const char *description;     ///< 一句话说明
    std::uint32_t abiVersion;    ///< 必须等于 kPluginAbiVersion
    const char *os;              ///< "windows" 或 "linux"
    const char *arch;            ///< 须与宿主 hostArch() 一致，如 "x86_64"、"aarch64"
    const char *compiler;        ///< 如 "mingw-clang"（须与宿主一致）
    const char *buildType;       ///< "Debug" / "Release" / "Any"
    const PluginDependency *dependencies; ///< 依赖数组，可为 nullptr
    std::size_t dependencyCount; ///< 依赖个数
};

/** @brief 检查报告里的一项。 */
struct CheckItem {
    std::string name;     ///< 检查项名称（如 abiVersion）
    std::string expected; ///< 期望值
    std::string actual;   ///< 实际值
    bool passed;          ///< 该项是否通过
    /** @brief 默认构造：标记为未通过。 */
    CheckItem(void) : passed(false) {}
};

/** @brief 插件检查总报告。 */
struct CheckReport {
    bool passed;                   ///< 全部检查项是否通过
    std::vector<CheckItem> items;  ///< 各项检查明细
    std::string summary;           ///< 给人看的总述
    /** @brief 默认构造：标记为未通过。 */
    CheckReport(void) : passed(false) {}
};

}  // namespace simfw
