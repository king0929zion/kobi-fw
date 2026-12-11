idf_component_register(SRCS "main.c" "hal_esp.c" "hal_esp_net.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp32_c5_touch_lcd_2_8 kobi_ui kobi_core kobi_voice nvs_flash esp_wifi esp_netif esp_event mdns
                                esp_http_client esp-tls mbedtls fatfs wear_levelling esp_partition app_update bootloader_support
                                bt esp_timer esp_codec_dev lwip spi_flash esp_http_server espcoredump
                       EMBED_TXTFILES "ota_pub.pem" "ota_pub_release.pem")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-misleading-indentation -Wno-format-truncation -Wno-error=format-truncation)
