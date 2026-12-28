#pragma once

/**
 * @file ProbeManifest.h
 * @brief 填写探针清单里与宿主比对的那些字段。
 *
 * 操作系统、架构、编译器按当前编译目标填写，这样正常探针能装上。
 * 坏 ABI、构建类型写成 Any，由每个 cpp 在包含本头之前改宏。
 */

#include "simfw/IPlugin.h"

#ifndef PROBE_ID
#error PROBE_ID
#endif
#ifndef PROBE_VERSION
#define PROBE_VERSION "1.0.0"
#endif
#ifndef PROBE_ABI
#define PROBE_ABI simfw::kPluginAbiVersion
#endif
#ifndef PROBE_BUILD
#ifdef NDEBUG
#define PROBE_BUILD "Release"
#else
#define PROBE_BUILD "Debug"
#endif
#endif

namespace probe {

/** @brief 写入 id、版本和平台字段。依赖数组由调用方另外填。 */
inline void fillCommon(simfw::PluginManifest *manifest) {
    manifest->id = PROBE_ID;
    manifest->name = PROBE_ID;
    manifest->version = PROBE_VERSION;
    manifest->description = "热插拔探针，只供 test_plugin_hotplug 使用";
    manifest->abiVersion = PROBE_ABI;
#if defined(_WIN32)
    manifest->os = "windows";
#else
    manifest->os = "linux";
#endif
    manifest->arch = simfw::hostArch();
#if defined(__clang__)
    manifest->compiler = "mingw-clang";
#elif defined(__GNUC__)
    manifest->compiler = "gcc";
#else
    manifest->compiler = "unknown";
#endif
    manifest->buildType = PROBE_BUILD;
}

}  // namespace probe
