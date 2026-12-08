file(GLOB UI_SRCS "src/*.c" "fonts/*.c" "assets/*.c")
idf_component_register(SRCS ${UI_SRCS}
                       INCLUDE_DIRS "include" "src"
                       REQUIRES lvgl__lvgl kobi_core kobi_voice json)
target_compile_definitions(${COMPONENT_LIB} PUBLIC LV_LVGL_H_INCLUDE_SIMPLE=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-function -Wno-unused-variable -Wno-format-truncation -Wno-missing-field-initializers -Wno-error -Wno-misleading-indentation -Wno-error=format-truncation)
