/**
 * @file main.cpp
 * @brief 显控登录用法示例。只包含 Login.h，只链显控库。
 *
 * 本程序扮演显控。主机步骤在另一个进程 test_login_host_peer 里，那个进程只包含 HostLogin.h。
 * 两边用管道传一行命令，报文放在命令里，按十六进制传递。库本身不发送。
 * 握手和用户名、口令在 sealLogin 里一次完成。库写出 161 字节登录报文，示例把这一段交给主机。
 * 库不判断口令对不对，也不分配角色。SimHost 没有调用这些函数。
 */

#include "simsession/Login.h"  // 显控侧：sealLogin、openLoginAck、seal、open、sessionExists、forgetSession

#include "LoginPeer.h"  // 启动对端进程，并用管道发命令
#include "TestFs.h"     // 创建临时目录，给主机放钥匙文件

#include <cstring>   // memcpy、memset
#include <iostream>  // 打印示例过程
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN  // 少包含一些 Windows 头
#endif
#include <windows.h>  // SetConsoleOutputCP、SetConsoleCP
#endif

namespace {

/**
 * @brief 把 Windows 控制台改成 UTF-8，后面打印的中文才能正常显示。
 *
 * Linux 终端本身按 UTF-8 处理，这个函数在非 Windows 上什么都不做。
 */
void setupConsoleUtf8(void) {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);  // 标准输出按 UTF-8 解释
    SetConsoleCP(CP_UTF8);        // 标准输入按 UTF-8 解释
#endif
}

/**
 * @brief 打印一行说明。
 * @param line 要显示的文字。
 */
void say(const std::string &line) { std::cout << line << std::endl; }

/**
 * @brief 把一段较短内容放进 128 字节正文，后面补 0。
 * @param out 调用方准备的 128 字节数组。
 * @param data 实际内容。可以为空。
 * @param n 实际内容字节数。
 */
void fillBody(unsigned char out[simsession::kSealPlainBytes], const void *data, std::size_t n) {
    (void)std::memset(out, 0, simsession::kSealPlainBytes);  // 先整段清 0，后面不够的位置保持 0
    if ((data) && (n > 0) && (n <= simsession::kSealPlainBytes)) {
        (void)std::memcpy(out, data, n);  // 把实际内容写到正文开头
    }
}

/**
 * @brief 打印某一步失败，并返回 false，方便调用方直接 return。
 * @param step 失败的步骤名，例如“密封登录”。
 * @param error 库或对端给出的原因。空字符串时只打印步骤名。
 * @return 固定返回 false。
 */
bool stop(const char *step, const std::string &error) {
    std::cout << step << " 失败";
    if (!(error.empty())) {
        std::cout << "：" << error;
    }
    std::cout << std::endl;
    return false;
}

/**
 * @brief 把 16 字节会话号转成 32 个十六进制字符，只用于打印。
 * @param id 会话号的原始字节。
 * @return 十六进制字符串。它不是会话号本身。
 */
std::string hexId(const unsigned char id[simsession::kSessionIdBytes]) {
    static const char *digits = "0123456789abcdef";           // 半个字节对应的字符
    std::string out(simsession::kSessionIdBytes * 2, '0');    // 每个字节写成两个字符
    for (std::size_t i = 0; i < simsession::kSessionIdBytes; ++i) {  // i 是当前字节下标
        out[i * 2] = digits[(id[i]) >> (4)];                      // 高 4 位
        out[i * 2 + 1] = digits[(id[i]) & (0x0F)];                // 低 4 位
    }
    return out;
}

/**
 * @brief 从一行文字里取出下一个以空格分隔的词。
 * @param line 整行文字。
 * @param at 当前读到的位置。返回后停在这个词后面，供下一次继续取。
 * @return 取出的词。已经到末尾时返回空串。
 */
std::string nextToken(const std::string &line, std::size_t *at) {
    while ((*at < line.size()) && (line[*at] == ' ')) {
        ++*at;
    }  // 跳过词前面的空格
    const std::size_t begin = *at;                       // 这个词的起始下标
    while ((*at < line.size()) && (line[*at] != ' ')) {
        ++*at;
    }  // 走到词尾或行尾
    return line.substr(begin, *at - begin);
}

/**
 * @brief 去掉对端回答开头的“OK ”，留下后面的内容。
 * @param reply 对端回的一整行，成功时以 OK 开头。
 * @return OK 后面的内容。只有 OK、没有后续内容时返回空串。
 */
std::string okRest(const std::string &reply) { return reply.size() > 3 ? reply.substr(3) : std::string(); }

