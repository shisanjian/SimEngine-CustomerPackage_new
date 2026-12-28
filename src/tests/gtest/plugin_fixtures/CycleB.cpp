/**
 * @file CycleB.cpp
 * @brief 验收夹具：和 CycleA 互相依赖的另一方。
 *
 * 只放这一个插件时依赖缺失；和 CycleA 放在一起时形成循环。
 */

/** @brief 循环里的第二个标识。 */
#define FIXTURE_ID "gtest.plug.cycle.b"

/** @brief 这个插件自己的版本。 */
#define FIXTURE_VERSION "1.0.0"

/** @brief 声明有一个依赖。 */
#define FIXTURE_DEP_COUNT 1

/** @brief 依赖回 CycleA，从而和 CycleA 互相等待。 */
#define FIXTURE_DEP_ID "gtest.plug.cycle.a"

/** @brief 对方版本满足。失败原因应是循环依赖。 */
#define FIXTURE_DEP_MIN "1.0.0"

/** @brief 按上面的宏生成插件实现。 */
#include "FixturePlugin.inc"
