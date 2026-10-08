#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file LogConfigFile.h
 * @brief 从 config/logger.json 覆盖 LoggerConfig。
 *
 * 文件只含使用人员要改的项，字段名和取值是英文，说明写在中文注释里。
 * 只改文件里写了的字段。文件不存在或解析失败时不改传入的 config。
 * 测试程序继续在代码里填 LoggerConfig，不必读这个文件。
 */

#include "simlogger/Export.h"      // SIMLOGGER_API
#include "simlogger/LogConfig.h"   // LoggerConfig

#include <string>  // 路径与错误说明

namespace simlogger {

/**
 * @brief 用 logger.json 覆盖 config 中出现的字段。
 * @param path 配置文件路径，通常是 <产物根>/config/logger.json
 * @param config 成功时就地覆盖；失败时保持调用前的值
 * @param baseDir 非空时，把相对的 logDirectory 接到这个目录后面（产物根）
 * @param error 失败原因。成功时清空。可为 NULL
 * @return 文件存在且整份解析成功
 */
SIMLOGGER_API bool applyLoggerConfigFile(const std::string &path,
                                         LoggerConfig *config,
                                         const std::string &baseDir,
                                         std::string *error);

}  // namespace simlogger
