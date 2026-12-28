#pragma once

/**
 * @file FactPublish.h
 * @brief 模型把仿真事实发到宿主总线上。模型不写记录文件。
 *
 * 事实类型就是 Facts.h 里的 ManeuverFact / DetectionFact / LaunchFact / HitFact。
 * 它们同时是发布/订阅的结构体，也是记录和查询用的结构体，不再另做一套字段。
 *
 * 模型侧：
 *   simrecord::ManeuverFact fact;
 *   fact.simTimeSec = simTime().dbl();
 *   fact.platformId = platformId_;
 *   simrecord::publishFact(fact);   // 主题 simrecord/maneuver
 *
 * 外部记录插件在 onInit 里 subscribe 这四种事实，过滤后再调用 Recorder::note*。
 * 总线还没绑上时 publishFact 直接返回，不写文件。
 */

#include "simrecord/Export.h"
#include "simrecord/Facts.h"

#include "simfw/EventBus.h"

namespace simrecord {

/** @brief 记下模型要发布事实的那条总线。空指针表示卸掉。不拥有总线。 */
SIMRECORD_API void bindFactBus(simfw::EventBus *bus);

/** @brief 当前事实总线。没有绑定时返回空。 */
SIMRECORD_API simfw::EventBus *factBus(void);

/**
 * @brief 按 T::topic() 异步发布一条仿真事实。
 * 仿真线程可以调用。没有总线时什么都不做。
 */
template <typename T>
inline void publishFact(const T &fact) {
    simfw::EventBus *bus = factBus();
    if (!(bus)) {
        return;
    }
    bus->publish(fact);
}

}  // namespace simrecord
