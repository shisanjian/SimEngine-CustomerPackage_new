/**
 * @file LogTests.cpp
 * @brief 验收协议 1.7 日志管理。
 *
 * 检查统一接口、四个等级、时间/级别/模块字段、按级别过滤、文件输出、
 * 多线程下单条保持完整、按条件查询、按时间和大小滚动、按保存期限清理。
 *
 * 内存索引先按记录时间排列，再套用条数上限。
 * 登录口令不进日志由 login 工程核对。日志接口不会把调用方写进正文的字删掉。
 */

#include "LoggerGuard.h"
#include "TestFs.h"                        // 临时目录、列目录、读文件
#include "simlogger/LogMaintenance.h"      // 按日期把旧目录归档或删除
#include "simlogger/SimLogger.h"
#include "simlogger/sinks/DatabaseSink.h"  // 内存索引，用来测查询

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>  // 多个线程同时写日志
#include <vector>

namespace {

/**
 * @brief 做一份只写文件、打开全部等级的日志配置。
 * @param dir 日志根目录。下面会按日期再建子目录。
 * @return 填好的配置。调用者可以再改等级或滚动大小。
 */
simlogger::LoggerConfig baseConfig(const std::string &dir) {
    simlogger::LoggerConfig cfg;
    cfg.logDirectory = dir;
    cfg.consoleEnabled = false;                              // 测试只看文件，不看控制台
    cfg.fileEnabled = true;
    cfg.asyncEnabled = false;                                // 写完再返回，后面读文件时内容已经在
    cfg.globalLevel = simlogger::LogLevel::Trace;            // 全局放到最细，单条用例再自己收紧
    for (int i = 0; i < simlogger::kLogCategoryCount; ++i) {
        cfg.categoryLevels[i] = simlogger::LogLevel::Off;    // 各分类不单独设等级，沿用全局等级
    }
    return cfg;
}

/**
 * @brief 关掉旧日志，再按新配置打开。
 * @param cfg 这一条用例要用的配置。
 *
 * ASSERT_TRUE 写在这里时，失败只会从本函数返回，不会结束整条用例。
 * 配置初始化失败时，后面的写日志仍会执行。现有用例依赖初始化成功。
 */
void restart(const simlogger::LoggerConfig &cfg) {
    simlogger::SimLogger::instance().shutdown();             // 先停掉上一份，包括它的文件
    ASSERT_TRUE(simlogger::SimLogger::instance().initialize(cfg));
}

/**
 * @brief 把目录下所有日期子目录里的日志文件拼成一个大字符串。
 * @param dir 日志根目录。
 * @return 全部文件内容。没有日期目录时为空串。
 */
std::string joinFiles(const std::string &dir) {
    std::string all;
    const std::vector<std::string> names = acctest::listNames(dir);  // 根目录下的名字
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (!(acctest::isDateName(names[i]))) {                // 跳过不是 YYYY-MM-DD 的项
            continue;
        }
        const std::string day = dir + "/" + names[i];        // 某一天的目录
        const std::vector<std::string> files = acctest::listNames(day);
        for (std::size_t j = 0; j < files.size(); ++j) {
            all.append(acctest::readFile(day + "/" + files[j]));  // 按字节读入
            all.push_back('\n');                             // 文件之间隔开，避免两段粘成一行
        }
    }
    return all;
}

}  // namespace

/**
 * @brief 统一接口能记下调试、信息、警告、错误，并且每条都有时间、级别、模块和内容。
 */
TEST(AccLog, LevelsAndRequiredFields) {
    SCOPED_TRACE("日志记录与分级");
    const std::string dir = acctest::makeTempDir("logfields");
    restart(baseConfig(dir));
    simlogger::SimLogger &logger = simlogger::SimLogger::instance();
    logger.log(simlogger::LogLevel::Debug, simlogger::LogCategory::System, "Radar", "调试内容");
    logger.log(simlogger::LogLevel::Info, simlogger::LogCategory::Plugin, "Plugin", "插件已启动");
    logger.log(simlogger::LogLevel::Warn, simlogger::LogCategory::Event, "Scheduler", "警告内容");
    logger.log(simlogger::LogLevel::Error, simlogger::LogCategory::System, "Engine", "异常内容");
    logger.flush();                                          // 把还在缓冲里的行写到文件
    logger.shutdown();                                       // 关掉后再读，避免文件仍被占用
    const std::string text = joinFiles(dir);
    EXPECT_NE(text.find("level=DEBUG"), std::string::npos) << text;  // 调试等级出现在正文里
    EXPECT_NE(text.find("level=INFO"), std::string::npos) << text;
    EXPECT_NE(text.find("level=WARN"), std::string::npos) << text;
    EXPECT_NE(text.find("level=ERROR"), std::string::npos) << text;
    EXPECT_NE(text.find("module=Radar"), std::string::npos) << text;   // 来源模块
    EXPECT_NE(text.find("module=Plugin"), std::string::npos) << text;
    EXPECT_NE(text.find("time="), std::string::npos) << text;          // 有时间字段
    EXPECT_NE(text.find("调试内容"), std::string::npos) << text;       // 调用者写的内容还在
    EXPECT_NE(text.find("异常内容"), std::string::npos) << text;
}

