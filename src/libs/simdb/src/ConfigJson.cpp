/**
 * @file ConfigJson.cpp
 * @brief database.json 专用的小型 JSON 解析器，不依赖第三方库。
 *
 * 支持对象、数组、字符串、整数、小数、true、false、null，以及 UTF-8 BOM。
 * 也允许 // 行注释和块注释。重复键、尾部多余内容、超过 64 层嵌套都会失败。
 * 整数尽量保持 int64，不先变成 double，避免大整数丢精度。
 * 解析错误抛 runtime_error，由 loadDatabaseConfigFile 接住并写成配置错误。
 */

#include "ConfigJson.h"

#include <cmath>
#include <locale>
#include <sstream>
#include <string>
#include <utility>

namespace simdb { namespace config_json {
namespace {

class Parser {
public:
    /** ***************************************************************************
     * @brief 借用当前配置文本并初始化解析游标，不复制整份输入。
     *****************************************************************************/
    explicit Parser(const std::string& text) : text_(text) {}

    /** ***************************************************************************
     * @brief 解析完整 JSON；允许 UTF-8 BOM，但拒绝根值后的多余内容。
     *****************************************************************************/
    JsonValue parse(void) {
        // 允许 UTF-8 文件带 BOM，避免不同编辑器保存后无法读取。
        if ((text_.size() >= 3) && (static_cast<unsigned char>(text_[0]) == 0xEF) && (static_cast<unsigned char>(text_[1]) == 0xBB) && (static_cast<unsigned char>(text_[2]) == 0xBF)) {
            position_ = 3;
        }
        JsonValue result = parseValue();
        skipWhitespace();
        if (position_ != text_.size()) {
            fail("JSON 末尾存在多余内容");
        }
        return result;
    }

private:
    /** ***************************************************************************
     * @brief 按下一个字符分派到对象、数组、字符串、数字或字面量解析器。
     *****************************************************************************/
    JsonValue parseValue(void) {
        // 限制递归嵌套，配置错误不能耗尽宿主程序栈。
        if (depth_ >= 64) {
            fail("JSON 嵌套超过 64 层");
        }
        struct DepthGuard {
            std::size_t& value;
            explicit DepthGuard(std::size_t& v) : value(v) { ++value; }
            ~DepthGuard(void) { --value; }
        } depthGuard(depth_);
        skipWhitespace();
        if (position_ >= text_.size()) {
            fail("JSON 内容为空或提前结束");
        }

        switch (text_[position_]) {
        case '{': return parseObject();
        case '[': return parseArray();
        case '"': return JsonValue(parseString());
        case 't': parseLiteral("true"); return JsonValue(true);
        case 'f': parseLiteral("false"); return JsonValue(false);
        case 'n': parseLiteral("null"); return JsonValue(nullptr);
        default:
            if ((text_[position_] == '-') || (isDigit(text_[position_]))) {
                return parseNumber();
            }
            fail("JSON 值类型不受支持");  /* fail 抛出，不会落到 switch 之外的后续语句 */
        }
    }

    /** ***************************************************************************
     * @brief 解析对象键值对，并拒绝重复键以免配置含义不明确。
     *****************************************************************************/
    JsonValue parseObject(void) {
        expect('{');
        JsonValue::Object object;
        skipWhitespace();
        if (consume('}')) {
            return JsonValue(std::move(object));
        }

        while (true) {
            skipWhitespace();
            if ((position_ >= text_.size()) || (text_[position_] != '"')) {
                fail("JSON 对象的键必须是字符串");
            }
            std::string key = parseString();
            skipWhitespace();
            expect(':');
            JsonValue value = parseValue();
            if (!(object.emplace(std::move(key), std::move(value)).second)) {
                fail("JSON 对象包含重复键");
            }
            skipWhitespace();
            if (consume('}')) {
                break;
            }
            expect(',');
        }
        return JsonValue(std::move(object));
    }

