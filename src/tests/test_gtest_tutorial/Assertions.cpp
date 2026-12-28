/**
 * @file Assertions.cpp
 * @brief 演示一条 TEST 怎么写，以及 EXPECT 和 ASSERT 的差别。
 *
 * 写下一个 TEST(套件名, 用例名)，就是登记一条测试用例。
 * 程序启动后，GTest 自带的 main 会把登记过的用例逐条执行。
 * EXPECT_* 失败后，本条用例继续往下走，方便一次看到多个检查点。
 * ASSERT_* 失败后，本条用例立刻结束，后面的语句不再执行。
 * 还要拿指针或下标继续用时，先用 ASSERT，避免后面拿着空指针往下算。
 */

#include "sample_port.h"  // 被测函数 clampPort：把端口限制在 1 到 65535

#include <gtest/gtest.h>  // TEST、EXPECT_EQ、EXPECT_NEAR 都从这里来

#include <string>  // 保存中文，并检查它占多少字节

/**
 * @brief 合法端口应原样返回。
 *
 * 规则是：小于 1 变成 1，大于 65535 变成 65535，中间的数不动。
 * 6000、1、65535 都在合法范围内，所以函数应把原来的数还回来。
 */
TEST(ClampPort, KeepsValid) {
    EXPECT_EQ(6000, clampPort(6000));    // 中间值 6000 不该被改
    EXPECT_EQ(1, clampPort(1));          // 最小合法值 1 应原样留下
    EXPECT_EQ(65535, clampPort(65535));  // 最大合法值 65535 应原样留下
}

/**
 * @brief 超出范围的端口应被收到两端。
 *
 * 0 和负数都比 1 小，应变成 1。70000 比 65535 大，应变成 65535。
 */
TEST(ClampPort, ClampsEnds) {
    EXPECT_EQ(1, clampPort(0));          // 0 小于下限，收到最小端口 1
    EXPECT_EQ(1, clampPort(-8));         // 负数同样收到最小端口 1
    EXPECT_EQ(65535, clampPort(70000));  // 超过上限，收到最大端口 65535
}

/**
 * @brief 小数比较要留一点误差，不能要求两边完全一样。
 *
 * 0.1 和 0.2 在计算机里是近似值，加起来常常不是精确的 0.3。
 * EXPECT_NEAR 的第三个数是允许的最大差距。这里允许差 0.000000000001。
 */
TEST(FloatCompare, UseNear) {
    EXPECT_NEAR(0.1 + 0.2, 0.3, 1e-12);  // 两边足够接近就算通过
}

/**
 * @brief 确认源码里的中文是按 UTF-8 放进程序的。
 *
 * “显控”两个汉字在 UTF-8 里一共 6 个字节。
 * 如果编译时被当成别的编码，长度会对不上，这条用例就会失败。
 */
TEST(Text, Utf8Bytes) {
    const std::string name = "显控";                      // 两个汉字
    EXPECT_EQ(std::string("显控"), name);                 // 内容应仍是“显控”
    EXPECT_EQ(static_cast<std::size_t>(6), name.size());  // UTF-8 下必须是 6 个字节
}

/**
 * @brief 名字里带 DISABLED_ 的用例默认不运行。
 *
 * 想临时把它也跑上，启动程序时加上 --gtest_also_run_disabled_tests。
 * 花括号里的检查和“超出范围”那条的第一句相同，用来演示“先写上、先不跑”。
 */
TEST(ClampPort, DISABLED_ReadyWhenFilledIn) {
    EXPECT_EQ(1, clampPort(0));  // 0 应被收成 1；默认运行时整条被跳过
}
