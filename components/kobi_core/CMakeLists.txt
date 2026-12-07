idf_component_register(SRCS "src/settings.c" "src/weather.c" "src/aichat.c" "src/calc.c" "src/aicfg.c" "src/chatlog.c" "src/pinyin.c" "src/pinyin_data.c"
                       INCLUDE_DIRS "include"
                       REQUIRES json)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-misleading-indentation -Wno-format-truncation -Wno-error=format-truncation)
