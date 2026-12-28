/**
 * @file LogConfigFile.cpp
 * @brief logger.json 解析。格式与 plugins.json 相同：JSON 子集，允许 // 行注释。
 *
 * 文件只开放使用人员要改的项。队列长度、异步写盘、分类等级等仍用代码缺省。
 * 不认识的项目或写错的取值会使整份文件失败，避免拼错后悄悄变成别的设置。
 */

#include "simlogger/LogConfigFile.h"

#include <cctype>    // isdigit / isalpha
#include <fstream>   // 读配置文件
#include <sstream>   // 把文件读成字符串

namespace simlogger {
namespace {

/** @brief 大小写不敏感的相等比较。配置里 Trace / TRACE 都认。 */
bool equalsIgnoreCase(const std::string &text, const char *literal) {
    std::size_t i = 0;
    for (; literal[i] != '\0'; ++i) {
        if (i >= text.size()) {
            return false;
        }
        const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
        const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(literal[i])));
        if (a != b) {
            return false;
        }
    }
    return i == text.size();
}

/** @brief 绝对路径：盘符，或以 /、\ 开头。其余都相对产物根。 */
bool isAbsolutePath(const std::string &path) {
    if (path.empty()) {
        return false;
    }
    if ((path[0] == '/') || (path[0] == '\\')) {
        return true;
    }
    return (path.size() >= 2) && 
           (std::isalpha(static_cast<unsigned char>(path[0]))) && 
           path[1] == ':';
}

/** @brief 把相对日志目录接到产物根后面。已经是绝对路径则原样返回。 */
std::string joinUnderBase(const std::string &base, const std::string &rel) {
    if ((rel.empty()) || (isAbsolutePath(rel)) || (base.empty())) {
        return rel;
    }
    std::string out = base;
    const char last = out[out.size() - 1];
    if ((last != '/') && (last != '\\')) {
        out.push_back('/');
    }
    std::size_t start = 0;
    if ((rel.size() >= 2) && (rel[0] == '.') && ((rel[1] == '/') || (rel[1] == '\\'))) {
        start = 2;
    }
    while ((start < rel.size()) && ((rel[start] == '/') || (rel[start] == '\\'))) {
        ++start;
    }
    out.append(rel, start, std::string::npos);
    return out;
}

/** @brief 轻量 JSON 解析器，只覆盖 logger.json 用到的类型。 */
struct JsonParser {
    std::string text;     // 整个文件
    std::size_t i;        // 当前下标
    std::string *error;   // 失败说明，可为 NULL

    explicit JsonParser(const std::string &src, std::string *err)
        : text(src), i(0), error(err) {}

    bool fail(const std::string &message) {
        if (error) {
            *error = message;
        }
        return false;
    }

    void skipWs(void) {
        while (i < text.size()) {
            const char c = text[i];
            if ((c == ' ') || (c == '\t') || (c == '\r') || (c == '\n')) {
                ++i;
                continue;
            }
            if ((c == '/') && (i + 1 < text.size()) && (text[i + 1] == '/')) {
                i += 2;
                while ((i < text.size()) && (text[i] != '\n')) {
                    ++i;
                }
                continue;
            }
            break;
        }
    }

    bool consume(char ch) {
        skipWs();
        if ((i < text.size()) && (text[i] == ch)) {
            ++i;
            return true;
        }
        return false;
    }

    bool expect(char ch, const char *what) {
        if (!(consume(ch))) {
            return fail(std::string("logger.json: 需要 ") + what);
        }
        return true;
    }