    /** ***************************************************************************
     * @brief 解析数组元素，并逐项校验逗号和结束括号。
     *****************************************************************************/
    JsonValue parseArray(void) {
        expect('[');
        JsonValue::Array array;
        skipWhitespace();
        if (consume(']')) {
            return JsonValue(std::move(array));
        }

        while (true) {
            array.emplace_back(parseValue());
            skipWhitespace();
            if (consume(']')) {
                break;
            }
            expect(',');
        }
        return JsonValue(std::move(array));
    }

    /** ***************************************************************************
     * @brief 解析字符串转义，并拒绝控制字符及不完整转义。
     *****************************************************************************/
    std::string parseString(void) {
        expect('"');
        std::string value;
        while (position_ < text_.size()) {
            const unsigned char character = static_cast<unsigned char>(text_[position_]);
            ++position_;
            if (character == '"') {
                return value;
            }
            if (character < 0x20) {
                fail("JSON 字符串包含未转义控制字符");
            }
            if (character != '\\') {
                value.push_back(static_cast<char>(character));
                continue;
            }
            if (position_ >= text_.size()) {
                fail("JSON 字符串转义不完整");
            }
            const char escaped = text_[position_];
            ++position_;
            switch (escaped) {
            case '"': value.push_back('"'); break;
            case '\\': value.push_back('\\'); break;
            case '/': value.push_back('/'); break;
            case 'b': value.push_back('\b'); break;
            case 'f': value.push_back('\f'); break;
            case 'n': value.push_back('\n'); break;
            case 'r': value.push_back('\r'); break;
            case 't': value.push_back('\t'); break;
            case 'u': appendUnicodeEscape(value); break;
            default:
                fail("JSON 字符串包含未知转义");  /* fail 抛出，不会落到 switch 之外的后续语句 */
            }
        }
        fail("JSON 字符串缺少结束引号");
    }

    /** ***************************************************************************
     * @brief 把 Unicode 转义编码为 UTF-8，并正确处理 UTF-16 代理项。
     *****************************************************************************/
    void appendUnicodeEscape(std::string& output) {
        std::uint32_t codePoint = readHexQuad();
        if ((codePoint >= 0xD800) && (codePoint <= 0xDBFF)) {
            if ((position_ + 2 > text_.size()) || (text_[position_] != '\\') || (text_[position_ + 1] != 'u')) {
                fail("JSON 高位代理项缺少低位代理项");
            }
            position_ += 2;
            const std::uint32_t low = readHexQuad();
            if ((low < 0xDC00) || (low > 0xDFFF)) {
                fail("JSON 低位代理项无效");
            }
            codePoint = 0x10000 + (((codePoint) - (0xD800)) << (10)) + ((low) - (0xDC00));
        } else if ((codePoint >= 0xDC00) && (codePoint <= 0xDFFF)) {
            fail("JSON 字符串出现孤立低位代理项");
        } else {
            /* 其余情况保持原处理 */
        }

        // 将 \uXXXX 转成 UTF-8，日志和消息名称可保留中文。
        if (codePoint <= 0x7F) {
            output.push_back(static_cast<char>(codePoint));
        } else if (codePoint <= 0x7FF) {
            output.push_back(static_cast<char>((0xC0) | ((codePoint) >> (6))));
            output.push_back(static_cast<char>((0x80) | ((codePoint) & (0x3F))));
        } else if (codePoint <= 0xFFFF) {
            output.push_back(static_cast<char>((0xE0) | ((codePoint) >> (12))));
            output.push_back(static_cast<char>((0x80) | (((codePoint) >> (6)) & (0x3F))));
            output.push_back(static_cast<char>((0x80) | ((codePoint) & (0x3F))));
        } else {
            output.push_back(static_cast<char>((0xF0) | ((codePoint) >> (18))));
            output.push_back(static_cast<char>((0x80) | (((codePoint) >> (12)) & (0x3F))));
            output.push_back(static_cast<char>((0x80) | (((codePoint) >> (6)) & (0x3F))));
            output.push_back(static_cast<char>((0x80) | ((codePoint) & (0x3F))));
        }
    }

