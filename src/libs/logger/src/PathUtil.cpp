/**
 * @file PathUtil.cpp
 * @brief C++14 可移植路径工具（不依赖 std::filesystem，兼容 gcc 7.1 / 银河麒麟）。
 *
 * Windows 用 _mkdir / FindFirstFile / FILETIME；POSIX 与 MinGW 用 mkdir / opendir / clock_gettime。
 * 路径在内存中统一成 '/'，避免混用反斜杠导致日期目录判断失败。
 */

#include "PathUtil.h"  // 本编译单元的声明

#include <cerrno>   // EEXIST：目录已存在时 mkdir 仍算成功
#include <cstdio>   // std::rename
#include <cstdlib>  // std::atoi 解析年月日
#include <cstring>  // std::memset 清零 tm
#include <ctime>    // std::tm / mktime / difftime / strftime

#if defined(_WIN32)                 // Windows API 与 CRT 目录函数
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN         // 减少 windows.h 拉入的无关头，加快编译
#endif
#ifndef NOMINMAX
#define NOMINMAX                    // 避免 Windows 的 min/max 宏污染 std::min/max
#endif
#include <direct.h>                 // _mkdir
#include <io.h>                     // 部分 MinGW 路径辅助
#include <sys/stat.h>               // struct stat / stat()
#include <windows.h>                // FILETIME、FindFirstFile、GetSystemTimeAsFileTime
#else                               // Linux / 麒麟
#include <dirent.h>                 // opendir / readdir
#include <sys/stat.h>               // mkdir / stat
#include <sys/types.h>              // mkdir 的 mode_t
#include <unistd.h>                 // POSIX 文件接口
#endif

#if defined(_WIN32) && defined(__MINGW32__)
#include <dirent.h>                 // MinGW 同时提供 POSIX dirent，listSubdirectories 走 opendir 分支
#endif