/**
 * @brief 自己的正文算法示例。明文多长就处理多长，末尾加 16 字节标签。
 *
 * 钥匙协商不经过这个类。key 和 iv 是接口要求的参数，这个示例不用它们。
 * 主机对端看到命令里的 xor 时，也用同一套异或和标签。
 */
class XorCipher : public simsession::Cipher {
public:
    virtual ~XorCipher(void) {}
    /** @brief 算法名字。库只保存这个名字，示例用它标明当前不是默认算法。 */
    virtual const char *name(void) const override { return "XOR"; }
    /**
     * @brief 把明文变成“密文 + 16 字节标签”。
     * @param key 接口要求的 32 字节密钥。这个示例不用。
     * @param iv 接口要求的初始向量。这个示例不用。
     * @param aad 附加校验数据。这个示例不逐字节使用。
     * @param aadLen 附加数据长度。标签第 1 个字节写成它的低 8 位，解开时用来核对。
     * @param plain 明文。plainLen 为 0 时可以为空指针。
     * @param plainLen 明文长度。
     * @param out 输出缓冲，写下密文和标签。
     * @param outCap out 能放下的字节数。
     * @param outLen 成功时写出实际长度，等于 plainLen + 16。
     * @param error 失败时写入原因。
     * @return 写好时返回 true。
     */
    virtual bool encrypt(const unsigned char key[simsession::kKeyBytes], const unsigned char iv[simsession::kIvBytes],
                 const unsigned char *aad, std::size_t aadLen, const unsigned char *plain, std::size_t plainLen,
                 unsigned char *out, std::size_t outCap, std::size_t *outLen, std::string *error) override {
        (void)key;  // 这个示例的异或不使用会话密钥
        (void)iv;   // 这个示例的异或不使用初始向量
        if ((!(out)) || (!(outLen)) || ((plainLen > 0) && (!(plain)))) {
            if (error) {
                *error = "没有输出缓冲区";
            }
            return false;
        }
        if (outCap < plainLen + simsession::kTagBytes) {
            if (error) {
                *error = "缓冲区不够";
            }
            return false;
        }
        for (std::size_t i = 0; i < plainLen; ++i) {
            out[i] = static_cast<unsigned char>((plain[i]) ^ (0x5A));
        }  // 逐字节异或
        out[plainLen] = static_cast<unsigned char>((aadLen) & (0xFF));  // 标签第 1 字节记下附加数据长度
        for (std::size_t i = 1; i < simsession::kTagBytes; ++i) {
            out[plainLen + i] = 0xA5;
        }  // 标签其余字节固定为 A5
        *outLen = plainLen + simsession::kTagBytes;
        (void)aad;
        return true;
    }

    /**
     * @brief 检查标签，再把密文还原成明文。
     * @param key 接口要求的 32 字节密钥。这个示例不用。
     * @param iv 接口要求的初始向量。这个示例不用。
     * @param aad 附加校验数据。这个示例不逐字节使用。
     * @param aadLen 附加数据长度。必须和加密时写入标签的值一致。
     * @param in 收到的密文和标签。
     * @param inLen in 的字节数，至少要有 16 字节标签。
     * @param plain 输出缓冲，写下还原后的明文。
     * @param plainCap plain 能放下的字节数。
     * @param plainLen 成功时写出明文长度。
     * @param error 失败时写入原因。
     * @return 标签正确并且还原成功时返回 true。
     */
    virtual bool decrypt(const unsigned char key[simsession::kKeyBytes], const unsigned char iv[simsession::kIvBytes],
                 const unsigned char *aad, std::size_t aadLen, const unsigned char *in, std::size_t inLen,
                 unsigned char *plain, std::size_t plainCap, std::size_t *plainLen, std::string *error) override {
        (void)key;
        (void)iv;
        (void)aad;
        if ((!(plainLen)) || (!(in)) || (inLen < simsession::kTagBytes) || (in[inLen - simsession::kTagBytes] != static_cast<unsigned char>((aadLen) & (0xFF)))) {
            if (error) {
                *error = "解密失败";
            }
            return false;
        }
        for (std::size_t i = 1; i < simsession::kTagBytes; ++i) {  // 检查标签其余字节是不是 A5
            if (in[inLen - simsession::kTagBytes + i] != 0xA5) {
                if (error) {
                    *error = "解密失败";
                }
                return false;
            }
        }
        const std::size_t n = inLen - simsession::kTagBytes;  // 去掉标签后的明文长度
        if ((n > plainCap) || ((n > 0) && (!(plain)))) {
            if (error) {
                *error = "缓冲区不够";
            }
            return false;
        }
        for (std::size_t i = 0; i < n; ++i) {
            plain[i] = static_cast<unsigned char>((in[i]) ^ (0x5A));
        }  // 再异或一次还原
        *plainLen = n;
        return true;
    }
};

