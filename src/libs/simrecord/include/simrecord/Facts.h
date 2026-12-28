#pragma once

/**
 * @file Facts.h
 * @brief 可回放的仿真事实。这些是结果，不是 OMNeT 的未来事件。
 *
 * 模型用 publishFact 把它们发到总线。外部记录插件过滤后原样写入记录，查询时也返回它们。
 * 回放时按仿真时刻重新 publish 到 EventBus，给显示和复盘用。
 * 不会因此再创建模块，也不会再打一发弹。插件自己的日志不使用这些结构体。
 *
 * 主题：
 *   simrecord/maneuver    飞机或导弹每一拍的位置
 *   simrecord/detection   雷达判定探测到的一刻
 *   simrecord/launch      导弹发射成功
 *   simrecord/hit         进入杀伤半径
 */

#include <string>

namespace simrecord {

/** @brief 一拍机动。kind 取 "aircraft" 或 "missile"，side 取 "red" / "blue" / "neutral"。 */
struct ManeuverFact {
    double simTimeSec = 0.0;     ///< 仿真秒
    std::string platformId;      ///< 平台业务 ID
    std::string kind;            ///< aircraft 或 missile
    std::string side;            ///< 阵营短名
    double latitude = 0.0;       ///< 纬度（度）
    double longitude = 0.0;      ///< 经度（度）
    double altitudeM = 0.0;      ///< 高度（米）
    double headingDeg = 0.0;     ///< 航向（度）
    double speedMps = 0.0;       ///< 地速（米/秒）
    int alive = 1;               ///< 1 存活，0 已被摧毁

    static const char *topic(void) { return "simrecord/maneuver"; }
};

/** @brief 一次探测。同一目标每个扫描周期命中都会记一条，第一条就是发现时刻。 */
struct DetectionFact {
    double simTimeSec = 0.0;     ///< 仿真秒
    std::string radarPlatformId; ///< 雷达所在平台或雷达 ID
    std::string targetId;        ///< 目标平台 ID
    double distanceKm = 0.0;     ///< 距离（公里）
    double latitude = 0.0;       ///< 目标纬度
    double longitude = 0.0;      ///< 目标经度

    static const char *topic(void) { return "simrecord/detection"; }
};

/** @brief 一次发射成功。失败的发射不记。 */
struct LaunchFact {
    double simTimeSec = 0.0;  ///< 仿真秒
    std::string shooterId;    ///< 射手平台
    std::string missileId;    ///< 新导弹平台 ID
    std::string targetId;     ///< 锁定目标
    double latitude = 0.0;    ///< 出发纬度
    double longitude = 0.0;   ///< 出发经度
    double headingDeg = 0.0;  ///< 初始航向

    static const char *topic(void) { return "simrecord/launch"; }
};

/** @brief 一次命中。位置是命中瞬间导弹的经纬度。 */
struct HitFact {
    double simTimeSec = 0.0;  ///< 仿真秒
    std::string missileId;    ///< 导弹平台
    std::string targetId;     ///< 被命中平台
    std::string shooterId;    ///< 发射该弹的平台
    double distanceKm = 0.0;  ///< 命中瞬间距离
    double latitude = 0.0;    ///< 命中点纬度
    double longitude = 0.0;   ///< 命中点经度

    static const char *topic(void) { return "simrecord/hit"; }
};

}  // namespace simrecord
