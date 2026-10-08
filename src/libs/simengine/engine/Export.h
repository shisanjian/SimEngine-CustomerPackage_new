#pragma once

/**
 * @file Export.h
 * @brief 仿真引擎库（simengine.dll）导出宏
 *
 * - 编译 simengine 时定义 SIMENGINE_BUILD → dllexport
 * - 插件/其它目标链接时 → dllimport
 * - 非 Windows 平台使用默认可见性属性导出符号
 */

#if defined(_WIN32)
#  if defined(SIMENGINE_BUILD)
#    define SIMENGINE_API __declspec(dllexport)  ///< Windows：编译本库时导出符号
#  else
#    define SIMENGINE_API __declspec(dllimport)  ///< Windows：链接本库时导入符号
#  endif
#else
#  define SIMENGINE_API __attribute__((visibility("default")))  ///< 非 Windows：默认可见性导出
#endif
