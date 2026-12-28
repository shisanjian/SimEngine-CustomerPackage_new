/**
 * @file main.cpp
 * @brief 日志清理、滚动、内存索引和丢弃计数。
 */

#include "simlogger/LogConfigFile.h"
#include "simlogger/LogMaintenance.h"
#include "simlogger/PerfStats.h"
#include "simlogger/SimLogger.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <direct.h>
#include <sys/stat.h>
#else
#include <sys/stat.h>
#endif

namespace {

int g_failed = 0;  // 失败条数，最后决定退出码

void expect(bool cond, const char *what) {
    if (!(cond)) {
        std::cout << "失败: " << what << std::endl;
        ++g_failed;
    } else {
        std::cout << "通过: " << what << std::endl;
    }
}

void testLoggerConfigFile(void) {
    simlogger::LoggerConfig original;
    original.logDirectory = "KEEP";
    std::string error;
    const bool missing = simlogger::applyLoggerConfigFile(
        "test_logger_config_missing.json", &original, "", &error);
    expect(!(missing), "缺少 logger.json 时返回失败");
    expect(original.logDirectory == "KEEP", "缺少文件时不改已有配置");

    {
        std::ofstream out("test_logger_bad.json", std::ios::binary);
        out << "{\n  // 详细程度写错\n  \"logLevel\": \"NO_SUCH\"\n}\n";
    }
    simlogger::LoggerConfig kept;
    kept.logDirectory = "KEEP";
    const bool badOk = simlogger::applyLoggerConfigFile(
        "test_logger_bad.json", &kept, "D:/root", &error);
    expect(!(badOk), "无法识别的等级会失败");
    expect(kept.logDirectory == "KEEP", "解析失败时不改已有配置");

    {
        std::ofstream out("test_logger_ok.json", std::ios::binary);
        out << "// 文件头注释\n"
            << "{\n"
            << "  \"logDirectory\": \"config/logs\",\n"
            << "  \"maxFileSizeMB\": 2,\n"
            << "  \"maxFilesPerDay\": 3,\n"
            << "  \"archiveDays\": 0,\n"
            << "  \"purgeArchiveDays\": 0,\n"
            << "  \"consoleEnabled\": false,\n"
            << "  \"logLevel\": \"Warn\",\n"
            << "  \"logPerfStats\": true\n"
            << "}\n";
    }
    simlogger::LoggerConfig cfg;
    const bool loaded = simlogger::applyLoggerConfigFile(
        "test_logger_ok.json", &cfg, "D:/product", &error);
    expect(loaded, error.empty() ? "合法 logger.json 能读入" : error.c_str());
    expect(cfg.logDirectory == "D:/product/config/logs", "相对目录接到产物根后面");
    expect(cfg.maxFileSizeBytes == 2U * 1024U * 1024U, "文件大小按 MB 换算");
    expect(cfg.maxFilesPerDay == 3, "每天保留文件数来自配置");
    expect(cfg.archiveDays == 0, "填 0 表示不归档");
    expect(cfg.purgeArchiveDays == 0, "填 0 表示不删除归档");
    expect(cfg.queueCapacity == 8192, "队列长度不在配置文件里，保持缺省");
    expect(!(cfg.consoleEnabled), "屏幕显示来自配置");
    expect(cfg.fileEnabled, "没写是否保存文件时保持缺省");
    expect(cfg.overflowPolicy == simlogger::LogOverflowPolicy::DropLowest, "溢出策略不在配置文件里");
    expect(cfg.globalLevel == simlogger::LogLevel::Warn, "警告对应 Warn");
    expect(cfg.logPerfStats, "结束时写性能统计来自配置");
    expect(cfg.categoryLevels[simlogger::categoryIndex(simlogger::LogCategory::Plugin)] ==
               simlogger::LogLevel::Off,
           "写了详细程度后，各类都跟随这一档");
    expect(cfg.categoryLevels[simlogger::categoryIndex(simlogger::LogCategory::Model)] ==
               simlogger::LogLevel::Off,
           "模型类别不再单独保持 Debug");

    {
        std::ofstream out("test_logger_abs.json", std::ios::binary);
        out << "{ \"logDirectory\": \"E:/logs\" }\n";
    }
    simlogger::LoggerConfig absCfg;
    const bool absOk = simlogger::applyLoggerConfigFile(
        "test_logger_abs.json", &absCfg, "D:/product", &error);
    expect(absOk, "绝对路径配置能读入");
    expect(absCfg.logDirectory == "E:/logs", "绝对路径不再拼到产物根后面");

    {
        std::ofstream out("test_logger_dev.json", std::ios::binary);
        out << "{ \"queueCapacity\": 16 }\n";
    }
    simlogger::LoggerConfig devCfg;
    devCfg.logDirectory = "KEEP";
    const bool devOk = simlogger::applyLoggerConfigFile(
        "test_logger_dev.json", &devCfg, "D:/product", &error);
    expect(!(devOk), "队列长度这类开发参数不能写进配置");
    expect(devCfg.logDirectory == "KEEP", "不认识的项目不会改已有配置");

    simlogger::LoggerConfig shipped;
    std::string shippedError;
    const bool shippedOk = simlogger::applyLoggerConfigFile(
        "../config/logger.json", &shipped, "D:/product", &shippedError);
    if ((!(shippedOk)) && (shippedError.find("找不到") != std::string::npos)) {
        std::cout << "跳过: 产物根还没有 logger.json" << std::endl;
    } else {
        expect(shippedOk, shippedError.empty() ? "仓库 logger.json 能读入" : shippedError.c_str());
        expect(shipped.logDirectory == "D:/product/config/logs", "仓库 logger.json 的目录接到产物根后面");
        expect(shipped.maxFileSizeBytes == 10U * 1024U * 1024U, "仓库 logger.json 的 10MB 已换算");
        expect(shipped.globalLevel == simlogger::LogLevel::Info, "仓库 logger.json 的 logLevel 是 Info");
        expect(shipped.categoryLevels[simlogger::categoryIndex(simlogger::LogCategory::Model)] ==
                   simlogger::LogLevel::Off,
               "仓库 logger.json 不再按类别单独设等级");
        expect(shipped.consoleEnabled, "仓库 logger.json 在屏幕上显示");
        expect(shipped.fileEnabled, "仓库 logger.json 保存到文件");
        expect(!(shipped.logPerfStats), "仓库 logger.json 默认不写性能统计");
    }

    (void)std::remove("test_logger_bad.json");
    (void)std::remove("test_logger_ok.json");
    (void)std::remove("test_logger_abs.json");
    (void)std::remove("test_logger_dev.json");
}

bool isDir(const std::string &path) {
    struct stat st;
    return (stat(path.c_str(), &st) == 0) && (((st.st_mode) & (S_IFDIR)) != 0);
}

bool isFile(const std::string &path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    return static_cast<bool>(in);
}

void makeDir(const std::string &path) {
#if defined(_WIN32)
    _mkdir(path.c_str());
#else
    mkdir(path.c_str(), 0755);  /* octal */
#endif
}

void wipe(const std::string &path) {
#if defined(_WIN32)
    const std::string cmd = "rmdir /s /q \"" + path + "\"";
    (void)std::system(cmd.c_str());
#else
    const std::string cmd = "rm -rf \"" + path + "\"";
    (void)std::system(cmd.c_str());
#endif
}

void touch(const std::string &path) {
    std::ofstream out(path.c_str(), std::ios::binary);
    out << "log-line\n";
}

std::string todayYmd(void) {
    const std::time_t now = std::time(nullptr);
    std::tm tm;
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    return std::string(buf);
}

}  // namespace