/**
 * @brief 启动主机对端进程。
 * @param peer 用来保存这个对端进程和管道的对象。
 * @param error 失败时写入原因。
 * @return 对端已经启动并回了 READY 时返回 true。
 *
 * 对端程序名是 test_login_host_peer，和本程序放在同一个目录。
 * siblingExe 按本程序路径拼出对端的完整路径。
 */
bool startHost(loginpeer::PeerProcess *peer, std::string *error) {
    return peer->start(loginpeer::siblingExe("test_login_host_peer"), error);
}

/**
 * @brief 示例一。两台显控各走一次登录、业务和注销。
 * @return 两台都走完返回 true。中途失败返回 false。
 *
 * 本进程只调用显控库。主机的解开、签发会话号、再解开业务，都通过 host.command 交给对端进程。
 */
bool exampleTwoDisplays(void) {
    std::string error;  // 某一步失败时，库或对端写在这里的原因
    say("示例一：一次调用完成握手和登录，然后发业务、注销");

    const std::string dir = acctest::makeTempDir("login");  // 临时目录。主机把私钥、公钥文件写在这里
    say("钥匙目录 " + dir);

    loginpeer::PeerProcess host;  // 主机对端进程。构造时还没启动，析构时会发 QUIT 并关掉
    if (!(startHost(&host, &error))) {
        return stop("启动主机", error);
    }
    std::string reply;  // 对端回的一整行，成功时以 OK 开头
    // 主机进程读取或生成钥匙。公钥交给显控，私钥留在主机进程。
    if (!(host.command("KEYS " + loginpeer::toHex(dir), &reply, &error))) {
        return stop("主机准备钥匙", error);
    }
    std::string publicPem;  // 主机公钥的 PEM 文本。sealLogin 用它做登录报文
    if ((!(loginpeer::fromHex(okRest(reply), &publicPem))) || (publicPem.empty())) {
        return stop("读取公钥", error);
    }

    const char *userNames[2] = {"operator", "planner"};       // 两台显控的用户名
    const char *passwords[2] = {"secret", "secret-2"};        // 两台显控的口令。示例里主机解开后再和这里核对
    unsigned char displayKeys[2][simsession::kKeyBytes];      // 每台显控自己留下的 32 字节会话密钥。sealLogin 写出
    unsigned char sessionIds[2][simsession::kSessionIdBytes]; // 主机签发的 16 字节会话号。从登录应答里取出
    unsigned char message[simsession::kLoginMessageBytes];    // 准备送出、或刚从对端收回的报文字节。登录报文最长，按 161 字节准备
    std::size_t messageLen = 0;                               // message 里实际有效的字节数
    unsigned char opened[simsession::kSealPlainBytes];        // 解开后的 128 字节正文

    for (int desk = 0; desk < 2; ++desk) {  // desk 为 0 是第一台，为 1 是第二台
        say(std::string("---- ") + userNames[desk] + " ----");
        // sealLogin 一次做完握手和登录。publicPem 是主机公钥。不传 Cipher 就用默认算法。
        // 登录报文固定写进 message 的前 161 字节。后面的应答和业务密文也是固定长度。
        if (!(simsession::sealLogin(publicPem, userNames[desk], passwords[desk], message, displayKeys[desk], &error))) {
            return stop("密封登录", error);
        }
        say("登录报文 " + std::to_string(simsession::kLoginMessageBytes) + " 字节，前面是临时公钥，后面是登录密文");

        const std::string slot = desk == 0 ? "0" : "1";  // 告诉主机把这次会话放在第几组，0 或 1
        // LOGIN：把 161 字节登录报文交给主机。aes 表示对端用默认算法解开。主机解开后把用户名、口令送回来。
        if (!(host.command("LOGIN aes " + loginpeer::toHex(message, simsession::kLoginMessageBytes) + " " + slot, &reply,
                          &error))) {
            return stop("解开登录", error);
        }
        std::size_t at = 0;                 // 解析对端回答时的当前位置
        const std::string rest = okRest(reply);  // 去掉开头的 OK 之后，剩下用户名、口令的十六进制
        std::string username;               // 主机解开得到的用户名
        std::string password;               // 主机解开得到的口令。核对完要清掉
        if ((!(loginpeer::fromHex(nextToken(rest, &at), &username))) || (!(loginpeer::fromHex(nextToken(rest, &at), &password)))) {
            return stop("解开登录", error);
        }
        say("解开得到用户名 " + username);
        // 和自己的账号核对。不通过就不要签发会话号，改为让主机 sealLoginAck(密钥, false, 0, ...)。
        if ((username != userNames[desk]) || (password != passwords[desk])) {
            password.clear();
            say("口令不对，不签发会话号");
            return false;
        }
        password.clear();  // 口令已经核对完，不再留在内存里的这个字符串中

        // ACK：让主机签发会话号并密封登录应答。1 表示接受。
        if (!(host.command("ACK " + slot + " 1 aes", &reply, &error))) {
            return stop("密封登录应答", error);
        }
        at = 0;
        const std::string ackRest = okRest(reply);  // 前面是登录应答报文，后面是 16 字节会话号
        if ((!(loginpeer::fromHex(nextToken(ackRest, &at), message, sizeof(message), &messageLen))) || (messageLen != simsession::kMaxLoginAckCipherBytes)) {
            return stop("密封登录应答", error);
        }
        if (!(loginpeer::fromHex(nextToken(ackRest, &at), sessionIds[desk], simsession::kSessionIdBytes, 0))) {
            return stop("密封登录应答", error);
        }

        bool ok = false;                                         // 登录应答里的成功标志。true 表示主机接受了登录
        unsigned char gotSession[simsession::kSessionIdBytes];   // 显控从应答里取出的会话号
        // openLoginAck：用显控保存的会话密钥解开应答。成功时库记下会话号。
        if (!(simsession::openLoginAck(displayKeys[desk], message, &ok, gotSession, &error))) {
            return stop("解开登录应答", error);
        }
        if (!(ok)) {
            return stop("登录被拒绝", error);
        }
        if (!(simsession::sessionExists(gotSession))) {
            return stop("记下会话号", error);
        }
        say("登录完成，会话号 " + hexId(gotSession) + "。库已记下");

        unsigned char pingBody[simsession::kSessionIdBytes + 5];  // 业务实际内容：前 16 字节会话号，后面 5 字节 ping1 或 ping2
        for (std::size_t i = 0; i < simsession::kSessionIdBytes; ++i) {
            pingBody[i] = gotSession[i];
        }
        pingBody[simsession::kSessionIdBytes + 0] = 'p';
        pingBody[simsession::kSessionIdBytes + 1] = 'i';
        pingBody[simsession::kSessionIdBytes + 2] = 'n';
        pingBody[simsession::kSessionIdBytes + 3] = 'g';
        pingBody[simsession::kSessionIdBytes + 4] = static_cast<unsigned char>('1' + desk);  // 第一台是 ping1，第二台是 ping2
        unsigned char payload[simsession::kSealPlainBytes];  // 送给 seal 的 128 字节正文。后面不够的补 0
        fillBody(payload, pingBody, sizeof(pingBody));
        if (!(simsession::seal(displayKeys[desk], payload, message))) {
            return stop("密封业务", "失败");
        }
        // OPEN：把业务密文交给主机解开。主机回 128 字节正文。
        if (!(host.command("OPEN " + slot + " aes " + loginpeer::toHex(message, simsession::kMaxMessageBytes), &reply,
                          &error))) {
            return stop("解开业务", error);
        }
        std::size_t openedLen = 0;  // 对端回的正文长度，必须正好是 128
        if ((!(loginpeer::fromHex(okRest(reply), opened, sizeof(opened), &openedLen))) || (openedLen != simsession::kSealPlainBytes)) {
            return stop("核对业务会话号", error);
        }
        say("收到业务 " + std::string(reinterpret_cast<const char *>(opened + simsession::kSessionIdBytes), 5));

        unsigned char logoutPlain[simsession::kSealPlainBytes];  // 注销正文：前 16 字节会话号，后面补 0
        fillBody(logoutPlain, gotSession, simsession::kSessionIdBytes);
        if (!(simsession::seal(displayKeys[desk], logoutPlain, message))) {
            return stop("密封登出", "失败");
        }
        if (!(host.command("OPEN " + slot + " aes " + loginpeer::toHex(message, simsession::kMaxMessageBytes), &reply,
                          &error))) {
            return stop("解开登出", error);
        }
        if ((!(loginpeer::fromHex(okRest(reply), opened, sizeof(opened), &openedLen))) || (openedLen != simsession::kSealPlainBytes)) {
            return stop("核对登出会话号", error);
        }
        say("主机核对会话号 " + hexId(opened));
        // FORGET：让主机从它自己进程的表里删掉这个会话号。成功时回 1。
        if ((!(host.command("FORGET " + loginpeer::toHex(opened, simsession::kSessionIdBytes), &reply, &error))) || (okRest(reply) != "1")) {
            return stop("删除会话号", error);
        }
        unsigned char ackPlain[simsession::kSealPlainBytes];  // 登出应答正文。第一个字节 1 表示成功，后面补 0
        const unsigned char ackOk = 1;                        // 注销成功标志
        fillBody(ackPlain, &ackOk, 1);
        // SEAL：让主机密封登出应答。明文必须是 128 字节。
        if (!(host.command("SEAL " + slot + " aes " + loginpeer::toHex(ackPlain, simsession::kSealPlainBytes), &reply, &error))) {
            return stop("密封登出应答", error);
        }
        if ((!(loginpeer::fromHex(okRest(reply), message, sizeof(message), &messageLen))) || (messageLen != simsession::kMaxMessageBytes)) {
            return stop("密封登出应答", error);
        }
        if (!(simsession::open(displayKeys[desk], message, opened))) {
            return stop("解开登出应答", "失败");
        }
        // 显控单独运行。注销应答成功后调用 forgetSession。主机进程里的表是另一份。
        simsession::forgetSession(gotSession);
        if (simsession::sessionExists(gotSession)) {
            return stop("删除会话号", error);
        }
        for (std::size_t i = 0; i < simsession::kSessionIdBytes; ++i) {
            gotSession[i] = 0;
        }  // 清掉本函数里保存的会话号
        say("注销完成，会话号已从库里删掉");
    }
    return true;
}

