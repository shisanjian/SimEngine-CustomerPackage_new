/**
 * @file Cipher.cpp
 * @brief 缺省加密算法 AES-256-GCM。只处理调用方给出的那些字节。
 */

#include "simsession/Cipher.h"

#include <openssl/err.h>
#include <openssl/evp.h>

#include <cstring>

namespace simsession {
namespace {

std::string osslError(void) {
    const unsigned long code = ERR_get_error();
    if (code == 0) {
        return "OpenSSL 调用失败";
    }
    char text[256];
    ERR_error_string_n(code, text, sizeof(text));
    return text;
}

bool aesGcmEncrypt(const unsigned char key[32], const unsigned char iv[12], const unsigned char *aad,
                   std::size_t aadLen, const unsigned char *plain, std::size_t plainLen, unsigned char *out,
                   std::string *error) {
    if ((!(plain)) || (!(out)) || (plainLen > 0x7FFFFFFF)) {
        if (error) {
            *error = "明文长度不对";
        }
        return false;
    }
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int len = 0;
    unsigned char scratch = 0;
    const unsigned char *aadPtr = ((aadLen == 0) || (!(aad))) ? &scratch  : aad;
    const bool started = (ctx) && (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), 0, 0, 0) == 1) && 
                         (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, 0) == 1) && 
                         (EVP_EncryptInit_ex(ctx, 0, 0, key, iv) == 1) && 
                         (EVP_EncryptUpdate(ctx, 0, &len, aadPtr, static_cast<int>(aadLen)) == 1) && 
                         EVP_EncryptUpdate(ctx, out, &len, plain, static_cast<int>(plainLen)) == 1;
    int total = started ? len : 0;
    int finalLen = 0;
    if ((!(started)) || (EVP_EncryptFinal_ex(ctx, out + total, &finalLen) != 1) || (static_cast<std::size_t>(total + finalLen) != plainLen)) {
        if (ctx) {
            EVP_CIPHER_CTX_free(ctx);
        }
        if (error) {
            *error = osslError();
        }
        return false;
    }
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, out + plainLen) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        if (error) {
            *error = osslError();
        }
        return false;
    }
    EVP_CIPHER_CTX_free(ctx);
    return true;
}

bool aesGcmDecrypt(const unsigned char key[32], const unsigned char iv[12], const unsigned char *aad,
                   std::size_t aadLen, const unsigned char *cipherAndTag, std::size_t cipherLen, unsigned char *plain,
                   std::string *error) {
    if ((!(cipherAndTag)) || (!(plain)) || (cipherLen < 16)) {
        if (error) {
            *error = "密文太短";
        }
        return false;
    }
    const std::size_t ctLen = cipherLen - 16;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int len = 0;
    unsigned char scratch = 0;
    const unsigned char *aadPtr = ((aadLen == 0) || (!(aad))) ? &scratch  : aad;
    const bool started = (ctx) && (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), 0, 0, 0) == 1) && 
                         (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, 0) == 1) && 
                         (EVP_DecryptInit_ex(ctx, 0, 0, key, iv) == 1) && 
                         (EVP_DecryptUpdate(ctx, 0, &len, aadPtr, static_cast<int>(aadLen)) == 1) && 
                         EVP_DecryptUpdate(ctx, plain, &len, cipherAndTag, static_cast<int>(ctLen)) == 1;
    unsigned char tag[16];
    (void)std::memcpy(tag, cipherAndTag + ctLen, 16);
    if ((!(started)) || (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tag) != 1)) {
        if (ctx) {
            EVP_CIPHER_CTX_free(ctx);
        }
        if (error) {
            *error = "无法设置认证标签";
        }
        return false;
    }
    int finalLen = 0;
    if ((EVP_DecryptFinal_ex(ctx, plain + len, &finalLen) != 1) || (static_cast<std::size_t>(len + finalLen) != ctLen)) {
        EVP_CIPHER_CTX_free(ctx);
        if (error) {
            *error = "密文被改过或密钥不对";
        }
        return false;
    }
    EVP_CIPHER_CTX_free(ctx);
    return true;
}

}  // namespace

Cipher::~Cipher(void) {}

const char *AesGcmCipher::name(void) const { return "AES-256-GCM"; }

bool AesGcmCipher::encrypt(const unsigned char key[kKeyBytes], const unsigned char iv[kIvBytes],
                           const unsigned char *aad, std::size_t aadLen, const unsigned char *plain,
                           std::size_t plainLen, unsigned char *out, std::size_t outCap, std::size_t *outLen,
                           std::string *error) {
    if ((!(out)) || (!(outLen)) || ((plainLen > 0) && (!(plain)))) {
        if (error) {
            *error = "没有输出缓冲区";
        }
        return false;
    }
    if (outCap < plainLen + kTagBytes) {
        if (error) {
            *error = "缓冲区不够";
        }
        return false;
    }
    static const unsigned char kEmpty = 0;
    if (!(aesGcmEncrypt(key, iv, aad, aadLen, plainLen == 0 ? &kEmpty : plain, plainLen, out, error))) {
        return false;
    }
    *outLen = plainLen + kTagBytes;
    return true;
}

bool AesGcmCipher::decrypt(const unsigned char key[kKeyBytes], const unsigned char iv[kIvBytes],
                           const unsigned char *aad, std::size_t aadLen, const unsigned char *in, std::size_t inLen,
                           unsigned char *plain, std::size_t plainCap, std::size_t *plainLen, std::string *error) {
    if ((!(plainLen)) || (!(in)) || (inLen < kTagBytes)) {
        if (error) {
            *error = "密文太短";
        }
        return false;
    }
    const std::size_t n = inLen - kTagBytes;
    if ((n > plainCap) || ((n > 0) && (!(plain)))) {
        if (error) {
            *error = "缓冲区不够";
        }
        return false;
    }
    unsigned char scratch = 0;
    if (!(aesGcmDecrypt(key, iv, aad, aadLen, in, inLen, n == 0 ? &scratch : plain, error))) {
        return false;
    }
    *plainLen = n;
    return true;
}

Cipher &defaultCipher(void) {
    static AesGcmCipher cipher;
    return cipher;
}

}  // namespace simsession