int main(void) {
    testLoggerConfigFile();
    wipe("test_support_logs");                         // 清掉上一轮残留
    makeDir("test_support_logs");
    makeDir("test_support_logs/2000-01-01");           // 很老的活动目录，应当被归档
    touch("test_support_logs/2000-01-01/runtime.log");
    makeDir("test_support_logs/archive");
    makeDir("test_support_logs/archive/2001-01-01");   // 已经在 archive 里、也很老，应当删除
    touch("test_support_logs/archive/2001-01-01/runtime.log");
    makeDir("test_support_logs/archive/2099-06-01");   // 未来日期，不能删
    touch("test_support_logs/archive/2099-06-01/runtime.log");

    const int moved = simlogger::archiveExpiredDateDirs("test_support_logs", "2026-09-28", 30);
    const int purged = simlogger::purgeExpiredArchive("test_support_logs", "2026-09-28", 30);
    expect(moved >= 1, "过期日期目录被搬进 archive");
    expect(purged >= 1, "archive 里更老的目录被删除");
    expect(!(isDir("test_support_logs/2000-01-01")), "2000-01-01 已离开活动目录");
    expect(!(isDir("test_support_logs/archive/2000-01-01")), "刚归档的 2000-01-01 也超过删除期限");
    expect(!(isDir("test_support_logs/archive/2001-01-01")), "2001-01-01 已删除");
    expect(isDir("test_support_logs/archive/2099-06-01"), "未到期的 archive 目录还在");

    wipe("test_support_roll");
    simlogger::LoggerConfig roll;
    roll.logDirectory = "test_support_roll";
    roll.maxFileSizeBytes = 300;                       // 很小，几条日志就会滚动
    roll.maxFilesPerDay = 5;
    roll.archiveDays = 0;                              // 这次不测归档
    roll.purgeArchiveDays = 0;
    roll.consoleEnabled = false;
    roll.fileEnabled = true;
    roll.indexEnabled = false;
    simlogger::SimLogger::instance().initialize(roll);
    for (int i = 0; i < 40; ++i) {
        SIM_INFO() << "滚动测试行 " << i << " XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX";
    }
    simlogger::SimLogger::instance().flush();
    simlogger::SimLogger::instance().shutdown();       // 必须在主线程停写线程，避免退出时卡住
    const std::string rolled = "test_support_roll/" + todayYmd() + "/runtime.1.log";
    expect(isFile(rolled), "单文件超过大小后出现 runtime.1.log");

    wipe("test_support_index");
    simlogger::LoggerConfig indexCfg;
    indexCfg.logDirectory = "test_support_index";
    indexCfg.consoleEnabled = false;
    indexCfg.indexEnabled = true;                      // 挂上内存索引，不连接数据库
    indexCfg.maxFileSizeBytes = 1024 * 1024;
    simlogger::SimLogger::instance().initialize(indexCfg);
    SIM_INFO() << "INDEX_MARKER_42";
    simlogger::SimLogger::instance().flush();
    simlogger::LogQuery query;
    query.limit = 20;
    const std::vector<simlogger::LogIndexRecord> rows =
        simlogger::SimLogger::instance().queryIndex(query);
    bool found = false;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        std::string line;
        if (!(simlogger::SimLogger::instance().readIndexDetail(rows[i], &line))) {
            continue;
        }
        if (line.find("INDEX_MARKER_42") != std::string::npos) {
            found = true;
        }
    }
    expect(!(rows.empty()), "内存索引里有记录");
    expect(found, "按偏移回读的行里有标记文本");
    simlogger::SimLogger::instance().shutdown();

    simlogger::PerfStats::reset();
    simlogger::LoggerConfig dropCfg;
    dropCfg.logDirectory = "test_support_drop";
    dropCfg.consoleEnabled = false;
    dropCfg.queueCapacity = 1;                         // 写线程被按住时，第二条起就会丢
    dropCfg.overflowPolicy = simlogger::LogOverflowPolicy::DropLowest;
    wipe("test_support_drop");
    simlogger::SimLogger::instance().initialize(dropCfg);
    simlogger::SimLogger::instance().setWriterPaused(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));  // 等写线程进入暂停
    for (int i = 0; i < 30; ++i) {
        SIM_INFO() << "会被丢掉的调试行 " << i;
    }
    const simlogger::PerfSnapshot snap = simlogger::PerfStats::snapshot();
    expect(snap.logDropped > 0, "队列满时日志丢弃计数大于 0");
    simlogger::SimLogger::instance().setWriterPaused(false);
    simlogger::SimLogger::instance().shutdown();

    if (g_failed == 0) {
        std::cout << "日志维护测试全部通过" << std::endl;
        return 0;
    }
    std::cout << "日志维护测试失败 " << g_failed << " 项" << std::endl;
    return 1;
}