/**
 * @brief 示例二。登录时把正文算法换成调用方自己的 Cipher。
 * @return 用同一算法密封并解开时返回 true。
 *
 * 这个示例只走到主机解开登录、取回用户名，不继续签发会话号。
 */
bool exampleCustomCipher(void) {
    say("示例二：登录时改用自己的加密算法");
    XorCipher xorCipher;  // 替换默认算法的对象。sealLogin 的最后一个参数传入它
    std::string error;    // 失败原因
    loginpeer::PeerProcess host;  // 再启动一个主机对端。上一个示例结束时那个进程已经关掉
    if (!(startHost(&host, &error))) {
        return stop("启动主机", error);
    }
    std::string reply;  // 对端回答
    if (!(host.command("MAKEKEYS", &reply, &error))) {
        return stop("生成钥匙", error);
    }  // 这次不写文件，只在主机进程里生成
    std::string publicPem;  // 主机新生成的公钥
    if ((!(loginpeer::fromHex(okRest(reply), &publicPem))) || (publicPem.empty())) {
        return stop("读取公钥", error);
    }

    unsigned char message[simsession::kLoginMessageBytes];  // 用替换算法封好的 161 字节登录报文
    unsigned char displayKey[simsession::kKeyBytes];        // 显控留下的会话密钥。这个示例后面不再使用
    if (!(simsession::sealLogin(publicPem, "u", "p", message, displayKey, &error, &xorCipher))) {
        return stop("密封登录", error);
    }
    // LOGIN 里的 xor 告诉主机对端：解开时也用同一套替换算法。0 表示用第 0 组会话槽。
    if (!(host.command("LOGIN xor " + loginpeer::toHex(message, simsession::kLoginMessageBytes) + " 0", &reply, &error))) {
        return stop("解开登录", error);
    }
    std::size_t at = 0;                      // 解析回答的位置
    const std::string rest = okRest(reply);  // 去掉 OK 后的内容
    std::string username;                    // 主机按替换算法解开得到的用户名
    if (!(loginpeer::fromHex(nextToken(rest, &at), &username))) {
        return stop("解开登录", error);
    }
    say("按换成的算法解开，用户名 " + username);
    return true;
}

}  // namespace

/**
 * @brief 显控示例入口。
 * @return 两个示例都成功时返回 0。任一个失败时返回 1。
 */
int main(void) {
    setupConsoleUtf8();
    if (!(exampleTwoDisplays())) {
        return 1;
    }  // 示例一：默认算法，两台显控走完登录、业务、注销
    if (!(exampleCustomCipher())) {
        return 1;
    } // 示例二：换成自己的正文算法，只验证能解开用户名
    say("两个示例都走完了。");
    return 0;
}
