#pragma once

/**
 * @file TestFs.h
 * @brief 验收测试用的临时目录、读写文件和列目录。
 *
 * 不使用 std::filesystem。Windows 的 MinGW 和银河麒麟的 GCC 因此走同一套系统调用。
 * 函数都写在头文件里，是因为每个测试程序只包含它，不单独再编一个库。
 */

#include <cerrno>     // Linux 上 mkdir 失败时看是不是“已经存在”
#include <cstdint>    // 固定宽度整数。本头文件的接口目前主要用 long 和 size_t
#include <fstream>    // 读写文件
#include <sstream>    // 拼临时目录名字
#include <string>
#include <vector>     // 目录里的名字列表

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN  // 少包含一些 Windows 头
#endif
#include <windows.h>  // 进程号、临时目录、列目录
#include <direct.h>   // _mkdir
#else
#include <dirent.h>     // opendir / readdir
#include <sys/stat.h>   // mkdir 的权限参数
#include <sys/types.h>
#include <unistd.h>     // getpid、getenv
#endif

namespace acctest {

/**
 * @brief 当前进程号。
 * @return 用来把临时目录和别的测试进程隔开。
 */
inline long currentPid(void) {
#if defined(_WIN32)
    return static_cast<long>(GetCurrentProcessId());
#else
    return static_cast<long>(::getpid());
#endif
}

/**
 * @brief 建一层目录。目录已经存在也当成功。
 * @param path 要创建的那一层，父目录必须已经在。
 * @return 创建成功或本来就存在时返回 true。
 */
inline bool makeDir(const std::string &path) {
    if (path.empty()) {                                      // 空路径无法创建
        return false;
    }
#if defined(_WIN32)
    if ((_mkdir(path.c_str()) == 0) || (GetLastError() == ERROR_ALREADY_EXISTS)) {
        return true;                                         // 新建成功，或者上次已经建过
    }
    return false;
#else
    if ((::mkdir(path.c_str(), 0755) == 0) || (errno == EEXIST)) {  /* octal */
        return true;                                         // 0755 是所有者可读写执行，其他人可读执行
    }
    return false;
#endif
}

/**
 * @brief 按路径逐段创建目录。path 里可以混用 / 和 \\。
 * @param path 可以是多级目录，例如 C:/tmp/a/b。
 * @return 每一段都成功时返回 true。
 */
inline bool makeDirs(const std::string &path) {
    std::string cur;                                         // 已经走过的前缀
    for (std::size_t i = 0; i < path.size(); ++i) {
        const char ch = path[i];
        cur.push_back(ch == '\\' ? '/' : ch);                // 反斜杠统一成斜杠再保存
        if ((ch == '/') || (ch == '\\')) {
            if ((cur.size() <= 1) || ((cur.size() == 3) && (cur[1] == ':'))) {
                continue;                                    // 跳过根 "/" 和 "C:/"，这两段不能单独 mkdir
            }
            if (!(makeDir(cur))) {
                return false;                                // 中间某一层失败就停
            }
        }
    }
    if ((!(cur.empty())) && (cur[cur.size() - 1] != '/')) {
        return makeDir(cur);                                 // 路径末尾没有斜杠时，最后一段也要建
    }
    return true;
}

/**
 * @brief 系统临时目录。
 * @return 末尾不带斜杠。Windows 问系统；Linux 先看 TMPDIR，没有就用 /tmp。
 */
inline std::string tempRoot(void) {
#if defined(_WIN32)
    char buf[MAX_PATH] = {0};
    const DWORD n = GetTempPathA(MAX_PATH, buf);             // 写入 buf，返回字符数
    if ((n == 0) || (n >= MAX_PATH)) {
        return ".";                                          // 问不到时退回当前目录
    }
    std::string path(buf, n);
    while ((!(path.empty())) && ((path[path.size() - 1] == '\\') || (path[path.size() - 1] == '/'))) {
        path.erase(path.size() - 1);                         // 去掉结尾的斜杠，调用者自己再拼
    }
    return path;
#else
    const char *env = ::getenv("TMPDIR");
    if ((env) && (env[0] != '\0')) {
        return env;
    }
    return "/tmp";
#endif
}

/**
 * @brief 新建一个空的临时目录。
 * @param tag 短英文标记，例如 "auth"。不要用中文，避免两种系统的路径编码不一致。
 * @return 新建目录的路径。名字里带进程号和递增序号，避免互相覆盖。
 */
inline std::string makeTempDir(const char *tag) {
    static int seq = 0;                                      // 本进程里第几个临时目录
    std::ostringstream oss;
    ++seq;
    oss << tempRoot() << "/sim_acc_" << (tag ? tag : "x") << "_" << currentPid() << "_" << seq;
    const std::string path = oss.str();
    makeDirs(path);                                          // 目录本身是一层，父级临时根应已存在
    return path;
}

/**
 * @brief 按字节拷贝文件。
 * @param from 源文件。
 * @param to 目标文件。父目录须已存在。
 * @return 两边都打开并且写完时返回 true。
 *
 * 插件夹具复制到临时目录时用它，这样每次只装需要的那几个库。
 */
inline bool copyFile(const std::string &from, const std::string &to) {
    std::ifstream in(from.c_str(), std::ios::binary);        // 按字节读，不改换行
    std::ofstream out(to.c_str(), (std::ios::binary) | (std::ios::trunc));  // 覆盖已有目标
    if ((!(in)) || (!(out))) {
        return false;
    }
    out << in.rdbuf();                                       // 整段拷过去
    return static_cast<bool>(out);                           // 写出失败时流会变成失败状态
}

/**
 * @brief 把整个文件读成字符串。
 * @param path 文件路径。
 * @return 文件内容。打不开时返回空串，调用者再根据需要判断文件是否存在。
 */
inline std::string readFile(const std::string &path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    if (!(in)) {
        return std::string();
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

/**
 * @brief 写出一个文本或二进制文件。
 * @param path 目标路径。父目录须已存在。
 * @param text 要写的全部内容。
 * @return 文件打开并写完时返回 true。
 */
inline bool writeFile(const std::string &path, const std::string &text) {
    std::ofstream out(path.c_str(), (std::ios::binary) | (std::ios::trunc));
    if (!(out)) {
        return false;
    }
    out << text;
    return static_cast<bool>(out);
}

/**
 * @brief 列出目录下的名字，不含 . 和 ..。
 * @param dir 目录路径。
 * @return 只有这一层的名字，不进入子目录。目录打不开时返回空列表。
 */
inline std::vector<std::string> listNames(const std::string &dir) {
    std::vector<std::string> names;
#if defined(_WIN32)
    const std::string pattern = dir + "\\*";                 // FindFirstFile 需要通配符
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return names;
    }
    do {
        const std::string name = fd.cFileName;
        if ((name != ".") && (name != "..")) {
            names.push_back(name);                          // 只要名字，不要 "." 和 ".."
        }
    } while (FindNextFileA(h, &fd));
    (void)FindClose(h);                                           // 用完搜索句柄必须关
#else
    DIR *d = ::opendir(dir.c_str());
    if (!(d)) {
        return names;
    }
    while (1) {
        dirent *ent = ::readdir(d);
        if (ent == nullptr) {
            break;
        }
        const std::string name = ent->d_name;
        if ((name != ".") && (name != "..")) {
            names.push_back(name);
        }
    }
    ::closedir(d);
#endif
    return names;
}

/**
 * @brief 判断名字是不是日志日期目录。
 * @param name 目录名，不是完整路径。
 * @return 形如 2019-01-01 时返回 true。长度、横线位置或出现非数字都返回 false。
 */
inline bool isDateName(const std::string &name) {
    if ((name.size() != 10) || (name[4] != '-') || (name[7] != '-')) {
        return false;                                       // 必须是四位年、横线、两位月、横线、两位日
    }
    for (std::size_t i = 0; i < name.size(); ++i) {
        if ((i == 4) || (i == 7)) {
            continue;                                       // 两个横线已经检查过
        }
        if ((name[i] < '0') || (name[i] > '9')) {
            return false;                                   // 其余位置必须是数字
        }
    }
    return true;
}

/**
 * @brief 动态库文件后缀。
 * @return Windows 返回 ".dll"，其它系统返回 ".so"。
 */
inline const char *librarySuffix(void) {
#if defined(_WIN32)
    return ".dll";
#else
    return ".so";
#endif
}

}  // namespace acctest
