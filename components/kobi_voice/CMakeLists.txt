# kobi_voice：r4 语音对话（纯逻辑 src/ 可主机测试；port/ 为 ESP-IDF 端口）
set(srcs "src/kv_util.c" "src/kv_net.c" "src/kv_proto.c" "src/kv_pipe.c" "src/kv_i18n.c" "port/kv_port_esp.c")
set(reqs json kobi_core)   # r4.2：供应商适配器 kprov（纯逻辑）
set(priv esp-tls mbedtls esp_timer lwip freertos log heap esp_hw_support)
# ESP-SR（WakeNet9s，ESP32-C5 只有无 AFE 版本）。组件管理器拉取 espressif/esp-sr 2.6.2（idf >=5.0，含 esp32c5 库）
idf_build_get_property(build_components BUILD_COMPONENTS)
if("espressif__esp-sr" IN_LIST build_components)
    list(APPEND priv espressif__esp-sr)
    set(have_sr 1)
else()
    set(have_sr 0)
endif()
idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       REQUIRES ${reqs}
                       PRIV_REQUIRES ${priv})
target_compile_definitions(${COMPONENT_LIB} PRIVATE KOBI_VOICE_HAVE_SR=${have_sr})
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
if(have_sr)
    # 唤醒词模型（wn9s_nihaoxiaozhi，用 esp-sr 的 pack_model.py 打包，约 123 KiB）嵌进应用镜像：不新增 model 分区，分区表不变
    target_add_binary_data(${COMPONENT_LIB} "model/srmodels.bin" BINARY)
endif()
