#pragma once

/**
 * @file HostLogin.h
 * @brief 主机使用的登录函数。不放进给显控的安装包，也不包含显控的 Login.h。
 *
 * 这些函数不保存私钥和会话密钥。私钥 PEM 由主机自己留着，调用时传进来。
 * 接受登录时，sealLoginAck 把会话号记进本进程的表，之后用 sessionExists 查询。
 * 业务和注销的密封、解开也在本文件。显控的 sealLogin、openLoginAck 不在本文件。
 * 库不发送，也不组通信帧。加密后的报文都是固定长度，调用方按对应长度准备数组。
 * 业务、注销的 seal / open：正文固定 128 字节，密文固定 156 字节。算法用默认的。
 *
 * 本文件给主机单独包含。不要和 Login.h 放进同一个源文件，两边都有同一组常量和默认参数。
 */

#include "simsession/Cipher.h"

#include <cstddef>
#include <string>

namespace simsession {

constexpr std::size_t kUserNameMaxBytes = 32;  ///< 用户名最长字节数。
constexpr std::size_t kPasswordMaxBytes = 32;  ///< 口令最长字节数。

/** @brief 登录明文固定字节数。用户名、口令按实际长度写入后，后面补 0。 */
constexpr std::size_t kLoginPlainBytes = 2 + kUserNameMaxBytes + 2 + kPasswordMaxBytes;

/** @brief 登录密文固定字节数。内容是 IV、加密后的 68 字节明文、标签。 */
constexpr std::size_t kMaxLoginCipherBytes = kIvBytes + kLoginPlainBytes + kTagBytes;

/** @brief 登录报文固定字节数。前 65 字节是临时公钥，后 96 字节是登录密文。 */
constexpr std::size_t kLoginMessageBytes = kPublicKeyBytes + kMaxLoginCipherBytes;

/** @brief 登录应答明文固定字节数。1 字节是否接受，后面 16 字节会话号。拒绝时会话号位置补 0。 */
constexpr std::size_t kLoginAckPlainBytes = 1 + kSessionIdBytes;

/** @brief 登录应答密文固定字节数。内容是 IV、加密后的应答明文、标签。数组按这个长度准备。 */
constexpr std::size_t kMaxLoginAckCipherBytes = kIvBytes + kLoginAckPlainBytes + kTagBytes;

/** @brief 业务或注销正文固定字节数。调用方准备满这一段，不够的后面补 0。 */
constexpr std::size_t kSealPlainBytes = 128;

/** @brief 业务或注销密文固定字节数。内容是 IV、加密后的固定明文、标签。数组按这个长度准备。 */
constexpr std::size_t kMaxMessageBytes = kIvBytes + kSealPlainBytes + kTagBytes;

/**
 * @brief 用会话密钥密封一段固定长度正文。算法用默认的。
 * @param sessionKey 调用方保存的 32 字节会话密钥。不能为空指针。
 * @param plain 128 字节正文。不能为空指针。不够的后面由调用方补 0。
 * @param message 调用方准备的数组，写下 156 字节密文。不能为空指针。
 * @return 密文写好时返回 true。没有密钥、没有数组或加密失败时返回 false。
 */
SIMSESSION_API bool seal(const unsigned char sessionKey[kKeyBytes], const unsigned char plain[kSealPlainBytes],
                        unsigned char message[kMaxMessageBytes]);

/**
 * @brief 解开 seal 写出的密文。库不解释正文。会话号还在不在要另调 sessionExists。
 * @param sessionKey 调用方保存的 32 字节会话密钥。不能为空指针。
 * @param message 收到的 156 字节密文。不能为空指针。
 * @param plain 调用方准备的数组，写下 128 字节正文。不能为空指针。
 * @return 密文解开时返回 true。没有密钥、没有数组、密钥不对或标签不符时返回 false。
 */
SIMSESSION_API bool open(const unsigned char sessionKey[kKeyBytes], const unsigned char message[kMaxMessageBytes],
                        unsigned char plain[kSealPlainBytes]);

/**
 * @brief 查询这个会话号是否还在本进程的表里。
 *
 * 表在库内部。调用方只查询，不直接接触保存会话号的变量。
 * @param sessionId 16 字节会话号。不是以 0 结尾的字符串。空指针当作不存在。
 * @return 表里有这 16 字节时返回 true。没记过、已经删除或传入空指针时返回 false。
 */
SIMSESSION_API bool sessionExists(const unsigned char sessionId[kSessionIdBytes]);

/**
 * @brief 从本进程的表里删掉这个会话号。
 *
 * 登出被接受后调用。删掉会话号不会停止仿真。本来就没有时返回 false，不会当成错误去改别的号。
 * @param sessionId 要删除的 16 字节会话号。空指针直接返回 false。
 * @return 刚才还在并且已经删掉时返回 true。本来就没有或传入空指针时返回 false。
 */
SIMSESSION_API bool forgetSession(const unsigned char sessionId[kSessionIdBytes]);

/**
 * @brief 生成一对长期钥匙，写成 PEM 文本返回。
 *
 * 主机自己把两段文字存到文件。私钥不要发给显控。公钥交给显控安装，不要放进登录密文。
 * @param privatePem 写出私钥 PEM。不能为空指针。调用方保存，库不留副本。
 * @param publicPem 写出公钥 PEM。不能为空指针。
 * @param error 失败时写入原因。可以为空指针。
 * @return 两段 PEM 都写好时返回 true。生成失败时返回 false，两个输出会被清空。
 */
SIMSESSION_API bool generateKeyPair(std::string *privatePem, std::string *publicPem, std::string *error);

/**
 * @brief 从私钥 PEM 文件读回文本，并导出对应的公钥文本。
 * @param path 私钥文件路径。文件已在时用它，不要再调用 generateKeyPair，否则公钥对不上。
 * @param privatePem 写出文件里的私钥 PEM。不能为空指针。
 * @param publicPem 写出从这把私钥导出的公钥 PEM。不能为空指针。
 * @param error 失败时写入原因。可以为空指针。
 * @return 私钥能读并且公钥能导出时返回 true。文件打不开或内容不是私钥时返回 false。
 */
SIMSESSION_API bool loadPrivatePemFile(const std::string &path, std::string *privatePem,
                                       std::string *publicPem, std::string *error);

/**
 * @brief 把一段 PEM 文本写到文件。
 * @param path 目标路径。父目录须已存在。已有文件会被覆盖。
 * @param pem 要写入的 PEM 文本，私钥或公钥都可以。
 * @param error 失败时写入原因。可以为空指针。
 * @return 文件写完时返回 true。路径打不开或写出失败时返回 false。
 */
SIMSESSION_API bool savePemFile(const std::string &path, const std::string &pem, std::string *error);

/**
 * @brief 生成 16 字节随机会话号。
 *
 * 只写到 out。这时还没有记入会话表，要等 sealLoginAck 接受成功。库不把这个号绑到连接对象上。
 * @param out 写出 16 字节。不能为空指针。不是以 0 结尾的字符串。
 * @param error 失败时写入原因。可以为空指针。
 * @return 16 字节写好时返回 true。没有输出缓冲区或随机数失败时返回 false。
 */
SIMSESSION_API bool makeSessionId(unsigned char out[kSessionIdBytes], std::string *error);

/**
 * @brief 解开显控送来的 161 字节登录报文。
 *
 * 与显控的 sealLogin 是同一次登录。口令对不对由主机判断，库不分配角色。
 * 报文前 65 字节是临时公钥，后 96 字节是登录密文。
 * @param hostPrivatePem 主机自己保存的私钥文本。
 * @param message 161 字节登录报文。不能为空指针。长度须为 kLoginMessageBytes。
 * @param username 写出用户名。不能为空指针。
 * @param password 写出口令。不能为空指针。用完由主机清掉。
 * @param sessionKey 写出和显控相同的 32 字节会话密钥。主机自己保存。不能为空指针。
 * @param error 失败时写入原因。可以为空指针。
 * @param cipher 须与显控 sealLogin 相同。空指针用 AES-256-GCM。
 * @return 报文解开并且用户名、口令格式正确时返回 true。密钥不对或字段无效时返回 false。
 */
SIMSESSION_API bool openLogin(const std::string &hostPrivatePem, const unsigned char message[kLoginMessageBytes],
                              std::string *username, std::string *password, unsigned char sessionKey[kKeyBytes],
                              std::string *error, Cipher *cipher = nullptr);

/**
 * @brief 密封登录应答。
 * @param sessionKey openLogin 交给主机保存的 32 字节会话密钥。不能为空指针。
 * @param ok true 表示接受这次登录，false 表示拒绝。
 * @param sessionId 接受时必须是 16 字节，并写进应答。密封成功后库记下这个号。拒绝时传空指针，不记。
 * @param message 调用方准备的数组，写下 45 字节应答密文。不能为空指针。长度须为 kMaxLoginAckCipherBytes。
 * @param error 失败时写入原因。可以为空指针。
 * @param cipher 须与显控解开应答时相同。空指针用 AES-256-GCM。
 * @return 应答写好时返回 true。没有密钥或接受时缺会话号时返回 false。
 */
SIMSESSION_API bool sealLoginAck(const unsigned char sessionKey[kKeyBytes], bool ok,
                                 const unsigned char sessionId[kSessionIdBytes],
                                 unsigned char message[kMaxLoginAckCipherBytes], std::string *error,
                                 Cipher *cipher = nullptr);

}  // namespace simsession
