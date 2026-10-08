#pragma once  // 防止头文件被重复包含

#include <cmath>  // 引入 sin/cos/atan2/sqrt 等数学函数

// 部分编译环境未定义 M_PI，这里做兼容兜底
#ifndef M_PI
#define M_PI 3.14159265358979323846  // 圆周率常量，用于角度/弧度换算
#endif

namespace models {  // 业务模型统一放在 models 命名空间

/**
 * @brief 地理计算工具结构体（仅含静态方法，无需实例化）。
 *        提供经纬度距离计算、航向推进等公共算法。
 */
struct GeoUtils {
    /**
     * @brief 将角度转换为弧度。
     * @param deg 角度值（单位：度）
     * @return 弧度值
     */
    static double deg2rad(double deg) {
        return deg * M_PI / 180.0;  // 度 * π / 180 = 弧度
    }

    /**
     * @brief 将弧度转换为角度。
     * @param rad 弧度值
     * @return 角度值（单位：度）
     */
    static double rad2deg(double rad) {
        return rad * 180.0 / M_PI;  // 弧度 * 180 / π = 度
    }

    /**
     * @brief 使用 Haversine 公式计算地球表面两点间大圆距离。
     * @param lat1 起点纬度（度）
     * @param lon1 起点经度（度）
     * @param lat2 终点纬度（度）
     * @param lon2 终点经度（度）
     * @return 地面距离（公里）
     */
    static double distanceKm(double lat1, double lon1, double lat2, double lon2) {
        const double R = 6371.0;  // 地球平均半径，单位：公里
        const double dLat = deg2rad(lat2 - lat1);  // 纬度差（弧度）
        const double dLon = deg2rad(lon2 - lon1);  // 经度差（弧度）
        // Haversine 中间量 a：由纬度差与经度差构成
        const double a =
            std::sin(dLat / 2.0) * std::sin(dLat / 2.0) +  // sin²(Δlat/2)
            std::cos(deg2rad(lat1)) * std::cos(deg2rad(lat2)) *  // cos(lat1)*cos(lat2)
                std::sin(dLon / 2.0) * std::sin(dLon / 2.0);  // * sin²(Δlon/2)
        // 圆心角 c（弧度）
        const double c = 2.0 * std::atan2(std::sqrt(a), std::sqrt(1.0 - a));
        return R * c;  // 弧长 = 半径 * 圆心角，得到公里距离
    }

    /**
     * @brief 按航向角与速度在短时间内推进经纬度位置。
     *        采用局部平面近似，适合演示场景的短距离运动。
     * @param lat 当前纬度（度，输入/输出，会被就地修改）
     * @param lon 当前经度（度，输入/输出，会被就地修改）
     * @param headingDeg 航向角（度）：0=正北，90=正东，180=正南，270=正西
     * @param speedMps 地速（米/秒）
     * @param dtSec 时间步长（秒）
     */
    static void moveByHeading(double &lat, double &lon, double headingDeg,
                              double speedMps, double dtSec) {
        const double distKm = (speedMps * dtSec) / 1000.0;  // 本步位移距离（公里）
        const double headingRad = deg2rad(headingDeg);  // 航向转为弧度，便于三角计算
        const double dNorth = distKm * std::cos(headingRad);  // 向北分量（公里）
        const double dEast = distKm * std::sin(headingRad);   // 向东分量（公里）
        lat += dNorth / 111.32;  // 1 纬度约等于 111.32 公里，换算为纬度增量
        const double cosLat = std::cos(deg2rad(lat));  // 当前纬度余弦，用于经度尺度
        // 经度 1 度对应的公里数随纬度变化；接近两极时做下限保护
        const double lonScale = 111.32 * (cosLat > 1e-6 ? cosLat : 1e-6);
        lon += dEast / lonScale;  // 向东位移换算为经度增量
    }

    /**
     * @brief 计算从起点指向终点的初始大圆航向角。
     * @param lat1 起点纬度（度）
     * @param lon1 起点经度（度）
     * @param lat2 终点纬度（度）
     * @param lon2 终点经度（度）
     * @return 航向角（度）：0=正北，90=正东，范围 [0, 360)
     */
    static double headingDegTo(double lat1, double lon1, double lat2, double lon2) {
        const double lat1r = deg2rad(lat1);  // 起点纬度（弧度）
        const double lat2r = deg2rad(lat2);  // 终点纬度（弧度）
        const double dLon = deg2rad(lon2 - lon1);  // 经度差（弧度）
        const double y = std::sin(dLon) * std::cos(lat2r);  // 航向公式的东向分量
        const double x = std::cos(lat1r) * std::sin(lat2r) -
                         std::sin(lat1r) * std::cos(lat2r) * std::cos(dLon);  // 北向分量
        double heading = rad2deg(std::atan2(y, x));  // atan2 得到 [-180, 180]
        if (heading < 0.0) {
            heading += 360.0;  // 归一化到 [0, 360)
        }
        return heading;
    }
};

}  // namespace models
