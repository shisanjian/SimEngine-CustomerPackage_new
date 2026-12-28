#pragma once

/**
 * @file Export.h
 * @brief simdb 动态库的符号导入导出。
 *
 * 编译 libsimdb 本身时定义 SIMDB_BUILD，头文件里的类标记为导出。
 * 插件和 SimHost 包含这个头时不定义该宏，标记为导入。
 * Linux 上用默认可见性，隐藏其余符号，避免和别的库撞名。
 */

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(SIMDB_BUILD)
// 编这个动态库时导出 Database 等公共类。
#    define SIMDB_API __declspec(dllexport)
#  else
// 插件和宿主引用这个动态库时改成导入。
#    define SIMDB_API __declspec(dllimport)
#  endif
#else
// Linux 只把标了 SIMDB_API 的符号公开，其余保持隐藏。
#  define SIMDB_API __attribute__((visibility("default")))
#endif
