#pragma once

/**
 * @file AuthService.h
 * @brief 登录、会话和权限检查。口令只在 login/addUser 的参数里出现，写审计日志时不带口令。
 *
 * 使用示例：
 *   simauth::AuthConfig cfg;
 *   cfg.enabled = true;
 *   cfg.userFile = "config/auth/users.json";
 *   simauth::AuthService::instance().configure(cfg);
 *   // 用户文件还是空的时候，可以创建第一个管理员，不需要会话
 *   service.addUser("admin", "change-me", simauth::Role::Admin);
 *   const std::string sid = service.login("admin", "change-me");
 *   service.setActiveSession(sid);
 *   if (service.allowActive(simauth::Action::StartStop)) { 启动仿真 }
 *
 * 认证关闭（默认）时 allow / allowActive 直接返回 true，现有 SimHost 不用登录。
 */

#include "simauth/Export.h"
#include "simauth/IAccountStore.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace simauth {

/** @brief 进程内认证服务。账号后端可以换成文件或以后的数据库。 */
class SIMAUTH_API AuthService {
public:
    static AuthService &instance();  ///< 进程内唯一实例

    /**
     * @brief 应用配置并加载用户文件。
     * 若还没有设置过存储，会按 cfg.userFile 创建 FileAccountStore。
     */
    void configure(const AuthConfig &config);

    /** @brief 换成别的账号后端。传入空指针则忽略。数据库占位可以放进来做接口演练。 */
    void setAccountStore(std::unique_ptr<IAccountStore> store);

    IAccountStore *accountStore();  ///< 当前后端，可能为空

    /**
     * @brief 按用户名新增。用户名已存在时失败，不会覆盖。
     * 认证已开启且库里已有用户时，要求当前会话是管理员。
     * 库是空的时允许创建第一个用户，且该用户必须是管理员。
     */
    bool addUser(const std::string &username, const std::string &password, Role role);

    /** @brief 按用户名查询。结果不含口令。认证开启且已有用户时要求管理员会话。 */
    bool findUser(const std::string &username, UserInfo *out);

    /** @brief 列出全部用户。结果不含口令。认证开启且已有用户时要求管理员会话。 */
    bool listUsers(std::vector<UserInfo> *out);

    /**
     * @brief 修改已有用户的口令、角色或启用状态。
     * 不能改登录名。不能把最后一个启用的管理员降级或停用。
     * 口令、角色或启用状态变化后，该用户已有会话作废。
     */
    bool updateUser(const std::string &login, const UserPatch &patch);

    /** @brief 删除用户。不能删除最后一个启用的管理员。该用户的会话一并作废。 */
    bool removeUser(const std::string &login);

    /**
     * @brief 校验口令并建立内存会话。
     * @return 会话 id；失败返回空串，原因在 lastError()。日志里不会出现 password。
     */
    std::string login(const std::string &login, const std::string &password);

    void logout(const std::string &sessionId);          ///< 丢掉一个会话
    void setActiveSession(const std::string &sessionId);  ///< 宿主把这次登录设成当前控制会话
    void clearActiveSession();                          ///< 清除当前会话

    bool allow(const std::string &sessionId, Action action);  ///< 指定会话是否可做该动作
    bool allowActive(Action action);                    ///< 用当前会话检查；认证关闭时为 true

    bool enabled() const;                               ///< 配置里的开关
    std::string lastError() const;                      ///< 最近一次失败原因，不含口令

private:
    AuthService();
    ~AuthService();
    AuthService(const AuthService &);
    AuthService &operator=(const AuthService &);

    class Impl;
    Impl *impl_;
};

}  // namespace simauth
