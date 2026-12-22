cmake_minimum_required(VERSION 3.16)
# r4.0 起：应用描述里的版本固定为固件版本（与 components/kobi_core/include/kobi_r3.h 的 KOBI_FW_VERSION 一致），
# 不再用构建时的 git describe（之前会写进「<提交>-dirty」这类与发布无关的字符串）
set(PROJECT_VER "r4.3.15")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/components/kobi_core/include/kobi_r3.h"
     KOBI_VERSION_LINE REGEX "^#define KOBI_FW_VERSION ")
if(NOT KOBI_VERSION_LINE STREQUAL "#define KOBI_FW_VERSION \"${PROJECT_VER}\"")
    message(FATAL_ERROR "KOBI_FW_VERSION must match PROJECT_VER for OTA and the device API")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(kobi_os_fw)

# r4.2 资源分区：tools/res_fonts.txt 列出的字库打包成 kobi-res.bin（KRES v1，tools/gen_res.py），
# `idf.py flash` 一并写到 res 分区（r4.3.1 起 0xA60000；r4.2–r4.3 为 0xE20000，跨 16 MiB 无法 mmap）；应用镜像不再包含这些字库
set(KOBI_RES_BIN "${CMAKE_BINARY_DIR}/kobi-res.bin")
file(STRINGS "${CMAKE_SOURCE_DIR}/tools/res_fonts.txt" KOBI_RES_FONTS REGEX "^kobi_font_")
set(KOBI_RES_DEPS "${CMAKE_SOURCE_DIR}/tools/gen_res.py" "${CMAKE_SOURCE_DIR}/tools/res_fonts.txt")
foreach(f ${KOBI_RES_FONTS})
    list(APPEND KOBI_RES_DEPS "${CMAKE_SOURCE_DIR}/components/kobi_ui/fonts/${f}.c")
endforeach()
idf_build_get_property(KOBI_PY PYTHON)
add_custom_command(OUTPUT "${KOBI_RES_BIN}"
                   COMMAND ${KOBI_PY} "${CMAKE_SOURCE_DIR}/tools/gen_res.py" "${CMAKE_SOURCE_DIR}/components/kobi_ui/fonts" "${KOBI_RES_BIN}" --ver 1 --tag r4.2
                   DEPENDS ${KOBI_RES_DEPS}
                   COMMENT "打包资源分区 kobi-res.bin")
add_custom_target(kobi_res ALL DEPENDS "${KOBI_RES_BIN}")
esptool_py_flash_to_partition(flash "res" "${KOBI_RES_BIN}")
