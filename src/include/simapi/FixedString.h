#pragma once

/**
 * @file FixedString.h
 * @brief 固定容量 C 字符串（总线 POD 友好，用法接近轻量 QString）
 *
 * 内存布局仅为 char data[N]，可放进跨插件事件结构体。
 * 赋值/构造自动保证 '\0' 结尾，调用方不必手写终止符。
 */

#include <cstddef>
#include <string>

namespace simapi {

template <std::size_t N>
struct FixedString {
    char data[N]; /**< 固定容量字符缓冲，始终以 '\0' 结尾 */

    /** @brief 构造为空串 */
    FixedString() { data[0] = '\0'; }

    /** @brief 从 C 字符串构造（过长则截断） */
    FixedString(const char *s) { assign(s); }

    /** @brief 从 C 字符串赋值（过长则截断） */
    FixedString &operator=(const char *s) {
        assign(s);
        return *this;
    }

    /** @brief 清空为长度为 0 的空串 */
    void clear() { data[0] = '\0'; }

    /** @brief 安全拷贝；s 为空则变成空串；过长则截断并保证结尾 '\0'。 */
    void assign(const char *s) {
        if (!s) {
            clear();
            return;
        }
        std::size_t i = 0;
        for (; (i + 1) < N && s[i] != '\0'; ++i) {
            data[i] = s[i];
        }
        data[i] = '\0';
        data[N - 1] = '\0';
    }

    /** @brief 返回以 '\0' 结尾的 C 字符串指针 */
    const char *c_str() const { return data; }
    /** @brief 判断当前是否为空串 */
    bool empty() const { return data[0] == '\0'; }
    /** @brief 返回编译期固定容量 N */
    static std::size_t capacity() { return N; }

    /** @brief 便于 strcmp：当作 C 字符串用。 */
    operator const char *() const { return data; }
};

/** @brief std::string 与 FixedString 拼接（左侧为 std::string） */
template <std::size_t N>
inline std::string operator+(const std::string &lhs, const FixedString<N> &rhs) {
    return lhs + rhs.c_str();
}

/** @brief FixedString 与 std::string 拼接（左侧为 FixedString） */
template <std::size_t N>
inline std::string operator+(const FixedString<N> &lhs, const std::string &rhs) {
    return std::string(lhs.c_str()) + rhs;
}

}  // namespace simapi
