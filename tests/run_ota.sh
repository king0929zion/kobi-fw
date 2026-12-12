#!/bin/sh
# r4.2：正式 OTA（kota）与资源分区（KRES）主机测试。需要：C 编译器、IDF 5.5.6 的 mbedtls 源码（编一次主机库）、
# 带 cryptography 的 Python（IDF 自带 Python 环境）、模拟器的 LVGL 目标文件（python3 sim/build_sim.py 之后才有）、gen_res.py 生成的资源包。
set -e
cd "$(dirname "$0")/.."
CC=${CC:-/workspace/kobi-sdk/bin/cc}
IDF=${IDF556:-/workspace/kobi-sdk-556/esp-idf}
M=$IDF/components/mbedtls/mbedtls; CJ=$IDF/components/json/cJSON; C=components/kobi_core/src
PYC=${PYCRYPTO:-/workspace/kobi-sdk-556/tools/python_env/idf5.5_py3.12_env/bin/python}
CC=$CC sh tests/build_mbedtls_host.sh
rm -rf build-host/ota; $PYC tests/gen_ota_fixtures.py build-host/ota >/dev/null
$CC -O0 -g -Wall -Wno-unused-result -Icomponents/kobi_core/include -I$CJ -I$M/include tests/test_ota.c $C/kota.c $C/r3_net.c $C/r41_logic.c $C/r3_life.c $C/r3_store.c \
    $C/kapi_crypto.c $C/aichat.c $C/aicfg.c $C/chatlog.c $C/settings.c $C/weather.c $C/calc.c $C/kprov.c $C/pinyin.c $C/pinyin_data.c tests/stub_rand.c $CJ/cJSON.c \
    build-host/libmbedcrypto_host.a -lm -lpthread -o build-host/test_ota_dbg
./build-host/test_ota_dbg build-host/ota > build-host/test_ota.out 2>&1 || { cat build-host/test_ota.out; exit 1; }
tail -1 build-host/test_ota.out
# KRES：真实 kres.c + 模拟器同一份 LVGL；资源包用 gen_res.py 现生成（与设备构建同一个工具）
LV=managed_components/lvgl__lvgl
ls build-sim/managed_components_lvgl__lvgl_src_core_lv_obj.c.o >/dev/null 2>&1 || { echo "先运行 python3 sim/build_sim.py"; exit 1; }
mkdir -p build-host/kres
python3 tools/gen_res.py components/kobi_ui/fonts build-host/kres/kobi-res.bin --ver 1 --tag r4.2 >/dev/null
FL="-O0 -g0 -fno-sanitize=undefined -DLV_CONF_INCLUDE_SIMPLE=1 -DLV_LVGL_H_INCLUDE_SIMPLE=1 -DKOBI_SIM=1 -w -Isim -I$LV -Icomponents/kobi_ui/include -Icomponents/kobi_ui/src -Icomponents/kobi_core/include -I$CJ"
for s in tests/test_kres.c components/kobi_ui/src/kres.c components/kobi_core/src/kapi_crypto.c components/kobi_core/src/r3_store.c; do $CC -c $FL $s -o build-host/kres/$(basename $s).o; done
$CC build-host/kres/*.o build-sim/managed_components_lvgl__lvgl_*.o build-sim/components_kobi_ui_fonts_kobi_font_fb12.c.o tests/stub_rand.c $CJ/cJSON.c -lm -lpthread -o build-host/test_kres_dbg
./build-host/test_kres_dbg build-host/kres/kobi-res.bin > build-host/test_kres.out 2>&1 || { cat build-host/test_kres.out; exit 1; }
tail -1 build-host/test_kres.out
# r4.3.1：Kobi 光栅化定点版对照 r4.3 浮点版（tests/raster_float_ref.c）
mkdir -p build-host/rz; for s in tests/test_raster.c tests/raster_float_ref.c components/kobi_ui/src/raster.c; do $CC -c $FL $s -o build-host/rz/rz_$(basename $s).o; done
$CC build-host/rz/rz_*.o build-sim/managed_components_lvgl__lvgl_*.o -lm -lpthread -o build-host/test_raster_dbg
./build-host/test_raster_dbg > build-host/test_raster.out 2>&1 || { cat build-host/test_raster.out; exit 1; }
tail -1 build-host/test_raster.out
