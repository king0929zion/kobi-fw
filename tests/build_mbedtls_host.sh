#!/bin/sh
# r4.2：主机测试 / 模拟器用的 mbedtls（取自 ESP-IDF 自带源码，默认配置），只编一次：build-host/libmbedcrypto_host.a
set -e
cd "$(dirname "$0")/.."
CC=${CC:-cc}
[ -z "$IDF_PATH" ] && for d in /workspace/kobi-sdk-556/esp-idf /workspace/kobi-sdk/esp-idf; do [ -d "$d" ] && IDF_PATH=$d && break; done
M=$IDF_PATH/components/mbedtls/mbedtls
OUT=build-host/mbedtls; LIB=build-host/libmbedcrypto_host.a
[ -f "$LIB" ] && exit 0
mkdir -p $OUT
for f in $M/library/*.c; do
  o=$OUT/$(basename $f .c).o
  [ -f $o ] || echo "$f $o"
done | xargs -P 3 -n 2 sh -c "$CC -O1 -g0 -w -I$M/include -I$M/library -c \$0 -o \$1"
ZIG=${ZIG:-/workspace/kobi-sdk/pylib/ziglang/zig}; (command -v ar >/dev/null && ar rcs $LIB $OUT/*.o) || $ZIG ar rcs $LIB $OUT/*.o
echo "built $LIB"