    /** ***************************************************************************
     * @brief 读取 \uXXXX 的四位十六进制值，非法字符立即报错。
     *****************************************************************************/
    std::uint32_t readHexQuad(void) {
        if (position_ + 4 > text_.size()) {
            fail("JSON Unicode 转义长度不足");
        }
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const unsigned char digit = static_cast<unsigned char>(text_[position_]);
            ++position_;
            value <<= (4);
            if ((digit >= '0') && (digit <= '9')) {
                value |= (static_cast<unsigned>((digit) - ('0')));
            }
            else if ((digit >= 'a') && (digit <= 'f')) {
                value |= (static_cast<unsigned>((digit) - ('a') + (10)));
            }
            else if ((digit >= 'A') && (digit <= 'F')) {
                value |= (static_cast<unsigned>((digit) - ('A') + (10)));
            }
            else {
                fail("JSON Unicode 转义包含非十六进制字符");
            }
        }
        return value;
    }

    /** ***************************************************************************
     * @brief 解析 JSON 整数或小数，并拒绝溢出、非法格式和非有限数。
     *****************************************************************************/
    JsonValue parseNumber(void) {
        const std::size_t start = position_;
        // 先按 JSON 语法扫描数字边界，再转换，拒绝前导零和残缺指数。
        if ((consume('-')) && (position_ >= text_.size())) {
            fail("JSON 数字格式不完整");
        }
        if (consume('0')) {
            if ((position_ < text_.size()) && (isDigit(text_[position_]))) {
                fail("JSON 整数不能包含多余前导零");
            }
        } else {
            if ((position_ >= text_.size()) || (text_[position_] < '1') || (text_[position_] > '9')) {
                fail("JSON 整数格式无效");
            }
            while ((position_ < text_.size()) && (isDigit(text_[position_]))) {
                ++position_;
            }
        }
        bool fractional = false;
        if (consume('.')) {
            fractional = true;
            if ((position_ >= text_.size()) || (!(isDigit(text_[position_])))) {
                fail("JSON 小数点后必须有数字");
            }
            while ((position_ < text_.size()) && (isDigit(text_[position_]))) {
                ++position_;
            }
        }
        if ((position_ < text_.size()) && ((text_[position_] == 'e') || (text_[position_] == 'E'))) {
            fractional = true;
            ++position_;
            if ((position_ < text_.size()) && ((text_[position_] == '+') || (text_[position_] == '-'))) {
                ++position_;
            }
            if ((position_ >= text_.size()) || (!(isDigit(text_[position_])))) {
                fail("JSON 指数部分必须有数字");
            }
            while ((position_ < text_.size()) && (isDigit(text_[position_]))) {
                ++position_;
            }
        }

        const char* begin = text_.data() + start;
        const char* end = text_.data() + position_;
        const std::string numberText(begin, end);
        if (fractional) {
            // 使用 classic locale，避免麒麟系统的区域设置把小数点解析成逗号。
            std::istringstream numberStream(numberText);
            numberStream.imbue(std::locale::classic());
            double result = 0.0;
            numberStream >> std::noskipws >> result;
            if ((numberStream.fail()) || (numberStream.peek() != std::char_traits<char>::eof()) || (!(std::isfinite(result)))) {
                fail("JSON 小数格式无效或超出范围");
            }
            return JsonValue(result);
        }
        // 整数保留为 int64，后续范围校验不会经过 double 舍入；stoll 兼容旧版 GCC。
        std::size_t parsedLength = 0;
        try {
            const long long result = std::stoll(numberText, &parsedLength, 10);
            if (parsedLength != numberText.size()) {
                fail("JSON 整数格式无效");
            }
            return JsonValue(static_cast<std::int64_t>(result));
        } catch (const std::out_of_range&) {
            fail("JSON 整数超出 64 位范围");
        }
    }

    /** ***************************************************************************
     * @brief 逐字符核对 true/false/null 字面量，拒绝拼写错误。
     *****************************************************************************/
    void parseLiteral(const std::string& literal) {
        if (text_.substr(position_, literal.size()) != literal) {
            fail("JSON 布尔值或 null 格式无效");
        }
        position_ += literal.size();
    }

