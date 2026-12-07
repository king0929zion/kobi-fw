/* kobi_voice 真机端口：main 在启动时注册音频操作（ES8311，24 kHz 单声道），然后 kv_init() */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    bool (*acquire)(int timeout_ms);                    /* 拿音频互斥量并打开 codec */
    void (*release)(void);
    int  (*mic_read)(int16_t *buf, int samples, int timeout_ms);
    int  (*spk_write)(const int16_t *buf, int samples);
    void (*spk_power)(bool on);                         /* 功放 */
} kv_audio_ops_t;
void kv_port_esp_init(const kv_audio_ops_t *audio);
#ifdef __cplusplus
}
#endif
