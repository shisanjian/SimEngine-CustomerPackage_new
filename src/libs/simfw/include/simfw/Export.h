#pragma once

/**
 * @file Export.h
 * @brief DLL 导出/导入宏（给新手看的说明）
 *
 * Windows 下，写在“库自己内部”的函数要用 dllexport 导出；
 * 别的程序“使用这个库”时，头文件里看到的是 dllimport。
 *
 * 我们约定：
 * - 编译 simfw.dll 时定义宏 SIMFW_BUILD → SIMFW_API = dllexport
 * - 宿主/插件链接 simfw 时不定义 SIMFW_BUILD → SIMFW_API = dllimport
 * - 插件自己导出的入口函数用 SIMFW_PLUGIN_API（始终 dllexport）
 */

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(SIMFW_BUILD)
#    define SIMFW_API __declspec(dllexport)   /* 编译本库时导出符号 */
#  else
#    define SIMFW_API __declspec(dllimport)   /* 使用本库时导入符号 */
#  endif
#  define SIMFW_PLUGIN_API __declspec(dllexport) /* 插件 DLL 入口始终导出 */
#else
/* Linux/macOS：用可见性属性，效果类似导出符号 */
#  define SIMFW_API __attribute__((visibility("default")))        /* 框架 API 可见性 */
#  define SIMFW_PLUGIN_API __attribute__((visibility("default"))) /* 插件入口可见性 */
#endif
