#pragma once

/**
 * @file Login.h
 * @brief 显控使用的登录函数。主机侧函数不在本文件，而在 HostLogin.h。
 *
 * 握手和用户名、口令在 sealLogin 里一次完成。调用方自己保存返回的 32 字节会话密钥。
 * openLoginAck 成功时，库把 16 字节会话号记进本进程的表。登出后调用 forgetSession 删掉。
 * 库不发送，也不组通信帧。加密后的报文都是固定长度，调用方按对应长度准备数组。
 *
 * 登录时 sealLogin 写出 161 字节：
 *   1. 前 65 字节是临时公钥。主机要先看到它，才能算出同一把会话密钥。
 *   2. 后 96 字节是登录密文：12 字节 IV | 加密后的 68 字节明文 | 16 字节标签。
 * 明文按实际长度写入用户名、口令，后面补 0 到 68 字节。
 * 用户名最长 32 字节，口令最长 32 字节。按字节计算，不是按字数。
 * 登录应答固定 45 字节。业务、注销的 seal / open：正文固定 128 字节，密文固定 156 字节。
 * 登录明文按实际内容写入，后面补 0，再加密。登录应答只带是否接受和会话号。
 * 业务或注销的正文由调用方准备满 128 字节，不够的后面补 0。
 *
 * 顺序：
 *   1. sealLogin。得到 161 字节登录报文，以及自己要留下的会话密钥。
 *   2. 收到主机应答后 openLoginAck。成功时写出 16 字节会话号，并在本进程记下。
 *   3. 之后用这把会话密钥调用 seal / open。
 *
 * 本文件给显控单独包含。不要和 HostLogin.h 放进同一个源文件，两边都有同一组常量和默认参数。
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

/** @brief 登录报文固定字节数。前 65 字节是临时公钥，后 96 字节是登录密文。数组按这个长度准备。 */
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
 * @brief 一次完成握手和登录密封。
 * @param hostPublicPem 部署时拿到的主机公钥文本。不要从网络上现收这份 PEM。
 * @param username 登录界面的用户名，1 到 32 字节。
 * @param password 登录界面的口令，1 到 32 字节。函数返回后不会留在库里。
 * @param message 调用方准备的数组，写下 161 字节登录报文。不能为空指针。长度须为 kLoginMessageBytes。
 * @param sessionKey 写出 32 字节会话密钥。显控自己保存，用来解开应答和以后的业务。不能为空指针。
 * @param error 失败时写入原因。可以为空指针。
 * @param cipher 正文算法。空指针用 AES-256-GCM。主机必须用同一种。钥匙协商不换。
 * @return 登录报文和会话密钥都写好时返回 true。参数无效、公钥不可用或加密失败时返回 false。
 */
SIMSESSION_API bool sealLogin(const std::string &hostPublicPem, const std::string &username,
                              const std::string &password, unsigned char message[kLoginMessageBytes],
                              unsigned char sessionKey[kKeyBytes], std::string *error, Cipher *cipher = nullptr);

/**
 * @brief 解开登录应答。
 * @param sessionKey sealLogin 交给显控保存的 32 字节会话密钥。不能为空指针。
 * @param message 主机送回的 45 字节应答密文。不能为空指针。长度须为 kMaxLoginAckCipherBytes。
 * @param ok 写出主机是否接受。函数返回 true 只表示密文能解开，是否登录成功看这个值。不能为空指针。
 * @param sessionId 接受时写出 16 字节会话号，库同时记下。拒绝时清成 0，不记入。不能为空指针。
 * @param error 失败时写入原因。可以为空指针。
 * @param cipher 须与密封应答时相同。空指针用 AES-256-GCM。
 * @return 应答解开并且格式正确时返回 true。解不开或格式不对时返回 false。
 */
SIMSESSION_API bool openLoginAck(const unsigned char sessionKey[kKeyBytes],
                                 const unsigned char message[kMaxLoginAckCipherBytes], bool *ok,
                                 unsigned char sessionId[kSessionIdBytes], std::string *error, Cipher *cipher = nullptr);

}  // namespace simsession
