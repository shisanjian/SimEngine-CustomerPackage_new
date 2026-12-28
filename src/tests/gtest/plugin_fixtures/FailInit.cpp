/**
 * @file FailInit.cpp
 * @brief 验收夹具：动态库能打开，但 onInit 故意失败。
 *
 * 用来核对失败结果里有插件标识和“初始化被拒绝”。
 * 目录装载还会把这句话写进日志；单独 loadPlugin 时，这句话目前只在返回值里。
 */

/** @brief 失败日志和返回值里应出现这个标识。 */
#define FIXTURE_ID "gtest.plug.failinit"

/** @brief 这个插件自己的版本。初始化失败发生在版本检查通过之后。 */
#define FIXTURE_VERSION "1.0.0"

/**
 * @brief 只要定义了这个宏，FixturePlugin.inc 的 onInit 就返回失败。
 * 宏的值是 1，真正起作用的是“它有没有被定义”。
 */
#define FIXTURE_FAIL_INIT 1

/** @brief 按上面的宏生成插件实现。 */
#include "FixturePlugin.inc"
