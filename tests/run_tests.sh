#!/bin/sh
# 主机单元测试（需要一个 C 编译器：cc / gcc / clang / zig cc）
set -e
cd "$(dirname "$0")/.."
CC=${CC:-cc}
IDF=${IDF_PATH:-/workspace/work/kobi-sdk/esp-idf}
CJSON=$IDF/components/json/cJSON
mkdir -p build-host
SRCS="tests/test_core.c components/kobi_core/src/settings.c components/kobi_core/src/weather.c components/kobi_core/src/aichat.c components/kobi_core/src/calc.c components/kobi_core/src/aicfg.c components/kobi_core/src/chatlog.c components/kobi_core/src/pinyin.c components/kobi_core/src/pinyin_data.c components/kobi_core/src/r3_store.c components/kobi_core/src/r3_net.c components/kobi_core/src/r3_life.c $CJSON/cJSON.c"
# -O0 + UBSan（zig cc 默认开启 UB 检查）。注：本沙箱（aarch64 容器）里 zig 优化级别构建的程序启动即 Illegal instruction，与被测代码无关，见 NOTES
$CC -O0 -g -Wall -Wno-unused-result -Icomponents/kobi_core/include -I$CJSON $SRCS -lm -o build-host/test_core_dbg
./build-host/test_core_dbg
# r3 回归（每个用例有名字，docs/REVIEW-r3.md 引用）
R3SRCS=$(echo "$SRCS" | sed 's#tests/test_core.c#tests/test_r3.c#')
$CC -O0 -g -Wall -Wno-unused-result -Icomponents/kobi_core/include -I$CJSON $R3SRCS -lm -o build-host/test_r3_dbg
mkdir -p build-host/r3data
./build-host/test_r3_dbg
