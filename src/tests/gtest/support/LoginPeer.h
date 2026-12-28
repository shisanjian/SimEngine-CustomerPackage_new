#pragma once

/**
 * @file LoginPeer.h
 * @brief 登录测试用的对端进程。本文件不包含 Login.h 或 HostLogin.h。
 *
 * 显控测试只链显控库，主机测试只链主机库。两边同名的 seal / open 不能进同一个程序，
 * 所以对端单独做成另一个可执行文件，用一行一条命令交换报文。
 * 示例程序用 PeerProcess 启动对端。对端程序用 toHex、fromHex、replyOk、replyErr、readLine。
 */

#include <cstddef>  // size_t
#include <cstdio>   // printf、fflush、fgetc
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN  // 少包含一些 Windows 头
#endif
#include <windows.h>  // CreatePipe、CreateProcessA、WriteFile、ReadFile
#else
#include <signal.h>     // 本文件目前没有直接用到信号
#include <sys/types.h>  // pid_t
#include <sys/wait.h>   // waitpid
#include <unistd.h>     // pipe、fork、dup2、execl、read、write、close
#endif

namespace loginpeer {

/**
 * @brief 把一段字节转成十六进制文字，方便放进一行命令。
 * @param data 原始字节。空指针或长度为 0 时返回 "-"。
 * @param n 字节数。
 * @return 每个字节两个字符。没有内容时返回 "-"。
 */
inline std::string toHex(const unsigned char *data, std::size_t n) {
    static const char *digits = "0123456789abcdef";  // 半个字节对应的字符
    if ((!(data)) || (n == 0)) {
        return "-";
    }                 // 空内容在命令里写成 -
    std::string out(n * 2, '0');                     // 每个字节写成两个字符
    for (std::size_t i = 0; i < n; ++i) {            // i 是当前字节下标
        out[i * 2] = digits[(data[i]) >> (4)];           // 高 4 位
        out[i * 2 + 1] = digits[(data[i]) & (0x0F)];     // 低 4 位
    }
    return out;
}

/**
 * @brief 把一段文字按字节转成十六进制。
 * @param text 原始文字，例如公钥 PEM、用户名。
 * @return 十六进制文字。空串返回 "-"。
 */
inline std::string toHex(const std::string &text) {
    if (text.empty()) {
        return "-";
    }
    return toHex(reinterpret_cast<const unsigned char *>(text.data()), text.size());
}

/**
 * @brief 把一个十六进制字符变成 0 到 15。
 * @param ch 一个字符，可以是 0-9、a-f、A-F。
 * @return 对应的数值。不是十六进制字符时返回 -1。
 */
inline int hexValue(unsigned char ch) {
    if ((ch >= '0') && (ch <= '9')) {
        return ch - '0';
    }
    if ((ch >= 'a') && (ch <= 'f')) {
        return ch - 'a' + 10;
    }
    if ((ch >= 'A') && (ch <= 'F')) {
        return ch - 'A' + 10;
    }
    return -1;
}

/**
 * @brief 把十六进制文字还原成普通字符串。
 * @param hex 命令里的十六进制。写成 "-" 表示空内容。
 * @param out 写出还原后的文字。不能为空指针。
 * @return 还原成功返回 true。长度是奇数或出现非法字符时返回 false。
 */
inline bool fromHex(const std::string &hex, std::string *out) {
    if (!(out)) {
        return false;
    }
    out->clear();
    if (hex == "-") {
        return true;
    }          // "-" 表示原来就是空
    if (hex.size() % 2 != 0) {
        return false;
    }  // 每个字节必须正好两个字符
    out->resize(hex.size() / 2);
    for (std::size_t i = 0; i < out->size(); ++i) {
        const int hi = hexValue(hex[i * 2]);      // 这个字节的高 4 位
        const int lo = hexValue(hex[i * 2 + 1]);  // 这个字节的低 4 位
        if ((hi < 0) || (lo < 0)) {
            out->clear();
            return false;
        }
        (*out)[i] = static_cast<char>(((hi) << (4)) | (lo));
    }
    return true;
}

/**
 * @brief 把十六进制文字还原成字节数组。
 * @param hex 命令里的十六进制。
 * @param out 调用方准备的数组。内容为空时可以是空指针。
 * @param cap out 能放下的字节数。
 * @param n 成功时写出实际字节数。可以为空指针。
 * @return 还原成功并且没有超出 cap 时返回 true。
 */
inline bool fromHex(const std::string &hex, unsigned char *out, std::size_t cap, std::size_t *n) {
    std::string bytes;  // 先还原成字符串，再拷到调用方的数组
    if ((!(fromHex(hex, &bytes))) || (bytes.size() > cap)) {
        return false;
    }
    if (n) {
        *n = bytes.size();
    }
    if ((!(bytes.empty())) && (out)) {
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            out[i] = static_cast<unsigned char>(bytes[i]);
        }
    }
    return (bytes.empty()) || (out);
}