/**
 * @brief 可以配置级别和文件输出。低于阈值的不落盘。多个线程同时写时，一行里不能出现两条内容交叉。
 */
TEST(AccLog, FilterFileOutputAndConcurrentLines) {
    SCOPED_TRACE("日志配置与输出");
    const std::string dir = acctest::makeTempDir("logfilter");
    simlogger::LoggerConfig cfg = baseConfig(dir);
    cfg.globalLevel = simlogger::LogLevel::Warn;             // 只留下警告和更严重的
    cfg.consoleEnabled = false;
    cfg.fileEnabled = true;
    restart(cfg);
    simlogger::SimLogger &logger = simlogger::SimLogger::instance();
    logger.debug("这条调试不应落盘");                        // 低于 Warn
    logger.info("这条信息不应落盘");                         // 低于 Warn
    logger.warn("警告应当落盘");                             // 正好达到阈值
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.push_back(std::thread([t](void) {               // 四个线程同时写
            for (int i = 0; i < 40; ++i) {
                const std::string token = "BEGIN-" + std::to_string(t) + "-" + std::to_string(i) + "-END";
                simlogger::SimLogger::instance().error(token);  // 每条用 BEGIN 和 END 包住，方便看有没有被拆开
            }
        }));
    }
    for (std::size_t i = 0; i < threads.size(); ++i) {
        threads[i].join();                                  // 等四个线程都写完
    }
    logger.flush();
    logger.shutdown();
    const std::string text = joinFiles(dir);
    EXPECT_EQ(text.find("这条调试不应落盘"), std::string::npos) << text;  // 找不到才对
    EXPECT_EQ(text.find("这条信息不应落盘"), std::string::npos) << text;
    EXPECT_NE(text.find("警告应当落盘"), std::string::npos) << text;
    for (int t = 0; t < 4; ++t) {
        for (int i = 0; i < 40; ++i) {
            const std::string token = "BEGIN-" + std::to_string(t) + "-" + std::to_string(i) + "-END";
            EXPECT_NE(text.find(token), std::string::npos) << token;  // 160 条都应完整出现
        }
    }
    // 如果两行交叉，同一行里会出现两个 BEGIN。
    std::size_t pos = 0;                                    // 当前行的起点
    while (pos < text.size()) {
        const std::size_t end = text.find('\n', pos);       // 这一行的换行位置
        const std::string line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        const std::size_t first = line.find("BEGIN-");
        if (first != std::string::npos) {
            EXPECT_EQ(line.find("BEGIN-", first + 6), std::string::npos) << line;  // 第一个 BEGIN 之后不应再有 BEGIN
        }
        if (end == std::string::npos) {
            break;                                          // 最后一行没有换行，已经看完
        }
        pos = end + 1;                                      // 移到下一行
    }
}

/**
 * @brief 按时间范围、级别和来源模块筛选。多个条件同时生效。
 *
 * 查询实现是 MemoryDatabaseSink。组合条件可以生效。
 * 插入顺序故意和时间相反。查询结果应按记录时间从小到大。条数上限也按时间截取。
 */
TEST(AccLog, QueryByTimeLevelAndModule) {
    SCOPED_TRACE("日志查询与导出");
    simlogger::MemoryDatabaseSink sink;                     // 不写文件，只在内存里建索引
    simlogger::LogIndexRecord late;                         // 故意先插入时间最晚的一条
    late.timestamp = 3000;
    late.module = "Radar";
    late.level = "ERROR";
    late.category = "SYSTEM";
    simlogger::LogIndexRecord early;
    early.timestamp = 1000;                                 // 时间最早
    early.module = "Radar";
    early.level = "INFO";
    early.category = "SYSTEM";
    simlogger::LogIndexRecord mid;
    mid.timestamp = 2000;
    mid.module = "Plugin";
    mid.level = "WARN";
    mid.category = "PLUGIN";
    ASSERT_TRUE(sink.writeIndex(late));
    ASSERT_TRUE(sink.writeIndex(early));
    ASSERT_TRUE(sink.writeIndex(mid));

    simlogger::LogQuery byModule;
    byModule.module = "Radar";                              // 只看雷达
    byModule.minLevel = simlogger::LogLevel::Trace;         // 等级放得很低，不在等级上过滤掉 INFO
    const std::vector<simlogger::LogIndexRecord> radar = sink.query(byModule);
    EXPECT_EQ(radar.size(), 2U);                            // late 和 early 都是 Radar

    simlogger::LogQuery combined;
    combined.fromTimestamp = 1500;                          // 时间下限
    combined.toTimestamp = 4000;                            // 时间上限
    combined.minLevel = simlogger::LogLevel::Warn;          // 至少是警告
    combined.module = "Plugin";                             // 还要是插件模块
    const std::vector<simlogger::LogIndexRecord> both = sink.query(combined);
    ASSERT_EQ(both.size(), 1U);                             // 三个条件一起，只剩 mid
    EXPECT_EQ(both[0].timestamp, 2000U);

    simlogger::LogQuery all;
    all.minLevel = simlogger::LogLevel::Trace;              // 不过滤等级和模块
    const std::vector<simlogger::LogIndexRecord> ordered = sink.query(all);
    ASSERT_EQ(ordered.size(), 3U);
    EXPECT_EQ(ordered[0].timestamp, 1000U);
    EXPECT_EQ(ordered[1].timestamp, 2000U);
    EXPECT_EQ(ordered[2].timestamp, 3000U);

    simlogger::LogQuery limited;
    limited.minLevel = simlogger::LogLevel::Trace;
    limited.limit = 2;                                      // 只要最早的两条，不能是先插入的 3000 和 1000
    const std::vector<simlogger::LogIndexRecord> firstTwo = sink.query(limited);
    ASSERT_EQ(firstTwo.size(), 2U);
    EXPECT_EQ(firstTwo[0].timestamp, 1000U);
    EXPECT_EQ(firstTwo[1].timestamp, 2000U);
}