    bool parseString(std::string *out) {
        skipWs();
        if ((i >= text.size()) || (text[i] != '"')) {
            return fail("logger.json: 需要字符串");
        }
        ++i;
        out->clear();
        while (i < text.size()) {
            const char c = text[i++];
            if (c == '"') {
                return true;
            }
            if ((c == '\\') && (i < text.size())) {
                const char e = text[i++];
                if ((e == '"') || (e == '\\') || (e == '/')) {
                    out->push_back(e);
                } else if (e == 'n') {
                    out->push_back('\n');
                } else if (e == 't') {
                    out->push_back('\t');
                } else if (e == 'r') {
                    out->push_back('\r');
                } else {
                    out->push_back(e);
                }
                continue;
            }
            out->push_back(c);
        }
        return fail("logger.json: 字符串没有结束引号");
    }

    bool parseBool(bool *out) {
        skipWs();
        if (text.compare(i, 4, "true") == 0) {
            i += 4;
            *out = true;
            return true;
        }
        if (text.compare(i, 5, "false") == 0) {
            i += 5;
            *out = false;
            return true;
        }
        return fail("logger.json: 需要 true 或 false");
    }

    bool parseInt64(long long *out) {
        skipWs();
        if (i >= text.size()) {
            return fail("logger.json: 需要数字");
        }
        int sign = 1;
        if (text[i] == '-') {
            sign = -1;
            ++i;
        }
        if ((i >= text.size()) || (!(std::isdigit(static_cast<unsigned char>(text[i]))))) {
            return fail("logger.json: 需要数字");
        }
        unsigned long long value = 0;
        while ((i < text.size()) && (std::isdigit(static_cast<unsigned char>(text[i])))) {
            const unsigned digit = static_cast<unsigned>(text[i] - '0');
            if (value > (18446744073709551615ULL - digit) / 10ULL) {
                return fail("logger.json: 数字超出范围");
            }
            value = value * 10ULL + digit;
            ++i;
        }
        if ((i < text.size()) && ((text[i] == '.') || (text[i] == 'e') || (text[i] == 'E'))) {
            return fail("logger.json: 不支持小数");
        }
        if (sign < 0) {
            if (value > 9223372036854775808ULL) {
                return fail("logger.json: 数字超出范围");
            }
            *out = -static_cast<long long>(value);
        } else {
            if (value > 9223372036854775807ULL) {
                return fail("logger.json: 数字超出范围");
            }
            *out = static_cast<long long>(value);
        }
        return true;
    }

    bool parseDayCount(int *out, const char *field) {
        long long value = 0;
        if (!(parseInt64(&value))) {
            return false;
        }
        if ((value > 2147483647LL) || (value < -2147483647LL)) {
            return fail(std::string("logger.json: ") + field + " 超出范围");
        }
        *out = static_cast<int>(value);
        return true;
    }

    bool parseSize(std::size_t *out, const char *field) {
        long long value = 0;
        if (!(parseInt64(&value))) {
            return false;
        }
        if (value <= 0) {
            return fail(std::string("logger.json: ") + field + " 必须大于 0");
        }
        *out = static_cast<std::size_t>(value);
        return true;
    }

    /** @brief 详细程度写成一个档位后，各类日志都跟着它，不再沿用代码里按类别分开的缺省。 */
    void followGlobal(LoggerConfig *config, LogLevel level) {
        config->globalLevel = level;
        for (int i = 0; i < kLogCategoryCount; ++i) {
            config->categoryLevels[i] = LogLevel::Off;
        }
    }

    bool parseMegabytes(std::size_t *out) {
        long long mb = 0;
        if (!(parseInt64(&mb))) {
            return false;
        }
        if (mb <= 0) {
            return fail("maxFileSizeMB 必须大于 0");
        }
        if (mb > 1048576LL) {
            return fail("maxFileSizeMB 太大");
        }
        *out = static_cast<std::size_t>(mb) * 1024U * 1024U;
        return true;
    }

