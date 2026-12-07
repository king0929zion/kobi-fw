#!/bin/bash
# r4 语音分支目标板构建：共享 SDK + 构建锁串行（沙箱只有 2 核）
# 用法：tools/vbuild.sh [构建目录]   默认 /workspace/kobi-build-voice
. /workspace/kobi-sdk/env.sh
cd "$(dirname "$0")/.."
B=${1:-/workspace/kobi-build-voice}
flock /workspace/kobi-sdk/.build.lock idf.py -B "$B" reconfigure build
