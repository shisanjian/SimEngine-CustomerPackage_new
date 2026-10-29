/**
 * @file Assertions.cpp
 * @brief TEST / EXPECT / ASSERT 的最小写法。
 *
 * EXPECT_* 失败后继续执行本条用例，适合一次看完多个检查点。
 * ASSERT_* 失败后立刻结束本条用例，后面的语句不再跑。
 * 指针、下标要用之前，用 ASSERT，避免后面解引用空指针。
 */

#include "sample_port.h"

#include <gtest/gtest.h>

#include <string>

TEST(ClampPort, KeepsValid) {
    EXPECT_EQ(6000, clampPort(6000));
    EXPECT_EQ(1, clampPort(1));
    EXPECT_EQ(65535, clampPort(65535));
}

TEST(ClampPort, ClampsEnds) {
    EXPECT_EQ(1, clampPort(0));
    EXPECT_EQ(1, clampPort(-8));
    EXPECT_EQ(65535, clampPort(70000));
}

TEST(FloatCompare, UseNear) {
    EXPECT_NEAR(0.1 + 0.2, 0.3, 1e-12);
}

TEST(Text, Utf8Bytes) {
    // 源码按 UTF-8 编译（-finput-charset/-fexec-charset）。
    // “显控”是 6 个字节。若被当成 GBK，长度会变成 4，这条会失败。
    const std::string name = "显控";
    EXPECT_EQ(std::string("显控"), name);
    EXPECT_EQ(static_cast<std::size_t>(6), name.size());
}

// 名字以 DISABLED_ 开头时，默认不执行。
// 临时打开：test_gtest_tutorial --gtest_also_run_disabled_tests
TEST(ClampPort, DISABLED_ReadyWhenFilledIn) {
    EXPECT_EQ(1, clampPort(0));
}
