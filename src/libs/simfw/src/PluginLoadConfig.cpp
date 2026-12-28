/**
 * @file PluginLoadConfig.cpp
 * @brief plugins.json 解析实现（轻量级，无第三方 JSON 库）
 *
 * 支持的格式：
 *
 * 1) 对象数组（推荐）：
 * {
 *   "version": 1,
 *   "plugins": [
 *     { "id": "simengine.core", "enabled": true },
 *     { "id": "sample.echo", "enabled": true }
 *   ]
 * }
 *
 * 2) 字符串数组（简写）：
 * {
 *   "plugins": [ "simengine.core", "sample.echo" ]
 * }
 *
 * 字段说明：
 * - id / name / dll：插件清单 id 或 DLL 文件名（三选一，优先 id）
 * - enabled：缺省 true；false 表示跳过该项但仍占位注释用途
 */

#include "simfw/PluginLoadConfig.h"

#include <cctype>
#include <fstream>
#include <sstream>
#include <string>

namespace simfw {
namespace {

/** @brief 简易 JSON 解析器（仅覆盖 plugins.json 所需子集）。 */
struct JsonParser {
    std::string text; ///< 待解析的完整文本
    std::size_t i;    ///< 当前解析位置

    /** @brief 用源文本构造解析器。 */
    explicit JsonParser(const std::string &src) : text(src), i(0) {}

