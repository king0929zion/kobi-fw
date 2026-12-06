idf_component_register(SRCS "main.c" "hal_esp.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp32_c5_touch_lcd_2_8 kobi_ui kobi_core nvs_flash esp_wifi esp_netif esp_event
                                esp_http_client esp-tls mbedtls fatfs wear_levelling esp_partition app_update bootloader_support
                                bt esp_timer esp_codec_dev lwip spi_flash)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-misleading-indentation -Wno-format-truncation -Wno-error=format-truncation)
