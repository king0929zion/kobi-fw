idf_component_register(SRCS "src/settings.c" "src/weather.c" "src/aichat.c" "src/calc.c"
                       INCLUDE_DIRS "include"
                       REQUIRES json)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-misleading-indentation -Wno-format-truncation -Wno-error=format-truncation)
