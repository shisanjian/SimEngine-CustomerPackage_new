/**
 * @file main.cpp
 * @brief 显控对端。只包含 Login.h，按命令调用显控库。
 *
 * 主机程序不能再链显控库，所以主机验收和主机示例把显控步骤放到这个进程里。
 * 本进程从标准输入读一行命令，做完后往标准输出回一行。主机示例用管道连到这里。
 * 库本身不发送。报文由调用方放进命令，按十六进制传递。
 */

#include "simsession/Login.h"  // 显控侧：sealLogin、openLoginAck、seal、open、sessionExists、forgetSession

#include "LoginPeer.h"  // toHex、fromHex、replyOk、replyErr、readLine

#include <cstdio>   // printf、fflush
#include <cstring>  // memcpy、memset
#include <string>

namespace {

/**
 * @brief 自己的正文算法示例。明文多长就处理多长，末尾加 16 字节标签。
 *
 * 钥匙协商不经过这个类。key 和 iv 是接口要求的参数，这个示例不用它们。
 * 主机示例命令里写 xor 时，主机那边也用同一套异或和标签。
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

XorCipher g_xor;                                      // 替换算法的全局对象。命令里写 xor 时传给库
unsigned char g_keys[2][simsession::kKeyBytes];       // 两台显控各自留下的 32 字节会话密钥。下标 0 是第一台，1 是第二台
unsigned char g_ids[2][simsession::kSessionIdBytes];  // 两台显控各自从登录应答里取出的 16 字节会话号

/**
 * @brief 按命令里的算法名字选出 Cipher。
 * @param name 命令里的算法词。写成 xor 时用替换算法，写成 aes 或其他时用库的默认算法。
 * @return xor 时返回 g_xor。其余情况返回空指针，库就用默认算法。
 */
simsession::Cipher *cipherOf(const std::string &name) { return name == "xor" ? &g_xor : nullptr; }

/**
 * @brief 从一行文字里取出下一个以空格分隔的词。
 * @param line 整行命令。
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
 * @brief 把命令里的槽位文字变成数组下标。
 * @param text 命令里的槽位，示例写成 0 或 1。
 * @return 文字是 1 时返回 1。其余情况返回 0。
 *
 * 本进程同时记住两台显控。slot 为 0 时用 g_keys[0]、g_ids[0]，为 1 时用第二组。
 * 主机示例第一台发 0，第二台发 1，这样两台的会话密钥和会话号不会互相覆盖。
 */
int slotOf(const std::string &text) { return text == "1" ? 1 : 0; }

/**
 * @brief 处理主机发来的一行命令，并回一行结果。
 * @param line 一整行命令。第一个词是命令名，后面是空格分开的参数。
 *
 * 成功时回 OK，失败时回 ERR。报文、公钥、明文都按十六进制放在命令里。
 */
void handle(const std::string &line) {
    std::size_t at = 0;                      // 当前读到命令的哪个位置。nextToken 会往后挪
    const std::string cmd = nextToken(line, &at);  // 第一个词，例如 SEALLOGIN、OPENACK
    std::string error;                       // 库失败时写在这里的原因
    if (cmd == "SEALLOGIN") {
        // 命令格式：SEALLOGIN 槽位 算法 公钥 用户名 口令。后面三项都是十六进制。
        // nextToken 取出槽位文字，slotOf 把它变成 0 或 1，用来选 g_keys 的哪一组。
        const int slot = slotOf(nextToken(line, &at));
        const std::string cipherName = nextToken(line, &at);  // aes 用默认算法，xor 用上面的替换算法
        std::string publicPem;  // 主机公钥的 PEM 文本。sealLogin 用它算出会话密钥
        std::string username;   // 登录用户名
        std::string password;   // 登录口令
        if ((!(loginpeer::fromHex(nextToken(line, &at), &publicPem))) || (!(loginpeer::fromHex(nextToken(line, &at), &username))) || (!(loginpeer::fromHex(nextToken(line, &at), &password)))) {
            loginpeer::replyErr("登录参数不对");
            return;
        }
        unsigned char message[simsession::kLoginMessageBytes];  // sealLogin 写下的 161 字节登录报文
        // sealLogin 一次做完握手和登录。会话密钥写进 g_keys[slot]，本进程后面解开应答、密封业务都用它。
        if (!(simsession::sealLogin(publicPem, username, password, message, g_keys[slot], &error, cipherOf(cipherName)))) {
            loginpeer::replyErr(error);
            return;
        }
        // 把 161 字节登录报文和这台显控的会话密钥交回主机示例。主机示例用前一项解开登录。
        loginpeer::replyOk(loginpeer::toHex(message, simsession::kLoginMessageBytes) + " " +
                           loginpeer::toHex(g_keys[slot], simsession::kKeyBytes));
        return;
    }
    if (cmd == "OPENACK") {
        // 命令格式：OPENACK 槽位 算法 登录应答报文。
        const int slot = slotOf(nextToken(line, &at));          // 用哪一台显控留下的会话密钥
        const std::string cipherName = nextToken(line, &at);    // 必须和密封应答时相同
        unsigned char frame[simsession::kMaxLoginAckCipherBytes];  // 主机封好的 45 字节登录应答
        std::size_t frameLen = 0;                                  // 应答实际字节数，必须正好是 45
        if ((!(loginpeer::fromHex(nextToken(line, &at), frame, sizeof(frame), &frameLen))) || (frameLen != simsession::kMaxLoginAckCipherBytes)) {
            loginpeer::replyErr("报文不对");
            return;
        }
        bool ok = false;         // 应答里的成功标志。true 表示主机接受了登录
        // openLoginAck 用 g_keys[slot] 解开应答。接受时把会话号写进 g_ids[slot]，库同时记进本进程的表。
        if (!(simsession::openLoginAck(g_keys[slot], frame, &ok, g_ids[slot], &error, cipherOf(cipherName)))) {
            loginpeer::replyErr(error);
            return;
        }
        // 回给主机：成功标志、会话号。1 表示接受，0 表示拒绝。
        loginpeer::replyOk(std::string(ok ? "1" : "0") + " " +
                           loginpeer::toHex(g_ids[slot], simsession::kSessionIdBytes));
        return;
    }
    if (cmd == "OPEN") {
        // 命令格式：OPEN 槽位 算法 报文。用来解开主机发来的业务或登出应答。
        const int slot = slotOf(nextToken(line, &at));        // 用哪一台显控的会话密钥
        const std::string cipherName = nextToken(line, &at);  // 必须和密封时相同
        unsigned char frame[simsession::kMaxMessageBytes];    // 收到的固定长度密文
        std::size_t frameLen = 0;                             // 帧的实际字节数，必须正好是 kMaxMessageBytes
        if ((!(loginpeer::fromHex(nextToken(line, &at), frame, sizeof(frame), &frameLen))) || (frameLen != simsession::kMaxMessageBytes)) {
            loginpeer::replyErr("报文不对");
            return;
        }
        unsigned char plain[simsession::kSealPlainBytes];     // 解开后的 128 字节正文
        (void)cipherName;                                     // seal / open 固定用默认算法，命令里的算法名不再传入
        if (!(simsession::open(g_keys[slot], frame, plain))) {
            loginpeer::replyErr("解开失败");
            return;
        }
        loginpeer::replyOk(loginpeer::toHex(plain, simsession::kSealPlainBytes));
        return;
    }
    if (cmd == "SEAL") {
        // 命令格式：SEAL 槽位 算法 明文。用来密封业务或注销。明文必须正好 128 字节。
        const int slot = slotOf(nextToken(line, &at));        // 用哪一台显控的会话密钥
        const std::string cipherName = nextToken(line, &at);  // 命令里仍带着算法名，seal 不再使用
        unsigned char plain[simsession::kSealPlainBytes];     // 要密封的 128 字节正文
        std::size_t plainLen = 0;                             // 明文实际字节数，必须正好是 128
        if ((!(loginpeer::fromHex(nextToken(line, &at), plain, sizeof(plain), &plainLen))) || (plainLen != simsession::kSealPlainBytes)) {
            loginpeer::replyErr("明文不对");
            return;
        }
        unsigned char message[simsession::kMaxMessageBytes];  // 密封后的固定长度密文
        (void)cipherName;                                     // seal 固定用默认算法
        if (!(simsession::seal(g_keys[slot], plain, message))) {
            loginpeer::replyErr("密封失败");
            return;
        }
        loginpeer::replyOk(loginpeer::toHex(message, simsession::kMaxMessageBytes));
        return;
    }
    if (cmd == "EXISTS") {
        // 命令格式：EXISTS 会话号。查询这个号还在不在本进程的表里。
        unsigned char id[simsession::kSessionIdBytes];  // 要查询的 16 字节会话号
        std::size_t n = 0;                              // 实际解出的字节数，必须正好是 16
        if ((!(loginpeer::fromHex(nextToken(line, &at), id, sizeof(id), &n))) || (n != simsession::kSessionIdBytes)) {
            loginpeer::replyErr("会话号不对");
            return;
        }
        loginpeer::replyOk(simsession::sessionExists(id) ? "1" : "0");  // 1 表示还在，0 表示不在
        return;
    }
    if (cmd == "FORGET") {
        // 命令格式：FORGET 会话号。登出后从本进程的表里删掉这个号。
        unsigned char id[simsession::kSessionIdBytes];  // 要删除的 16 字节会话号
        std::size_t n = 0;                              // 实际解出的字节数，必须正好是 16
        if ((!(loginpeer::fromHex(nextToken(line, &at), id, sizeof(id), &n))) || (n != simsession::kSessionIdBytes)) {
            loginpeer::replyErr("会话号不对");
            return;
        }
        loginpeer::replyOk(simsession::forgetSession(id) ? "1" : "0");  // 1 表示刚才还在并且已删掉
        return;
    }
    loginpeer::replyErr("不认识的命令");
}

}  // namespace

/**
 * @brief 显控对端入口。
 * @return 正常退出时返回 0。
 *
 * 启动后先打印 READY，告诉主机示例本进程已经可以收命令。
 * 然后一行一行读标准输入。收到 QUIT 就结束。空行忽略。
 */
int main(void) {
    (void)std::printf("READY\n");  // 主机示例的 start 会等到这一行
    (void)std::fflush(stdout);     // 立刻送出，避免卡在缓冲区里
    std::string line;        // 刚读到的一行命令
    while (loginpeer::readLine(&line)) {
        if (line == "QUIT") {
            break;
        }     // 主机示例结束时发 QUIT
        if (!(line.empty())) {
            handle(line);
        }
    }
    return 0;
}
