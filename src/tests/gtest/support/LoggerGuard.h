#pragma once

/**
 * @file LoggerGuard.h
 * @brief 测试进程退出前，先把日志单例关掉。
 *
 * 事件总线在回调抛错时会写一条错误日志。日志默认还有一条后台写文件的线程。
 * 如果拖到 liblogger 这个动态库被卸载时才析构，等待那条线程会卡住，测试进程退不出来。
 * 把本对象放进测试可执行文件，进程退出时先调用 shutdown，那时动态库还在。
 * 这里不修改 SimLogger 本身。
 */

#include "simlogger/SimLogger.h"  // 日志单例的 shutdown

namespace {

/**
 * @brief 一个只在析构时关日志的对象。
 *
 * 它是文件里的静态对象。程序即将退出、静态对象开始析构时，析构函数会被调用。
 */
struct AccLoggerGuard {
    /** @brief 关掉日志，让后台线程在动态库卸载前结束。 */
    ~AccLoggerGuard(void) { simlogger::SimLogger::instance().shutdown(); }
};

/** @brief 整个测试进程只有这一份。包含本头文件的程序都会在退出时关日志。 */
AccLoggerGuard g_accLoggerGuard;

}  // namespace
