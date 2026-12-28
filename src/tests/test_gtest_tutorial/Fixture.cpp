/**
 * @file Fixture.cpp
 * @brief 演示 TEST_F：每条用例先准备一份自己的数据，跑完再拆掉。
 *
 * TEST_F 的第一个名字是夹具类，不是随便起的套件名。
 * 每条用例开始前会新建一个夹具对象，并调用 SetUp。
 * 用例结束后调用 TearDown，然后这个对象被销毁。
 * 所以一条用例里改过的计数，下一条仍从 SetUp 设好的初值开始。
 */

#include <gtest/gtest.h>  // TEST_F、EXPECT_EQ，以及夹具基类 testing::Test

#include <string>  // 用字符串记下当前做到哪一步

namespace {

/**
 * @brief 一个只会做加法的计数器，专门给夹具演示用。
 *
 * 构造时从 0 开始。测试不直接 new 它，而是放进夹具里，由 SetUp 先加一次。
 */
class Counter {
public:
    /** @brief 新计数器从 0 开始。 */
    Counter(void) : n_(0) {}

    /**
     * @brief 把计数加上 delta。
     * @param delta 要加上的数。本文件里只用正数。
     */
    void add(int delta) { n_ += delta; }

    /**
     * @brief 读出当前计数。
     * @return 从构造以来加过的总和。
     */
    int get(void) const { return n_; }

private:
    int n_;  // 当前计数，外面只能通过 add 和 get 碰到它
};

/**
 * @brief 计数器夹具。每条 TEST_F 都会得到一份新的 CounterTest。
 *
 * SetUp 把计数加到 10，并把阶段记成 "setup"。
 * TearDown 在阶段字符串后面接上 " teardown"，用来表示清理已经跑过。
 */
class CounterTest : public ::testing::Test {
public:
    virtual ~CounterTest(void) {}
protected:
    /**
     * @brief 用例正文之前执行。每条 TEST_F 都会重新走进来。
     */
    virtual void SetUp(void) override {
        counter_.add(10);   // 让用例开始时计数已经是 10，而不是 0
        phase_ = "setup";   // 记下“准备阶段已经做完”
    }

    /**
     * @brief 用例正文之后执行。不管断言成功还是失败，都会走进来。
     */
    virtual void TearDown(void) override { phase_ += " teardown"; }  // 在阶段文字后接上清理标记

    Counter counter_;    // 本条用例私有的计数器，下一条不会接着用它
    std::string phase_;  // 本条用例做到哪一步
};

/**
 * @brief 刚进入用例时，应看到 SetUp 留下的初值。
 */
TEST_F(CounterTest, StartsFromSetUp) {
    EXPECT_EQ(std::string("setup"), phase_);  // SetUp 已把阶段写成 setup
    EXPECT_EQ(10, counter_.get());            // SetUp 已先加上 10
}

/**
 * @brief 在本条用例里再加 5，只影响这一条。
 */
TEST_F(CounterTest, MutationStaysInThisCase) {
    counter_.add(5);                // 在 SetUp 的 10 上再加 5
    EXPECT_EQ(15, counter_.get());  // 这一条里应看到 15
}

/**
 * @brief 另一条用例仍从 SetUp 的 10 开始，看不到上一条加的 5。
 */
TEST_F(CounterTest, AnotherCaseIsClean) {
    EXPECT_EQ(10, counter_.get());  // 新夹具重新 SetUp，计数回到 10
}

}  // namespace
