#!/bin/sh
# 主机单元测试（需要一个 C 编译器：cc / gcc / clang / zig cc）
set -e
cd "$(dirname "$0")/.."
CC=${CC:-cc}
if [ -z "$IDF_PATH" ]; then
  for d in /workspace/kobi-sdk/esp-idf /workspace/work/kobi-sdk/esp-idf; do [ -d "$d" ] && IDF_PATH=$d && break; done
fi
IDF=$IDF_PATH
CJSON=$IDF/components/json/cJSON
mkdir -p build-host
$CC -std=c11 -O2 -g -Wall -Wextra -Werror -Icomponents/kobi_core/include tests/test_kmaze.c components/kobi_core/src/kmaze.c -lm -o build-host/test_kmaze
./build-host/test_kmaze
$CC -std=c11 -O2 -g -Wall -Wextra -Werror -Icomponents/kobi_core/include tests/test_k2048.c components/kobi_core/src/k2048.c -o build-host/test_k2048
./build-host/test_k2048
$CC -std=c11 -D_POSIX_C_SOURCE=200809L -O2 -g -Wall -Wextra -Wno-misleading-indentation -Icomponents/kobi_core/include -I$CJSON tests/test_wardrobe.c components/kobi_core/src/kwardrobe.c components/kobi_core/src/r3_store.c $CJSON/cJSON.c -o build-host/test_wardrobe
./build-host/test_wardrobe
SRCS="tests/test_core.c components/kobi_core/src/settings.c components/kobi_core/src/weather.c components/kobi_core/src/aichat.c components/kobi_core/src/calc.c components/kobi_core/src/aicfg.c components/kobi_core/src/chatlog.c components/kobi_core/src/pinyin.c components/kobi_core/src/pinyin_data.c components/kobi_core/src/r3_store.c components/kobi_core/src/r3_net.c components/kobi_core/src/r3_life.c components/kobi_core/src/kprov.c components/kobi_core/src/kapi_crypto.c tests/stub_rand.c $CJSON/cJSON.c"
# -O0 + UBSan（zig cc 默认开启 UB 检查）。注：本沙箱（aarch64 容器）里 zig 优化级别构建的程序启动即 Illegal instruction，与被测代码无关，见 NOTES
$CC -O0 -g -Wall -Wno-unused-result -Icomponents/kobi_core/include -I$CJSON $SRCS -lm -lpthread -o build-host/test_core_dbg
./build-host/test_core_dbg
# r3 回归（每个用例有名字，docs/REVIEW-r3.md 引用）
R3SRCS=$(echo "$SRCS" | sed 's#tests/test_core.c#tests/test_r3.c#')
$CC -O0 -g -Wall -Wno-unused-result -Icomponents/kobi_core/include -I$CJSON $R3SRCS -lm -o build-host/test_r3_dbg
mkdir -p build-host/r3data
./build-host/test_r3_dbg
# r4.1 验收（评审《Kobi 需要修复与改进》固件侧场景，每个用例名带评审章节号）：进程内驱动真实 kapi，可控时钟 + 单文件写失败注入
R41SRCS="tests/test_r41.c components/kobi_core/src/kapi.c components/kobi_core/src/kwardrobe.c components/kobi_core/src/kapi_crypto.c components/kobi_core/src/r41_logic.c components/kobi_core/src/settings.c components/kobi_core/src/aicfg.c components/kobi_core/src/r3_store.c components/kobi_core/src/r3_net.c components/kobi_core/src/r3_life.c components/kobi_core/src/weather.c components/kobi_core/src/aichat.c components/kobi_core/src/chatlog.c components/kobi_core/src/calc.c components/kobi_core/src/ktools.c components/kobi_core/src/ktools_exec.c components/kobi_core/src/kenv.c components/kobi_core/src/kbub.c components/kobi_core/src/kprov.c components/kobi_core/src/kr43.c $CJSON/cJSON.c"
$CC -O0 -g -Wall -Wno-unused-result -DKAPI_TEST -Icomponents/kobi_core/include -I$CJSON $R41SRCS -lm -lpthread -o build-host/test_r41_dbg
./build-host/test_r41_dbg > build-host/test_r41.out 2>&1 || { cat build-host/test_r41.out; exit 1; }
tail -1 build-host/test_r41.out
# r4.2 验收：AI 工具 / 供应商适配器（录制响应回放）/ Key 迁移 / 气泡调度 / 温湿度 / 协议 1.2（同一组源文件）
R42SRCS=$(echo "$R41SRCS" | sed 's#tests/test_r41.c#tests/test_r42.c#')
$CC -O0 -g -Wall -Wno-unused-result -DKAPI_TEST -D_GNU_SOURCE -Icomponents/kobi_core/include -I$CJSON $R42SRCS -lm -lpthread -o build-host/test_r42_dbg
./build-host/test_r42_dbg > build-host/test_r42.out 2>&1 || { cat build-host/test_r42.out; exit 1; }
tail -1 build-host/test_r42.out
# r4.3 验收（纯逻辑）：息屏与夜间、情绪、人设与称呼、上下文组装与摘要、对话记录扩展、崩溃转储脱敏
R43SRCS="tests/test_r43.c components/kobi_core/src/kr43.c $(echo "$SRCS" | sed 's#tests/test_core.c##; s#components/kobi_core/src/pinyin.c##; s#components/kobi_core/src/pinyin_data.c##')"
$CC -O0 -g -Wall -Wno-unused-result -D_GNU_SOURCE -Icomponents/kobi_core/include -I$CJSON $R43SRCS -lm -o build-host/test_r43_dbg
./build-host/test_r43_dbg > build-host/test_r43.out 2>&1 || { cat build-host/test_r43.out; exit 1; }
tail -1 build-host/test_r43.out
# r4.3 协议 1.3 验收：真实 kapi（版本 / 设置可见性 / 人设预览 / 对话记录 / 轮转 / 崩溃转储脱敏）
R43ASRCS=$(echo "$R41SRCS" | sed 's#tests/test_r41.c#tests/test_r43_api.c#')
$CC -O0 -g -Wall -Wno-unused-result -Wno-unused-function -DKAPI_TEST -D_GNU_SOURCE -Icomponents/kobi_core/include -I$CJSON $R43ASRCS -lm -lpthread -o build-host/test_r43_api_dbg
./build-host/test_r43_api_dbg > build-host/test_r43_api.out 2>&1 || { cat build-host/test_r43_api.out; exit 1; }
tail -1 build-host/test_r43_api.out
# r4 语音：纯逻辑单元测试 + 连本地 mock 服务器（tests/mock_voice_server.py）的端到端场景
VSRCS="components/kobi_core/src/aicfg.c components/kobi_core/src/kprov.c components/kobi_core/src/kapi_crypto.c components/kobi_core/src/r3_store.c tests/stub_rand.c tests/test_voice.c tests/kv_port_posix.c components/kobi_voice/src/kv_util.c components/kobi_voice/src/kv_net.c components/kobi_voice/src/kv_proto.c components/kobi_voice/src/kv_pipe.c components/kobi_voice/src/kv_i18n.c $CJSON/cJSON.c"
$CC -O0 -g -Wall -Wno-unused-result -Icomponents/kobi_voice/include -Icomponents/kobi_core/include -I$CJSON $VSRCS -lm -lpthread -o build-host/test_voice_dbg
VPORT=${KV_MOCK_PORT:-0}
VLOG=$(mktemp "${TMPDIR:-/tmp}/kobi-voice.XXXXXXXX")
PY=${PYTHON:-python3}
$PY tests/mock_voice_server.py "$VPORT" "$VLOG" > build-host/mock_voice.out 2>&1 &
MOCK=$!
cleanup_voice() { kill "$MOCK" 2>/dev/null || true; rm -f "$VLOG"; }
trap cleanup_voice EXIT
i=0; while [ "$i" -lt 50 ] && ! grep -q '^READY ' build-host/mock_voice.out; do
    kill -0 "$MOCK" 2>/dev/null || { cat build-host/mock_voice.out; exit 1; }
    sleep 0.1; i=$((i+1))
done
VPORT=$(awk '/^READY [0-9]+$/ {print $2; exit}' build-host/mock_voice.out)
[ -n "$VPORT" ] || { cat build-host/mock_voice.out; exit 1; }
./build-host/test_voice_dbg "$VPORT" "$VLOG"
cleanup_voice
trap - EXIT
# r4.0 设备管理协议：主机单测 + 三方一致性（mock / 主机 kapi / 模拟器）+ 模拟器端到端
sh tests/run_api.sh
# r4.2 正式 OTA（kota：签名正确/错误/降级/HTTP/分区表/哈希/回滚）+ 资源分区 KRES（缺失/损坏/截断/不完整降级）
sh tests/run_ota.sh
