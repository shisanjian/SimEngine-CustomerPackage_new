/**
 * @file Low.cpp
 * @brief 验收夹具：依赖基础插件，但把最低版本要得过高。
 *
 * 基础插件只有 1.2.0，这里要求 9.0.0。装配应被拒绝，原因里应能看到双方标识。
 */

/** @brief 这个插件自己的标识。版本过低的提示里应出现它。 */
#define FIXTURE_ID "gtest.plug.low"

/** @brief 这个插件自己的版本。失败原因来自依赖版本，不来自这一行。 */
#define FIXTURE_VERSION "1.0.0"

/** @brief 声明有一个依赖。 */
#define FIXTURE_DEP_COUNT 1

/** @brief 仍依赖基础插件。 */
#define FIXTURE_DEP_ID "gtest.plug.base"

/** @brief 要求 9.0.0。基础插件达不到，用来制造“版本过低”。 */
#define FIXTURE_DEP_MIN "9.0.0"

/** @brief 按上面的宏生成插件实现。 */
#include "FixturePlugin.inc"
