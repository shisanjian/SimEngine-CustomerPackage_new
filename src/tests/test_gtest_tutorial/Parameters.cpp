/**
 * @file Parameters.cpp
 * @brief 演示 TEST_P：同一段检查配一张输入表，表里一行就是一条用例。
 *
 * 普通 TEST 要为每个输入抄一遍检查。TEST_P 把检查写一次，
 * INSTANTIATE_TEST_SUITE_P 再给出多组输入。GTest 会为每一组单独跑一遍。
 */

#include "sample_port.h"  // 被测函数 clampPort

#include <gtest/gtest.h>  // TEST_P、INSTANTIATE_TEST_SUITE_P、GetParam

#include <ostream>   // PrintTo 要把一行参数打印到输出流
#include <sstream>   // 把数字拼成用例名字
#include <string>    // 用例名字是字符串

namespace {

/**
 * @brief 表格里的一行：一个输入端口，以及期望得到的结果。
 */
struct PortCase {
    int in;      // 交给 clampPort 的端口
    int expect;  // 希望函数返回的端口
};

/**
 * @brief 把整数写成用例名字里的一段。
 * @param value 可以是正数、0 或负数。
 * @return 非负数原样写成数字；负数写成 n 加绝对值，例如 -4 写成 n4。
 *
 * 用例名字里不能出现减号。减号会被测试列表当成别的符号。
 */
std::string portToken(int value) {
    std::ostringstream os;       // 用来把数字拼成文字
    if (value < 0) {             // 负数不能直接放进用例名
        os << "n" << -value;     // -4 变成 n4
    } else {
        os << value;             // 0 和正数直接写成十进制
    }
    return os.str();             // 取出拼好的文字
}

/**
 * @brief 给一组参数起用例名。名字只含字母、数字和下划线。
 * @param info GTest 传来的这一组参数，以及它在表里的序号。
 * @return 例如 in_6000_out_6000、in_n4_out_1。
 *
 * 不用结构体在内存里的字节来起名。那样换一台机器，名字可能不一样。
 * Windows x86_64 和麒麟上的飞腾、鲲鹏看到的 ctest 名字因此相同。
 */
std::string PortParamName(const ::testing::TestParamInfo<PortCase> &info) {
    return "in_" + portToken(info.param.in) + "_out_" + portToken(info.param.expect);
}

/**
 * @brief 断言失败时，把这一行参数打印成人能读的文字。
 * @param row 失败的那一组输入和期望。
 * @param os GTest 提供的输出位置。函数把文字写进去，不自己打印到屏幕。
 */
void PrintTo(const PortCase &row, std::ostream *os) {
    *os << portToken(row.in) << "_to_" << portToken(row.expect);  // 例如 70000_to_65535
}

/**
 * @brief 参数化夹具。每跑一组 PortCase，GTest 就新建一个 PortParam。
 *
 * TestWithParam 让用例里可以用 GetParam() 拿到当前这一行。
 */
class PortParam : public ::testing::TestWithParam<PortCase> {};

/**
 * @brief 用当前这一行的输入调用 clampPort，再和期望比较。
 *
 * 表里有几行，这条检查就会跑几次。每次的 GetParam() 不同。
 */
TEST_P(PortParam, Clamps) {
    const PortCase row = GetParam();                  // 取出当前这一行
    EXPECT_EQ(row.expect, clampPort(row.in));        // 实际返回值应等于这一行写的期望
}

/**
 * @brief 登记参数表。Samples 是这张表的名字，PortParam 是上面的夹具。
 *
 * 六行分别是：中间值、最小合法值、最大合法值、0、负数、过大的数。
 * 最后一个参数 PortParamName 负责把每一行变成用例名。
 */
INSTANTIATE_TEST_SUITE_P(Samples, PortParam,
                         ::testing::Values(PortCase{6000, 6000},    // 合法值保持不变
                                           PortCase{1, 1},          // 下限本身保持不变
                                           PortCase{65535, 65535},  // 上限本身保持不变
                                           PortCase{0, 1},          // 0 收到 1
                                           PortCase{-4, 1},         // 负数收到 1
                                           PortCase{70000, 65535}), // 过大的数收到 65535
                         PortParamName);

}  // namespace