    /** ***************************************************************************
     * @brief 跳过 JSON 允许的空白，不吞掉其他字符。
     *****************************************************************************/
    void skipWhitespace(void) {
        while (position_ < text_.size()) {
            const char character = text_[position_];
            if ((character == ' ') || (character == '\t') || (character == '\r') || (character == '\n')) {
                ++position_;
                continue;
            }
            // 配置文件和工程里其它 json 一样，允许 // 与 /* */ 注释。
            if ((character == '/') && (position_ + 1 < text_.size()) && (text_[position_ + 1] == '/')) {
                position_ += 2;
                while ((position_ < text_.size()) && (text_[position_] != '\n')) {
                    ++position_;
                }
                continue;
            }
            if ((character == '/') && (position_ + 1 < text_.size()) && (text_[position_ + 1] == '*')) {
                position_ += 2;
                while ((position_ + 1 < text_.size()) && (!((text_[position_] == '*') && (text_[position_ + 1] == '/')))) {
                    ++position_;
                }
                if (position_ + 1 >= text_.size()) {
                    fail("JSON 注释未结束");
                }
                position_ += 2;
                continue;
            }
            break;
        }
    }

    /** ***************************************************************************
     * @brief 仅在字符匹配时推进游标，供可选语法分支使用。
     *****************************************************************************/
    bool consume(char expected) {
        if ((position_ < text_.size()) && (text_[position_] == expected)) {
            ++position_;
            return true;
        }
        return false;
    }

    /** ***************************************************************************
     * @brief 要求必需分隔符，缺失时报告具体位置。
     *****************************************************************************/
    void expect(char expected) {
        if (!(consume(expected))) {
            fail(std::string("JSON 缺少字符 '") + expected + "'");
        }
    }

    /** ***************************************************************************
     * @brief 只判断 ASCII 数字，避免 locale 改变 JSON 数字语义。
     *****************************************************************************/
    static bool isDigit(unsigned char character) {
        return (character >= '0') && (character <= '9');
    }

    /** ***************************************************************************
     * @brief 抛出带游标位置的解析错误，由配置加载边界捕获。
     *****************************************************************************/
    [[noreturn]] void fail(const std::string& message) const {
        throw std::runtime_error(message + "，位置 " + std::to_string(position_));
    }

