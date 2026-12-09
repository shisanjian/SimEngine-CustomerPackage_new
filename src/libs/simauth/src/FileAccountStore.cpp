/**
 * @file FileAccountStore.cpp
 * @brief users.json，以及不连接数据库的占位实现。
 *
 * 格式与 logger.json 相同：JSON 子集，允许 // 行注释。
 * password 字段由程序写成带盐的慢哈希。旧文件里的口令原文在登录成功后改写。
 */

#include "simauth/FileAccountStore.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace simauth {
namespace {

/** 文件里还没有 // 说明时，保存补上这几行，避免写成没人看得懂的纯数据。 */
const char *kDefaultComments[] = {
    "// 用户账号。字段名和取值用英文，说明写在注释里。",
    "// 请改软件目录下 config\\auth\\users.json 这一份。",
    "// 每个账号写 username、password、role。password 是带盐哈希，不要手写口令原文。",
    "// role 填 admin、operator 或 analyst。enabled 填 true 或 false，可以不写，不写就是 true。",
    "// 认证默认关闭，不登录也能启动仿真。",
};

/** 建出文件所在的每一级目录。已存在不算失败。 */
bool mkdirParent(const std::string &filePath) {
    std::string cur;
    for (std::size_t i = 0; i < filePath.size(); ++i) {
        const char c = filePath[i];
        cur.push_back(c == '\\' ? '/' : c);          // 统一成 '/' 再找分隔符
        if (cur.back() != '/') {
            continue;
        }
        if (cur.size() <= 1) {                       // 跳过根 "/"
            continue;
        }
        std::string dir = cur.substr(0, cur.size() - 1);
#if defined(_WIN32)
        if (dir.size() == 2 && dir[1] == ':') {      // 跳过 "C:" 这种盘符
            continue;
        }
        _mkdir(dir.c_str());                         // 已存在时失败也没关系
#else
        mkdir(dir.c_str(), 0755);
#endif
    }
    return true;
}

/** 写入 JSON 字符串，引号和反斜杠要转义。 */
std::string jsonString(const std::string &text) {
    std::string out = "\"";
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
    return out;
}

/** @brief 只解析 users.json 用到的对象、数组、字符串、布尔和整数。 */
struct UsersParser {
    std::string text;
    std::size_t i;
    std::string *error;
    std::vector<std::string> *comments;

    UsersParser(const std::string &src, std::string *err, std::vector<std::string> *notes)
        : text(src), i(0), error(err), comments(notes) {}

    bool fail(const std::string &message) {
        if (error) {
            *error = message;
        }
        return false;
    }

