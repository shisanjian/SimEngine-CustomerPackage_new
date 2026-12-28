/**
 * @file Base.cpp
 * @brief 验收夹具：被别的插件依赖的基础插件。
 *
 * 这个文件自己没有函数。它先设定插件标识和版本，再包含 FixturePlugin.inc。
 * 包含之后，编译器按这些宏生成清单、创建函数和销毁函数。
 * 动态库文件名是 GTestPlugB_base。字母 B 排在依赖它的 GTestPlugA_need 后面。
 * 如果装载只按文件名排序，基础插件会后启动。协议要求被依赖的先启动，测试用这个差别来核对。
 */

/** @brief 插件标识。别的夹具用这串字声明“我依赖谁”。 */
#define FIXTURE_ID "gtest.plug.base"

/** @brief 插件版本 1.2.0。要求不低于 1.0.0 的依赖能通过，要求 9.0.0 的不能通过。 */
#define FIXTURE_VERSION "1.2.0"

/** @brief 插件的加载、初始化和清单都写在这个被包含的文件里。 */
#include "FixturePlugin.inc"
