#!/bin/bash
# r4.2 目标板构建：ESP-IDF 5.5.6（/workspace/kobi-sdk-556），构建锁串行（沙箱只有 2 核）
# 用法：tools/build556.sh [构建目录]   默认 /workspace/kobi-build-r42
. /workspace/kobi-sdk-556/env.sh >/dev/null
cd "$(dirname "$0")/.."
B=${1:-/workspace/kobi-build-r42}
flock /workspace/kobi-sdk/.build.lock idf.py -B "$B" ${RECONF-reconfigure} build
