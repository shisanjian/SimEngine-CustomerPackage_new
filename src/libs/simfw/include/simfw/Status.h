#pragma once

/**
 * @file Status.h
 * @brief 统一返回状态码
 *
 * 为什么不用 bool？
 * - true/false 只能表示成功/失败，不知道“为什么失败”
 * - Status 枚举可以区分：参数错、找不到、版本不匹配、循环依赖……
 *
 * Result = 状态码 + 一段给人看的说明文字。
 */

#include <string>

namespace simfw {

/** @brief 统一状态码（接口同步返回时使用）。 */
enum class Status {
    Ok = 0,                 ///< 成功
    Failed = 1,             ///< 一般性失败
    InvalidArgument = 2,    ///< 参数不合法（空指针、空字符串等）
    NotFound = 3,           ///< 找不到对象（插件/主题/订阅）
    AlreadyExists = 4,      ///< 已经存在（重复注册）
    VersionMismatch = 5,    ///< 版本/ABI/类型不匹配
    DependencyMissing = 6,  ///< 缺少依赖插件
    CyclicDependency = 7,   ///< 插件互相依赖形成环
    BadState = 8,           ///< 当前状态不允许该操作
    Timeout = 9,            ///< 超时
    Unsupported = 10,       ///< 功能不支持
    Busy = 11,              ///< 正忙（例如正在录制）
    IntegrityError = 12,    ///< 文件/数据损坏
    Aborted = 13,           ///< 操作被中止
    PermissionDenied = 14   ///< 认证已开启但当前会话无权执行
};

/** @brief 把枚举转成可读字符串，方便打日志。 */
inline const char *statusToString(Status s) {
    switch (s) {
    case Status::Ok: return "Ok";
    case Status::Failed: return "Failed";
    case Status::InvalidArgument: return "InvalidArgument";
    case Status::NotFound: return "NotFound";
    case Status::AlreadyExists: return "AlreadyExists";
    case Status::VersionMismatch: return "VersionMismatch";
    case Status::DependencyMissing: return "DependencyMissing";
    case Status::CyclicDependency: return "CyclicDependency";
    case Status::BadState: return "BadState";
    case Status::Timeout: return "Timeout";
    case Status::Unsupported: return "Unsupported";
    case Status::Busy: return "Busy";
    case Status::IntegrityError: return "IntegrityError";
    case Status::Aborted: return "Aborted";
    case Status::PermissionDenied: return "PermissionDenied";
    default:
        break;
    }
    return "Unknown";
}

/**
 * @brief 带说明的操作结果。
 *
 * 用法示例：
 *   Result r = doSomething();
 *   if (!r.ok()) {
 *       std::cout << r.message << std::endl;
 *   }
 */
struct Result {
    Status status;       ///< 状态码
    std::string message; ///< 失败原因（成功时通常为空）

    /** @brief 默认构造成功结果。 */
    Result(void) : status(Status::Ok) {}
    /** @brief 按状态码与说明文字构造结果。 */
    explicit Result(Status s, std::string msg = std::string())
        : status(s), message(std::move(msg)) {}

    /** @brief 是否成功。 */
    bool ok(void) const { return status == Status::Ok; }

    /** @brief 快捷构造：成功。 */
    static Result success(void) { return Result(Status::Ok); }

    /** @brief 快捷构造：失败。 */
    static Result error(Status s, std::string msg) { return Result(s, std::move(msg)); }
};

}  // namespace simfw
