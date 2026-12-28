#pragma once

/**
 * @file Export.h
 * @brief simsession 动态库的导入导出。
 *
 * 编译 libsimsession 或 libsimsession_host 时定义 SIMSESSION_BUILD。调用方包含这些头时不定义它。
 */

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(SIMSESSION_BUILD)
#    define SIMSESSION_API __declspec(dllexport)
#  else
#    define SIMSESSION_API __declspec(dllimport)
#  endif
#else
#  define SIMSESSION_API __attribute__((visibility("default")))
#endif
