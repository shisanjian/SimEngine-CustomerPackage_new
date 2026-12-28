/**
 * @file CombatMessage.cc
 * @brief 作战报文：在 cMessage 上附加平台 ID、目标、经纬度等业务字段。
 *
 * OMNeT 的 send / sendDirect / dup 会走拷贝构造和 dup()；业务字段必须自己拷。
 * Register_Class 让动态类型名可用于日志和包检查。
 */

#include "CombatMessage.h"  // 包含作战报文类声明，提供字段与 getter/setter 接口

namespace models {  // 进入 models 命名空间，与头文件中的 CombatMessage 定义对应

/**
 * @brief OMNeT++ 类注册宏：使 dup 与动态类型识别能认出 CombatMessage 真正类型
 */
Register_Class(CombatMessage);

/**
 * @brief 普通构造：只设 cMessage 名字，业务字段保持头文件里的默认值。
 * @param name 填入 cMessage 名字，便于 OMNeT 日志识别
 */
/**
 * @brief 仅调用基类构造，业务字段沿用头文件默认值
 */
CombatMessage::CombatMessage(const char *name) : omnetpp::cMessage(name) {}

/**
 * @brief 拷贝构造：先拷 cMessage 部分，再 copyFrom 业务字段。
 * 先拷贝 cMessage 基类部分
 */
CombatMessage::CombatMessage(const CombatMessage &other) : omnetpp::cMessage(other) {
    copyFrom(other);  // 基类只拷贝 cMessage 部分，业务字段要自己拷
}  // 拷贝构造结束

/**
 * @brief 赋值：先防自赋值，再拷 cMessage，最后拷平台/目标等字段。
 * 赋值运算符：完整拷贝基类与业务字段
 */
CombatMessage &CombatMessage::operator=(const CombatMessage &other) {
    if (this == &other) {  // 若左值与右值是同一对象
        return *this;      // 自赋值直接返回，避免清掉自己
    }  // 非自赋值，继续拷贝
    omnetpp::cMessage::operator=(other);  // 拷贝 kind、name、timestamp 等 cMessage 成员
    copyFrom(other);                      // 拷贝平台 ID、目标、经纬度等业务字段
    return *this;                         // 返回左值引用，支持链式赋值
}  // operator= 结束

/**
 * @brief 拷贝全部业务字段（平台 ID、目标、经纬度等）。
 * 逐字段拷贝业务数据，供拷贝构造与赋值复用
 */
void CombatMessage::copyFrom(const CombatMessage &other) {
    sourcePlatform_ = other.sourcePlatform_;  // 拷贝源平台 ID（谁发出）
    destPlatform_ = other.destPlatform_;      // 拷贝目的平台 ID（发到哪座平台）
    destComponent_ = other.destComponent_;    // 拷贝对端子模块名，如 fireControl
    targetId_ = other.targetId_;              // 拷贝航迹/命令里的目标；回执里借填导弹 ID
    latitude_ = other.latitude_;              // 拷贝目标纬度
    longitude_ = other.longitude_;            // 拷贝目标经度
    distanceKm_ = other.distanceKm_;          // 拷贝相对距离
    headingDeg_ = other.headingDeg_;          // 拷贝制导航向
    text_ = other.text_;                      // 拷贝附加文本，如 ENGAGE
}  // copyFrom 结束

}  // namespace models  // 结束 models 命名空间
