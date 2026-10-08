#pragma once

/**
 * @file Export.h
 * @brief simauth.dll 的导入导出宏。编译本库时定义 SIMAUTH_BUILD。
 */

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(SIMAUTH_BUILD)
#    define SIMAUTH_API __declspec(dllexport)
#  else
#    define SIMAUTH_API __declspec(dllimport)
#  endif
#else
#  define SIMAUTH_API __attribute__((visibility("default")))
#endif
