/**
 * @file Need.cpp
 * @brief 验收夹具：依赖基础插件，并且版本要求能够满足。
 *
 * 它要求 gtest.plug.base 至少是 1.0.0。基础插件实际是 1.2.0，所以应当能装配。
 */

/** @brief 这个插件自己的标识。 */
#define FIXTURE_ID "gtest.plug.need"

/** @brief 这个插件自己的版本。依赖检查看的是对方版本，不是这一行。 */
#define FIXTURE_VERSION "1.0.0"

/** @brief 打开依赖。为 0 时 FixturePlugin.inc 不会填写依赖数组。 */
#define FIXTURE_DEP_COUNT 1

/** @brief 被依赖插件的标识，必须和 Base.cpp 里的 FIXTURE_ID 相同。 */
#define FIXTURE_DEP_ID "gtest.plug.base"

/** @brief 要求对方至少这个版本。1.2.0 不低于 1.0.0，检查应通过。 */
#define FIXTURE_DEP_MIN "1.0.0"

/** @brief 按上面的宏生成插件实现。 */
#include "FixturePlugin.inc"
