#pragma once

/**
 * @file LogMaintenance.h
 * @brief 日志目录归档与 archive 清理。写线程和测试都可以调用，不进仿真线程。
 *
 * 滚动本身仍由 FileSink 的按大小滚动完成。这里只做两件目录级的事：
 *   1. 把 logRoot 下过期的 YYYY-MM-DD 目录搬进 logRoot/archive/
 *   2. 删除 archive 里更老的日期目录
 */

#include "simlogger/Export.h"

#include <string>

namespace simlogger {

/**
 * @brief 把早于 archiveDays 的日期目录从 logRoot 搬到 logRoot/archive。
 * @return 成功搬动的目录个数。archiveDays<=0 时什么也不做。
 */
SIMLOGGER_API int archiveExpiredDateDirs(const std::string &logRoot,
                                         const std::string &todayYmd,
                                         int archiveDays);

/**
 * @brief 删除 archive 里早于 purgeDays 的日期目录（含其中的日志文件）。
 * @return 成功删除的目录个数。purgeDays<=0 时什么也不做。
 */
SIMLOGGER_API int purgeExpiredArchive(const std::string &logRoot,
                                      const std::string &todayYmd,
                                      int purgeDays);

}  // namespace simlogger
