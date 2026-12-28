#pragma once

/**
 * @file ProbeEvents.h
 * @brief 热插拔探针和测试程序共用的总线消息。
 *
 * 测试进程和探针动态库必须用同一个类型、同一个主题。
 * 类型对不上时，总线会丢掉这次回调，用例就会误判成「没订上」。
 *
 * 这些消息没有业务含义，只用来观察订阅还在不在、回调在哪条线程上执行。
 */

namespace hotplug {

/** @brief 普通探针在 onInit 里订的消息。卸载后不应再进插件回调。 */
struct Ping {
    int value;
    Ping(void) : value(0) {}
    static const char *topic(void) { return "hotplug/probe_ping"; }
};

/**
 * @brief 在插件自己 new 出来的线程里订的消息。
 * 那条线程上没有 PluginActivation，框架不会把这条订阅算到插件头上。
 */
struct RawPing {
    int value;
    RawPing(void) : value(0) {}
    static const char *topic(void) { return "hotplug/probe_raw"; }
};

/**
 * @brief 让总线后台线程钻进一次长时间回调，用来测卸载超时。
 * 测试程序不要对它调用 flush()。flush 会在调用线程里把回调跑完，
 * 卸载就等不到「后台回调还没结束」。
 */
struct Block {
    int value;
    Block(void) : value(0) {}
    static const char *topic(void) { return "hotplug/probe_block"; }
};

}  // namespace hotplug