/**
 * @brief 找出和当前程序在同一目录里的另一个可执行文件。
 * @param name 不带路径的程序名，例如 test_login_display_peer。
 * @return 完整路径。Windows 上会补 .exe。找不到当前程序路径时，只返回传入的名字。
 */
inline std::string siblingExe(const char *name) {
    std::string path;  // 当前正在运行的程序路径
#if defined(_WIN32)
    char buf[MAX_PATH] = {0};  // GetModuleFileNameA 写下的路径
    const DWORD n = GetModuleFileNameA(0, buf, MAX_PATH);  // 0 表示当前进程
    if ((n == 0) || (n >= MAX_PATH)) {
        return std::string();
    }
    path.assign(buf, n);
#else
    char buf[4096] = {0};  // readlink 写下的路径
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);  // 当前进程的可执行文件
    if (n <= 0) {
        return std::string();
    }
    path.assign(buf, static_cast<std::size_t>(n));
#endif
    const std::size_t slash = path.find_last_of("/\\");  // 最后一个目录分隔符
    if (slash == std::string::npos) {
        return std::string(name ? name : "");
    }
    std::string exe = path.substr(0, slash + 1) + (name ? name : "");  // 同一目录 + 对端程序名
#if defined(_WIN32)
    exe += ".exe";
#endif
    return exe;
}

/**
 * @brief 对端成功时回一行 OK。
 * @param rest OK 后面的内容。空串时只回 OK。
 */
inline void replyOk(const std::string &rest) {
    if (rest.empty()) {
        (void)std::printf("OK\n");
    }
    else {
        (void)std::printf("OK %s\n", rest.c_str());
    }
    (void)std::fflush(stdout);  // 立刻送出，调用方才能读到
}

/**
 * @brief 对端失败时回一行 ERR。
 * @param error 失败原因。空串时写成“失败”。
 */
inline void replyErr(const std::string &error) {
    (void)std::printf("ERR %s\n", error.empty() ? "失败" : error.c_str());
    (void)std::fflush(stdout);
}

/**
 * @brief 从标准输入读一行。对端进程用它收命令。
 * @param line 写出读到的内容，不含换行。不能为空指针。
 * @return 读到内容或读到换行时返回 true。输入结束并且没有内容时返回 false。
 */
inline bool readLine(std::string *line) {
    if (!(line)) {
        return false;
    }
    line->clear();
    int ch = 0;  // 当前读到的一个字符
    while (1) {
        ch = std::fgetc(stdin);
        if (ch == EOF) {
            break;
        }
        if (ch == '\n') {
            break;
        }                       // 一行结束
        if (ch != '\r') {
            line->push_back(static_cast<char>(ch));
        }  // 丢掉 Windows 的回车
    }
    return (ch != EOF) || (!(line->empty()));
}

/**
 * @brief 启动对端进程，并用两根管道跟它说话。
 *
 * 示例程序持有这个对象。start 之后用 command 发一行、等一行回答。
 * 析构时发 QUIT 并关掉对端。
 */
class PeerProcess {
public:
    /** @brief 构造时还没启动。句柄先标成无效。 */
    PeerProcess(void)
#if defined(_WIN32)
        : inWrite_(INVALID_HANDLE_VALUE), outRead_(INVALID_HANDLE_VALUE), process_(INVALID_HANDLE_VALUE)
#else
        : inWrite_(-1), outRead_(-1), pid_(-1)
#endif
    {
    }

    /** @brief 析构时关掉对端。 */
    ~PeerProcess(void) { stop(); }

