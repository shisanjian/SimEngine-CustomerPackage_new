#pragma once

/**
 * @file MiniJson.h
 * @brief 框架级极简 JSON（header-only）—— 供各插件解析自己 config 目录下的 JSON。
 *
 * 为什么自己写：仓库里没有第三方 JSON 库（不引 asio/zmq/nlohmann）；simlogger/
 * LogConfigFile.cpp、simfw/PluginLoadConfig.cpp 都是各自文件内的私有实现。本头
 * 把同样的"JSON 子集"解析器提到框架层，任何一个插件/库都能直接用：
 *   net.bridge  → config/netbridge.json
 *   monitor.status → config/monitor.json
 *
 * 支持：object / array / string / number / true / false / null，
 *       以及 `//` 行注释（与 plugins.json、logger.json 保持一致）。
 * 限制：深度上限 32 层；数字一律按 double 存（另有 asInt 取整）。
 *
 * 用法见 doc/创建新插件.md 的「读 JSON 配置」。
 * 能编译的完整调用在 src/tests/test_gtest_minijson/MiniJsonExample.cpp。
 */

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace simfw {
namespace json {

/** @brief JSON 值（只读用途，够用即可）。 */
struct Value {
    /** @brief 值类型。 */
    enum Type { Null, Bool, Num, Str, Arr, Obj };

    Type type = Null;                 ///< 值类型
    bool b = false;                   ///< Bool 值
    double num = 0.0;                 ///< Num 值
    std::string str;                  ///< Str 值
    std::vector<Value> arr;           ///< Arr 元素
    std::vector<std::pair<std::string, Value> > obj;  ///< Obj 键值（保持文件顺序）

    bool isNull(void) const { return type == Null; }
    bool isBool(void) const { return type == Bool; }
    bool isNum(void) const { return type == Num; }
    bool isStr(void) const { return type == Str; }
    bool isArr(void) const { return type == Arr; }
    bool isObj(void) const { return type == Obj; }

    /** @brief 按 key 查对象成员；不是对象或不存在返回 nullptr。 */
    const Value *find(const std::string &key) const {
        if (type != Obj) {
            return nullptr;
        }
        for (std::size_t i = 0; i < obj.size(); ++i) {
            if (obj[i].first == key) {
                return &obj[i].second;
            }
        }
        return nullptr;
    }

    /** @brief 取字符串；类型不符返回 def。 */
    std::string asString(const std::string &def = std::string()) const {
        return type == Str ? str : def;
    }
    /** @brief 取数字；类型不符（或布尔）返回 def。 */
    double asNum(double def = 0.0) const { return type == Num ? num : def; }
    /** @brief 取整数；类型不符返回 def。 */
    long long asInt(long long def = 0) const {
        return type == Num ? static_cast<long long>(num) : def;
    }
    /** @brief 取布尔；类型不符返回 def。 */
    bool asBool(bool def = false) const { return type == Bool ? b : def; }

    /** @brief 字符串数组取值（元素非字符串则跳过）。 */
    std::vector<std::string> asStringList(void) const {
        std::vector<std::string> out;
        if (type != Arr) {
            return out;
        }
        for (std::size_t i = 0; i < arr.size(); ++i) {
            if (arr[i].type == Str) {
                out.push_back(arr[i].str);
            }
        }
        return out;
    }
};

/** @brief 递归下降解析器（文件内私有风格，与 LogConfigFile 一致）。 */
class Parser {
public:
    Parser(const std::string &src, std::string *err)
        : text_(src), i_(0), error_(err), depth_(0) {
        if (error_) {
            error_->clear();
        }
    }

    /** @brief 解析整个文档；失败返回 false 并写 error_。 */
    bool parse(Value *out) {
        if (!(out)) {
            return fail("输出指针为空");
        }
        skipWs();
        if (!(parseValue(out))) {
            return false;
        }
        skipWs();
        if (i_ != text_.size()) {
            return fail("结尾有多余内容");
        }
        return true;
    }

private:
    static const int kMaxDepth = 32;

    bool fail(const std::string &message) {
        if (error_) {
            std::ostringstream oss;
            oss << "JSON: " << message << "（第 " << lineOf() << " 行）";
            *error_ = oss.str();
        }
        return false;
    }

    /** @brief 当前下标对应的行号（1 起，报错用）。 */
    std::size_t lineOf(void) const {
        std::size_t line = 1;
        for (std::size_t k = 0; (k < i_) && (k < text_.size()); ++k) {
            if (text_[k] == '\n') {
                ++line;
            }
        }
        return line;
    }

    /** @brief 跳过空白与 // 行注释。 */
    void skipWs(void) {
        while (i_ < text_.size()) {
            const char c = text_[i_];
            if ((c == ' ') || (c == '\t') || (c == '\r') || (c == '\n')) {
                ++i_;
                continue;
            }
            if ((c == '/') && (i_ + 1 < text_.size()) && (text_[i_ + 1] == '/')) {
                i_ += 2;
                while ((i_ < text_.size()) && (text_[i_] != '\n')) {
                    ++i_;
                }
                continue;
            }
            break;
        }
    }

    bool parseValue(Value *out) {
        ++depth_;
        if (depth_ > kMaxDepth) {
            return fail("嵌套过深");
        }
        skipWs();
        if (i_ >= text_.size()) {
            return fail("意外结束");
        }
        const char c = text_[i_];
        bool ok = false;
        if (c == '{') {
            ok = parseObject(out);
        } else if (c == '[') {
            ok = parseArray(out);
        } else if (c == '"') {
            out->type = Value::Str;
            ok = parseString(&out->str);
        } else if ((c == 't') || (c == 'f')) {
            ok = parseBool(out);
        } else if (c == 'n') {
            ok = parseNull(out);
        } else {
            ok = parseNumber(out);
        }
        --depth_;
        return ok;
    }

    bool parseObject(Value *out) {
        out->type = Value::Obj;
        out->obj.clear();
        ++i_;  // '{'
        skipWs();
        if ((i_ < text_.size()) && (text_[i_] == '}')) {
            ++i_;
            return true;
        }
        while (true) {
            skipWs();
            std::string key;
            if (!(parseString(&key))) {
                return false;
            }
            skipWs();
            if ((i_ >= text_.size()) || (text_[i_] != ':')) {
                return fail("对象成员缺少冒号");
            }
            ++i_;
            Value v;
            if (!(parseValue(&v))) {
                return false;
            }
            out->obj.push_back(std::make_pair(key, v));
            skipWs();
            if ((i_ < text_.size()) && (text_[i_] == ',')) {
                ++i_;
                continue;
            }
            if ((i_ < text_.size()) && (text_[i_] == '}')) {
                ++i_;
                return true;
            }
            return fail("对象成员之间缺少逗号或右花括号");
        }
    }

    bool parseArray(Value *out) {
        out->type = Value::Arr;
        out->arr.clear();
        ++i_;  // '['
        skipWs();
        if ((i_ < text_.size()) && (text_[i_] == ']')) {
            ++i_;
            return true;
        }
        while (true) {
            Value v;
            if (!(parseValue(&v))) {
                return false;
            }
            out->arr.push_back(v);
            skipWs();
            if ((i_ < text_.size()) && (text_[i_] == ',')) {
                ++i_;
                continue;
            }
            if ((i_ < text_.size()) && (text_[i_] == ']')) {
                ++i_;
                return true;
            }
            return fail("数组元素之间缺少逗号或右方括号");
        }
    }

    bool parseString(std::string *out) {
        skipWs();
        if ((i_ >= text_.size()) || (text_[i_] != '"')) {
            return fail("需要字符串");
        }
        ++i_;
        out->clear();
        while (i_ < text_.size()) {
            const char c = text_[i_++];
            if (c == '"') {
                return true;
            }
            if ((c == '\\') && (i_ < text_.size())) {
                const char e = text_[i_++];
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
        return fail("字符串没有结束引号");
    }

    bool parseBool(Value *out) {
        if (text_.compare(i_, 4, "true") == 0) {
            i_ += 4;
            out->type = Value::Bool;
            out->b = true;
            return true;
        }
        if (text_.compare(i_, 5, "false") == 0) {
            i_ += 5;
            out->type = Value::Bool;
            out->b = false;
            return true;
        }
        return fail("需要 true 或 false");
    }

    bool parseNull(Value *out) {
        if (text_.compare(i_, 4, "null") == 0) {
            i_ += 4;
            out->type = Value::Null;
            return true;
        }
        return fail("需要 null");
    }

    bool parseNumber(Value *out) {
        const std::size_t start = i_;
        if ((i_ < text_.size()) && ((text_[i_] == '-') || (text_[i_] == '+'))) {
            ++i_;
        }
        bool digits = false;
        while ((i_ < text_.size()) && (std::isdigit(static_cast<unsigned char>(text_[i_])))) {
            ++i_;
            digits = true;
        }
        if ((i_ < text_.size()) && (text_[i_] == '.')) {
            ++i_;
            while ((i_ < text_.size()) && (std::isdigit(static_cast<unsigned char>(text_[i_])))) {
                ++i_;
                digits = true;
            }
        }
        if ((i_ < text_.size()) && ((text_[i_] == 'e') || (text_[i_] == 'E'))) {
            ++i_;
            if ((i_ < text_.size()) && ((text_[i_] == '-') || (text_[i_] == '+'))) {
                ++i_;
            }
            while ((i_ < text_.size()) && (std::isdigit(static_cast<unsigned char>(text_[i_])))) {
                ++i_;
            }
        }
        if (!(digits)) {
            return fail("需要数字");
        }
        out->type = Value::Num;
        out->num = std::strtod(text_.substr(start, i_ - start).c_str(), nullptr);
        return true;
    }

    std::string text_;      ///< 整个文本
    std::size_t i_;         ///< 当前下标
    std::string *error_;    ///< 失败说明（可为 nullptr）
    int depth_;             ///< 当前嵌套深度
};

/** @brief 解析字符串形式的 JSON 文本。 */
inline bool parse(const std::string &text, Value *out, std::string *err) {
    Parser p(text, err);
    return p.parse(out);
}

/** @brief 读文件并解析；失败时 err 说明原因（含"打不开"）。 */
inline bool loadFile(const std::string &path, Value *out, std::string *err) {
    std::ifstream in(path.c_str(), std::ios::binary);
    if (!(in)) {
        if (err) {
            *err = "打不开配置文件 " + path;
        }
        return false;
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    return parse(oss.str(), out, err);
}

}  // namespace json
}  // namespace simfw
