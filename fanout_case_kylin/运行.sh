#!/bin/bash
# 先编译，再跑分发延迟测试。
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
bash "$ROOT/build.sh"
cd "$ROOT/bin"
./test_fanout_delay
