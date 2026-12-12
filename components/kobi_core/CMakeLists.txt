idf_component_register(SRCS "src/settings.c" "src/weather.c" "src/aichat.c" "src/calc.c" "src/aicfg.c" "src/chatlog.c" "src/pinyin.c" "src/pinyin_data.c" "src/r3_store.c" "src/r3_net.c" "src/r3_life.c" "src/kapi.c" "src/kapi_crypto.c" "src/r41_logic.c" "src/ktools.c" "src/ktools_exec.c" "src/kenv.c" "src/kbub.c" "src/kprov.c" "src/kota.c" "src/kr43.c"
                       INCLUDE_DIRS "include"
                       REQUIRES json mbedtls
                       LDFRAGMENTS "linker.lf")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-misleading-indentation -Wno-format-truncation -Wno-error=format-truncation)
