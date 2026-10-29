/**
 * @file Parameters.cpp
 * @brief TEST_P：同一段检查配一张表。加一条用例就是在 Values 里加一行。
 */

#include "sample_port.h"

#include <gtest/gtest.h>

#include <ostream>
#include <sstream>
#include <string>

namespace {

struct PortCase {
    int in;
    int expect;
};

std::string portToken(int value) {
    std::ostringstream os;
    if (value < 0) {
        os << "n" << -value;
    } else {
        os << value;
    }
    return os.str();
}

// 用例名只含字母、数字、下划线。负数写成 n4，避免减号，也避免按内存字节命名。
// 这样 Windows x86_64 和麒麟上的飞腾/鲲鹏看到的 ctest 名字相同。
std::string PortParamName(const ::testing::TestParamInfo<PortCase> &info) {
    return "in_" + portToken(info.param.in) + "_out_" + portToken(info.param.expect);
}

void PrintTo(const PortCase &row, std::ostream *os) {
    *os << portToken(row.in) << "_to_" << portToken(row.expect);
}

class PortParam : public ::testing::TestWithParam<PortCase> {};

TEST_P(PortParam, Clamps) {
    const PortCase row = GetParam();
    EXPECT_EQ(row.expect, clampPort(row.in));
}

INSTANTIATE_TEST_SUITE_P(Samples, PortParam,
                         ::testing::Values(PortCase{6000, 6000},
                                           PortCase{1, 1},
                                           PortCase{65535, 65535},
                                           PortCase{0, 1},
                                           PortCase{-4, 1},
                                           PortCase{70000, 65535}),
                         PortParamName);

}  // namespace
