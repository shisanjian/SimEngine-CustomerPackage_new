#pragma once

/**
 * @file Export.h
 * @brief simfanout 动态库的导入导出。
 *
 * 编译 libsimfanout 时定义 SIMFANOUT_BUILD。调用方包含这些头时不定义它。
 */

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(SIMFANOUT_BUILD)
#    define SIMFANOUT_API __declspec(dllexport)
#  else
#    define SIMFANOUT_API __declspec(dllimport)
#  endif
#else
#  define SIMFANOUT_API __attribute__((visibility("default")))
#endif
