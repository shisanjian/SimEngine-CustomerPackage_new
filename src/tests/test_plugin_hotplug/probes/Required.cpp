/**
 * @brief 必需依赖 hotplug.plain。
 * 底座不在时装载失败；底座还被它引用时，卸载底座必须失败且底座保持原样。
 */
#define PROBE_ID "hotplug.required"
#define PROBE_HAS_DEP 1
#define PROBE_DEP_ID "hotplug.plain"
#define PROBE_DEP_MIN "1.0.0"
#define PROBE_DEP_OPTIONAL 0
#include "SimplePlugin.inc"
