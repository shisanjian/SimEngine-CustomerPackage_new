#pragma once

/**
 * @file CombatTypes.h
 * @brief 作战体系公共类型：对应 AFSIM 中平台阵营、组件角色、报文种类。
 *
 * 本文件只放枚举与常量，不依赖 OMNeT++，可被消息、平台、组件共同包含。
 */

#include <string>

namespace models {

/** @brief 平台阵营，用于敌我识别与指挥链归属。 */
enum class ForceSide {
    Red,   ///< 红方
    Blue,  ///< 蓝方
    Neutral
};

/** @brief 平台类别：飞机 / 导弹等，对应 AFSIM 的 platform type。 */
enum class PlatformKind {
    Aircraft,  ///< 有人/无人作战飞机
    Missile,   ///< 仿真过程中动态生成的导弹
    Unknown
};

/** @brief 组件类别：对应 AFSIM 的 sensor / comm / weapon / processor。 */
enum class ComponentKind {
    Core,        ///< 平台本体（运动学与实体管理，不是挂载件）
    Navigation,  ///< 导航
    Comm,        ///< 通信
    Radar,       ///< 雷达传感器
    FireControl, ///< 火控 / 武器管理
    Command,     ///< 指挥控制（C2）
    Seeker       ///< 导弹导引头
};

/**
 * @brief 组件间 / 平台间作战报文种类。
 *        填入 CombatMessage::setKind()，与普通定时 cMessage（kind=0）区分。
 */
enum CombatKind {
    CK_TRACK_REPORT = 1,  ///< 雷达航迹报告（传感器 → 火控 / 上级 C2）
    CK_ENGAGE_ORDER = 2,  ///< 交战命令（指挥官 → 下属火控）
    CK_LAUNCH_ACK = 3,    ///< 发射确认（火控 → 本平台其它组件）
    CK_GUIDANCE = 4,      ///< 制导指令（导引头 → 导航）
    CK_STATUS = 5         ///< 状态/心跳（预留）
};

/** @brief 将阵营字符串（NED 参数 side）解析为枚举。 */
inline ForceSide parseForceSide(const std::string &s) {
    if ((s == "blue") || (s == "Blue") || (s == "BLUE")) {
        return ForceSide::Blue;
    }
    if ((s == "neutral") || (s == "Neutral")) {
        return ForceSide::Neutral;
    }
    return ForceSide::Red;
}

/** @brief 将平台类别字符串解析为枚举。 */
inline PlatformKind parsePlatformKind(const std::string &s) {
    if ((s == "missile") || (s == "Missile")) {
        return PlatformKind::Missile;
    }
    if ((s == "aircraft") || (s == "Aircraft")) {
        return PlatformKind::Aircraft;
    }
    return PlatformKind::Unknown;
}

/** @brief 阵营转日志用短名。 */
inline const char *forceSideName(ForceSide side) {
    switch (side) {
        case ForceSide::Blue: return "蓝";
        case ForceSide::Neutral: return "中立";
        default: return "红";
    }
}

}  // namespace models