    const std::string& text_;
    std::size_t position_ = 0;
    std::size_t depth_ = 0;
};

} // namespace

/** ***************************************************************************
 * @brief 构造 JSON 空值，所有基础槽位保持安全默认值。
 *****************************************************************************/
JsonValue::JsonValue(void)
    : kind_(Kind::Null), booleanValue_(false), integerValue_(0), numberValue_(0.0) {}

/** ***************************************************************************
 * @brief 显式构造 JSON null。
 *****************************************************************************/
JsonValue::JsonValue(std::nullptr_t)
    : kind_(Kind::Null), booleanValue_(false), integerValue_(0), numberValue_(0.0) {}

/** ***************************************************************************
 * @brief 保存布尔值并设置类型标签。
 *****************************************************************************/
JsonValue::JsonValue(bool value)
    : kind_(Kind::Boolean), booleanValue_(value), integerValue_(0), numberValue_(0.0) {}

/** ***************************************************************************
 * @brief 保存精确整数，不先转成可能丢精度的 double。
 *****************************************************************************/
JsonValue::JsonValue(std::int64_t value)
    : kind_(Kind::Integer), booleanValue_(false), integerValue_(value), numberValue_(0.0) {}

/** ***************************************************************************
 * @brief 保存小数值并设置数字类型标签。
 *****************************************************************************/
JsonValue::JsonValue(double value)
    : kind_(Kind::Number), booleanValue_(false), integerValue_(0), numberValue_(value) {}

/** ***************************************************************************
 * @brief 接管解析出的字符串。
 *****************************************************************************/
JsonValue::JsonValue(std::string value)
    : kind_(Kind::String), booleanValue_(false), integerValue_(0), numberValue_(0.0),
      stringValue_(std::move(value)) {}

/** ***************************************************************************
 * @brief 接管数组元素，避免不必要的深拷贝。
 *****************************************************************************/
JsonValue::JsonValue(Array value)
    : kind_(Kind::Array), booleanValue_(false), integerValue_(0), numberValue_(0.0),
      arrayValue_(std::move(value)) {}

/** ***************************************************************************
 * @brief 接管对象字段，键的重复性已在解析阶段检查。
 *****************************************************************************/
JsonValue::JsonValue(Object value)
    : kind_(Kind::Object), booleanValue_(false), integerValue_(0), numberValue_(0.0),
      objectValue_(std::move(value)) {}

/** ***************************************************************************
 * @brief 取必需字段；缺失时抛出可定位的配置错误。
 *****************************************************************************/
const JsonValue& JsonValue::at(const std::string& key) const {
    const auto& object = asObject();
    const auto found = object.find(key);
    if (found == object.end()) {
        throw std::runtime_error("JSON 缺少必需字段: " + key);
    }
    return found->second;
}

/** ***************************************************************************
 * @brief 取可选字段；缺失返回 nullptr，错类型仍拒绝。
 *****************************************************************************/
const JsonValue* JsonValue::find(const std::string& key) const {
    if (kind_ != Kind::Object) {
        throw std::runtime_error("JSON 当前值不是对象");
    }
    const auto found = objectValue_.find(key);
    return found == objectValue_.end() ? nullptr : &found->second;
}

/** ***************************************************************************
 * @brief 严格读取数组，不对错误类型做隐式转换。
 *****************************************************************************/
const JsonValue::Array& JsonValue::asArray(void) const {
    if (kind_ != Kind::Array) {
        throw std::runtime_error("JSON 字段必须是数组");
    }
    return arrayValue_;
}

/** ***************************************************************************
 * @brief 严格读取对象，防止非对象配置被静默接受。
 *****************************************************************************/
const JsonValue::Object& JsonValue::asObject(void) const {
    if (kind_ != Kind::Object) {
        throw std::runtime_error("JSON 字段必须是对象");
    }
    return objectValue_;
}

/** ***************************************************************************
 * @brief 严格读取字符串，其引用只在 JsonValue 存活期间有效。
 *****************************************************************************/
const std::string& JsonValue::asString(void) const {
    if (kind_ != Kind::String) {
        throw std::runtime_error("JSON 字段必须是字符串");
    }
    return stringValue_;
}

/** ***************************************************************************
 * @brief 只接受整数；小数不能静默截断为配置整数。
 *****************************************************************************/
std::int64_t JsonValue::asInteger(void) const {
    if (kind_ != Kind::Integer) {
        throw std::runtime_error("JSON 字段必须是整数");
    }
    return integerValue_;
}

/** ***************************************************************************
 * @brief 读取数值；只允许整数或小数两类来源。
 *****************************************************************************/
double JsonValue::asNumber(void) const {
    if (kind_ == Kind::Number) {
        return numberValue_;
    }
    if (kind_ == Kind::Integer) {
        return static_cast<double>(integerValue_);
    }
    throw std::runtime_error("JSON 字段必须是数字");
}

/** ***************************************************************************
 * @brief 只接受布尔值，不把字符串 true 或数值 1 当布尔。
 *****************************************************************************/
bool JsonValue::asBool(void) const {
    if (kind_ != Kind::Boolean) {
        throw std::runtime_error("JSON 字段必须是布尔值");
    }
    return booleanValue_;
}

/** ***************************************************************************
 * @brief 检查 JSON 值的 null 类型标签。
 *****************************************************************************/
bool JsonValue::isNull(void) const {
    return kind_ == Kind::Null;
}

/** ***************************************************************************
 * @brief 解析完整 JSON 文本，错误以异常返回配置加载边界。
 *****************************************************************************/
JsonValue parseJson(const std::string& text) {
    return Parser(text).parse();
}

} } // namespace simdb::config_json
