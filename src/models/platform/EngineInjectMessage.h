#pragma once

/**
 * @file EngineInjectMessage.h
 * @brief 外部插件 injectData 投进来的报文（与 injectAt 的空壳 cMessage 成对）。
 *
 * 插件不要 new 本类。插件只调 ISimulationControl::injectData 或发 InjectDataEvent。
 * 仿真线程 flush 时构造本对象，scheduleAt 到目标 simple 模块。
 *
 * 模型怎么解析（PlatformCore 已按下面写好；其它组件覆盖 onInjectData）：
 * @code
 * EngineInjectMessage *inj = dynamic_cast<EngineInjectMessage *>(msg);
 * if (!inj) {
 *     // 可能是 injectAt 的普通 cMessage，只能看 msg->getName()
 *     return;
 * }
 * double v = 0.0;
 * if (inj->fieldAsDouble("headingDegDelta", &v)) {  // 数字键：字符串 "30" → 30.0
 *     setHeadingDeg(headingDeg() + v);
 * }
 * if (inj->hasField("targetId")) {                  // 文本键
 *     targetId_ = inj->field("targetId");
 * }
 * // 遍历全部键：inj->fields()
 * // 二进制包用 typeId() / payloadData() / payloadSize()，接收见 PlatformCore::applyPluginData。
 * @endcode
 */

#include <omnetpp.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace models {

class EngineInjectMessage : public omnetpp::cMessage {
public:
    virtual ~EngineInjectMessage(void) {}
    /** @brief name 来自插件 injectData 的 msgName，缺省 pluginData。 */
    explicit EngineInjectMessage(const char *name = "pluginData");
    EngineInjectMessage(const EngineInjectMessage &other);
    EngineInjectMessage &operator=(const EngineInjectMessage &other);
    /** @brief OMNeT 转发/dup 时必须能深拷贝字段。 */
    virtual EngineInjectMessage *dup(void) const override { return new EngineInjectMessage(*this); }

    /** @brief 仿真线程写入插件传来的全部键值。 */
    void setFields(std::map<std::string, std::string> fields) { fields_ = std::move(fields); }
    /** @brief 只读全部字段；模型可自行遍历不认识的键。 */
    const std::map<std::string, std::string> &fields(void) const { return fields_; }

    /** @brief 是否带了这个键（值可以是空字符串）。 */
    bool hasField(const std::string &key) const;
    /** @brief 取字符串值；没有该键则返回空串。 */
    std::string field(const std::string &key) const;
    /**
     * @brief 把字段解析成 double。
     * @return 有该键且能读成数字为 true，并写入 *out
     */
    bool fieldAsDouble(const std::string &key, double *out) const;

    /**
     * @brief 写入二进制重载拷来的整包。字符串键值版不要调用。
     * typeId 是插件与模型约定的格式编号，bytes 是结构体的一份拷贝。
     */
    void setPayload(std::uint32_t typeId, std::vector<std::uint8_t> bytes) {
        typeId_ = typeId;
        payload_ = std::move(bytes);
    }
    /** @brief 格式编号。字符串键值版为 0。 */
    std::uint32_t typeId(void) const { return typeId_; }
    /** @brief 字节块首地址。空包时为 nullptr。对齐只保证 1 字节，读取请 memcpy。 */
    const void *payloadData(void) const { return payload_.empty() ? nullptr : payload_.data(); }
    /** @brief 字节块长度。字符串键值版为 0。 */
    std::size_t payloadSize(void) const { return payload_.size(); }
    /** @brief 只读字节块。 */
    const std::vector<std::uint8_t> &payload(void) const { return payload_; }

private:
    void copyFrom(const EngineInjectMessage &other);
    std::map<std::string, std::string> fields_;  ///< 字符串键值版；二进制版为空
    std::uint32_t typeId_ = 0;                   ///< 二进制版格式编号
    std::vector<std::uint8_t> payload_;          ///< 二进制版结构体拷贝
};

}  // namespace models
