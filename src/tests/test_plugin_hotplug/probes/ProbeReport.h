#pragma once

/**
 * @file ProbeReport.h
 * @brief 把探针里的计数写到宿主目录。
 *
 * 普通插件卸载时会 FreeLibrary。动态库里的静态变量随后不能再读。
 * onUnload 还在库映射期间，这时把数字写进文本，测试再读文件。
 */

#include <fstream>
#include <string>

namespace probe {

/** @brief 覆盖写成若干行 key=value。失败时测试读不到文件，按未通过处理。 */
inline void writeReport(const std::string &path, const std::string &body) {
    std::ofstream out(path.c_str(), (std::ios::binary) | (std::ios::trunc));
    out << body;
}

}  // namespace probe