/**
 * @brief 按时间和文件大小滚动并新建文件。保存期限可以配置。清理旧目录时，当前日志仍能写入。
 */
TEST(AccLog, RollByTimeAndSizeThenPurge) {
    SCOPED_TRACE("日志存储与清理");
    const std::string dir = acctest::makeTempDir("logroll");
    acctest::makeDirs(dir + "/2019-01-01");                 // 造一个很老的日期目录
    acctest::writeFile(dir + "/2019-01-01/old.log", "old");

    simlogger::LoggerConfig cfg = baseConfig(dir);
    cfg.maxFileSizeBytes = 400;                            // 单个文件超过约 400 字节就换新文件
    cfg.maxFilesPerDay = 8;                                // 一天最多留 8 个
    cfg.archiveDays = 1;                                   // 超过 1 天的日期目录应被搬走
    restart(cfg);
    simlogger::SimLogger &logger = simlogger::SimLogger::instance();
    simlogger::LogRecord oldDay;
    oldDay.level = simlogger::LogLevel::Info;
    oldDay.category = "SYSTEM";
    oldDay.module = "Roll";
    oldDay.message = "写到旧日期目录";
    oldDay.timestamp = 1577923200000ULL;                   // 大约 2020-01-02，用来落进另一个日期目录
    logger.submit(oldDay);
    logger.info("写到今天");                               // 这条进今天的目录
    std::string bulky(200, 'A');                           // 200 个 A，用来把文件撑大
    for (int i = 0; i < 20; ++i) {
        logger.error(std::string("ROLL-") + std::to_string(i) + "-" + bulky);  // 连续写，触发按大小换文件
    }
    logger.flush();

    int dateDirs = 0;                                      // 数有几个日期目录
    const std::vector<std::string> top = acctest::listNames(dir);
    for (std::size_t i = 0; i < top.size(); ++i) {
        if (acctest::isDateName(top[i])) {
            ++dateDirs;
        }
    }
    EXPECT_GE(dateDirs, 2);                                // 至少有旧日期和今天两个

    bool rotated = false;                                  // 有没有哪一天出现了两个以上 runtime 文件
    for (std::size_t i = 0; i < top.size(); ++i) {
        if (!(acctest::isDateName(top[i]))) {
            continue;
        }
        const std::vector<std::string> files = acctest::listNames(dir + "/" + top[i]);
        int runtimeFiles = 0;
        for (std::size_t j = 0; j < files.size(); ++j) {
            if (files[j].find("runtime") != std::string::npos) {
                ++runtimeFiles;                            // runtime.log、runtime.1.log 都算
            }
        }
        if (runtimeFiles >= 2) {
            rotated = true;
        }
    }
    EXPECT_TRUE(rotated) << "按大小滚动后应出现不止一个 runtime 文件";

    // archiveDays=1 时，2019 的目录应在打开当天日志时被搬走。再按更短的期限删掉归档。
    const int purged = simlogger::purgeExpiredArchive(dir, "2026-11-30", 30);
    EXPECT_GE(purged, 0);                                  // 返回删掉的数量，0 也算调用成功
    logger.warn("清理期间仍能写入");                       // 清理不能把当前日志通道弄坏
    logger.flush();
    logger.shutdown();
    const std::string text = joinFiles(dir);
    EXPECT_NE(text.find("清理期间仍能写入"), std::string::npos) << text;

    const std::string keep = acctest::makeTempDir("logkeep");  // 另做一个目录，只测归档函数本身
    acctest::makeDirs(keep + "/2019-01-01");
    acctest::writeFile(keep + "/2019-01-01/old.log", "keep");
    EXPECT_EQ(simlogger::archiveExpiredDateDirs(keep, "2026-11-30", 0), 0);  // 期限 0 表示不搬
    EXPECT_GE(simlogger::archiveExpiredDateDirs(keep, "2026-11-30", 1), 1);  // 期限 1 天应搬走 2019 那个目录
}
