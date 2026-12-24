/* 真机平台层内部共享（hal_esp.c / hal_esp_net.c） */
#pragma once
#include "kobi_hal.h"
#include "kobi_core.h"
#include "kobi_r3.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_http_client.h"
#include "esp_codec_dev.h"

#define SR 24000
#define REC_MAX_S 15
extern SemaphoreHandle_t g_audio_mx;
bool hal_audio_open(void);
void hal_voice_init(void);     /* r4：注册 kobi_voice 音频操作 */
void hal_play_pcm(const int16_t *pcm, size_t samples);
/* Transfers a finished recording once. Caller frees it. */
uint8_t *hal_rec_take_wav(uint32_t *len);
void hal_wav_header(uint8_t *h, uint32_t bytes);
esp_http_client_handle_t hal_open_post(const hal_ai_cfg_t *cfg, const char *path, const char *ctype, int len, int timeout, esp_err_t *err);
bool hal_delivery_init(void);
bool hal_ui_post_fragment(void (*fn)(void *),void *arg);
bool hal_ui_post_result(void (*fn)(void *),void *arg);
bool hal_ui_post_chat_ordered(void (*fn)(void *), void *arg);
void hal_net_init(void);
void hal_net_post_ui(bool safe_mode);
bool hal_wifi_is_connected(void);
void hal_boot_stage(int stage);
extern const char *TAG_HAL;
