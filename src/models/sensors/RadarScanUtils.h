#pragma once

/**
 * @file RadarScanUtils.h
 * @brief 两部雷达共用的快照 / 探测算法 / 日志（纯计算，可进线程池）
 */

#include "platform/AircraftPlatform.h"
#include "platform/GeoUtils.h"

#include <omnetpp.h>
#include "simlogger/SimLogger.h"
#include "simrecord/FactPublish.h"  // 旧雷达演示：探测到时同样发到总线
#include <string>
#include <vector>

namespace models {

/** @brief 飞机位置快照：只含数值和字符串，可安全交给工人线程。 */
struct RadarTargetSnapshot {
    std::string platformId;
    std::string moduleName;
    double latitude = 0.0;
    double longitude = 0.0;
    double altitudeM = 0.0;
};

/** @brief 单目标探测结果。 */
struct RadarScanResult {
    RadarTargetSnapshot target;
    double distanceKm = 0.0;
    bool detected = false;
};

/** @brief Haversine 距离判定；禁止传入 OMNeT 模块指针。 */
inline RadarScanResult detectOneTarget(double radarLat, double radarLon, double rangeKm,
                                       RadarTargetSnapshot target) {
    RadarScanResult result;
    result.target = std::move(target);
    result.distanceKm = GeoUtils::distanceKm(radarLat, radarLon, result.target.latitude,
                                             result.target.longitude);
    result.detected = (result.distanceKm <= rangeKm);
    return result;
}

/** @brief 在仿真线程收集父网络内全部 AircraftPlatform 快照。 */
inline std::vector<RadarTargetSnapshot> collectAircraftSnapshots(
    const omnetpp::cModule *self) {
    std::vector<RadarTargetSnapshot> targets;
    omnetpp::cModule *net = self ? self->getParentModule() : nullptr;
    if (!(net)) {
        return targets;
    }
    for (omnetpp::cModule::SubmoduleIterator it(net); !(it.end()); ++it) {
        omnetpp::cModule *mod = *it;
        if (mod == self) {
            continue;
        }
        AircraftPlatform *ac = dynamic_cast<AircraftPlatform *>(mod);
        if (!(ac)) {
            continue;
        }
        RadarTargetSnapshot snap;
        snap.platformId = ac->getPlatformId();
        snap.moduleName = ac->getFullName();
        snap.latitude = ac->getLatitude();
        snap.longitude = ac->getLongitude();
        snap.altitudeM = ac->getAltitudeM();
        targets.push_back(std::move(snap));
    }
    return targets;
}

/** @brief 打印一条探测结果，并累加命中计数。 */
inline void applyScanResult(const RadarScanResult &result, const std::string &radarId,
                            int *foundInRange, int *detectCount) {
    if (result.detected) {
        ++(*foundInRange);
        ++(*detectCount);
        SIM_INFO(simlogger::LogCategory::Model) << "  【探测到】[" << radarId << "] 目标=" << result.target.platformId
                  << " 模块=" << result.target.moduleName
                  << " 位置=(" << result.target.latitude << ", "
                  << result.target.longitude << ")"
                  << " 高度=" << result.target.altitudeM << "米"
                  << " 距离=" << result.distanceKm << "公里"
                  << " 时刻=" << omnetpp::simTime() << "\n";
        simrecord::DetectionFact seen;                 // 和作战雷达同一条回放主题
        seen.simTimeSec = omnetpp::simTime().dbl();
        seen.radarPlatformId = radarId;
        seen.targetId = result.target.platformId;
        seen.distanceKm = result.distanceKm;
        seen.latitude = result.target.latitude;
        seen.longitude = result.target.longitude;
        simrecord::publishFact(seen);              // 主题 simrecord/detection
    } else {
        SIM_INFO(simlogger::LogCategory::Model) << "  【未探测到】[" << radarId << "] 目标=" << result.target.platformId
                  << " 位置=(" << result.target.latitude << ", "
                  << result.target.longitude << ")"
                  << " 距离=" << result.distanceKm << "公里（超出探测半径）"
                  << " 时刻=" << omnetpp::simTime() << "\n";
    }
}

}  // namespace models
