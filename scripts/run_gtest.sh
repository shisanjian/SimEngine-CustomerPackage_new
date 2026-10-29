#!/bin/bash
# 在银河麒麟上跑三个 GTest 示例。
# 用法：bash scripts/run_gtest.sh [构建目录]
# 默认构建目录：build/kylin-release
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${1:-$ROOT/build/kylin-release}"
BIN="$BUILD/bin"

if [[ ! -x "$BIN/test_gtest_tutorial" ]]; then
    echo "找不到 $BIN/test_gtest_tutorial" >&2
    echo "先执行：bash scripts/build_kylin.sh" >&2
    exit 1
fi

cd "$BIN"
./test_gtest_tutorial
./test_gtest_minijson
./test_gtest_wire
