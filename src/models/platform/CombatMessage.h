#pragma once

/**
 * @file CombatMessage.h
 * @brief 作战报文：平台内总线与平台间数据链共用。
 *
 * 继承 cMessage，kind 用 CombatKind（CK_TRACK_REPORT 等）。
 * sendDirect 到组件 in 门；跨平台由 CommRadio 转发。
 *
 * 优先级：setPriority(simapi::EventPriority::High) 必须在 scheduleAt/send
 * 之前调用。数值越小越先处理（同一仿真时刻）；已在 FES 里时不要改。
 */

#include "CombatTypes.h"
#include "simapi/EventPriority.h"

#include <omnetpp.h>
#include <string>

namespace models {

class CombatMessage : public omnetpp::cMessage {
public:
    virtual ~CombatMessage(void) {}
    /**
     * @brief 构造空载荷报文。
     * @param name 消息名，日志/调试用，如 "engageOrder"
     */
    explicit CombatMessage(const char *name = "combatMsg");
    CombatMessage(const CombatMessage &other);
    CombatMessage &operator=(const CombatMessage &other);
    /** @brief OMNeT 转发/dup 时必须能深拷贝字段。 */
    virtual CombatMessage *dup(void) const override { return new CombatMessage(*this); }

    void setSourcePlatform(const std::string &v) { sourcePlatform_ = v; }
    void setDestPlatform(const std::string &v) { destPlatform_ = v; }
    void setDestComponent(const std::string &v) { destComponent_ = v; }
    void setTargetId(const std::string &v) { targetId_ = v; }
    void setLatitude(double v) { latitude_ = v; }
    void setLongitude(double v) { longitude_ = v; }
    void setDistanceKm(double v) { distanceKm_ = v; }
    void setHeadingDeg(double v) { headingDeg_ = v; }
    void setText(const std::string &v) { text_ = v; }

    const std::string &sourcePlatform(void) const { return sourcePlatform_; }
    const std::string &destPlatform(void) const { return destPlatform_; }
    /** @brief 宿平台内子模块名，如 fireControl / c2 / nav。 */
    const std::string &destComponent(void) const { return destComponent_; }
    /** @brief 航迹或交战所针对的目标 platformId。 */
    const std::string &targetId(void) const { return targetId_; }
    double latitude(void) const { return latitude_; }
    double longitude(void) const { return longitude_; }
    double distanceKm(void) const { return distanceKm_; }
    double headingDeg(void) const { return headingDeg_; }
    const std::string &text(void) const { return text_; }

    /**
     * @brief 设置调度优先级（封装 cMessage::setSchedulingPriority）。
     * @param p 数值越小越先；建议用 simapi::EventPriority 档位。默认 0。
     *
     * 消息已 scheduleAt / 已在 FES 中时禁止调用。
     */
    void setPriority(int p) { setSchedulingPriority(static_cast<short>(p)); }

    /** @brief 当前调度优先级，缺省 0。 */
    int getPriority(void) const { return getSchedulingPriority(); }

private:
    void copyFrom(const CombatMessage &other);

    std::string sourcePlatform_;  ///< 发出方平台 ID
    std::string destPlatform_;    ///< 空或等于本机 = 本地投递
    std::string destComponent_;   ///< 对端子模块实例名
    std::string targetId_;        ///< 业务目标
    double latitude_ = 0.0;       ///< 航迹/制导纬度
    double longitude_ = 0.0;
    double distanceKm_ = 0.0;     ///< 相对距离
    double headingDeg_ = 0.0;     ///< 制导航向
    std::string text_;            ///< 附加说明，如 "ENGAGE"
};

}  // namespace models
