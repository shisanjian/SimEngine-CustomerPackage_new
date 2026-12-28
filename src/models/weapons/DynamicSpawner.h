#pragma once

/**
 * @file DynamicSpawner.h
 * @brief 仿真中途按 NED 类型创建平台（导弹发射）。
 *
 * 步骤：cModuleType::find → create → 写外壳参数 → finalizeParameters
 *       → buildInside → scheduleStart → callInitialize。
 * 子模块会通过 parent.xxx 拿到这些参数。
 */

#include <omnetpp.h>
#include <string>

namespace models {

/** @brief 一枚待发射导弹要写入 MissilePlatform 外壳的全部 NED 参数。 */
struct MissileLaunchSpec {
    std::string nedType = "simengine.platform.MissilePlatform";  ///< NED 全名；短名亦可
    std::string platformId;                   ///< 新弹业务 ID，如 MSL-STK-1
    std::string side = "red";                 ///< 阵营字符串
    std::string shooterId;                    ///< 发射机 platformId
    std::string targetId;                     ///< 导引头锁定目标
    std::string commandSuperior;              ///< 通常等于射手，挂指挥链
    double latitude = 0.0;                    ///< 初始纬度（一般=载机当前）
    double longitude = 0.0;
    double altitudeM = 0.0;
    double headingDeg = 0.0;                  ///< 初始航向，指向目标
    double speedMps = 800.0;
    double moveIntervalSec = 0.2;             ///< core 移动步长（秒）
    double killRadiusKm = 0.15;
    double maxFlightTimeSec = 60.0;
    double commRangeKm = 80.0;                ///< 弹上电台半径
};

class DynamicSpawner {
public:
    /**
     * @brief 在网络根下创建导弹 compound。
     * @param spec    发射参数
     * @param network 一般为 getSimulation()->getSystemModule()
     * @return 新模块；失败 nullptr（找不到类型、网络为空、create 抛错）
     */
    static omnetpp::cModule *spawnMissile(const MissileLaunchSpec &spec,
                                          omnetpp::cModule *network);

    /** @brief 导弹序号归零（换仿真网络时由注册表调用）。 */
    static void resetCounter(void);

private:
    static int launchSeq_;  ///< 用于模块名 missile_1、missile_2…
};

}  // namespace models
