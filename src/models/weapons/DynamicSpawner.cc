/**
 * @file DynamicSpawner.cc
 * @brief 仿真中途在网络根下动态 create 导弹 compound（MissilePlatform）。
 *
 * 静态 NED 里没有导弹子模块；火控 tryLaunch → PlatformCore::launchMissile → 本文件。
 * 必须在 finalizeParameters 之前写 compound 参数，子模块才能 parent.xxx 继承。
 */

#include "DynamicSpawner.h"  // 包含本模块声明：MissileLaunchSpec、spawnMissile、resetCounter

#include "simlogger/SimLogger.h"  // 提供 std::cout / std::flush，失败/成功都打日志
#include <sstream>   // 提供 std::ostringstream，拼模块实例名 missile_N

namespace models {  // 进入 models 命名空间，与头文件定义对应

int DynamicSpawner::launchSeq_ = 0;  // 静态发射序号；换网时 resetCounter 归零

/**
 * @brief 换仿真网络时序号从 1 再计，避免 missile_N 重名。
 * 换场景或换网络根时由 PlatformRegistry 调用
 */
void DynamicSpawner::resetCounter(void) {
    launchSeq_ = 0;  // 重置为 0，下次 spawn 先 ++ 变成 1
}  // resetCounter 结束

/**
 * @brief 在网络根 create 导弹外壳，写参后 initialize。
 * @param spec 平台 ID、阵营、位置、目标、杀伤半径等
 * @param network 系统模块（CombatScenario），导弹与 commander 同级
 * @return 新模块指针；失败打日志并返回 nullptr
 * 火控发射时调用，动态创建导弹
 */
omnetpp::cModule *DynamicSpawner::spawnMissile(const MissileLaunchSpec &spec,  // 导弹规格：ID/位置/目标等
                                               omnetpp::cModule *network) {
    if (!(network)) {  // getSystemModule() 在未 setup 时可能为空
        SIM_INFO(simlogger::LogCategory::Model) << "[导弹发射] 失败：网络根模块为空\n" << std::flush;  // 打印失败原因
        return nullptr;  // 无法创建，返回空指针
    }  // 网络根有效才继续

    omnetpp::cModuleType *type = omnetpp::cModuleType::find(spec.nedType.c_str());
    if ((!(type)) && (spec.nedType.find('.') == std::string::npos)) {
        const char *prefixes[5] = {
            "simengine.platform.",
            "simengine.weapons.",
            "simengine.sensors.",
            "simengine.comm.",
        };
        for (const char *prefix : prefixes) {
            type = omnetpp::cModuleType::find((std::string(prefix) + spec.nedType).c_str());
            if (type) {
                break;
            }
        }
    }
    if (!(type)) {
        const auto dot = spec.nedType.rfind('.');
        if ((dot != std::string::npos) && (dot + 1 < spec.nedType.size())) {
            type = omnetpp::cModuleType::find(spec.nedType.substr(dot + 1).c_str());
        }
    }
    if (!(type)) {  // 两种名字都找不到：NED 未加载或类型名写错
        SIM_INFO(simlogger::LogCategory::Model) << "[导弹发射] 失败：找不到 NED 类型 " << spec.nedType << "\n"  // 打印类型名
                  << std::flush;  // 刷新输出
        return nullptr;  // 无法创建，返回空指针
    }  // 类型有效才继续

    ++launchSeq_;                       // 本场仿真第几枚弹（从 1 起）
    std::ostringstream name;            // 声明字符串流，用于拼实例名
    name << "missile_" << launchSeq_;   // 生成 OMNeT 实例名，必须在同一父模块下唯一

    omnetpp::cModule *mod = nullptr;    // 声明新模块指针；create 成功后指向新 compound
    try {  // 捕获 create/initialize 过程中的异常
        mod = type->create(name.str().c_str(), network);  // 挂到网络根下，尚未 initialize

        // 在 finalizeParameters 之前写入 compound 参数，子模块会用 parent.xxx 继承
        if (mod->hasPar("platformId")) {  // 若 NED 声明了 platformId 参数
            mod->par("platformId") = spec.platformId;  // 写入业务 ID，如 MSL-STK-1
        }  // platformId 参数写入结束
        if (mod->hasPar("side")) {  // 若声明了 side 参数
            mod->par("side") = spec.side;  // 写入 "red" / "blue"，与射手同阵营
        }  // side 参数写入结束
        if (mod->hasPar("commandSuperior")) {  // 若声明了 commandSuperior 参数
            mod->par("commandSuperior") = spec.commandSuperior;  // 写入上级 ID，通常等于射手 platformId
        }  // commandSuperior 参数写入结束
        if (mod->hasPar("platformKind")) {  // 若声明了 platformKind 参数
            mod->par("platformKind") = "missile";  // 写入 "missile"，core 据此启自毁定时、命中检测
        }  // platformKind 参数写入结束
        if (mod->hasPar("latitude")) {  // 若声明了 latitude 参数
            mod->par("latitude") = spec.latitude;  // 写入出生点纬度=射手当前纬度
        }  // latitude 参数写入结束
        if (mod->hasPar("longitude")) {  // 若声明了 longitude 参数
            mod->par("longitude") = spec.longitude;  // 写入出生点经度
        }  // longitude 参数写入结束
        if (mod->hasPar("altitudeM")) {  // 若声明了 altitudeM 参数
            mod->par("altitudeM") = spec.altitudeM;  // 写入出生高度（米）
        }  // altitudeM 参数写入结束
        if (mod->hasPar("headingDeg")) {  // 若声明了 headingDeg 参数
            mod->par("headingDeg") = spec.headingDeg;  // 写入火控算好的指向目标航向
        }  // headingDeg 参数写入结束
        if (mod->hasPar("speedMps")) {  // 若声明了 speedMps 参数
            mod->par("speedMps") = spec.speedMps;  // 写入导弹地速（米/秒）
        }  // speedMps 参数写入结束
        if (mod->hasPar("moveInterval")) {  // 若声明了 moveInterval 参数
            mod->par("moveInterval") = spec.moveIntervalSec;  // 写入 core 推进周期（秒）
        }  // moveInterval 参数写入结束
        if (mod->hasPar("commRangeKm")) {  // 若声明了 commRangeKm 参数
            mod->par("commRangeKm") = spec.commRangeKm;  // 写入通信半径，转给 comm.rangeKm
        }  // commRangeKm 参数写入结束
        if (mod->hasPar("targetId")) {  // 若声明了 targetId 参数
            mod->par("targetId") = spec.targetId;  // 写入导引头锁定目标 ID
        }  // targetId 参数写入结束
        if (mod->hasPar("shooterId")) {  // 若声明了 shooterId 参数
            mod->par("shooterId") = spec.shooterId;  // 写入射手 ID，日志用
        }  // shooterId 参数写入结束
        if (mod->hasPar("killRadiusKm")) {  // 若声明了 killRadiusKm 参数
            mod->par("killRadiusKm") = spec.killRadiusKm;  // 写入杀伤半径，距目标小于此值则引爆
        }  // killRadiusKm 参数写入结束
        if (mod->hasPar("maxFlightTime")) {  // 若声明了 maxFlightTime 参数
            mod->par("maxFlightTime") = spec.maxFlightTimeSec;  // 写入超时秒数，到点未命中则自毁
        }  // maxFlightTime 参数写入结束

        mod->finalizeParameters();              // 锁定参数，子模块可解析 parent.xxx
        mod->buildInside();                     // 创建 core/nav/comm/seeker 子模块
        mod->scheduleStart(omnetpp::simTime()); // 从当前仿真时刻开始
        mod->callInitialize();                  // 调用 initialize；core 登记名册、seeker 预约寻的
    } catch (const std::exception &ex) {  // create 到 initialize 任一步失败
        SIM_INFO(simlogger::LogCategory::Model) << "[导弹发射] 异常: " << ex.what() << "\n" << std::flush;  // 打印异常信息
        return nullptr;  // create 到一半失败；半成品交给 OMNeT 错误路径
    }  // try-catch 结束

    SIM_INFO(simlogger::LogCategory::Model) << "[导弹发射] 时刻=" << omnetpp::simTime() << "秒 创建模块="  // 打印成功日志：仿真时刻
              << (mod ? mod->getFullName() : "?") << " 平台ID=" << spec.platformId  // 续写模块全名与平台 ID
              << " 射手=" << spec.shooterId << " 目标=" << spec.targetId  // 续写射手与目标 ID
              << " 位置=(" << spec.latitude << ", " << spec.longitude << ")\n"  // 续写出生经纬度
              << std::flush;  // 立刻刷出，避免缓冲
    return mod;  // 返回新模块指针；生命周期由网络树管理
}  // spawnMissile 结束

}  // namespace models  // 结束 models 命名空间

