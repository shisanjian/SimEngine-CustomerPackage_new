#pragma once

/**
 * @file sample_port.h
 * @brief 教学用的小函数。Windows 和麒麟都能编译，只使用 C++ 自带的语法。
 *
 * 测试用例在 Assertions.cpp 和 Parameters.cpp 里调用它。
 * 它不连接网络，也不读配置，方便看清 GTest 本身怎么写。
 */

/**
 * @brief 把端口号限制在 1 到 65535。
 * @param port 调用者传来的端口。可以是合法值，也可以是 0、负数或过大的数。
 * @return 小于 1 时返回 1，大于 65535 时返回 65535，其余原样返回。
 */
inline int clampPort(int port) {
    if (port < 1) {      // 0 和负数都算太小
        return 1;        // 收到最小合法端口
    }
    if (port > 65535) {  // 超过无符号 16 位能表示的最大端口
        return 65535;    // 收到最大合法端口
    }
    return port;         // 已经在范围内，不用改
}