    /** @brief 跳过空白与 // 行注释。 */
    void skipWs(void) {
        while (i < text.size()) {
            const char c = text[i];
            if ((c == ' ') || (c == '\t') || (c == '\r') || (c == '\n')) {
                ++i;
                continue;
            }
            // 非标准但方便：允许 // 行注释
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

    /** @brief 若下一字符为 ch 则消费并返回 true。 */
    bool consume(char ch) {
        skipWs();
        if ((i < text.size()) && (text[i] == ch)) {
            ++i;
            return true;
        }
        return false;
    }

    /** @brief 查看下一字符是否为 ch（不消费）。 */
    bool peek(char ch) {
        skipWs();
        return (i < text.size()) && (text[i] == ch);
    }

    /** @brief 期望下一字符为 ch，否则返回错误。 */
    Result expect(char ch, const char *what) {
        if (!(consume(ch))) {
            return Result::error(Status::InvalidArgument,
                                 std::string("plugins.json: expected ") + what);
        }
        return Result::success();
    }

    /** @brief 解析 JSON 字符串到 out。 */
    Result parseString(std::string *out) {
        skipWs();
        if ((i >= text.size()) || (text[i] != '"')) {
            return Result::error(Status::InvalidArgument, "plugins.json: expected string");
        }
        ++i;
        out->clear();
        while (i < text.size()) {
            const char c = text[i++];
            if (c == '"') {
                return Result::success();
            }
            if ((c == '\\') && (i < text.size())) {
                const char e = text[i++];
                switch (e) {
                case '"':  /* 共用分支 */
                case '\\':  /* 共用分支 */
                case '/':
                    out->push_back(e);
                    break;
                case 'n':
                    out->push_back('\n');
                    break;
                case 't':
                    out->push_back('\t');
                    break;
                case 'r':
                    out->push_back('\r');
                    break;
                default:
                    out->push_back(e);
                    break;
                }
                continue;
            }
            out->push_back(c);
        }
        return Result::error(Status::InvalidArgument, "plugins.json: unterminated string");
    }

    /** @brief 解析 true/false 布尔值。 */
    Result parseBool(bool *out) {
        skipWs();
        if (text.compare(i, 4, "true") == 0) {
            i += 4;
            *out = true;
            return Result::success();
        }
        if (text.compare(i, 5, "false") == 0) {
            i += 5;
            *out = false;
            return Result::success();
        }
        return Result::error(Status::InvalidArgument, "plugins.json: expected true/false");
    }

    /** @brief 跳过任意 JSON 值（不关心内容）。 */
    Result skipValue(void) {
        skipWs();
        if (i >= text.size()) {
            return Result::error(Status::InvalidArgument, "plugins.json: unexpected end");
        }
        const char c = text[i];
        if (c == '"') {
            std::string tmp;
            return parseString(&tmp);
        }
        if ((c == 't') || (c == 'f')) {
            bool b = false;
            return parseBool(&b);
        }
        if ((c == 'n') && (text.compare(i, 4, "null") == 0)) {
            i += 4;
            return Result::success();
        }
        if (c == '{') {
            return skipObject();
        }
        if (c == '[') {
            return skipArray();
        }
        // number
        if ((c == '-') || (std::isdigit(static_cast<unsigned char>(c)))) {
            if (c == '-') {
                ++i;
            }
            while ((i < text.size()) && ((std::isdigit(static_cast<unsigned char>(text[i]))) || (text[i] == '.') || (text[i] == 'e') || (text[i] == 'E') || (text[i] == '+') || (text[i] == '-'))) {
                ++i;
            }
            return Result::success();
        }
        return Result::error(Status::InvalidArgument, "plugins.json: unknown value");
    }

    /** @brief 跳过整个 JSON 对象。 */
    Result skipObject(void) {
        Result r = expect('{', "'{'");
        if (!(r.ok())) {
            return r;
        }
        skipWs();
        if (consume('}')) {
            return Result::success();
        }
        while (1) {
            std::string key;
            r = parseString(&key);
            if (!(r.ok())) {
                return r;
            }
            r = expect(':', "':'");
            if (!(r.ok())) {
                return r;
            }
            r = skipValue();
            if (!(r.ok())) {
                return r;
            }
            skipWs();
            if (consume('}')) {
                return Result::success();
            }
            r = expect(',', "','");
            if (!(r.ok())) {
                return r;
            }
        }
    }

    /** @brief 跳过整个 JSON 数组。 */
    Result skipArray(void) {
        Result r = expect('[', "'['");
        if (!(r.ok())) {
            return r;
        }
        skipWs();
        if (consume(']')) {
            return Result::success();
        }
        while (1) {
            r = skipValue();
            if (!(r.ok())) {
                return r;
            }
            skipWs();
            if (consume(']')) {
                return Result::success();
            }
            r = expect(',', "','");
            if (!(r.ok())) {
                return r;
            }
        }
    }

    /** @brief 解析单个插件对象，取出 id 与 enabled。 */
    Result parsePluginObject(std::string *idOut, bool *enabledOut) {
        *enabledOut = true;
        idOut->clear();
        Result r = expect('{', "'{'");
        if (!(r.ok())) {
            return r;
        }
        skipWs();
        if (consume('}')) {
            return Result::success();
        }
        while (1) {
            std::string key;
            r = parseString(&key);
            if (!(r.ok())) {
                return r;
            }
            r = expect(':', "':'");
            if (!(r.ok())) {
                return r;
            }
            if ((key == "id") || (key == "name") || (key == "dll")) {
                std::string val;
                r = parseString(&val);
                if (!(r.ok())) {
                    return r;
                }
                if (key == "id") {
                    *idOut = val;
                } else if (idOut->empty()) {
                    *idOut = val;
                }
            } else if (key == "enabled") {
                r = parseBool(enabledOut);
                if (!(r.ok())) {
                    return r;
                }
            } else {
                r = skipValue();
                if (!(r.ok())) {
                    return r;
                }
            }
            skipWs();
            if (consume('}')) {
                return Result::success();
            }
            r = expect(',', "','");
            if (!(r.ok())) {
                return r;
            }
        }
    }

    /** @brief 解析 plugins 数组，收集启用的条目。 */
    Result parsePluginsArray(std::vector<std::string> *entries) {
        Result r = expect('[', "'['");
        if (!(r.ok())) {
            return r;
        }
        skipWs();
        if (consume(']')) {
            return Result::success();
        }
        while (1) {
            skipWs();
            if (peek('"')) {
                std::string id;
                r = parseString(&id);
                if (!(r.ok())) {
                    return r;
                }
                if (!(id.empty())) {
                    entries->push_back(id);
                }
            } else if (peek('{')) {
                std::string id;
                bool enabled = true;
                r = parsePluginObject(&id, &enabled);
                if (!(r.ok())) {
                    return r;
                }
                if ((enabled) && (!(id.empty()))) {
                    entries->push_back(id);
                }
            } else {
                return Result::error(Status::InvalidArgument,
                                     "plugins.json: plugins[] 元素须为字符串或对象");
            }
            skipWs();
            if (consume(']')) {
                return Result::success();
            }
            r = expect(',', "','");
            if (!(r.ok())) {
                return r;
            }
        }
    }

    /** @brief 解析根对象并读取 plugins 数组。 */
    Result parseRoot(std::vector<std::string> *entries) {
        Result r = expect('{', "root '{'");
        if (!(r.ok())) {
            return r;
        }
        skipWs();
        if (consume('}')) {
            return Result::success();
        }
        bool sawPlugins = false;
        while (1) {
            std::string key;
            r = parseString(&key);
            if (!(r.ok())) {
                return r;
            }
            r = expect(':', "':'");
            if (!(r.ok())) {
                return r;
            }
            if ((key == "plugins") || (key == "load_order") || (key == "loadOrder")) {
                r = parsePluginsArray(entries);
                if (!(r.ok())) {
                    return r;
                }
                sawPlugins = true;
            } else {
                r = skipValue();
                if (!(r.ok())) {
                    return r;
                }
            }
            skipWs();
            if (consume('}')) {
                break;
            }
            r = expect(',', "','");
            if (!(r.ok())) {
                return r;
            }
        }
        if (!(sawPlugins)) {
            return Result::error(Status::InvalidArgument,
                                 "plugins.json: 缺少 \"plugins\" 数组");
        }
        skipWs();
        return Result::success();
    }
};

/**
 * @brief 读取整个配置文件内容到字符串。
 */
std::string readFileAll(const std::string &path, Result *err) {
    std::ifstream in(path.c_str(), (std::ios::in) | (std::ios::binary));
    if (!(in)) {
        *err = Result::error(Status::NotFound, "cannot open plugin config: " + path);
        return std::string();
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    *err = Result::success();
    return oss.str();
}

}  // namespace

/**
 * @brief 从 JSON 文件解析插件装载清单。
 */
Result loadPluginLoadConfigFile(const std::string &path, PluginLoadConfig *out) {
    if (!(out)) {
        return Result::error(Status::InvalidArgument, "null PluginLoadConfig");
    }
    out->entries.clear();
    out->sourcePath.clear();

    Result io = Result::success();
    const std::string text = readFileAll(path, &io);
    if (!(io.ok())) {
        return io;
    }

    JsonParser parser(text);
    Result r = parser.parseRoot(&out->entries);
    if (!(r.ok())) {
        return r;
    }
    out->sourcePath = path;
    return Result::success();
}

}  // namespace simfw
