idf_component_register(SRCS "src/settings.c" "src/weather.c" "src/aichat.c" "src/calc.c" "src/aicfg.c" "src/chatlog.c" "src/pinyin.c" "src/pinyin_data.c" "src/r3_store.c" "src/r3_net.c" "src/r3_life.c" "src/kapi.c" "src/kapi_crypto.c" "src/r41_logic.c" "src/ktools.c" "src/ktools_exec.c" "src/kenv.c" "src/kbub.c" "src/kprov.c" "src/kota.c" "src/kr43.c" "src/kmaze.c" "src/k2048.c" "src/kwardrobe.c"
                       INCLUDE_DIRS "include"
                       REQUIRES json mbedtls
                       LDFRAGMENTS "linker.lf")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-misleading-indentation -Wno-format-truncation -Wno-error=format-truncation)
# r4.3.2：计算器解析器不内联（递归下降每层栈从 ~13 KB 降到 ~5.5 KB；计算本身在 PSRAM 大栈任务上跑，见 calc_set_runner）
set_source_files_properties(src/calc.c PROPERTIES COMPILE_OPTIONS "-fno-inline")
