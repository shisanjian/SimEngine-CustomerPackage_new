#!/bin/bash
# 在银河麒麟或其它 Linux 上编译分发延迟测试。不依赖 OMNeT++ 和整仓工程。
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

if [[ "$(uname -s)" != "Linux" ]]; then
    echo "这个工程要在 Linux 或银河麒麟上编译。" >&2
    exit 1
fi

CXX="${CXX:-g++}"
if ! command -v "$CXX" >/dev/null 2>&1; then
    echo "找不到编译器 $CXX。请先安装 g++。" >&2
    exit 1
fi

mkdir -p "$ROOT/bin"

"$CXX" -O3 -std=gnu++14 -fPIC -finput-charset=UTF-8 -fexec-charset=UTF-8 \
    -DSIMFANOUT_BUILD -I"$ROOT/include" \
    -shared -Wl,-soname,libsimfanout.so \
    "$ROOT/src/FanoutBus.cpp" \
    -o "$ROOT/bin/libsimfanout.so" -pthread

"$CXX" -O3 -std=gnu++14 -finput-charset=UTF-8 -fexec-charset=UTF-8 \
    -I"$ROOT/include" \
    "$ROOT/test/main.cpp" \
    -o "$ROOT/bin/test_fanout_delay" \
    -L"$ROOT/bin" -lsimfanout -pthread -Wl,-rpath,'$ORIGIN'

echo "编译完成：$ROOT/bin/test_fanout_delay"
