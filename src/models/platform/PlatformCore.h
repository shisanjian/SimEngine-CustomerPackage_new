#pragma once

/**
 * @file PlatformCore.h
 * @brief 平台“身体”：位置、注册表、指挥链、导弹发射与碰炸。
 *
 * OMNeT 的 simple 不能再嵌套子模块，所以外壳是 compound，本类是里面名叫 core 的 simple。
 * 飞机只周期飞；导弹额外按 targetId 算距离，进入 killRadiusKm 则引爆并拆除外壳。
 */

#include "platform/CombatTypes.h"

#include <omnetpp.h>
#include <string>

namespace models {

struct MissileLaunchSpec;

class PlatformCore : public omnetpp::cSimpleModule {
public:
    /** @brief 业务 ID，全网唯一，指挥/通信/导引头都认这个。 */
    const std::string &platformId(void) const { return platformId_; }
    /** @brief 上级 platformId；空=指挥链顶端。 */
    const std::string &commandSuperior(void) const { return commandSuperior_; }
    /** @brief 导弹锁定目标；飞机一般为空。 */
    const std::string &targetId(void) const { return targetId_; }
    /** @brief 发射本弹的平台 ID。 */
    const std::string &shooterId(void) const { return shooterId_; }
    ForceSide side(void) const { return side_; }
    PlatformKind kind(void) const { return kind_; }
    double latitude(void) const { return latitude_; }
    double longitude(void) const { return longitude_; }
    double altitudeM(void) const { return altitudeM_; }
    double headingDeg(void) const { return headingDeg_; }
    double speedMps(void) const { return speedMps_; }
    double killRadiusKm(void) const { return killRadiusKm_; }
    /** @brief false 后停止机动；雷达扫描会跳过。 */
    bool isAlive(void) const { return alive_; }

    /**
     * @brief 导航/导引头改航向。
     * @param headingDeg 度，0 北 90 东；会归一化到 [0,360)
     */
    void setHeadingDeg(double headingDeg);

    /** @brief 改地速（米/秒）。 */
    void setSpeedMps(double speedMps);

    /** @brief 改纬度（度）。 */
    void setLatitude(double latitude);
    /** @brief 改经度（度）。 */
    void setLongitude(double longitude);
    /** @brief 改高度（米）。 */
    void setAltitudeM(double altitudeM);

    /**
     * @brief 解析插件 injectData 的字段，写进本机运行时状态（不是 NED cPar）。
     *
     * 认识的键：
     *   latitude / longitude / altitudeM  位置
     *   headingDeg                       绝对航向（度）
     *   headingDegDelta                  在当前航向上再转（度），例如 "30"
     *   speedMps                         地速
     *   alive                            "0"/"false" 摧毁
     *   targetId / commandSuperior       字符串
     * 不认识的键忽略。组件收到 inject 时默认也会调到这里。
     */
    void applyPluginData(const class EngineInjectMessage *msg);

    /**
     * @brief 标记存活。从 true→false 时取消移动定时并打日志。
     * @param alive false=被摧毁
     */
    void setAlive(bool alive);

    /**
     * @brief 在网络根下动态 create 一枚导弹 compound。
     * @param spec 位置通常取本机当前经纬度，航向指向目标
     * @return DynamicSpawner 成功则 true
     */
    bool launchMissile(const MissileLaunchSpec &spec);

    /**
     * @brief 在本平台外壳内按实例名找组件。
     * @param nedName 如 "comm"
     */
    omnetpp::cModule *findComponent(const char *nedName) const;

    /** @brief 父 compound；导弹命中后 deleteModule 的就是它。 */
    omnetpp::cModule *shellModule(void) const { return getParentModule(); }

    PlatformCore(void) {}
    /** @brief 注销注册表并 cancelAndDelete 自有定时消息。 */
    virtual ~PlatformCore(void);

protected:
    virtual int numInitStages(void) const override { return 2; }
    /**
     * @brief stage0：读 NED、登记、调度移动（导弹再调度超时自毁）。
     *        stage1：打印指挥链上下级。
     */
    virtual void initialize(int stage) override;
    /**
     * @brief 处理 moveEvent / selfDestructEvent / destroyShellEvent。
     * @param msg 未知消息则 delete
     */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /** @brief 注销并打印最终位置。 */
    virtual void finish(void) override;
    /** @brief 按航向推进一步；导弹则判断是否进入杀伤半径。 */
    void advanceMotion(void);

    /**
     * @brief 命中：目标 setAlive(false)，本弹预约立刻拆除外壳。
     * @param target 注册表里的目标 core，非空
     */
    void detonateOn(PlatformCore *target);

    /** @brief 对父 compound 调用 deleteModule（仅动态导弹）。 */
    void destroyShell(void);

private:
    std::string platformId_;           ///< 对应 NED platformId
    std::string commandSuperior_;      ///< 对应 NED commandSuperior
    std::string targetId_;             ///< 导弹锁定目标
    std::string shooterId_;            ///< 发射平台
    ForceSide side_ = ForceSide::Red;
    PlatformKind kind_ = PlatformKind::Aircraft;
    double latitude_ = 0.0;            ///< 度
    double longitude_ = 0.0;           ///< 度
    double altitudeM_ = 0.0;           ///< 米
    double headingDeg_ = 0.0;          ///< 度
    double speedMps_ = 0.0;            ///< 米/秒
    double killRadiusKm_ = 0.05;       ///< 公里
    omnetpp::simtime_t moveInterval_;  ///< 移动周期
    omnetpp::simtime_t maxFlightTime_; ///< 导弹最长飞行
    bool alive_ = true;
    bool registered_ = false;          ///< 是否已 add 进注册表

    omnetpp::cMessage *moveEvent_ = nullptr;         ///< 周期移动
    omnetpp::cMessage *selfDestructEvent_ = nullptr; ///< 导弹超时
    omnetpp::cMessage *destroyShellEvent_ = nullptr; ///< 命中后拆外壳
};

}  // namespace models
