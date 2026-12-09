#pragma once

/**
 * @file AuthTypes.h
 * @brief 登录认证用的角色、动作、用户记录和配置。
 *
 * 角色：
 *   操作员  启停仿真、开始录制
 *   分析员  回放、查日志、看统计
 *   管理员  上面全部，外加装插件和管用户
 */

#include <cstdint>
#include <string>

namespace simauth {

/** @brief 账号角色。文件里写成 operator / analyst / admin。 */
enum class Role {
    Operator = 0,  ///< 启停与录制
    Analyst = 1,   ///< 回放和查询
    Admin = 2      ///< 全部权限，含插件和用户
};

/** @brief 需要先通过会话检查的动作。认证关闭时这些检查直接通过。 */
enum class Action {
    StartStop = 0,     ///< 启动、暂停、恢复、停止仿真
    LoadPlugin = 1,    ///< 装载插件
    Record = 2,        ///< 开始录制
    ReplayQuery = 3,   ///< 回放、查日志、读统计
    ManageUsers = 4    ///< 增加或修改账号
};

/** @brief 落盘的用户。password 是带盐的慢哈希；读到旧文件时才暂时仍是口令原文。 */
struct UserRecord {
    std::string login;          ///< 用户名，不能为空，不能含换行，不能重复
    std::string password;       ///< pbkdf2-sha256$迭代$盐$哈希，或尚未迁移的旧原文
    Role role = Role::Operator; ///< 角色，决定能做哪些操作
    bool enabled = true;        ///< false 时拒绝登录
};

/** @brief 查询结果。不含口令。 */
struct UserInfo {
    std::string login;          ///< 用户名
    Role role = Role::Operator; ///< 角色
    bool enabled = true;        ///< 是否允许登录
};

/**
 * @brief 修改用户时只改标成 true 的字段。用户名不能改。
 */
struct UserPatch {
    bool setPassword = false;          ///< true 时换成 password
    std::string password;              ///< 新口令，仅 setPassword 时使用
    bool setRole = false;              ///< true 时改角色
    Role role = Role::Operator;        ///< 新角色
    bool setEnabled = false;           ///< true 时改启用状态
    bool enabled = true;               ///< 新的启用状态
};

/** @brief 认证配置。enabled 默认 false，现有演示不用登录也能启动。 */
struct AuthConfig {
    bool enabled = false;                              ///< true 后控制动作才检查会话
    std::string userFile = "config/auth/users.json";   ///< 本地用户文件
    int64_t sessionTtlMs = 8 * 3600 * 1000;            ///< 会话有效期，毫秒
};

/** @brief 角色的文件用短名。未知值当操作员，避免把空串写成管理员。 */
inline const char *roleName(Role role) {
    switch (role) {
    case Role::Admin:
        return "admin";
    case Role::Analyst:
        return "analyst";
    case Role::Operator:
    default:
        return "operator";
    }
}

/** @brief 从文件短名解析角色。认不出时返回 false，调用方不要默默提权。 */
inline bool roleFromName(const std::string &name, Role *out) {
    if (!out) {
        return false;
    }
    if (name == "admin") {
        *out = Role::Admin;
        return true;
    }
    if (name == "analyst") {
        *out = Role::Analyst;
        return true;
    }
    if (name == "operator") {
        *out = Role::Operator;
        return true;
    }
    return false;
}

/**
 * @brief 角色是否允许该动作。
 * 操作员不能装插件、不能管用户。分析员不能启停、不能录制。管理员都可以。
 */
inline bool roleAllows(Role role, Action action) {
    if (role == Role::Admin) {
        return true;
    }
    if (role == Role::Operator) {
        return action == Action::StartStop || action == Action::Record ||
               action == Action::ReplayQuery;
    }
    if (role == Role::Analyst) {
        return action == Action::ReplayQuery;
    }
    return false;
}

}  // namespace simauth
