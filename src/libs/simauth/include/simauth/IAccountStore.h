#pragma once

/**
 * @file IAccountStore.h
 * @brief 账号存储接口。本版用本地文件，达梦实现留着但不连接。
 *
 * 登录流程只调用本接口，不拼 SQL。以后换成数据库时替换实现即可。
 */

#include "simauth/AuthTypes.h"
#include "simauth/Export.h"

#include <vector>

namespace simauth {

/** @brief 用户目录。find / upsert 的用户记录里没有口令明文。 */
class SIMAUTH_API IAccountStore {
public:
    virtual ~IAccountStore() {}

    virtual bool load() = 0;                                  ///< 从后端读入全部用户
    virtual bool save() = 0;                                  ///< 把内存中的用户写回后端
    virtual bool find(const std::string &login, UserRecord *out) const = 0;  ///< 按登录名查找
    virtual bool list(std::vector<UserRecord> *out) const = 0;  ///< 列出全部用户，含密码
    virtual bool upsert(const UserRecord &user) = 0;          ///< 新增或覆盖一条用户
    virtual bool remove(const std::string &login) = 0;        ///< 按登录名删除
    virtual int userCount() const = 0;                        ///< 当前用户数，用于判断是不是第一个管理员
    virtual bool isConnected() const = 0;                     ///< 文件实现恒 true；数据库占位恒 false
    virtual std::string lastError() const = 0;                ///< 最近一次失败原因
};

/**
 * @brief 数据库账号库占位。所有读写失败，避免误以为已经连上达梦。
 */
class SIMAUTH_API DatabaseAccountStore : public IAccountStore {
public:
    DatabaseAccountStore();
    ~DatabaseAccountStore() override;

    bool load() override;
    bool save() override;
    bool find(const std::string &login, UserRecord *out) const override;
    bool list(std::vector<UserRecord> *out) const override;
    bool upsert(const UserRecord &user) override;
    bool remove(const std::string &login) override;
    int userCount() const override;
    bool isConnected() const override;
    std::string lastError() const override;

private:
    std::string lastError_;  ///< 固定说明数据库未连接
};

}  // namespace simauth
