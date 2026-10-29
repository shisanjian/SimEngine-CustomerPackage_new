#pragma once

/**
 * @file Export.h
 * @brief simdb 动态库的导入导出宏。编译本库时定义 SIMDB_BUILD。
 */

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(SIMDB_BUILD)
#    define SIMDB_API __declspec(dllexport)
#  else
#    define SIMDB_API __declspec(dllimport)
#  endif
#else
#  define SIMDB_API __attribute__((visibility("default")))
#endif