    /**
     * @brief 启动对端程序，并等到它打印 READY。
     * @param exe 对端可执行文件路径。通常由 siblingExe 得到。
     * @param error 失败时写入原因。
     * @return 对端已就绪时返回 true。
     */
    bool start(const std::string &exe, std::string *error) {
        stop();  // 如果以前启动过，先关掉
        if (exe.empty()) {
            if (error) {
                *error = "没有对端程序";
            }
            return false;
        }
#if defined(_WIN32)
        SECURITY_ATTRIBUTES sa;          // 管道安全属性。bInheritHandle 为真，子进程才能继承
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        sa.lpSecurityDescriptor = 0;
        HANDLE childInRead = INVALID_HANDLE_VALUE;    // 子进程用来读命令的一端
        HANDLE childOutWrite = INVALID_HANDLE_VALUE;  // 子进程用来写回答的一端
        // 第一根管道：父进程写命令，子进程读。第二根管道：子进程写回答，父进程读。
        if ((!(CreatePipe(&childInRead, &inWrite_, &sa, 0))) || (!(CreatePipe(&outRead_, &childOutWrite, &sa, 0)))) {
            if (error) {
                *error = "打不开对端管道";
            }
            stop();
            return false;
        }
        SetHandleInformation(inWrite_, HANDLE_FLAG_INHERIT, 0);   // 父进程自己用的写端不要被子进程继承
        SetHandleInformation(outRead_, HANDLE_FLAG_INHERIT, 0);  // 父进程自己用的读端不要被子进程继承
        STARTUPINFOA si;  // 告诉子进程：标准输入、标准输出接到管道上
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = childInRead;
        si.hStdOutput = childOutWrite;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);  // 错误输出仍用当前控制台
        PROCESS_INFORMATION pi;  // CreateProcessA 写下的进程和线程句柄
        ZeroMemory(&pi, sizeof(pi));
        std::string cmd = "\"" + exe + "\"";  // 命令行。路径加引号，避免空格拆开
        const BOOL ok = CreateProcessA(exe.c_str(), &cmd[0], 0, 0, TRUE, CREATE_NO_WINDOW, 0, 0, &si, &pi);
        (void)CloseHandle(childInRead);    // 子进程已经继承，父进程关掉自己不用的那一端
        (void)CloseHandle(childOutWrite);
        if (!(ok)) {
            if (error) {
                *error = "启动不了对端程序";
            }
            stop();
            return false;
        }
        (void)CloseHandle(pi.hThread);  // 线程句柄用不到
        process_ = pi.hProcess;   // 留下进程句柄，结束时等待它退出
#else
        int inPipe[2];   // 父进程写、子进程读
        int outPipe[2];  // 子进程写、父进程读
        if ((::pipe(inPipe) != 0) || (::pipe(outPipe) != 0)) {
            if (error) {
                *error = "打不开对端管道";
            }
            return false;
        }
        const pid_t pid = ::fork();  // 复制出子进程
        if (pid < 0) {
            if (error) {
                *error = "启动不了对端程序";
            }
            ::close(inPipe[0]);
            ::close(inPipe[1]);
            ::close(outPipe[0]);
            ::close(outPipe[1]);
            return false;
        }
        if (pid == 0) {
            // 子进程：把管道接到标准输入和标准输出，再换成对端程序。
            ::dup2(inPipe[0], STDIN_FILENO);
            ::dup2(outPipe[1], STDOUT_FILENO);
            ::close(inPipe[0]);
            ::close(inPipe[1]);
            ::close(outPipe[0]);
            ::close(outPipe[1]);
            ::execl(exe.c_str(), exe.c_str(), static_cast<char *>(nullptr));
            ::_exit(127);  // execl 失败才会走到这里
        }
        ::close(inPipe[0]);   // 父进程不用读命令的那一端
        ::close(outPipe[1]);  // 父进程不用写回答的那一端
        inWrite_ = inPipe[1];
        outRead_ = outPipe[0];
        pid_ = pid;
#endif
        std::string ready;  // 对端启动后应先回 READY
        if ((!(readReply(&ready, error))) || (ready != "READY")) {
            if ((error) && (error->empty())) {
                *error = "对端没有就绪";
            }
            stop();
            return false;
        }
        return true;
    }

    /**
     * @brief 向对端发一行命令，并等一行回答。
     * @param line 要发送的命令，函数会补上换行。
     * @param reply 写出对端回的一整行。可以为空指针。
     * @param error 失败时写入原因。
     * @return 回答以 OK 开头时返回 true。OK 后面可以再跟内容。
     */
    bool command(const std::string &line, std::string *reply, std::string *error) {
        if (!(writeLine(line, error))) {
            return false;
        }
        if (!(readReply(reply, error))) {
            return false;
        }
        // 只有 OK，或 OK 后面跟空格和内容，都算成功。
        if ((reply) && (reply->compare(0, 2, "OK") == 0) && ((reply->size() == 2) || ((*reply)[2] == ' '))) {
            return true;
        }
        if (error) {
            if ((reply) && (reply->compare(0, 4, "ERR ") == 0)) {
                *error = reply->substr(4);
            }  // 去掉 ERR 前缀
            else {
                *error = reply ? *reply : "对端没有回答";
            }
        }
        return false;
    }

    /** @brief 向对端发 QUIT，关掉管道，并等待对端退出。可以重复调用。 */
    void stop(void) {
#if defined(_WIN32)
        if (inWrite_ != INVALID_HANDLE_VALUE) {
            DWORD written = 0;       // 实际写出的字节数。这里不检查
            const char *quit = "QUIT\n";
            WriteFile(inWrite_, quit, 5, &written, 0);
            (void)CloseHandle(inWrite_);
            inWrite_ = INVALID_HANDLE_VALUE;
        }
        if (outRead_ != INVALID_HANDLE_VALUE) {
            (void)CloseHandle(outRead_);
            outRead_ = INVALID_HANDLE_VALUE;
        }
        if (process_ != INVALID_HANDLE_VALUE) {
            WaitForSingleObject(process_, 3000);  // 最多等 3 秒
            (void)CloseHandle(process_);
            process_ = INVALID_HANDLE_VALUE;
        }
#else
        if (inWrite_ >= 0) {
            const char *quit = "QUIT\n";
            ::write(inWrite_, quit, 5);
            ::close(inWrite_);
            inWrite_ = -1;
        }
        if (outRead_ >= 0) {
            ::close(outRead_);
            outRead_ = -1;
        }
        if (pid_ > 0) {
            int status = 0;  // 子进程退出状态。这里不检查
            ::waitpid(pid_, &status, 0);
            pid_ = -1;
        }
#endif
    }

