#pragma once

/**
 * @file PlatformRegistry.h
 * @brief 运行时平台名册：platformId → PlatformCore*。
 *
 * 雷达/通信/火控/导引头都查这张表，而不是遍历网络子模块。
 * 仅仿真线程访问。restart 换网时 add() 发现 system module 变了会清空。
 */

#include <map>
#include <string>
#include <vector>

namespace omnetpp {
class cModule;
}

namespace models {

class PlatformCore;

class PlatformRegistry {
public:
    /** @brief 进程内单例。 */
    static PlatformRegistry &instance(void);

    /**
     * @brief 按 platformId 登记。空 ID 忽略。同 ID 后登记覆盖前者。
     * @param platform 通常是刚 initialize 的 core
     */
    void add(PlatformCore *platform);

    /**
     * @brief 按指针注销（析构/finish 都可调，可重复）。
     * @param platform 要移除的 core
     */
    void remove(PlatformCore *platform);

    /**
     * @brief 按业务 ID 查找。
     * @param platformId 如 RED-STK
     * @return 找不到返回 nullptr
     */
    PlatformCore *find(const std::string &platformId) const;

    /** @brief 当前表中全部平台（含导弹）。 */
    std::vector<PlatformCore *> all(void) const;

    /**
     * @brief 指挥链下属：commandSuperior() == commanderId 的平台。
     * @param commanderId 上级 platformId
     */
    std::vector<PlatformCore *> subordinatesOf(const std::string &commanderId) const;

    /** @brief 清空表（一般靠 add 时自动换网清理）。 */
    void clear(void);

private:
    PlatformRegistry() = default;
    /** @brief 若当前 system module 与绑定的不一致，清空并重置导弹序号。 */
    void ensureBoundToCurrentNetwork(void);

    omnetpp::cModule *boundNetwork_ = nullptr;           ///< 绑定的网络根
    std::map<std::string, PlatformCore *> byId_;         ///< ID → core
};

}  // namespace models
