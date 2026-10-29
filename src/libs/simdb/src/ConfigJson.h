#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace simdb { namespace config_json {

// 保存 simdb 配置使用的 JSON 类型，不依赖 C++17 variant 或第三方库。
class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;

    JsonValue();
    explicit JsonValue(std::nullptr_t);
    explicit JsonValue(bool value);
    explicit JsonValue(std::int64_t value);
    explicit JsonValue(double value);
    explicit JsonValue(std::string value);
    explicit JsonValue(Array value);
    explicit JsonValue(Object value);

    // 必需字段用 at()；可选字段用 find()，缺失时分别报错或返回空指针。
    const JsonValue& at(const std::string& key) const;
    const JsonValue* find(const std::string& key) const;
    // 类型访问器严格检查 JSON 实际类型，避免配置错误被静默转换。
    const Array& asArray() const;
    const Object& asObject() const;
    const std::string& asString() const;
    std::int64_t asInteger() const;
    double asNumber() const;
    bool asBool() const;
    bool isNull() const;

private:
    enum class Kind {
        Null,
        Boolean,
        Integer,
        Number,
        String,
        Array,
        Object
    };

    Kind kind_;
    bool booleanValue_;
    std::int64_t integerValue_;
    double numberValue_;
    std::string stringValue_;
    Array arrayValue_;
    Object objectValue_;
};

// 解析完整 JSON 文本；配置限定使用对象、数组、字符串、整数、小数、布尔和 null。
/** ***************************************************************************
 * @brief 解析完整 JSON，支持 BOM/Unicode，拒绝重复键/越界数值/超深嵌套。
 * @param text 配置原文。
 * @return 值对象；格式错误抛出 runtime_error，由配置边界捕获。
 *****************************************************************************/
JsonValue parseJson(const std::string& text);

} } // namespace simdb::config_json