private:
    /**
     * @brief 向对端写一行，末尾补换行。
     * @param line 命令内容。
     * @param error 失败时写入原因。
     * @return 全部写出时返回 true。
     */
    bool writeLine(const std::string &line, std::string *error) {
        const std::string text = line + "\n";  // 对端按行读取，所以必须带换行
#if defined(_WIN32)
        if (inWrite_ == INVALID_HANDLE_VALUE) {
            if (error) {
                *error = "对端没有启动";
            }
            return false;
        }
        DWORD written = 0;  // 实际写出的字节数
        if ((!(WriteFile(inWrite_, text.data(), static_cast<DWORD>(text.size()), &written, 0))) || (written != text.size())) {
            if (error) {
                *error = "写不了对端";
            }
            return false;
        }
#else
        if (inWrite_ < 0) {
            if (error) {
                *error = "对端没有启动";
            }
            return false;
        }
        if (::write(inWrite_, text.data(), text.size()) != static_cast<ssize_t>(text.size())) {
            if (error) {
                *error = "写不了对端";
            }
            return false;
        }
#endif
        return true;
    }

    /**
     * @brief 从对端读一行回答。
     * @param reply 写出读到的内容，不含换行。可以为空指针。
     * @param error 失败时写入原因。
     * @return 读到一行时返回 true。对端退出时返回 false。
     */
    bool readReply(std::string *reply, std::string *error) {
        if (reply) {
            reply->clear();
        }
        std::string line;  // 正在拼的这一行
        while (1) {
            char ch = 0;  // 当前读到的一个字节
#if defined(_WIN32)
            DWORD n = 0;  // 实际读到的字节数
            if ((outRead_ == INVALID_HANDLE_VALUE) || (!(ReadFile(outRead_, &ch, 1, &n, 0))) || (n == 0)) {
                if (error) {
                    *error = "对端已退出";
                }
                return false;
            }
#else
            if ((outRead_ < 0) || (::read(outRead_, &ch, 1) != 1)) {
                if (error) {
                    *error = "对端已退出";
                }
                return false;
            }
#endif
            if (ch == '\n') {
                break;
            }
            if (ch != '\r') {
                line.push_back(ch);
            }  // 丢掉 Windows 的回车
        }
        if (reply) {
            *reply = line;
        }
        return true;
    }

#if defined(_WIN32)
    HANDLE inWrite_;   // 父进程往对端写命令的管道端
    HANDLE outRead_;   // 父进程从对端读回答的管道端
    HANDLE process_;   // 对端进程句柄
#else
    int inWrite_;    // 父进程往对端写命令的管道文件描述符
    int outRead_;    // 父进程从对端读回答的管道文件描述符
    pid_t pid_;      // 对端进程号
#endif
};

}  // namespace loginpeer
