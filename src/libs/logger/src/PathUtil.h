#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file PathUtil.h
 * @brief C++14 可移植路径工具声明。不依赖 std::filesystem，兼容 gcc 7.1 / 银河麒麟 V10。
 *
 * 仅 logger 内部使用，不放进 include/simlogger，避免变成对外 API。
 */

#include <cstdint>  // uint64_t：文件大小、毫秒时间戳
#include <string>   // 路径字符串
#include <vector>   // listSubdirectories 返回子目录名列表

namespace simlogger {
namespace pathutil {  // 与业务路径逻辑隔离，避免污染 simlogger 主命名空间

std::string join(const std::string &a, const std::string &b);          // 用 '/' 拼接两段路径并规范化
std::string normalize(const std::string &path);                        // 反斜杠改正斜杠，去掉末尾多余 '/'
bool mkdirRecursive(const std::string &path);                          // 逐级创建目录，已存在不算失败
bool exists(const std::string &path);                                  // 文件或目录是否存在
bool isDirectory(const std::string &path);                             // 是否为目录
bool renamePath(const std::string &from, const std::string &to);       // 目录归档时 rename 到 archive/
uint64_t fileSize(const std::string &path);                            // 当前文件字节数，供索引 offset 使用
std::vector<std::string> listSubdirectories(const std::string &path);  // 列出直接子目录名（不含 . 和 ..）
std::vector<std::string> listEntries(const std::string &path);        // 列出直接子项名（文件和目录，不含 . 和 ..）
bool removeTree(const std::string &path);                             // 递归删除文件或目录；路径不存在视为成功
std::string formatDate(uint64_t timestampMs);                          // 本地时区 YYYY-MM-DD，用作日期子目录名
std::string formatDateTime(uint64_t timestampMs);                      // 本地时区 YYYY-MM-DD HH:MM:SS，写入 time= 字段
uint64_t nowMilliseconds();                                            // 当前墙钟 Unix 毫秒
bool isDateDirectoryName(const std::string &name);                     // 是否形如 2026-09-16
int daysBetweenDates(const std::string &fromYmd, const std::string &toYmd);  // 两个日期相差天数，归档用

}  // namespace pathutil
}  // namespace simlogger