    void skipWs() {
        while (i < text.size()) {
            const char c = text[i];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++i;
                continue;
            }
            if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
                std::string comment = "//";
                i += 2;
                while (i < text.size() && text[i] != '\n') {
                    if (text[i] != '\r') {
                        comment.push_back(text[i]);
                    }
                    ++i;
                }
                if (comments) {
                    comments->push_back(comment);  // 保存时再写回，避免改账号冲掉说明
                }
                continue;
            }
            break;
        }
    }

    bool consume(char ch) {
        skipWs();
        if (i < text.size() && text[i] == ch) {
            ++i;
            return true;
        }
        return false;
    }

    bool expect(char ch, const char *what) {
        if (!consume(ch)) {
            return fail(std::string("users.json: 需要 ") + what);
        }
        return true;
    }

    bool parseString(std::string *out) {
        skipWs();
        if (i >= text.size() || text[i] != '"') {
            return fail("users.json: 需要字符串");
        }
        ++i;
        out->clear();
        while (i < text.size()) {
            const char c = text[i++];
            if (c == '"') {
                return true;
            }
            if (c == '\\' && i < text.size()) {
                const char e = text[i++];
                if (e == '"' || e == '\\' || e == '/') {
                    out->push_back(e);
                } else if (e == 'n') {
                    out->push_back('\n');
                } else if (e == 't') {
                    out->push_back('\t');
                } else if (e == 'r') {
                    out->push_back('\r');
                } else {
                    out->push_back(e);
                }
                continue;
            }
            out->push_back(c);
        }
        return fail("users.json: 字符串没有结束引号");
    }

    bool parseBool(bool *out) {
        skipWs();
        if (text.compare(i, 4, "true") == 0) {
            i += 4;
            *out = true;
            return true;
        }
        if (text.compare(i, 5, "false") == 0) {
            i += 5;
            *out = false;
            return true;
        }
        return fail("users.json: enabled 需要 true 或 false");
    }

    bool parseUser(std::map<std::string, UserRecord> *users) {
        if (!expect('{', "{")) {
            return false;
        }
        UserRecord user;
        bool seenName = false;
        bool seenPassword = false;
        bool seenRole = false;
        if (!consume('}')) {
            while (true) {
                std::string key;
                if (!parseString(&key)) {
                    return false;
                }
                if (!expect(':', ":")) {
                    return false;
                }
                if (key == "username") {
                    if (seenName) {
                        return fail("users.json: username 重复");
                    }
                    seenName = true;
                    if (!parseString(&user.login)) {
                        return false;
                    }
                } else if (key == "password") {
                    if (seenPassword) {
                        return fail("users.json: password 重复");
                    }
                    seenPassword = true;
                    if (!parseString(&user.password)) {
                        return false;
                    }
                } else if (key == "role") {
                    if (seenRole) {
                        return fail("users.json: role 重复");
                    }
                    seenRole = true;
                    std::string roleText;
                    if (!parseString(&roleText) || !roleFromName(roleText, &user.role)) {
                        return fail("users.json: role 请填 admin、operator、analyst 之一");
                    }
                } else if (key == "enabled") {
                    if (!parseBool(&user.enabled)) {
                        return false;
                    }
                } else {
                    return fail("users.json: 不认识的字段 " + key);
                }
                skipWs();
                if (consume(',')) {
                    continue;
                }
                break;
            }
            if (!expect('}', "}")) {
                return false;
            }
        }
        if (!seenName || user.login.empty() || user.login.find('\n') != std::string::npos ||
            user.login.find('\r') != std::string::npos) {
            return fail("users.json: username 不能为空或含换行");
        }
        if (!seenPassword || user.password.empty()) {
            return fail("users.json: password 不能为空");
        }
        if (!seenRole) {
            return fail("users.json: 缺少 role");
        }
        if (users->find(user.login) != users->end()) {
            return fail("users.json: 登录名重复 " + user.login);
        }
        (*users)[user.login] = user;
        return true;
    }

    bool parse(std::map<std::string, UserRecord> *users) {
        if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) == 0xBB &&
            static_cast<unsigned char>(text[2]) == 0xBF) {
            i = 3;  // 去掉 UTF-8 BOM
        }
        skipWs();
        if (i >= text.size()) {  // 只有注释或空白：当成还没有账号
            return true;
        }
        if (!expect('{', "{")) {
            return false;
        }
        bool seenUsers = false;
        if (!consume('}')) {
            while (true) {
                std::string key;
                if (!parseString(&key)) {
                    return false;
                }
                if (!expect(':', ":")) {
                    return false;
                }
                if (key == "users") {
                    if (seenUsers) {
                        return fail("users.json: users 重复");
                    }
                    seenUsers = true;
                    if (!expect('[', "[")) {
                        return false;
                    }
                    if (!consume(']')) {
                        while (true) {
                            if (!parseUser(users)) {
                                return false;
                            }
                            if (consume(',')) {
                                continue;
                            }
                            break;
                        }
                        if (!expect(']', "]")) {
                            return false;
                        }
                    }
                } else {
                    return fail("users.json: 不认识的字段 " + key);
                }
                if (consume(',')) {
                    continue;
                }
                break;
            }
            if (!expect('}', "}")) {
                return false;
            }
        }
        if (!seenUsers) {
            return fail("users.json: 缺少 users");
        }
        skipWs();
        if (i < text.size()) {
            return fail("users.json: 文件末尾还有多余内容");
        }
        return true;
    }
};

}  // namespace

FileAccountStore::FileAccountStore(const std::string &path) : path_(path) {}

FileAccountStore::~FileAccountStore() {}

bool FileAccountStore::load() {
    std::lock_guard<std::mutex> lock(mu_);
    users_.clear();
    comments_.clear();
    lastError_.clear();
    std::ifstream in(path_.c_str(), std::ios::binary);
    if (!in) {                                       // 第一次使用：还没有文件
        return true;
    }
    std::ostringstream raw;
    raw << in.rdbuf();
    UsersParser parser(raw.str(), &lastError_, &comments_);
    if (!parser.parse(&users_)) {
        users_.clear();
        comments_.clear();
        return false;
    }
    return true;
}

