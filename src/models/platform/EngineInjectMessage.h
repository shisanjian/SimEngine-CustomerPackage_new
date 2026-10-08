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
 * @endcode
 */

#include <omnetpp.h>

#include <map>
#include <string>

namespace models {

class EngineInjectMessage : public omnetpp::cMessage {
public:
    /** @brief name 来自插件 injectData 的 msgName，缺省 pluginData。 */
    explicit EngineInjectMessage(const char *name = "pluginData");
    EngineInjectMessage(const EngineInjectMessage &other);
    EngineInjectMessage &operator=(const EngineInjectMessage &other);
    /** @brief OMNeT 转发/dup 时必须能深拷贝字段。 */
    EngineInjectMessage *dup() const override { return new EngineInjectMessage(*this); }

    /** @brief 仿真线程写入插件传来的全部键值。 */
    void setFields(std::map<std::string, std::string> fields) { fields_ = std::move(fields); }
    /** @brief 只读全部字段；模型可自行遍历不认识的键。 */
    const std::map<std::string, std::string> &fields() const { return fields_; }

    /** @brief 是否带了这个键（值可以是空字符串）。 */
    bool hasField(const std::string &key) const;
    /** @brief 取字符串值；没有该键则返回空串。 */
    std::string field(const std::string &key) const;
    /**
     * @brief 把字段解析成 double。
     * @return 有该键且能读成数字为 true，并写入 *out
     */
    bool fieldAsDouble(const std::string &key, double *out) const;

private:
    void copyFrom(const EngineInjectMessage &other);
    std::map<std::string, std::string> fields_;  ///< 插件传入的键值，数字也是字符串
};

}  // namespace models
