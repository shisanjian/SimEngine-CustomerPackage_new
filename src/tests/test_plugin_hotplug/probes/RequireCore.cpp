/**
 * @brief 必需依赖 simengine.core，自己不碰仿真。
 *
 * 不装 sample.echo 来做这件检查。echo 的 onStart 会自己开一场仿真，
 * onStop 里又调用会执行 OMNeT SHUTDOWN 的 stop()。那条路径和热卸载要保住的运行时冲突。
 * 依赖挡卸载只看清单里的 optional 标志，用本探针就够。
 */
#define PROBE_ID "hotplug.requirecore"
#define PROBE_HAS_DEP 1
#define PROBE_DEP_ID "simengine.core"
#define PROBE_DEP_MIN "0.1.0"
#define PROBE_DEP_OPTIONAL 0
#include "SimplePlugin.inc"
