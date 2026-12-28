/**
 * @file main.cpp
 * @brief 主机登录用法示例。只包含 HostLogin.h，只链主机库。
 *
 * 本程序扮演主机。显控步骤在另一个进程 test_login_display_peer 里，那个进程只包含 Login.h。
 * 两边用管道传一行命令，报文放在命令里，按十六进制传递。库本身不发送。
 * 库不判断口令对不对。核对完由主机清掉口令。
 */

#include "simsession/HostLogin.h"  // 主机侧：openLogin、sealLoginAck、seal、open、sessionExists、forgetSession

#include "LoginPeer.h"  // 启动对端进程，并用管道发命令
#include "TestFs.h"     // 创建临时目录，用来放主机钥匙文件

#include <cstring>   // memcpy、memset
#include <fstream>   // 查看私钥文件在不在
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
 * @param step 失败的步骤名，例如“解开登录”。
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
 * 显控对端看到命令里的 xor 时，也用同一套异或和标签。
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
 * @brief 示例一。主机接待两台显控，各走一次登录、业务和注销。
 * @return 两台都走完返回 true。中途失败返回 false。
 *
 * 本进程只调用主机库。显控的密封登录、解开应答、密封业务和注销，都通过 display.command 交给对端进程。
 */
bool exampleTwoDisplays(void) {
    std::string error;  // 某一步失败时，库或对端写在这里的原因
    say("示例一：主机解开登录，签发会话号，再收业务和注销");

    const std::string dir = acctest::makeTempDir("loginhost");  // 临时目录，用来放这台主机的钥匙文件
    const std::string keyPath = dir + "/host_key.pem";          // 私钥文件路径。解开登录要用私钥
    const std::string pubPath = dir + "/host_pub.pem";          // 公钥文件路径。公钥要交给显控
    say("钥匙目录 " + dir);

    std::string privatePem;  // 主机私钥的 PEM 文本。只留在本进程，不发给显控
    std::string publicPem;   // 主机公钥的 PEM 文本。发给显控，用来密封登录
    std::ifstream keyFile(keyPath.c_str(), std::ios::binary);  // 用来判断私钥文件是否已经存在
    if (keyFile.good()) {
        keyFile.close();  // 确认文件在之后就关掉，真正读取交给 loadPrivatePemFile
        if (!(simsession::loadPrivatePemFile(keyPath, &privatePem, &publicPem, &error))) {
            return stop("读取私钥", error);
        }
        say("私钥文件已在，直接读取");
    } else {
        if (!(simsession::generateKeyPair(&privatePem, &publicPem, &error))) {
            return stop("生成钥匙", error);
        }
        if (!(simsession::savePemFile(keyPath, privatePem, &error))) {
            return stop("保存私钥", error);
        }
        if (!(simsession::savePemFile(pubPath, publicPem, &error))) {
            return stop("保存公钥", error);
        }
        say("没有私钥文件，生成后写成 PEM");
    }

    loginpeer::PeerProcess display;  // 显控对端进程。构造时还没启动，析构时会发 QUIT 并关掉
    if (!(display.start(loginpeer::siblingExe("test_login_display_peer"), &error))) {
        return stop("启动显控", error);
    }

    const char *userNames[2] = {"operator", "planner"};    // 两台显控的用户名
    const char *passwords[2] = {"secret", "secret-2"};     // 两台显控的口令。主机解开后再和这里核对
    unsigned char hostKeys[2][simsession::kKeyBytes];      // 每台显控对应的 32 字节会话密钥。openLogin 写出
    unsigned char sessionIds[2][simsession::kSessionIdBytes];  // 主机为每台显控签发的 16 字节会话号
    unsigned char message[simsession::kLoginMessageBytes]; // 从对端收回、或主机自己封好的报文字节。登录报文最长，按 161 字节准备
    std::size_t messageLen = 0;                            // message 里实际有效的字节数
    unsigned char opened[simsession::kSealPlainBytes];     // 主机解开后的 128 字节正文

    for (int desk = 0; desk < 2; ++desk) {  // desk 为 0 是第一台，为 1 是第二台
        say(std::string("---- ") + userNames[desk] + " ----");
        const std::string slot = desk == 0 ? "0" : "1";  // 告诉显控对端把这次会话放在第几组，0 或 1
        std::string reply;  // 对端回的一整行，成功时以 OK 开头
        // SEALLOGIN：让显控对端用公钥、用户名、口令做出 161 字节登录报文。aes 表示用默认算法。
        if (!(display.command("SEALLOGIN " + slot + " aes " + loginpeer::toHex(publicPem) + " " +
                                 loginpeer::toHex(userNames[desk]) + " " + loginpeer::toHex(passwords[desk]),
                             &reply, &error))) {
            return stop("密封登录", error);
        }
        std::size_t at = 0;                    // 解析对端回答时的当前位置
        const std::string sealed = okRest(reply);  // 去掉 OK 之后，剩下登录报文和显控会话密钥的十六进制
        if ((!(loginpeer::fromHex(nextToken(sealed, &at), message, sizeof(message), &messageLen))) || (messageLen != simsession::kLoginMessageBytes)) {
            return stop("密封登录", error);
        }
        say("登录报文 " + std::to_string(messageLen) + " 字节，前面是临时公钥，后面是登录密文");

        std::string username;  // 解开登录后得到的用户名
        std::string password;  // 解开登录后得到的口令。核对完要清掉
        if (!(simsession::openLogin(privatePem, message, &username, &password, hostKeys[desk], &error))) {
            return stop("解开登录", error);
        }
        say("解开得到用户名 " + username);
        if ((username != userNames[desk]) || (password != passwords[desk])) {
            password.clear();
            say("口令不对，不签发会话号");
            return false;
        }
        password.clear();  // 口令已经核对完，不再留在这个字符串里

        if (!(simsession::makeSessionId(sessionIds[desk], &error))) {
            return stop("生成会话号", error);
        }
        if (simsession::sessionExists(sessionIds[desk])) {
            return stop("会话号提前记下了", error);
        }  // 签发前表里还不该有
        // true 表示接受登录。sealLoginAck 成功后，库把会话号记进本进程的表。
        if (!(simsession::sealLoginAck(hostKeys[desk], true, sessionIds[desk], message, &error))) {
            return stop("密封登录应答", error);
        }
        if (!(simsession::sessionExists(sessionIds[desk]))) {
            return stop("记下会话号", error);
        }
        // OPENACK：把登录应答交给显控对端解开。对端成功后会在它自己的进程里记下会话号。
        if (!(display.command("OPENACK " + slot + " aes " + loginpeer::toHex(message, simsession::kMaxLoginAckCipherBytes),
                             &reply, &error))) {
            return stop("解开登录应答", error);
        }
        say("登录完成，会话号 " + hexId(sessionIds[desk]) + "。库已记下");

        unsigned char pingBody[simsession::kSessionIdBytes + 5];  // 业务实际内容：前 16 字节会话号，后面 5 字节 ping1 或 ping2
        for (std::size_t i = 0; i < simsession::kSessionIdBytes; ++i) {
            pingBody[i] = sessionIds[desk][i];
        }
        pingBody[simsession::kSessionIdBytes + 0] = 'p';
        pingBody[simsession::kSessionIdBytes + 1] = 'i';
        pingBody[simsession::kSessionIdBytes + 2] = 'n';
        pingBody[simsession::kSessionIdBytes + 3] = 'g';
        pingBody[simsession::kSessionIdBytes + 4] = static_cast<unsigned char>('1' + desk);  // 第一台是 ping1，第二台是 ping2
        unsigned char payload[simsession::kSealPlainBytes];  // 送给对端 seal 的 128 字节正文。后面不够的补 0
        fillBody(payload, pingBody, sizeof(pingBody));
        // SEAL：让显控对端密封业务正文。
        if (!(display.command("SEAL " + slot + " aes " + loginpeer::toHex(payload, sizeof(payload)), &reply, &error))) {
            return stop("密封业务", error);
        }
        if ((!(loginpeer::fromHex(okRest(reply), message, sizeof(message), &messageLen))) || (messageLen != simsession::kMaxMessageBytes)) {
            return stop("密封业务", error);
        }
        if (!(simsession::open(hostKeys[desk], message, opened))) {
            return stop("解开业务", "失败");
        }
        if (!(simsession::sessionExists(opened))) {
            return stop("核对业务会话号", error);  // 明文开头的 16 字节必须是还在表里的会话号
        }
        say("收到业务 " + std::string(reinterpret_cast<const char *>(opened + simsession::kSessionIdBytes), 5));

        unsigned char logoutPlain[simsession::kSealPlainBytes];  // 注销正文：前 16 字节会话号，后面补 0
        fillBody(logoutPlain, sessionIds[desk], simsession::kSessionIdBytes);
        // SEAL：让显控对端密封注销。明文必须是 128 字节。
        if (!(display.command("SEAL " + slot + " aes " + loginpeer::toHex(logoutPlain, sizeof(logoutPlain)),
                             &reply, &error))) {
            return stop("密封登出", error);
        }
        if ((!(loginpeer::fromHex(okRest(reply), message, sizeof(message), &messageLen))) || (messageLen != simsession::kMaxMessageBytes)) {
            return stop("密封登出", error);
        }
        if (!(simsession::open(hostKeys[desk], message, opened))) {
            return stop("解开登出", "失败");
        }
        if (!(simsession::sessionExists(opened))) {
            return stop("核对登出会话号", error);
        }
        say("主机核对会话号 " + hexId(opened));
        if (!(simsession::forgetSession(opened))) {
            return stop("删除会话号", error);
        }  // 主机从自己进程的表里删掉
        const unsigned char ackOk = 1;                        // 登出应答的成功标志。1 表示注销成功
        unsigned char ackPlain[simsession::kSealPlainBytes];  // 登出应答正文。第一个字节是成功标志，后面补 0
        fillBody(ackPlain, &ackOk, 1);
        if (!(simsession::seal(hostKeys[desk], ackPlain, message))) {
            return stop("密封登出应答", "失败");
        }
        // OPEN：把登出应答交给显控对端解开。
        if (!(display.command("OPEN " + slot + " aes " + loginpeer::toHex(message, simsession::kMaxMessageBytes), &reply,
                             &error))) {
            return stop("解开登出应答", error);
        }
        // FORGET：让显控对端也删掉它自己进程里的会话号。这里不检查返回值，示例一前面的步骤已经走完。
        display.command("FORGET " + loginpeer::toHex(sessionIds[desk], simsession::kSessionIdBytes), &reply, &error);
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
    XorCipher xorCipher;     // 替换默认算法的对象。openLogin 的最后一个参数传入它
    std::string error;       // 失败原因
    std::string privatePem;  // 这次新生成的主机私钥
    std::string publicPem;   // 这次新生成的主机公钥，交给显控对端
    if (!(simsession::generateKeyPair(&privatePem, &publicPem, &error))) {
        return stop("生成钥匙", error);
    }

    loginpeer::PeerProcess display;  // 再启动一个显控对端。上一个示例结束时那个进程已经关掉
    if (!(display.start(loginpeer::siblingExe("test_login_display_peer"), &error))) {
        return stop("启动显控", error);
    }
    std::string reply;  // 对端回答
    // SEALLOGIN 里的 xor 告诉显控对端：密封时用同一套替换算法。0 表示用第 0 组会话槽。
    if (!(display.command("SEALLOGIN 0 xor " + loginpeer::toHex(publicPem) + " " + loginpeer::toHex("u") + " " +
                             loginpeer::toHex("p"),
                         &reply, &error))) {
        return stop("密封登录", error);
    }
    unsigned char message[simsession::kLoginMessageBytes];  // 显控对端封好的 161 字节登录报文
    std::size_t messageLen = 0;                             // 登录报文长度，必须正好是 161
    std::size_t at = 0;                                     // 解析回答的位置
    const std::string sealed = okRest(reply);               // 去掉 OK 后的登录报文
    if ((!(loginpeer::fromHex(nextToken(sealed, &at), message, sizeof(message), &messageLen))) || (messageLen != simsession::kLoginMessageBytes)) {
        return stop("密封登录", error);
    }
    std::string username;                     // 解开得到的用户名
    std::string password;                     // 解开得到的口令。这个示例打印用户名后清掉
    unsigned char hostKey[simsession::kKeyBytes];  // 主机得到的会话密钥。这个示例后面不再使用
    if (!(simsession::openLogin(privatePem, message, &username, &password, hostKey, &error, &xorCipher))) {
        return stop("解开登录", error);
    }
    say("按换成的算法解开，用户名 " + username);
    password.clear();
    return true;
}

}  // namespace

/**
 * @brief 主机示例入口。
 * @return 两个示例都成功时返回 0。任一个失败时返回 1。
 */
int main(void) {
    setupConsoleUtf8();
    if (!(exampleTwoDisplays())) {
        return 1;
    }   // 示例一：默认算法，两台显控走完登录、业务、注销
    if (!(exampleCustomCipher())) {
        return 1;
    }  // 示例二：换成自己的正文算法，只验证能解开用户名
    say("两个示例都走完了。");
    return 0;
}
