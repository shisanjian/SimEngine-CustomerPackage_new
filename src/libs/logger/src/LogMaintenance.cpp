/**
 * @file LogMaintenance.cpp
 * @brief 日期目录归档，以及 archive 超期删除。只碰文件系统，不写仿真状态。
 */

#include "simlogger/LogMaintenance.h"

#include "PathUtil.h"

namespace simlogger {

/** @brief 超期日期目录改名进 archive/。目标已存在则跳过，避免覆盖另一份归档。 */
int archiveExpiredDateDirs(const std::string &logRoot,
                           const std::string &todayYmd,
                           int archiveDays) {
    if (archiveDays <= 0) {                              // 配置成不归档
        return 0;
    }
    const std::string archiveRoot = pathutil::join(logRoot, "archive");  // 归档根
    const std::vector<std::string> dirs = pathutil::listSubdirectories(logRoot);
    int moved = 0;                                       // 本次真正 rename 成功的个数
    for (std::size_t i = 0; i < dirs.size(); ++i) {
        const std::string &name = dirs[i];
        if ((name == "archive") || (!(pathutil::isDateDirectoryName(name)))) {
            continue;                                    // 跳过 archive 自己和非日期目录
        }
        const int age = pathutil::daysBetweenDates(name, todayYmd);
        if (age <= archiveDays) {                        // 还在保留天数内
            continue;
        }
        pathutil::mkdirRecursive(archiveRoot);           // 有东西要搬才创建 archive
        const std::string from = pathutil::join(logRoot, name);
        const std::string to = pathutil::join(archiveRoot, name);
        if (pathutil::exists(to)) {                      // 已经归档过同名日期
            continue;
        }
        if (pathutil::renamePath(from, to)) {            // 同盘改名，不复制文件内容
            ++moved;
        }
    }
    return moved;
}

/** @brief 删除 archive 中过期的日期目录。不碰仍在 logRoot 下、还没归档的目录。 */
int purgeExpiredArchive(const std::string &logRoot,
                        const std::string &todayYmd,
                        int purgeDays) {
    if (purgeDays <= 0) {                                // 配置成不删除
        return 0;
    }
    const std::string archiveRoot = pathutil::join(logRoot, "archive");
    if (!(pathutil::isDirectory(archiveRoot))) {           // 还没有归档目录
        return 0;
    }
    const std::vector<std::string> dirs = pathutil::listSubdirectories(archiveRoot);
    int removed = 0;
    for (std::size_t i = 0; i < dirs.size(); ++i) {
        const std::string &name = dirs[i];
        if (!(pathutil::isDateDirectoryName(name))) {      // 只删日期目录，不动手工放进来的其它文件夹
            continue;
        }
        const int age = pathutil::daysBetweenDates(name, todayYmd);
        if (age <= purgeDays) {                          // 未超过删除期限
            continue;
        }
        const std::string full = pathutil::join(archiveRoot, name);
        if (pathutil::removeTree(full)) {                // 连同里面的 runtime.log 一起删
            ++removed;
        }
    }
    return removed;
}

}  // namespace simlogger
