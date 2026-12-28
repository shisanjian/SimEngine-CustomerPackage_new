#pragma once

/**
 * @file Cipher.h
 * @brief 正文加解密。默认是 AES-256-GCM。调用方可以换成自己的算法。
 *
 * 明文多长就加密多长，不再补到固定 256 字节。密文是明文再加 16 字节标签。
 * 会话密钥仍是 32 字节，由登录那一次调用算好后交给调用方保存。IV 12 字节，每次密封换一个。
 * 两边必须使用同一种算法，否则对端解不开。这个接口不负责钥匙协商，也不保存会话号。
 */

#include "simsession/Export.h"

#include <cstddef>
#include <string>

namespace simsession {

constexpr std::size_t kKeyBytes = 32;
constexpr std::size_t kIvBytes = 12;
constexpr std::size_t kTagBytes = 16;
constexpr std::size_t kSessionIdBytes = 16;
constexpr std::size_t kPublicKeyBytes = 65;

/** @brief 可替换的对称加密。不负责握手，也不生成会话号。 */
class SIMSESSION_API Cipher {
public:
    /** @brief 析构。对象本身不持有会话密钥。 */
    virtual ~Cipher(void);

    /**
     * @brief 算法名称，便于两边核对是不是同一套。
     * @return 不以空指针返回。内容在对象存活期间保持有效。
     */
    virtual const char *name(void) const = 0;

    /**
     * @brief 加密实际长度的明文。
     * @param key 32 字节会话密钥。由调用方保存，库不留副本。
     * @param iv 12 字节。每次密封换一个。
     * @param aad 附加数据，参与校验但不写入 out。aadLen 为 0 时可以是空指针。
     * @param aadLen aad 的字节数。
     * @param plain 明文。plainLen 为 0 时可以是空指针。
     * @param plainLen plain 的字节数。不再补到固定 256 字节。
     * @param out 调用方准备的数组，写下密文再加 16 字节标签。不能为空指针。
     * @param outCap out 能放下的字节数。小于 plainLen + kTagBytes 时返回 false。
     * @param outLen 成功时写出实际字节数，就是 plainLen + kTagBytes。不能为空指针。
     * @param error 失败时写入原因。可以为空指针。
     * @return 密文写好时返回 true。缓冲区无效或加密失败时返回 false。
     */
    virtual bool encrypt(const unsigned char key[kKeyBytes], const unsigned char iv[kIvBytes],
                         const unsigned char *aad, std::size_t aadLen, const unsigned char *plain,
                         std::size_t plainLen, unsigned char *out, std::size_t outCap, std::size_t *outLen,
                         std::string *error) = 0;

    /**
     * @brief 解密 encrypt 写出的那一段。
     * @param key 32 字节会话密钥，须与加密时相同。
     * @param iv 12 字节，须与加密时相同。
     * @param aad 附加数据，须与加密时相同。aadLen 为 0 时可以是空指针。
     * @param aadLen aad 的字节数。
     * @param in encrypt 写出的密文和 16 字节标签。不能为空指针。
     * @param inLen in 的字节数，至少为 kTagBytes。
     * @param plain 调用方准备的数组，写下明文，不含标签。明文长度为 0 时可以是空指针。
     * @param plainCap plain 能放下的字节数。小于 inLen - kTagBytes 时返回 false。
     * @param plainLen 成功时写出明文长度，就是 inLen - kTagBytes。不能为空指针。
     * @param error 失败时写入原因。可以为空指针。
     * @return 标签通过并且明文写好时返回 true。密文太短或标签不符时返回 false。
     */
    virtual bool decrypt(const unsigned char key[kKeyBytes], const unsigned char iv[kIvBytes],
                         const unsigned char *aad, std::size_t aadLen, const unsigned char *in,
                         std::size_t inLen, unsigned char *plain, std::size_t plainCap, std::size_t *plainLen,
                         std::string *error) = 0;
};

/**
 * @brief 缺省算法 AES-256-GCM。
 *
 * 明文多长，密文就多长，再加 16 字节标签。参数含义与 Cipher 的同名函数相同。
 */
class SIMSESSION_API AesGcmCipher : public Cipher {
public:
    /**
     * @brief 返回算法名称。
     * @return 固定为 "AES-256-GCM"。
     */
    virtual const char *name(void) const override;

    /**
     * @brief 用 AES-256-GCM 加密实际长度的明文。
     * @param key 32 字节会话密钥。
     * @param iv 12 字节。
     * @param aad 附加数据。aadLen 为 0 时可以是空指针。
     * @param aadLen aad 的字节数。
     * @param plain 明文。plainLen 为 0 时可以是空指针。
     * @param plainLen 明文长度。
     * @param out 调用方准备的数组。不能为空指针。
     * @param outCap out 能放下的字节数。
     * @param outLen 成功时写出 plainLen + 16。不能为空指针。
     * @param error 失败时写入原因。可以为空指针。
     * @return 密文和标签写好时返回 true。
     */
    virtual bool encrypt(const unsigned char key[kKeyBytes], const unsigned char iv[kIvBytes],
                 const unsigned char *aad, std::size_t aadLen, const unsigned char *plain,
                 std::size_t plainLen, unsigned char *out, std::size_t outCap, std::size_t *outLen,
                 std::string *error) override;

    /**
     * @brief 用 AES-256-GCM 解密。
     * @param key 32 字节会话密钥，须与加密时相同。
     * @param iv 12 字节，须与加密时相同。
     * @param aad 附加数据，须与加密时相同。aadLen 为 0 时可以是空指针。
     * @param aadLen aad 的字节数。
     * @param in 密文接 16 字节标签。不能为空指针。
     * @param inLen in 的字节数，至少 16。
     * @param plain 调用方准备的数组。明文长度为 0 时可以是空指针。
     * @param plainCap plain 能放下的字节数。
     * @param plainLen 成功时写出明文长度。不能为空指针。
     * @param error 失败时写入原因。可以为空指针。
     * @return 标签通过时返回 true。密钥不对或密文被改过时返回 false。
     */
    virtual bool decrypt(const unsigned char key[kKeyBytes], const unsigned char iv[kIvBytes],
                 const unsigned char *aad, std::size_t aadLen, const unsigned char *in,
                 std::size_t inLen, unsigned char *plain, std::size_t plainCap, std::size_t *plainLen,
                 std::string *error) override;
};

/**
 * @brief 没有传入 Cipher 时使用的缺省对象。
 * @return 进程内的 AES-256-GCM。对象不保存密钥，可以同时给多次密封使用。
 */
SIMSESSION_API Cipher &defaultCipher(void);

}  // namespace simsession
