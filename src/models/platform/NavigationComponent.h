#pragma once

#include "ComponentBase.h"

namespace models {

/**
 * @brief 导航：收 CK_GUIDANCE，调用 host->setHeadingDeg。
 *
 * 飞机平时很少收到制导；导弹上由 Seeker 周期发送。
 */
class NavigationComponent : public ComponentBase {
public:
    virtual ~NavigationComponent(void) {}
protected:
    /**
     * @brief stage1 打一条就绪日志。
     * @param stage 0 无操作
     */
    virtual void initializeComponent(int stage) override;

    /**
     * @brief 仅处理 GUIDANCE；其它 kind 忽略。
     * @param msg 基类随后 delete
     */
    virtual void onCombatMessage(CombatMessage *msg) override;
};

}  // namespace models