    bool parseDetail(LoggerConfig *config) {
        std::string textValue;
        if (!(parseString(&textValue))) {
            return false;
        }
        LogLevel level = LogLevel::Info;
        if (equalsIgnoreCase(textValue, "Off")) {
            level = LogLevel::Off;
        } else if (equalsIgnoreCase(textValue, "Error")) {
            level = LogLevel::Error;
        } else if ((equalsIgnoreCase(textValue, "Warn")) || (equalsIgnoreCase(textValue, "Warning"))) {
            level = LogLevel::Warn;
        } else if (equalsIgnoreCase(textValue, "Info")) {
            level = LogLevel::Info;
        } else if (equalsIgnoreCase(textValue, "Debug")) {
            level = LogLevel::Debug;
        } else {
            return fail("logLevel 请填 Off、Error、Warn、Info、Debug 之一");
        }
        followGlobal(config, level);
        return true;
    }

    bool applyField(const std::string &key, LoggerConfig *config) {
        if (key == "logDirectory") {
            if (!(parseString(&config->logDirectory))) {
                return false;
            }
            if (config->logDirectory.empty()) {
                return fail("logDirectory 不能为空");
            }
            return true;
        }
        if (key == "maxFileSizeMB") {
            return parseMegabytes(&config->maxFileSizeBytes);
        }
        if (key == "maxFilesPerDay") {
            return parseSize(&config->maxFilesPerDay, "maxFilesPerDay");
        }
        if (key == "archiveDays") {
            return parseDayCount(&config->archiveDays, "archiveDays");
        }
        if (key == "purgeArchiveDays") {
            return parseDayCount(&config->purgeArchiveDays, "purgeArchiveDays");
        }
        if (key == "consoleEnabled") {
            return parseBool(&config->consoleEnabled);
        }
        if (key == "fileEnabled") {
            return parseBool(&config->fileEnabled);
        }
        if (key == "logLevel") {
            return parseDetail(config);
        }
        if (key == "logPerfStats") {
            return parseBool(&config->logPerfStats);
        }
        return fail("不认识这一项：\"" + key + "\"。配置文件里只保留使用人员要改的项目");
    }

    bool parseRoot(LoggerConfig *config) {
        if ((text.size() >= 3) && (static_cast<unsigned char>(text[0]) == 0xEF) && (static_cast<unsigned char>(text[1]) == 0xBB) && (static_cast<unsigned char>(text[2]) == 0xBF)) {
            i = 3;  // 跳过 UTF-8 BOM，方便用记事本保存
        }
        if (!(expect('{', "'{'"))) {
            return false;
        }
        skipWs();
        if (consume('}')) {
            skipWs();
            if (i < text.size()) {
                return fail("logger.json: 对象结束后还有多余内容");
            }
            return true;
        }
        while (1) {
            std::string key;
            if (!(parseString(&key))) {
                return false;
            }
            if (!(expect(':', "':'"))) {
                return false;
            }
            if (!(applyField(key, config))) {
                return false;
            }
            skipWs();
            if (consume('}')) {
                break;
            }
            if (!(expect(',', "','"))) {
                return false;
            }
        }
        skipWs();
        if (i < text.size()) {
            return fail("logger.json: 对象结束后还有多余内容");
        }
        return true;
    }
};

}  // namespace

bool applyLoggerConfigFile(const std::string &path,
                           LoggerConfig *config,
                           const std::string &baseDir,
                           std::string *error) {
    if (!(config)) {
        if (error) {
            *error = "logger.json: config 为空";
        }
        return false;
    }
    std::ifstream in(path.c_str(), (std::ios::in) | (std::ios::binary));
    if (!(in)) {
        if (error) {
            *error = "找不到日志配置 " + path;
        }
        return false;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    LoggerConfig next = *config;  // 先拷一份，解析失败时不改调用者的配置
    JsonParser parser(buffer.str(), error);
    if (!(parser.parseRoot(&next))) {
        return false;
    }
    next.logDirectory = joinUnderBase(baseDir, next.logDirectory);
    if (next.logDirectory.empty()) {
        if (error) {
            *error = "logDirectory 不能为空";
        }
        return false;
    }
    *config = next;
    if (error) {
        error->clear();
    }
    return true;
}

}  // namespace simlogger
