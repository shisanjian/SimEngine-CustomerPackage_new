/**
 * @file AircraftPlatform.cc
 * @brief 独立飞机 simple 模块：按航向匀速推进（RadarScenario 用）。
 *
 * 作战场景改用 CombatAircraft 外壳 + PlatformCore；本文件保留给旧雷达演示。
 */

#include "platform/AircraftPlatform.h"  // 包含本模块类声明，提供 AircraftPlatform 成员与接口定义
#include "platform/GeoUtils.h"          // 包含地理工具：按航向与速度推进经纬度的算法

#include "simlogger/SimLogger.h"  // 统一日志 API，禁止直接调 spdlog
#include "simrecord/FactPublish.h"  // 每拍位置发到总线；外部记录插件决定要不要写入文件

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 cMessage、simTime、EV 等可直接书写

namespace models {  // 进入 models 命名空间，与 NED @namespace(models) 对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 AircraftPlatform 注册到仿真内核，使 NED 能实例化
 */
Define_Module(AircraftPlatform);

/**
 * @brief 读取 NED 参数并调度首次移动事件。
 * 仿真开始时由内核调用一次，完成参数读取与首次移动调度
 */
void AircraftPlatform::initialize(void) {
    // 写法：SIM_LOG_SCOPE 绑定 OMNeT 全路径（如 RadarScenario.acNear），后续 SIM_* 自动带 module=
    SIM_LOG_SCOPE(getFullPath());
    platformId_ = par("platformId").stdstringValue();  // 从 NED 参数表读取平台标识（string）
    latitude_ = par("latitude");                       // 读取初始纬度（度）
    longitude_ = par("longitude");                     // 读取初始经度（度）
    altitudeM_ = par("altitudeM");                     // 读取初始高度（米）
    headingDeg_ = par("headingDeg");                   // 读取航向角（度）
    speedMps_ = par("speedMps");                       // 读取速度（米/秒）
    moveInterval_ = par("moveInterval");               // 读取位置更新周期（仿真秒）

    // 场景：平台初始化完成。流式 SIM_INFO(MODEL)，变量用 << 拼接，不要用 spdlog。
    SIM_INFO(simlogger::LogCategory::Model) << "[飞机] " << platformId_ << " 初始化完成，位置=("
              << latitude_ << ", " << longitude_ << ")，高度=" << altitudeM_
              << "米，航向=" << headingDeg_ << "度，速度=" << speedMps_ << "米/秒";

    moveEvent_ = new cMessage("moveEvent");                 // 在堆上创建自调度移动事件（生命周期由本模块管理）
    scheduleAt(simTime() + moveInterval_, moveEvent_);      // 把该消息安排到当前仿真时间加一个周期后，触发首次移动
}  // initialize 结束

/**
 * @brief 响应移动定时消息并按航向速度更新位置。
 * 每当有消息送达本模块时由内核调用
 */
void AircraftPlatform::handleMessage(cMessage *msg) {
    SIM_LOG_SCOPE(getFullPath());
    if (msg != moveEvent_) {  // 若不是本模块自己的移动定时消息（例如误投递的其它消息）
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;  // 释放该未知消息，防止内存泄漏
            doomedMsg = nullptr;
        }
        return;      // 提前返回，不执行位置更新
    }  // 确认是 moveEvent_ 后继续

    GeoUtils::moveByHeading(latitude_, longitude_, headingDeg_, speedMps_,  // 按航向、速度与时间步长
                            moveInterval_.dbl());  // 推进经纬度坐标

    SIM_INFO(simlogger::LogCategory::Model) << "[飞机] " << platformId_ << " 时刻=" << simTime()  // 每拍移动打一行
              << " 位置=(" << latitude_ << ", " << longitude_ << ")\n" << std::flush;  // 续写位置并刷新

    simrecord::ManeuverFact fact;                 // 这一拍的位置事实，回放按它连成轨迹
    fact.simTimeSec = simTime().dbl();            // 仿真秒
    fact.platformId = platformId_;                // 业务 ID
    fact.kind = "aircraft";                       // 旧演示飞机没有导弹分支
    fact.side = "unknown";                        // 这个简单模块没有阵营参数
    fact.latitude = latitude_;
    fact.longitude = longitude_;
    fact.altitudeM = altitudeM_;
    fact.headingDeg = headingDeg_;
    fact.speedMps = speedMps_;
    fact.alive = 1;
    simrecord::publishFact(fact);                 // 主题 simrecord/maneuver。记录插件过滤后再写入文件

    scheduleAt(simTime() + moveInterval_, moveEvent_);  // 扫描结束后再预约下一次移动，形成固定周期循环
}  // handleMessage 结束

/**
 * @brief 仿真结束时输出飞机最终位置。
 * 仿真结束时由内核调用，用于输出本模块最终状态
 */
void AircraftPlatform::finish(void) {
    SIM_INFO(simlogger::LogCategory::Model) << "[飞机] " << platformId_ << " 仿真结束，最终位置=("  // 打印最终位置
              << latitude_ << ", " << longitude_ << ")\n" << std::flush;  // 续写经纬度并刷新
}  // finish 结束

}  // namespace models  // 结束 models 命名空间
