/**
 * @file RadarSensor.cc
 * @brief 挂载雷达：周期扫名册，半径内敌方航迹送给本机火控和上级 C2。
 *
 * 与独立 simple Radar 不同：位置来自兄弟 core，目标来自 PlatformRegistry。
 */

#include "RadarSensor.h"  // 包含本模块类声明，提供 RadarSensor 成员与接口定义

#include "platform/GeoUtils.h"          // 包含地理工具：本机与目标距离
#include "platform/PlatformCore.h"             // 包含平台身体：host 位置、阵营、上级
#include "platform/PlatformRegistry.h"  // 包含平台名册：all() 列出全部平台

#include "simlogger/SimLogger.h"  // 统一日志：SIM_INFO / SIM_DEBUG / SIM_LOG_SCOPE，只写文件
#include "simrecord/FactPublish.h"  // 探测到目标时把事实发到总线

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 cMessage、simTime 等可直接书写

namespace models {  // 进入 models 命名空间，与头文件中的 RadarSensor 定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 RadarSensor 注册到仿真内核，使 NED 中的 RadarSensor 能实例化
 */
Define_Module(RadarSensor);

/**
 * @brief 取消尚未触发的扫描定时，避免析构后仍投递。
 * 对象销毁时由 C++ 运行时调用
 */
RadarSensor::~RadarSensor(void) {
    cancelAndDelete(scanEvent_);  // 取消并释放扫描定时消息，可能仍在 FES
    scanEvent_ = nullptr;         // 成员指针置空
}  // ~RadarSensor 结束

/**
 * @brief 读探测参数并预约第一次扫描。
 * @param stage 0=读参调度；1=打印就绪
 * 由 ComponentBase::initialize 按阶段调用
 */
void RadarSensor::initializeComponent(int stage) {
    // ComponentBase 已 SIM_LOG_SCOPE(getFullPath())，本函数日志会带上模块全路径
    if (stage == 0) {  // 第一阶段：读参并预约扫描
        rangeKm_ = par("rangeKm");                          // 读取探测半径（公里）
        detectFriendly_ = par("detectFriendly").boolValue();  // 读取是否探测友军；false=跳过同阵营
        scanInterval_ = par("scanInterval");                // 读取扫描周期（仿真时间）
        scanEvent_ = new cMessage("scanEvent");             // 在堆上创建自调度扫描闹钟
        scheduleAt(simTime() + scanInterval_, scanEvent_);  // 安排一个周期后第一次扫描，错开出生瞬间
        // 场景：读参完成。DEBUG 默认会进 runtime.log（MODEL 阈值=DEBUG）。
        SIM_DEBUG(simlogger::LogCategory::Model)
            << "[雷达组件] 读参 rangeKm=" << rangeKm_ << " scanInterval=" << scanInterval_
            << " detectFriendly=" << (detectFriendly_ ? 1 : 0);
    }  // stage == 0 分支结束
    if (stage == 1) {  // 第二阶段：打印就绪信息
        PlatformCore *host = hostPlatform();  // 取得兄弟 core 平台身体
        if (!(host)) {
            // 场景：组件找不到本机 core，属于真实故障，写 ERROR（同时进 error.log）。
            SIM_ERROR(simlogger::LogCategory::Model)
                << "[雷达组件] " << componentId_ << " 初始化失败：找不到兄弟模块 core";
            return;
        }
        // 场景：模型就绪。INFO + MODEL，simTime 由引擎自动填。
        SIM_INFO(simlogger::LogCategory::Model) << "[雷达组件] " << host->platformId()
                  << " 就绪 半径=" << rangeKm_ << "公里 周期=" << scanInterval_
                  << "秒 时刻=" << simTime();
    }  // stage == 1 分支结束
}  // initializeComponent 结束

/**
 * @brief 到点扫描；本机仍存活才预约下一拍。
 * @param msg 扫描闹钟走本逻辑；其它交给 ComponentBase
 * 每当有消息送达本模块时由内核或基类调用
 */
void RadarSensor::handleMessage(cMessage *msg) {
    if (msg == scanEvent_) {  // 若是扫描闹钟（复用同一消息，不要 delete）
        performScan();        // 扫名册、发航迹给火控和上级 C2
        PlatformCore *host = hostPlatform();  // 取得本机平台身体
        if ((host) && (host->isAlive())) {  // 本机仍存活
            scheduleAt(simTime() + scanInterval_, scanEvent_);  // 安排下一周期扫描；飞机被摧毁后停扫
        }  // 续订扫描判断结束
        return;  // 扫描消息处理完毕，提前返回
    }  // scanEvent_ 分支结束
    ComponentBase::handleMessage(msg);  // 其它消息交给基类：作战报文或未知消息
}  // handleMessage 结束

/**
 * @brief 扫注册表：跳过自己/已死/友军，进半径则通知火控和上级 C2。
 * 每个扫描周期执行一次完整探测流程
 */
void RadarSensor::performScan(void) {
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    if ((!(host)) || (!(host->isAlive()))) {  // 没有身体或已死
        return;  // 无法扫描，直接返回
    }  // 本机有效才继续
    ++scanCount_;  // 扫描次数加一，统计用

    std::vector<PlatformCore *> platforms = PlatformRegistry::instance().all();  // 列出名册中全部平台（飞机+在飞导弹）
    int found = 0;  // 本周期半径内敌方个数，初始为 0
    SIM_INFO(simlogger::LogCategory::Model) << "-------- [雷达组件 " << host->platformId() << "] 第 " << scanCount_
              << " 次扫描 时刻=" << simTime() << " 半径=" << rangeKm_
              << "公里 --------";  // 场景：周期扫描横幅。每拍 INFO，module/simTime/eventId 自动带上

    for (size_t i = 0; i < platforms.size(); ++i) {  // 遍历名册中每一个平台
        PlatformCore *tgt = platforms[i];  // 取第 i 个平台指针
        if ((!(tgt)) || (tgt == host) || (!(tgt->isAlive()))) {  // 空指针、自己、或已摧毁
            continue;  // 跳过，检查下一个
        }  // 有效敌方目标才继续
        if ((!(detectFriendly_)) && (tgt->side() == host->side())) {  // 默认不探测同阵营
            continue;  // 跳过友军
        }  // 阵营过滤结束
        const double d = GeoUtils::distanceKm(host->latitude(), host->longitude(),  // 本机到目标的大圆距离
                                              tgt->latitude(), tgt->longitude());  // 计算本机到目标的距离（公里）
        const bool inRange = (d <= rangeKm_);  // 判断是否在探测半径内
        if (inRange) {  // 目标落在探测半径内
            ++found;         // 本周期命中计数加一
            ++detectCount_;  // 累计命中加一（同一目标每周期都算）
            SIM_INFO(simlogger::LogCategory::Model) << "  【探测到】目标=" << tgt->platformId()  // 打印探测到目标日志
                      << " 阵营=" << forceSideName(tgt->side()) << " 距离=" << d  // 续写阵营与距离
                      << "公里 位置=(" << tgt->latitude() << ", " << tgt->longitude()  // 续写目标经纬度
                      << ") 时刻=" << simTime() << "\n";  // 续写当前仿真时刻

            CombatMessage *toFc = new CombatMessage("trackReport");  // 创建给本机火控的航迹报文
            toFc->setKind(CK_TRACK_REPORT);           // 设置报文种类为航迹报告
            toFc->setTargetId(tgt->platformId());      // 设置目标平台 ID
            toFc->setLatitude(tgt->latitude());        // 设置目标纬度
            toFc->setLongitude(tgt->longitude());      // 设置目标经度
            toFc->setDistanceKm(d);                    // 设置本机到目标距离
            sendLocal("fireControl", toFc);  // 不经电台，直接投给本机火控

            simrecord::DetectionFact seen;             // 本周期探测到的一条航迹
            seen.simTimeSec = simTime().dbl();
            seen.radarPlatformId = host->platformId();
            seen.targetId = tgt->platformId();
            seen.distanceKm = d;
            seen.latitude = tgt->latitude();
            seen.longitude = tgt->longitude();
            simrecord::publishFact(seen);             // 主题 simrecord/detection。回放时第一条就是发现时刻

            if (!(host->commandSuperior().empty())) {  // 若配置了上级指挥平台
                CombatMessage *toC2 = new CombatMessage("trackToC2");  // 创建给上级 C2 的航迹报文副本
                toC2->setKind(CK_TRACK_REPORT);           // 设置报文种类为航迹报告
                toC2->setTargetId(tgt->platformId());      // 设置目标平台 ID
                toC2->setLatitude(tgt->latitude());        // 设置目标纬度
                toC2->setLongitude(tgt->longitude());      // 设置目标经度
                toC2->setDistanceKm(d);                    // 设置距离
                toC2->setDestComponent("c2");              // 指定对端投递到 c2 组件
                sendToPlatform(host->commandSuperior(), "c2", toC2);  // 经双方 comm 转发给上级 C2
            }  // 上报上级 C2 结束
        } else {  // 目标不在探测半径内
            EV << "  【未探测到】目标=" << tgt->platformId() << " 距离=" << d  // 向事件日志输出未探测信息
               << "公里\n";  // 续写距离并换行；只进事件日志，减少控制台噪音
        }  // 在/不在半径分支结束
    }  // 平台遍历循环结束

    if (found == 0) {  // 本周期没有任何敌方落在半径内
        SIM_INFO(simlogger::LogCategory::Model) << "  （本周期探测半径内无敌方目标）时刻=" << simTime() << "\n";  // 打印空结果与时刻
    }  // 空结果提示结束
    SIM_INFO(simlogger::LogCategory::Model) << std::flush;  // 一整块扫描日志一起刷出
}  // performScan 结束

/**
 * @brief 打印本机雷达扫描次数与半径内累计探测数。
 * 仿真结束时由内核调用
 */
void RadarSensor::finish(void) {
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    SIM_INFO(simlogger::LogCategory::Model) << "[雷达组件] " << (host ? host->platformId() : componentId_)  // 打印结束统计
              << " 结束 扫描=" << scanCount_ << " 累计命中=" << detectCount_  // 续写扫描次数与累计命中
              << " 时刻=" << simTime() << "\n"  // 续写结束时的仿真时刻
              << std::flush;  // 刷新输出
}  // finish 结束

}  // namespace models  // 结束 models 命名空间

