/**
 * @file CommRadio.cc
 * @brief 平台电台：本机投递 + 按距离把报文转发到对端 comm。
 *
 * 组件 sendToPlatform 都先送到本机 comm；本类再决定 deliverLocal 还是 forwardRemote。
 * 对端 comm 收到后 destPlatform 已是自己，走 deliverLocal 给火控/C2。
 */

#include "CommRadio.h"  // 包含本模块类声明，提供 CommRadio 成员与接口定义

#include "platform/GeoUtils.h"          // 包含地理工具：通信距离
#include "platform/PlatformCore.h"             // 包含平台身体：本机/对端位置与存活
#include "platform/PlatformRegistry.h"  // 包含平台名册：find(destPlatform)

#include "simlogger/SimLogger.h"  // 提供 std::cout / std::flush，用于通信失败日志

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 sendDirect 等可直接书写

namespace models {  // 进入 models 命名空间，与头文件中的 CommRadio 定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 CommRadio 注册到仿真内核，使 NED 中的 CommRadio 能实例化
 */
Define_Module(CommRadio);

/**
 * @brief stage0 读通信半径；stage1 打印。
 * 由 ComponentBase::initialize 按阶段调用
 */
void CommRadio::initializeComponent(int stage) {
    if (stage == 0) {  // 第一阶段：读参
        rangeKm_ = par("rangeKm");  // 读取通信半径（公里），通常由外壳 commRangeKm 转发而来
    }  // stage == 0 分支结束
    if (stage == 1) {  // 第二阶段：打印就绪信息
        PlatformCore *host = hostPlatform();  // 取得本机平台身体
        SIM_INFO(simlogger::LogCategory::Model) << "[通信] " << (host ? host->platformId() : "?")  // 打印电台就绪横幅
                  << " 电台就绪，通信半径=" << rangeKm_ << "公里\n"  // 续写通信半径
                  << std::flush;  // 刷新输出
    }  // stage == 1 分支结束
}  // initializeComponent 结束

/**
 * @brief 电台入站：全部当作战报文交给基类分流（会调 onCombatMessage 再 delete 原件）。
 * 每当有消息送达本模块时调用
 */
void CommRadio::handleMessage(cMessage *msg) {
    ComponentBase::handleMessage(msg);  // 交给基类；转发用 dup，原件在基类 delete
}  // handleMessage 结束

/**
 * @brief 宿平台是自己则本地投递，否则按距离转发。
 *
 * 注意：基类随后会 delete msg，所以转发出去的必须是 dup。
 * 基类收到作战报文后调用
 */
void CommRadio::onCombatMessage(CombatMessage *msg) {
    if (!(msg)) {  // 空指针防御
        return;  // 无报文可处理，直接返回
    }  // 报文有效才继续
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    if ((!(host)) || (!(host->isAlive()))) {  // 本机不存在或已死
        return;  // 本机已死，电台不工作，直接返回
    }  // 本机存活才继续

    const std::string &destPlat = msg->destPlatform();  // 取得报文指定的宿平台 ID
    if ((destPlat.empty()) || (destPlat == host->platformId())) {  // 宿平台为空或就是自己
        deliverLocal(msg);  // 给本机火控/C2/nav；内部 dup
        return;             // 本地投递完毕，提前返回
    }  // 本地投递分支结束
    forwardRemote(msg);  // 宿平台是别的平台，按距离转发；内部 dup
}  // onCombatMessage 结束

/**
 * @brief destComponent 为空时按报文种类猜火控或 C2；dup 后 sendDirect。
 * 宿平台是自己时调用
 */
void CommRadio::deliverLocal(CombatMessage *msg) {
    std::string destComp = msg->destComponent();  // 取发送方填的子模块名
    if (destComp.empty()) {  // 未指定目标组件，按报文种类猜测
        if (msg->getKind() == CK_ENGAGE_ORDER) {  // 若是交战命令
            destComp = "fireControl";  // 交战命令默认给火控
        } else if (msg->getKind() == CK_TRACK_REPORT) {  // 若是航迹报告
            destComp = "c2";  // 航迹默认给 C2
        } else {  // 其它种类
            destComp = "core";  // 其它给身体（core 没有 in 门则会失败返回）
        }  // 按种类猜测结束
    }  // 目标组件名确定结束
    if ((destComp == getName()) || (destComp == "comm")) {  // 目标是电台自己
        return;  // 避免电台投给自己形成环，直接返回
    }  // 自环防护结束
    cModule *dest = findSibling(destComp.c_str());  // 在同外壳下按名找兄弟组件
    if ((!(dest)) || (!(dest->hasGate("in")))) {  // 本机没挂该组件，或没有 in 门
        return;  // 无法投递（例如突击机可能无 C2），直接返回
    }  // 目标组件有效才继续
    sendDirect(msg->dup(), dest, "in");  // 投递副本；所有权交给对方；原件由基类 delete
}  // deliverLocal 结束

/**
 * @brief 对端不存在、已摧毁或超通信半径则丢弃。
 * 宿平台是其它平台时调用
 */
void CommRadio::forwardRemote(CombatMessage *msg) {
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    PlatformCore *peer = PlatformRegistry::instance().find(msg->destPlatform());  // 在名册里查宿平台 core
    if ((!(host)) || (!(peer)) || (!(peer->isAlive()))) {  // 本机或对端不存在，或对端已摧毁
        SIM_INFO(simlogger::LogCategory::Model) << "[通信] " << (host ? host->platformId() : "?") << " 无法投递到 "  // 打印投递失败日志
                  << msg->destPlatform() << "（目标不存在或已摧毁）\n"  // 续写宿平台 ID 与原因
                  << std::flush;  // 刷新输出
        return;  // 无法转发，直接返回
    }  // 对端有效才继续
    const double d = GeoUtils::distanceKm(host->latitude(), host->longitude(),  // 本机到对端的大圆距离
                                          peer->latitude(), peer->longitude());  // 计算本机到对端的距离（公里）
    if (d > rangeKm_) {  // 超出通信半径
        SIM_INFO(simlogger::LogCategory::Model) << "[通信] " << host->platformId() << " → " << peer->platformId()  // 打印超距日志
                  << " 超出通信半径 距离=" << d << "公里 半径=" << rangeKm_ << "\n"  // 续写距离与半径
                  << std::flush;  // 刷新输出
        return;  // 不转发，直接返回
    }  // 距离检查结束
    cModule *peerComm = peer->findComponent("comm");  // 在对端外壳下找电台组件
    if ((!(peerComm)) || (!(peerComm->hasGate("in")))) {  // 对端未挂电台或没有 in 门
        SIM_INFO(simlogger::LogCategory::Model) << "[通信] 对端 " << peer->platformId() << " 无电台\n" << std::flush;  // 打印对端无电台日志
        return;  // 无法转发，直接返回
    }  // 对端电台有效才继续
    CombatMessage *copy = msg->dup();  // 必须拷贝：原件马上被基类删
    copy->setDestPlatform(peer->platformId());  // 对端 comm 看到是“给我的”，走 deliverLocal
    sendDirect(copy, peerComm, "in");  // 把副本投给对端电台的 in 门
    SIM_INFO(simlogger::LogCategory::Model) << "[通信] " << host->platformId() << " → " << peer->platformId()  // 打印跨平台转发
              << " 转发 kind=" << msg->getKind() << " 距离=" << d << "公里 时刻="  // 续写种类与距离
              << simTime() << "\n" << std::flush;  // 续写时刻并刷新
}  // forwardRemote 结束

}  // namespace models  // 结束 models 命名空间

