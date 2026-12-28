#pragma once

/**
 * @file RecordIo.h
 * @brief 记录文件的小端读写和 CRC32。只给 simrecord 内部用。
 *
 * 文件布局：
 *   32 字节头 "SIMREC01" + version=1
 *   若干帧
 *   索引 "SIMIDX01"
 *   32 字节尾 "SIMFTR01"，里面有索引偏移和索引 CRC
 * 帧内：魔数、仿真时刻、序号、标志、主题、载荷、CRC。
 * 新文件的 CRC 覆盖仿真时刻到载荷。文件尾最后 4 字节为 1。
 * 旧文件这 4 字节是 0，CRC 只覆盖载荷，仍能打开。
 * 标志 bit0 = 命令。命令默认不回放。
 */

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace simrecord {
namespace io {

const uint32_t kFlagCommand = 1U;          // 退出、改时钟、创建模块、删除模块
const uint32_t kFrameMagic = 0x314D5246U;  // 小端落盘后是 ASCII "FRM1"
const char kFileMagic[8] = {'S', 'I', 'M', 'R', 'E', 'C', '0', '1'};
const char kIndexMagic[8] = {'S', 'I', 'M', 'I', 'D', 'X', '0', '1'};
const char kFooterMagic[8] = {'S', 'I', 'M', 'F', 'T', 'R', '0', '1'};
const uint32_t kVersion = 1U;
const uint32_t kFrameCrcPayload = 0U;  // 旧文件：CRC 只覆盖载荷
const uint32_t kFrameCrcHeader = 1U;   // 新文件：CRC 从仿真时刻覆盖到载荷
const std::size_t kHeaderBytes = 32;
const std::size_t kFooterBytes = 32;

inline void appendU8(std::vector<unsigned char> *out, unsigned char v) {
    out->push_back(v);
}

inline void appendU16(std::vector<unsigned char> *out, uint16_t v) {
    out->push_back(static_cast<unsigned char>((v) & (0xFFU)));
    out->push_back(static_cast<unsigned char>(((v) >> (8)) & (0xFFU)));
}

inline void appendU32(std::vector<unsigned char> *out, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out->push_back(static_cast<unsigned char>(((v) >> (8 * i)) & (0xFFU)));
    }
}

inline void appendU64(std::vector<unsigned char> *out, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out->push_back(static_cast<unsigned char>(((v) >> (8 * i)) & (0xFFU)));
    }
}

inline void appendF64(std::vector<unsigned char> *out, double v) {
    unsigned char b[8];
    (void)std::memcpy(b, &v, 8);                     // 本机是小端，与文件约定一致
    out->insert(out->end(), b, b + 8);
}

inline void appendStr(std::vector<unsigned char> *out, const std::string &s) {
    appendU32(out, static_cast<uint32_t>(s.size()));
    out->insert(out->end(), s.begin(), s.end());
}

/** @brief 从一段字节里按顺序取字段。越界返回 false，不抛异常。 */
class Cursor {
public:
    Cursor(const unsigned char *data, std::size_t size) : data_(data), size_(size), pos_(0) {}

    bool u8(unsigned char *v) {
        const unsigned char *p = nullptr;
        if (!(take(1, &p))) {
            return false;
        }
        *v = p[0];
        return true;
    }

    bool u16(uint16_t *v) {
        const unsigned char *p = nullptr;
        if (!(take(2, &p))) {
            return false;
        }
        *v = static_cast<uint16_t>((p[0]) | ((static_cast<uint16_t>(p[1])) << (8)));
        return true;
    }

    bool u32(uint32_t *v) {
        const unsigned char *p = nullptr;
        if (!(take(4, &p))) {
            return false;
        }
        uint32_t x = 0;
        for (int i = 0; i < 4; ++i) {
            x |= ((static_cast<uint32_t>(p[i])) << (8 * i));
        }
        *v = x;
        return true;
    }

    bool u64(uint64_t *v) {
        const unsigned char *p = nullptr;
        if (!(take(8, &p))) {
            return false;
        }
        uint64_t x = 0;
        for (int i = 0; i < 8; ++i) {
            x |= ((static_cast<uint64_t>(p[i])) << (8 * i));
        }
        *v = x;
        return true;
    }

    bool f64(double *v) {
        const unsigned char *p = nullptr;
        if (!(take(8, &p))) {
            return false;
        }
        (void)std::memcpy(v, p, 8);
        return true;
    }

    bool f32(float *v) {
        const unsigned char *p = nullptr;
        if (!(take(4, &p))) {
            return false;
        }
        (void)std::memcpy(v, p, 4);
        return true;
    }

    bool str(std::string *v) {
        uint32_t n = 0;
        if ((!(u32(&n))) || (n > 1024U * 1024U)) {   // 拒绝异常大的字符串，避免坏文件撑爆内存
            return false;
        }
        const unsigned char *p = nullptr;
        if (!(take(n, &p))) {
            return false;
        }
        v->assign(reinterpret_cast<const char *>(p), n);
        return true;
    }

    bool i32(int32_t *v) {
        uint32_t u = 0;
        if (!(u32(&u))) {
            return false;
        }
        *v = static_cast<int32_t>(u);
        return true;
    }

    std::size_t remaining(void) const { return size_ - pos_; }

private:
    bool take(std::size_t n, const unsigned char **out) {
        if ((!(data_)) || (pos_ + n > size_)) {
            return false;
        }
        *out = data_ + pos_;
        pos_ += n;
        return true;
    }

    const unsigned char *data_;
    std::size_t size_;
    std::size_t pos_;
};

inline uint32_t crc32(const unsigned char *data, std::size_t len) {
    uint32_t c = 0xFFFFFFFFU;                  // IEEE CRC32 初值
    for (std::size_t i = 0; i < len; ++i) {
        c ^= (data ? data[i] : 0);
        for (int bit = 0; bit < 8; ++bit) {
            const uint32_t mask = -((c) & (1U));  // 最低位为 1 时掩码全 1，否则 0
            c = ((c) >> (1)) ^ ((0xEDB88320U) & (mask));
        }
    }
    return ~(c);
}

}  // namespace io
}  // namespace simrecord
