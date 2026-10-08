#pragma once

/**
 * @file Export.h
 * @brief simrecord.dll 的导入导出宏。编译本库时定义 SIMRECORD_BUILD。
 */

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(SIMRECORD_BUILD)
#    define SIMRECORD_API __declspec(dllexport)
#  else
#    define SIMRECORD_API __declspec(dllimport)
#  endif
#else
#  define SIMRECORD_API __attribute__((visibility("default")))
#endif
