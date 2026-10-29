#pragma once

/**
 * @file sample_port.h
 * @brief 教学用纯函数。Windows 与麒麟共用，只依赖 C++14。
 */

inline int clampPort(int port) {
    if (port < 1) {
        return 1;
    }
    if (port > 65535) {
        return 65535;
    }
    return port;
}
