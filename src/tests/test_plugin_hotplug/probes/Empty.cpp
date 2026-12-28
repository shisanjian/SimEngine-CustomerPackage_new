/**
 * @file Empty.cpp
 * @brief 合法的动态库，但不导出插件入口。
 *
 * 用来和「文本文件头不是 MZ」分开：文件头通过之后，还要有
 * simfw_plugin_manifest、simfw_create_plugin、simfw_destroy_plugin。
 * 这里只导出一个无关符号，装载必须失败，并且不能留在已装载列表里。
 */

#if defined(_WIN32)
#define HOTPLUG_EXPORT __declspec(dllexport)
#else
#define HOTPLUG_EXPORT __attribute__((visibility("default")))
#endif

extern "C" HOTPLUG_EXPORT int hotplug_empty_anchor(void) { return 1; }
