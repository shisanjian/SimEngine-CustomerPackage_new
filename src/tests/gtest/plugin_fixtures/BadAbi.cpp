/**
 * @file BadAbi.cpp
 * @brief 验收夹具：故意使用和宿主不一致的 ABI 版本。
 *
 * ABI 是二进制接口版本。插件和宿主的虚函数布局必须一致。
 * 这里写成 1，宿主当前不是 1，校验应拒绝，并在说明里带上插件标识。
 */

/** @brief 校验失败的说明里应出现这个标识。 */
#define FIXTURE_ID "gtest.plug.badabi"

/** @brief 插件版本。这条用例失败的原因是 ABI，不是这个版本号。 */
#define FIXTURE_VERSION "1.0.0"

/** @brief 故意写成 1，不使用 simfw::kPluginAbiVersion。 */
#define FIXTURE_ABI 1U

/** @brief 按上面的宏生成插件实现。清单里的 abiVersion 会是 1。 */
#include "FixturePlugin.inc"
