/**
 * @file NavigationComponent.cc
 * @brief 导航组件：把导引头的 CK_GUIDANCE 航向写进本机 core。
 *
 * 飞机也可以挂 nav，但演示里只有导弹 seeker 会发制导。
 */

#include "NavigationComponent.h"  // 包含本类声明，提供 NavigationComponent 成员与接口定义

#include "PlatformCore.h"       // 包含平台核心类，提供 setHeadingDeg 等航向写入接口

#include "simlogger/SimLogger.h"  // 提供 std::cout / std::flush

using namespace omnetpp;  // simTime()

namespace models {  // 进入 models 命名空间，与头文件中的 NavigationComponent 定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 NavigationComponent 注册到仿真内核，使 NED 能实例化
 */
Define_Module(NavigationComponent);

/**
 * @brief stage1：确认能找到本机 core。
 * 多阶段初始化回调，stage1 时确认宿主平台就绪
 */
void NavigationComponent::initializeComponent(int stage) {
    if (stage == 1) {  // 仅在第二阶段（stage 1）执行，此时兄弟模块已创建完毕
        PlatformCore *host = hostPlatform();  // 取得本机 PlatformCore 兄弟模块指针
        SIM_INFO(simlogger::LogCategory::Model) << "[导航] " << (host ? host->platformId() : "?") << " 组件就绪\n"  // 打印导航就绪
                  << std::flush;  // 刷新输出
    }  // stage 1 处理结束
}  // initializeComponent 结束

/**
 * @brief 把报文中的航向写进 core，导弹靠这个转弯。
 * @param msg 非制导报文直接忽略
 * 收到作战报文时的回调，仅处理制导类报文
 */
void NavigationComponent::onCombatMessage(CombatMessage *msg) {
    if ((!(msg)) || (msg->getKind() != CK_GUIDANCE)) {  // 若报文为空或不是制导类型
        return;  // 只处理导引头发来的 CK_GUIDANCE，其它报文直接忽略
    }  // 确认为制导报文，继续处理
    PlatformCore *host = hostPlatform();  // 取得本机 PlatformCore 指针
    if ((!(host)) || (!(host->isAlive()))) {  // 若找不到宿主或平台已死亡（弹已引爆或拆除）
        return;  // 无法写入航向，提前返回
    }  // 宿主存活，可写入航向
    host->setHeadingDeg(msg->headingDeg());  // 把报文航向写入 core，归一化后下一拍 advanceMotion 用新航向
    if (msg->distanceKm() > 0.0) {  // 若报文携带有效距离信息（大于零）
        SIM_INFO(simlogger::LogCategory::Model) << "[导航] " << host->platformId() << " 接收制导 新航向="  // 打印制导
                  << msg->headingDeg() << "度 距目标=" << msg->distanceKm() << "公里 时刻="  // 续写航向与距离
                  << simTime() << "\n" << std::flush;  // 续写时刻并刷新
    }  // 无距离信息则静默写入航向，不打印日志
}  // onCombatMessage 结束

}  // namespace models  // 结束 models 命名空间
