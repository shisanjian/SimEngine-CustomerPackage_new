/**
 * @file CycleA.cpp
 * @brief 验收夹具：和 CycleB 互相依赖的其中一方。
 *
 * A 依赖 B，B 又依赖 A。装载时应识别出循环，不能无限等待谁先启动。
 */

/** @brief 循环里的第一个标识。 */
#define FIXTURE_ID "gtest.plug.cycle.a"

/** @brief 这个插件自己的版本。循环检查不看版本高低。 */
#define FIXTURE_VERSION "1.0.0"

/** @brief 声明有一个依赖。 */
#define FIXTURE_DEP_COUNT 1

/** @brief 依赖循环的另一方。 */
#define FIXTURE_DEP_ID "gtest.plug.cycle.b"

/** @brief 对方版本是 1.0.0，版本本身是满足的。失败原因应是循环，不是版本。 */
#define FIXTURE_DEP_MIN "1.0.0"

/** @brief 按上面的宏生成插件实现。 */
#include "FixturePlugin.inc"
