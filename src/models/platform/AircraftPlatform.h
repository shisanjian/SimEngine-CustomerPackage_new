#pragma once  // 防止头文件被重复包含

#include <omnetpp.h>  // OMNeT++ 内核头文件（模块、消息、仿真时间等）
#include <string>     // std::string，用于平台标识

namespace models {  // 业务模型命名空间

/**
 * @brief 飞机平台简单模块。
 *
 * 职责：
 * 1) 保存平台标识、经纬度、高度、航向、速度等状态；
 * 2) 按固定周期（moveInterval）更新自身位置；
 * 3) 向雷达等外部模块提供位置查询接口。
 */
class AircraftPlatform : public omnetpp::cSimpleModule {
public:
    virtual ~AircraftPlatform(void) {}
    /** @brief 获取当前纬度（度）。 */
    double getLatitude(void) const { return latitude_; }

    /** @brief 获取当前经度（度）。 */
    double getLongitude(void) const { return longitude_; }

    /** @brief 获取当前高度（米）。 */
    double getAltitudeM(void) const { return altitudeM_; }

    /** @brief 获取平台业务标识字符串。 */
    const std::string &getPlatformId(void) const { return platformId_; }

protected:
    std::string platformId_;                 ///< 平台 ID，例如 "AC-NEAR"
    double latitude_ = 0.0;                  ///< 当前纬度（度）
    double longitude_ = 0.0;                 ///< 当前经度（度）
    double altitudeM_ = 0.0;                 ///< 当前高度（米）
    double headingDeg_ = 0.0;                ///< 航向角（度）：0北/90东
    double speedMps_ = 0.0;                  ///< 速度（米/秒）
    omnetpp::simtime_t moveInterval_;        ///< 位置更新周期（仿真时间）
    omnetpp::cMessage *moveEvent_ = nullptr; ///< 自调度“移动”定时消息

    /** @brief 模块初始化：读取 NED 参数并调度首次移动。 */
    virtual void initialize(void) override;
    /** @brief 消息处理：响应移动定时事件并更新位置。 */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /** @brief 仿真结束回调：输出最终位置。 */
    virtual void finish(void) override;
};

}  // namespace models
