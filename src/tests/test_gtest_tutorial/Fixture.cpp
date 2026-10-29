/**
 * @file Fixture.cpp
 * @brief TEST_F：每个用例都有自己的一份夹具，SetUp 在用例前，TearDown 在用例后。
 *
 * 用例之间不共享对象。一条里改过的计数，下一条仍从 SetUp 的初值开始。
 */

#include <gtest/gtest.h>

#include <string>

namespace {

class Counter {
public:
    Counter() : n_(0) {}

    void add(int delta) { n_ += delta; }
    int get() const { return n_; }

private:
    int n_;
};

class CounterTest : public ::testing::Test {
protected:
    void SetUp() override {
        counter_.add(10);
        phase_ = "setup";
    }

    void TearDown() override { phase_ += " teardown"; }

    Counter counter_;
    std::string phase_;
};

TEST_F(CounterTest, StartsFromSetUp) {
    EXPECT_EQ(std::string("setup"), phase_);
    EXPECT_EQ(10, counter_.get());
}

TEST_F(CounterTest, MutationStaysInThisCase) {
    counter_.add(5);
    EXPECT_EQ(15, counter_.get());
}

TEST_F(CounterTest, AnotherCaseIsClean) {
    EXPECT_EQ(10, counter_.get());
}

}  // namespace