namespace simlogger {
namespace pathutil {
namespace {  // 匿名命名空间：仅本 cpp 可见的辅助函数

/** 创建单层目录。已存在返回 true，避免递归创建时把 EEXIST 当失败。 */
bool createOneDir(const std::string &path) {
    if (path.empty()) {             // 空路径无法创建
        return false;
    }
#if defined(_WIN32)
    const int rc = _mkdir(path.c_str());          // Windows：无权限位参数
#else
    const int rc = mkdir(path.c_str(), 0755);     // POSIX：rwxr-xr-x /* octal */
#endif
    return (rc == 0) || (errno == EEXIST);            // 新建成功，或本来就在，都算成功
}

/** 毫秒时间戳 → 本地时区 std::tm。Windows 用 localtime_s，POSIX 用可重入的 localtime_r。 */
std::tm toLocalTm(uint64_t timestampMs) {
    const std::time_t sec = static_cast<std::time_t>(timestampMs / 1000ULL);  // 毫秒转秒
    std::tm out;                                                              // 输出日历时间
    (void)std::memset(&out, 0, sizeof(out));                                        // 未填字段清零，避免垃圾进 strftime
#if defined(_WIN32)
    localtime_s(&out, &sec);        // MSVCRT / MinGW 安全版本，结果写到 out
#else
    localtime_r(&sec, &out);        // POSIX 可重入版本，避免静态缓冲竞态
#endif
    return out;
}

/** 解析 YYYY-MM-DD。成功返回 0 并写出年/月/日；格式或范围非法返回 -1。 */
int parseYmd(const std::string &ymd, int *year, int *month, int *day) {
    if ((ymd.size() != 10) || (ymd[4] != '-') || (ymd[7] != '-')) {  // 必须刚好 10 字符且第 5、8 位是 '-'
        return -1;
    }
    *year = std::atoi(ymd.substr(0, 4).c_str());   // 前 4 位年
    *month = std::atoi(ymd.substr(5, 2).c_str());  // 中间 2 位月
    *day = std::atoi(ymd.substr(8, 2).c_str());    // 后 2 位日
    if ((*year < 1970) || (*month < 1) || (*month > 12) || (*day < 1) || (*day > 31)) {  // 粗范围检查，不验每月天数
        return -1;
    }
    return 0;  // 解析成功
}

}  // namespace

/** 把 '\\' 换成 '/'，并去掉末尾多余斜杠（根路径 "/" 保留）。 */
std::string normalize(const std::string &path) {
    std::string out = path;                         // 拷贝后再改，不修改入参
    for (std::size_t i = 0; i < out.size(); ++i) {  // 逐字符扫描
        if (out[i] == '\\') {                       // Windows 分隔符统一成 POSIX 风格
            out[i] = '/';
        }
    }
    while ((out.size() > 1) && (out[out.size() - 1] == '/')) {  // 去掉尾部 '/'，但保留单独的 "/"
        out.erase(out.size() - 1);
    }
    return out;
}

/** 拼接两段路径。空段直接返回另一段；右侧开头的分隔符会剥掉，避免出现 "a//b"。 */
std::string join(const std::string &a, const std::string &b) {
    if (a.empty()) {                 // 左空：只规范化右段
        return normalize(b);
    }
    if (b.empty()) {                 // 右空：只规范化左段
        return normalize(a);
    }
    const std::string left = normalize(a);  // 左段先规范化
    std::string right = b;                  // 右段要剥开头分隔符，暂不整体 normalize（避免丢掉相对段）
    while ((!(right.empty())) && ((right[0] == '/') || (right[0] == '\\'))) {  // 去掉右段开头的斜杠或反斜杠
        right.erase(0, 1);
    }
    return left + "/" + right;       // 中间只插一个 '/'
}

/** 按 '/' 逐级创建目录。跳过空段、根 "/"、以及 Windows 盘符 "C:"。 */
bool mkdirRecursive(const std::string &path) {
    const std::string n = normalize(path);  // 统一分隔符后再切段
    if (n.empty()) {                        // 空路径无法创建
        return false;
    }
    std::string current;                    // 从左到右累积的前缀路径
    for (std::size_t i = 0; i < n.size(); ++i) {
        current.push_back(n[i]);            // 先把当前字符收进去
        if ((n[i] == '/') || (i + 1 == n.size())) {  // 碰到分隔符，或已经是最后一个字符：可以创建这一层
            std::string toCreate = current;
            if ((toCreate.size() > 1) && (toCreate[toCreate.size() - 1] == '/')) {  // 去掉层末尾的 '/'
                toCreate.erase(toCreate.size() - 1);
            }
            if ((toCreate.empty()) || (toCreate == "/")) {  // POSIX 根目录无需创建
                continue;
            }
            if ((toCreate.size() == 2) && (toCreate[1] == ':')) {  // Windows 盘符 "C:" 不是可创建目录
                continue;
            }
            createOneDir(toCreate);         // 单层创建；失败不立刻返回，最后用 exists 判断整体结果
        }
    }
    return (isDirectory(n)) || (exists(n));     // 最终路径是目录，或至少存在（极端情况下可能是文件）
}

/** stat 成功即认为路径存在（文件或目录）。 */
bool exists(const std::string &path) {
    struct stat st;                         // POSIX/Windows 都有的文件状态结构
    return stat(path.c_str(), &st) == 0;    // 0 表示能取到元数据
}

/** 存在且 st_mode 带目录位。 */
bool isDirectory(const std::string &path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {     // 不存在或无权访问
        return false;
    }
    return ((st.st_mode) & (S_IFDIR)) != 0;     // 目录位
}

/** 把 from 重命名/移动到 to。归档日期目录时使用。 */
bool renamePath(const std::string &from, const std::string &to) {
    return std::rename(from.c_str(), to.c_str()) == 0;  // 0 表示成功；跨盘可能失败，当前同盘 archive 足够
}

/** 返回文件字节大小；失败或负数时返回 0，避免把错误码当成 offset。 */
uint64_t fileSize(const std::string &path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {     // 文件还不存在（当天第一行）时 offset 从 0 起
        return 0;
    }
    if (st.st_size < 0) {                   // 防御：某些实现 size 可能异常
        return 0;
    }
    return static_cast<uint64_t>(st.st_size);
}

/** 列出 path 下的直接子目录名。MSVC 用 FindFirstFile；MinGW/Linux 用 opendir。 */
std::vector<std::string> listSubdirectories(const std::string &path) {
    std::vector<std::string> out;           // 只收集目录名，不含完整路径
#if defined(_WIN32) && !defined(__MINGW32__)  // 纯 MSVC：用 Win32 枚举
    WIN32_FIND_DATAA data;                  // ANSI 版文件信息（工程是窄字符路径）
    const std::string pattern = join(path, "*");  // 例如 config/logs/*
    HANDLE h = FindFirstFileA(pattern.c_str(), &data);
    if (h == INVALID_HANDLE_VALUE) {        // 目录不存在或无权
        return out;
    }
    do {
        if ((data.dwFileAttributes) & (FILE_ATTRIBUTE_DIRECTORY)) {  // 只要目录
            const std::string name = data.cFileName;
            if ((name != ".") && (name != "..")) {  // 跳过当前/上级
                out.push_back(name);
            }
        }
    } while (FindNextFileA(h, &data));      // 继续枚举
    (void)FindClose(h);                           // 释放查找句柄
#else                                       // MinGW 与 POSIX：dirent
    DIR *dir = opendir(path.c_str());
    if (!(dir)) {                             // 打不开则返回空列表
        return out;
    }
    while (1) {
        const dirent *entry = readdir(dir);
        if (entry == nullptr) {
            break;
        }  // 逐项读取
        // 跳过 "." 和 ".."
        if ((entry->d_name[0] == '.') && ((entry->d_name[1] == '\0') || ((entry->d_name[1] == '.') && (entry->d_name[2] == '\0')))) {
            continue;
        }
        const std::string full = join(path, entry->d_name);  // 拼成完整路径再 stat
        if (isDirectory(full)) {            // 只要目录，不要普通文件
            out.push_back(entry->d_name);
        }
    }
    closedir(dir);                          // 关闭目录流
#endif
    return out;
}

/** 列出目录下的文件和子目录名。清理 archive 时要先删里面的日志文件。 */
std::vector<std::string> listEntries(const std::string &path) {
    std::vector<std::string> out;           // 只收名字，调用方再用 join 拼完整路径
#if defined(_WIN32) && !defined(__MINGW32__)
    WIN32_FIND_DATAA data;                  // ANSI 查找结果
    const std::string pattern = join(path, "*");
    HANDLE h = FindFirstFileA(pattern.c_str(), &data);
    if (h == INVALID_HANDLE_VALUE) {        // 目录打不开就当空
        return out;
    }
    do {
        const std::string name = data.cFileName;
        if ((name != ".") && (name != "..")) {  // 跳过当前目录和上级目录
            out.push_back(name);
        }
    } while (FindNextFileA(h, &data));
    (void)FindClose(h);
#else
    DIR *dir = opendir(path.c_str());       // MinGW / POSIX 用目录流
    if (!(dir)) {
        return out;
    }
    while (1) {
        const dirent *entry = readdir(dir);
        if (entry == nullptr) {
            break;
        }
        if ((entry->d_name[0] == '.') && ((entry->d_name[1] == '\0') || ((entry->d_name[1] == '.') && (entry->d_name[2] == '\0')))) {
            continue;                       // 跳过 "." 和 ".."
        }
        out.push_back(entry->d_name);       // 文件和目录都要，递归删除时再区分
    }
    closedir(dir);
#endif
    return out;
}

/** 删掉一个空目录。Windows CRT 用 _rmdir，POSIX 用 rmdir。 */
bool removeEmptyDir(const std::string &path) {
#if defined(_WIN32)
    return _rmdir(path.c_str()) == 0;       // 0 表示目录已空且删除成功
#else
    return ::rmdir(path.c_str()) == 0;
#endif
}

/** 递归删除。先删子项，再删自己；文件直接 unlink。 */
bool removeTree(const std::string &path) {
    if (!(exists(path))) {                    // 已经不在，清理目标达到了
        return true;
    }
    if (!(isDirectory(path))) {               // 普通文件或滚动日志
        return std::remove(path.c_str()) == 0;
    }
    const std::vector<std::string> children = listEntries(path);
    for (std::size_t i = 0; i < children.size(); ++i) {
        if (!(removeTree(join(path, children[i])))) {  // 任一子项失败则整棵失败
            return false;
        }
    }
    return removeEmptyDir(path);            // 子项都没了才能删目录本身
}

/** 本地日期 YYYY-MM-DD，用作 config/logs 下的子目录名。 */
std::string formatDate(uint64_t timestampMs) {
    const std::tm tm = toLocalTm(timestampMs);  // 转成本地日历
    char buf[16];                               // 足够放下 "YYYY-MM-DD" + '\0'
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    return std::string(buf);
}

/** 本地日期时间，写入日志行的 time= 字段。 */
std::string formatDateTime(uint64_t timestampMs) {
    const std::tm tm = toLocalTm(timestampMs);
    char buf[32];                               // 足够放下 "YYYY-MM-DD HH:MM:SS"
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    return std::string(buf);
}

/** 当前墙钟 Unix 毫秒。Windows 从 FILETIME（1601 纪元）换算；POSIX 用 CLOCK_REALTIME。 */
uint64_t nowMilliseconds(void) {
#if defined(_WIN32)
    FILETIME ft;                            // 100 纳秒间隔，从 1601-01-01 起算
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli;                     // 把高低 32 位拼成 64 位
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    const uint64_t epochDiff = 116444736000000000ULL;  // 1601 到 1970 的 100ns 间隔数
    if (uli.QuadPart < epochDiff) {         // 防御：时间早于 Unix 纪元
        return 0;
    }
    return (uli.QuadPart - epochDiff) / 10000ULL;  // 100ns → 毫秒
#else
    struct timespec ts;                     // 秒 + 纳秒
    clock_gettime(CLOCK_REALTIME, &ts);     // 墙钟，不是单调钟（日志要的是可读时间）
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL +
           static_cast<uint64_t>(ts.tv_nsec / 1000000L);  // 纳秒截成毫秒
#endif
}

/** 目录名是否是合法日期，用来区分 2026-09-16 和 archive 等普通目录。 */
bool isDateDirectoryName(const std::string &name) {
    int y = 0;                              // 年输出槽
    int m = 0;                              // 月
    int d = 0;                              // 日
    return parseYmd(name, &y, &m, &d) == 0; // 解析成功即为日期目录
}

/** 两个 YYYY-MM-DD 之间的整天数（四舍五入）。非法日期返回 0，避免把整个 logs 都归档掉。 */
int daysBetweenDates(const std::string &fromYmd, const std::string &toYmd) {
    int y1 = 0, m1 = 0, d1 = 0, y2 = 0, m2 = 0, d2 = 0;  // 起止年月日
    if ((parseYmd(fromYmd, &y1, &m1, &d1) != 0) || (parseYmd(toYmd, &y2, &m2, &d2) != 0)) {
        return 0;                           // 任一侧非法则不当成“很旧”
    }
    std::tm a;                              // 起始日历
    std::tm b;                              // 结束日历
    (void)std::memset(&a, 0, sizeof(a));          // 清零，避免 tm_isdst 等垃圾影响 mktime
    (void)std::memset(&b, 0, sizeof(b));
    a.tm_year = y1 - 1900;                  // tm_year 从 1900 起算
    a.tm_mon = m1 - 1;                      // tm_mon 从 0 起算
    a.tm_mday = d1;
    b.tm_year = y2 - 1900;
    b.tm_mon = m2 - 1;
    b.tm_mday = d2;
    const std::time_t ta = std::mktime(&a); // 转成本地 time_t
    const std::time_t tb = std::mktime(&b);
    if ((ta == static_cast<std::time_t>(-1)) || (tb == static_cast<std::time_t>(-1))) {  // mktime 失败
        return 0;
    }
    const double diff = std::difftime(tb, ta) / 86400.0;  // 秒差换成天
    if (diff >= 0.0) {
        return static_cast<int>(diff + 0.5);  // 正数四舍五入
    }
    return static_cast<int>(diff - 0.5);      // 负数向远离 0 四舍五入
}

}  // namespace pathutil
}  // namespace simlogger
