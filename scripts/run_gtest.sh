#!/bin/bash
# 在银河麒麟上跑 GTest 示例和验收协议功能项。
# 用法：bash scripts/run_gtest.sh [构建目录]
# 默认构建目录：build/kylin-release
# 验收项里标了【未通过】的用例会使该程序返回非零，脚本会继续跑完再退出。
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${1:-$ROOT/build/kylin-release}"
BIN="$BUILD/bin"

if [[ ! -x "$BIN/test_gtest_tutorial" ]]; then
    echo "找不到 $BIN/test_gtest_tutorial" >&2
    echo "先执行：bash build.sh" >&2
    exit 1
fi

cd "$BIN"
fail=0
for name in \
    test_gtest_tutorial test_gtest_minijson test_gtest_wire \
    test_gtest_acc_event test_gtest_acc_plugin test_gtest_acc_time \
    test_gtest_acc_pubsub test_gtest_acc_thread test_gtest_acc_login \
    test_gtest_acc_log test_gtest_acc_perf
do
    echo "===== $name ====="
    if [[ ! -x "$BIN/$name" ]]; then
        echo "找不到 $BIN/$name" >&2
        fail=1
        continue
    fi
    "./$name" || fail=1
done
exit "$fail"
