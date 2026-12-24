file(GLOB UI_SRCS "src/*.c" "fonts/*.c" "assets/*.c")
list(APPEND UI_SRCS "${CMAKE_CURRENT_LIST_DIR}/src/page_maze.c" "${CMAKE_CURRENT_LIST_DIR}/src/page_2048.c")
list(REMOVE_DUPLICATES UI_SRCS)
# r4.2：tools/res_fonts.txt 列出的大字库打进 res 分区（tools/gen_res.py），不再编进应用镜像
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../../tools/res_fonts.txt" RES_FONTS REGEX "^kobi_font_")
foreach(f ${RES_FONTS})
    list(REMOVE_ITEM UI_SRCS "${CMAKE_CURRENT_LIST_DIR}/fonts/${f}.c")
endforeach()
list(REMOVE_ITEM UI_SRCS "${CMAKE_CURRENT_LIST_DIR}/assets/icons_gen.c")
idf_component_register(SRCS ${UI_SRCS}
                       INCLUDE_DIRS "include" "src"
                       REQUIRES lvgl__lvgl kobi_core kobi_voice json
                       PRIV_REQUIRES mbedtls
                       LDFRAGMENTS "linker.lf")
target_compile_definitions(${COMPONENT_LIB} PUBLIC LV_LVGL_H_INCLUDE_SIMPLE=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-function -Wno-unused-variable -Wno-format-truncation -Wno-missing-field-initializers -Wno-error -Wno-misleading-indentation -Wno-error=format-truncation)
# Keep the animation and raster loops optimized for speed on C5.
set_source_files_properties(src/kobi.c src/nav.c src/raster.c src/kobi_engine.c PROPERTIES COMPILE_OPTIONS "-O2")

idf_build_get_property(PACK_PY PYTHON)
set(PACKED_ICONS "${CMAKE_CURRENT_BINARY_DIR}/icons_lz.c")
add_custom_command(OUTPUT "${PACKED_ICONS}"
    COMMAND "${PACK_PY}" "${CMAKE_CURRENT_LIST_DIR}/../../tools/pack_icons.py"
            "${CMAKE_CURRENT_LIST_DIR}/assets/icons_gen.c" "${PACKED_ICONS}"
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/assets/icons_gen.c" "${CMAKE_CURRENT_LIST_DIR}/../../tools/pack_icons.py"
    VERBATIM)
target_sources(${COMPONENT_LIB} PRIVATE "${PACKED_ICONS}")
