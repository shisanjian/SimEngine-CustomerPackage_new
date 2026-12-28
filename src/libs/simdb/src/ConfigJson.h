#pragma once

/**
 * @file ConfigJson.h
 * @brief simdb 自己用的 JSON 值。只给 database.json 解析，不是插件用的公共解析器。
 *
 * 插件读自己的配置用 simfw/MiniJson.h。这里更严：重复键会拒绝，整数单独保存，
 * 类型不对就抛异常，不会静默转成别的类型。
 */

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

    JsonValue(void);
    /**
     * @brief 显式的 JSON null，和默认构造一样。
     */
    explicit JsonValue(std::nullptr_t);
    explicit JsonValue(bool value);
    /**
     * @brief 配置里的整数走这条，不经过 double。
     */
    explicit JsonValue(std::int64_t value);
    explicit JsonValue(double value);
    explicit JsonValue(std::string value);
    explicit JsonValue(Array value);
    explicit JsonValue(Object value);

    /**
     * @brief 必需字段。键不存在或当前值不是对象时抛异常。
     */
    const JsonValue& at(const std::string& key) const;
    /**
     * @brief 可选字段。没有这个键时返回空指针；当前值不是对象时抛异常。
     */
    const JsonValue* find(const std::string& key) const;
    /**
     * @brief 下面的读取都要求 JSON 类型正好匹配，不会把 "1" 当成数字或布尔。
     */
    const Array& asArray(void) const;
    const Object& asObject(void) const;
    const std::string& asString(void) const;
    /**
     * @brief 必须是不带小数点的整数。1.0 不能当成 1。
     */
    std::int64_t asInteger(void) const;
    /**
     * @brief 整数或小数都可以，整数会转成 double。
     */
    double asNumber(void) const;
    bool asBool(void) const;
    bool isNull(void) const;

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

/**
 * @brief 解析完整 JSON，支持 BOM/Unicode，拒绝重复键/越界数值/超深嵌套。
 * @param text 配置原文。
 * @return 值对象；格式错误抛出 runtime_error，由配置边界捕获。
 */
JsonValue parseJson(const std::string& text);

} } // namespace simdb::config_json