bool FileAccountStore::save() {
    std::lock_guard<std::mutex> lock(mu_);
    lastError_.clear();
    mkdirParent(path_);
    const std::string tmp = path_ + ".tmp";          // 先写临时文件，避免写到一半把原文件截断
    {
        std::ofstream out(tmp.c_str(), std::ios::binary | std::ios::trunc);
        if (!out) {
            lastError_ = "写不了用户文件";
            return false;
        }
        if (comments_.empty()) {
            const std::size_t n = sizeof(kDefaultComments) / sizeof(kDefaultComments[0]);
            for (std::size_t i = 0; i < n; ++i) {
                out << kDefaultComments[i] << "\n";
            }
        } else {
            for (std::size_t i = 0; i < comments_.size(); ++i) {
                out << comments_[i] << "\n";         // 说明写回，避免一改账号就把注释冲掉
            }
        }
        out << "{\n  \"users\": [\n";
        bool first = true;
        for (std::map<std::string, UserRecord>::const_iterator it = users_.begin();
             it != users_.end(); ++it) {
            const UserRecord &user = it->second;
            if (!first) {
                out << ",\n";
            }
            first = false;
            out << "    {\n";
            out << "      \"username\": " << jsonString(user.login) << ",\n";
            out << "      \"password\": " << jsonString(user.password) << ",\n";
            out << "      \"role\": " << jsonString(roleName(user.role)) << ",\n";
            out << "      \"enabled\": " << (user.enabled ? "true" : "false") << "\n";
            out << "    }";
        }
        if (!users_.empty()) {
            out << "\n";
        }
        out << "  ]\n}\n";
        if (!out.good()) {
            lastError_ = "用户文件写入中断";
            return false;
        }
    }
    if (std::rename(tmp.c_str(), path_.c_str()) != 0) {
        std::remove(path_.c_str());                  // Windows 上目标已存在时 rename 会失败
        if (std::rename(tmp.c_str(), path_.c_str()) != 0) {
            lastError_ = "用户文件改名失败";
            return false;
        }
    }
    return true;
}

bool FileAccountStore::find(const std::string &login, UserRecord *out) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!out) {
        return false;
    }
    std::map<std::string, UserRecord>::const_iterator it = users_.find(login);
    if (it == users_.end()) {
        return false;
    }
    *out = it->second;
    return true;
}

bool FileAccountStore::list(std::vector<UserRecord> *out) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!out) {
        return false;
    }
    out->clear();
    for (std::map<std::string, UserRecord>::const_iterator it = users_.begin(); it != users_.end();
         ++it) {
        out->push_back(it->second);
    }
    return true;
}

bool FileAccountStore::upsert(const UserRecord &user) {
    std::lock_guard<std::mutex> lock(mu_);
    if (user.login.empty() || user.login.find('\n') != std::string::npos ||
        user.login.find('\r') != std::string::npos) {
        lastError_ = "登录名不能为空或含换行";
        return false;
    }
    users_[user.login] = user;
    lastError_.clear();
    return true;
}

bool FileAccountStore::remove(const std::string &login) {
    std::lock_guard<std::mutex> lock(mu_);
    std::map<std::string, UserRecord>::iterator it = users_.find(login);
    if (it == users_.end()) {
        lastError_ = "没有这个用户";
        return false;
    }
    users_.erase(it);
    lastError_.clear();
    return true;
}

int FileAccountStore::userCount() const {
    std::lock_guard<std::mutex> lock(mu_);
    return static_cast<int>(users_.size());
}

bool FileAccountStore::isConnected() const {
    return true;
}

std::string FileAccountStore::lastError() const {
    std::lock_guard<std::mutex> lock(mu_);
    return lastError_;
}

DatabaseAccountStore::DatabaseAccountStore() {
    lastError_ = "数据库未连接";
}

DatabaseAccountStore::~DatabaseAccountStore() {}

bool DatabaseAccountStore::load() {
    lastError_ = "数据库未连接";
    return false;
}

bool DatabaseAccountStore::save() {
    lastError_ = "数据库未连接";
    return false;
}

bool DatabaseAccountStore::find(const std::string &login, UserRecord *out) const {
    (void)login;
    (void)out;
    return false;
}

bool DatabaseAccountStore::list(std::vector<UserRecord> *out) const {
    (void)out;
    return false;
}

bool DatabaseAccountStore::upsert(const UserRecord &user) {
    (void)user;
    lastError_ = "数据库未连接";
    return false;
}

bool DatabaseAccountStore::remove(const std::string &login) {
    (void)login;
    lastError_ = "数据库未连接";
    return false;
}

int DatabaseAccountStore::userCount() const {
    return 0;
}

bool DatabaseAccountStore::isConnected() const {
    return false;
}

std::string DatabaseAccountStore::lastError() const {
    return lastError_;
}

}  // namespace simauth
