#pragma once

/**
 * @file Sha256.h
 * @brief 口令摘要用的 SHA-256。不引入 OpenSSL。
 */

#include "simauth/Export.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace simauth {

/** @brief 计算 data 的 SHA-256，输出 32 字节到 out。out 不可为空。 */
SIMAUTH_API void sha256(const unsigned char *data, std::size_t len, unsigned char out[32]);

/** @brief 把任意字节串做成小写十六进制 SHA-256。 */
SIMAUTH_API std::string sha256Hex(const std::string &data);

/** @brief 原始字节转小写十六进制。 */
SIMAUTH_API std::string toHex(const unsigned char *data, std::size_t len);

/** @brief 十六进制还原成原始字节。长度必须是偶数，且只含 0-9 a-f A-F。 */
SIMAUTH_API bool fromHex(const std::string &hex, std::string *out);

}  // namespace simauth
