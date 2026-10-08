#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file Export.h
 * @brief simlogger.dll（产物名 liblogger.dll）的符号导入/导出宏。
 *
 * 业务模块只链接本库、只包含 simlogger 头文件，禁止直接包含 spdlog。
 *
 * Windows / Cygwin：
 *   - 编译本库时定义 SIMLOGGER_BUILD → __declspec(dllexport)，把 API 导出给宿主/插件
 *   - 宿主、插件、其它库链接时未定义该宏 → __declspec(dllimport)，从 DLL 导入符号
 * Linux / 银河麒麟：
 *   - 使用 default visibility，保证动态库对外可见（配合 -fvisibility=hidden 时仍能导出）
 */

// Windows 与 Cygwin 使用 MSVC/MinGW 的 dllimport/dllexport 机制
#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(SIMLOGGER_BUILD)                 // 正在编译 logger 动态库本身
#    define SIMLOGGER_API __declspec(dllexport)  // 把类/函数导出到 DLL
#  else                                        // 正在编译使用本库的宿主或插件
#    define SIMLOGGER_API __declspec(dllimport)  // 从 DLL 导入符号
#  endif
#else                                          // 非 Windows：ELF 动态库
#  define SIMLOGGER_API __attribute__((visibility("default")))  // 明确导出，避免 hidden 默认可见性把 API 藏掉
#endif
