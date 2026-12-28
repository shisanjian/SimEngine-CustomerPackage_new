/**
 * @brief 可选依赖 hotplug.plain。
 * 底座还没装时也必须能装上；底座卸载时不能被它挡住。
 */
#define PROBE_ID "hotplug.optional"
#define PROBE_HAS_DEP 1
#define PROBE_DEP_ID "hotplug.plain"
#define PROBE_DEP_MIN "1.0.0"
#define PROBE_DEP_OPTIONAL 1
#include "SimplePlugin.inc"
