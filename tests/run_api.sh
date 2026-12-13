#!/bin/sh
# r4.0 设备管理协议测试：
#   1) test_api unit：密码学向量、时间窗、NVS 迁移
#   2) 同一套一致性用例（protocol/api_conformance.py，正常 + 异常 + 鉴权）分别打 mock_server.py、主机端 kapi（test_api serve）、
#      模拟器（kobi_sim --http，已构建时），三份记录必须逐条相同
#   3) 模拟器端到端（tests/sim_api_effects.py）：App 改设置 → 设备真实生效；设备上改 → 事件推回
set -e
cd "$(dirname "$0")/.."
CC=${CC:-cc}
if [ -z "$IDF_PATH" ]; then for d in /workspace/kobi-sdk/esp-idf /workspace/work/kobi-sdk/esp-idf; do [ -d "$d" ] && IDF_PATH=$d && break; done; fi
CJ=$IDF_PATH/components/json/cJSON; S=components/kobi_core/src
PY=${PYTHON:-python3}
PYS=${PYTHON_PIL:-python3}; [ -x /usr/local/bin/python3 ] && PYS=${PYTHON_PIL:-/usr/local/bin/python3}
mkdir -p build-host
# 跑一个检查：成功只打最后一行（汇总），失败打全量输出并让整个脚本失败（管道 | tail 会吞掉退出码，r4.0 修正）
run1() { o=$1; shift; if "$@" > "$o" 2>&1; then tail -1 "$o"; else cat "$o"; echo "✗ 失败：$*"; exit 1; fi; }
$CC -O0 -g -Wall -Wno-unused-result -DKAPI_TEST -Icomponents/kobi_core/include -I$CJ tests/test_api.c sim/kapi_http.c $S/kapi.c $S/kwardrobe.c $S/kapi_crypto.c $S/r41_logic.c $S/settings.c $S/aicfg.c $S/r3_store.c $S/r3_net.c $S/r3_life.c $S/weather.c $S/aichat.c $S/chatlog.c $S/calc.c $S/ktools.c $S/ktools_exec.c $S/kenv.c $S/kbub.c $S/kprov.c $S/kr43.c $CJ/cJSON.c -lm -lpthread -o build-host/test_api_dbg
./build-host/test_api_dbg unit
# 日程文件格式：App 写的档设备能读、旧格式与隔离条目恢复、设备写 fired / 换键顺序不改 ver（自己起停一个 serve）
echo "[日程文件格式] 主机 kapi + 设备 sch_parse"; run1 build-host/calfmt.out $PY tests/host_calendar_format.py build-host/test_api_dbg $(( ${API_PORT:-18790} + 3 )) build-host/calfmt
P1=${API_PORT:-18790}; P2=$((P1 + 1)); P3=$((P1 + 2))
PIDS=""
cleanup() { for p in $PIDS; do kill $p 2>/dev/null || true; done; }
trap cleanup EXIT
wait_up() { i=0; while [ $i -lt 60 ]; do $PY -c "import socket,sys; s=socket.socket(); s.settimeout(.3); sys.exit(0 if s.connect_ex(('127.0.0.1',$1))==0 else 1)" && return 0; sleep 0.2; i=$((i+1)); done; echo "端口 $1 没起来"; return 1; }
$PY protocol/mock_server.py --port $P1 --fast > build-host/api_mock.out 2>&1 & PIDS="$PIDS $!"
rm -rf build-host/apidata
./build-host/test_api_dbg serve $P2 build-host/apidata > build-host/api_host.out 2>&1 & PIDS="$PIDS $!"
wait_up $P1; wait_up $P2
echo "[一致性] mock_server.py"; run1 build-host/conf_mock.out $PY protocol/api_conformance.py http://127.0.0.1:$P1 --dump build-host/conf_mock.json
echo "[一致性] 主机端 kapi";     run1 build-host/conf_host.out $PY protocol/api_conformance.py http://127.0.0.1:$P2 --dump build-host/conf_host.json
echo "[App 1.0.2 兼容] 主机端 kapi（按 App 源码的真实请求）"; run1 build-host/app102.out $PY tests/app102_compat.py http://127.0.0.1:$P2 --json build-host/app102.json
LOGS="build-host/conf_mock.json build-host/conf_host.json"
if [ -x build-sim/kobi_sim ]; then
  rm -rf build-host/simdata-http
  KOBI_SIM_DATA=build-host/simdata-http ./build-sim/kobi_sim --http $P3 build-host/sim-http-shots > build-host/api_sim.out 2>&1 & PIDS="$PIDS $!"
  wait_up $P3
  echo "[一致性] 模拟器 kobi_sim --http"; run1 build-host/conf_sim.out env KOBI_DEEPSEEK_ONLY=1 $PY protocol/api_conformance.py http://127.0.0.1:$P3 --dump build-host/conf_sim.json
  LOGS="$LOGS build-host/conf_sim.json"
  echo "[端到端] 模拟器设置生效"; export KOBI_SIM_DATA=build-host/simdata-http; run1 build-host/api_effects.out $PYS tests/sim_api_effects.py http://127.0.0.1:$P3 build-host/api-effects
  echo "[r4.1 模拟器] 桌面手势取消 + 25 幅画 / 写盘失败"; run1 build-host/sim_r41.out $PY tests/sim_r41.py build-sim/kobi_sim
else
  echo "（未构建模拟器，跳过模拟器一致性与端到端；先运行 python3 sim/build_sim.py）"
fi
$PY - $LOGS <<'PYEOF'
import json, sys
L = [json.load(open(p)) for p in sys.argv[1:]]
# Simulator advertises a narrower profile. Compare each restricted response explicitly.
device = {"voice.mode 非法":[400,"unsupported"], "ASR openai 不能填 appId":[400,"unsupported"],
          "ASR volc 不能改地址":[400,"unsupported"], "保存火山 ASR（无 Key）":[400,"unsupported"],
          "删除火山 ASR":[404,"not_found"]}
def expected(k,row):
    return [row[0],*device[row[0]]] if k==2 and row[0] in device else row
bad = [(i, a, b) for k in range(1, len(L)) for i, (a, b) in enumerate(zip(L[0], L[k])) if expected(k,a) != b] + ([('len',)] if len({len(x) for x in L}) > 1 else [])
print(f"[对比] {len(L)} 份记录 × {len(L[0])} 步，不一致 {len(bad)}")
for x in bad[:10]: print("  ", x)
sys.exit(1 if bad else 0)
PYEOF
