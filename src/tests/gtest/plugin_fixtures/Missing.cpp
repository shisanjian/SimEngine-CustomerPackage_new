/**
 * @file Missing.cpp
 * @brief 验收夹具：依赖一个根本不存在的插件。
 *
 * 目录里不会放入 gtest.plug.absent。装载应因依赖缺失失败，原因里应有两边的标识。
 */

/** @brief 这个插件自己的标识。缺失提示里应出现它。 */
#define FIXTURE_ID "gtest.plug.missing"

/** @brief 这个插件自己的版本。 */
#define FIXTURE_VERSION "1.0.0"

/** @brief 声明有一个依赖。 */
#define FIXTURE_DEP_COUNT 1

/** @brief 这个标识没有任何夹具提供，用来制造“依赖缺失”。 */
#define FIXTURE_DEP_ID "gtest.plug.absent"

/** @brief 最低版本。对方不存在时，版本比较不会发生。 */
#define FIXTURE_DEP_MIN "1.0.0"

/** @brief 按上面的宏生成插件实现。 */
#include "FixturePlugin.inc"
