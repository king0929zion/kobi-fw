cmake_minimum_required(VERSION 3.16)
# r4.0：应用描述里的版本固定为固件版本（与 components/kobi_core/include/kobi_r3.h 的 KOBI_FW_VERSION 一致），
# 不再用构建时的 git describe（之前会写进「<提交>-dirty」这类与发布无关的字符串）
set(PROJECT_VER "r4.0.1")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(kobi_os_fw)
