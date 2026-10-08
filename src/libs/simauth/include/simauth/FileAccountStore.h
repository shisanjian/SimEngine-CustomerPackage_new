#pragma once

/**
 * @file FileAccountStore.h
 * @brief 文本用户表。口令不以明文出现。
 */

#include "simauth/IAccountStore.h"

#include <map>
#include <vector>
#include <mutex>
#include <string>

namespace simauth {

/** @brief config/auth/users.json。JSON 子集，允许 // 行注释。口令不以明文出现。 */
class SIMAUTH_API FileAccountStore : public IAccountStore {
public:
    explicit FileAccountStore(const std::string &path);  ///< 只记下路径，不立刻读盘
    ~FileAccountStore() override;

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
    FileAccountStore(const FileAccountStore &);
    FileAccountStore &operator=(const FileAccountStore &);

    std::string path_;
    std::map<std::string, UserRecord> users_;
    std::vector<std::string> comments_;  ///< 以 # 开头的说明和空行，保存时原样写回
    mutable std::mutex mu_;
    std::string lastError_;
};

}  // namespace simauth
