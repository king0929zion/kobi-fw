"""Run the ESP recording code with deterministic codec and RTOS stubs."""
import subprocess, tempfile
from pathlib import Path

src=Path('main/hal_esp.c').read_text()
rec=src[src.index('#include <stdatomic.h>',src.index('/* ================= 录音')):src.index('typedef struct { char path[128]; hal_result_cb_t')]
rec=src[src.index('static bool audio_write('):src.index('void hal_play_pcm(')]+rec
pre=r"""
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <assert.h>
#include <stdbool.h>
#include <math.h>
#include <string.h>
#define SR 24000
#define REC_MAX_S 15
#define ESP_CODEC_DEV_OK 0
#define ESP_LOGE(...)
#define ESP_LOGW(...)
#define pdTRUE 1
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define MALLOC_CAP_SPIRAM 1
#define KFS_OK 0
enum { HAL_MIC_BUSY, HAL_MIC_CODEC, HAL_MIC_NOMEM, HAL_MIC_OK };
typedef unsigned TickType_t;
static int alloc_fail, task_fail, available=1, ticks, delayed;
static int s_codec, g_audio_mx;
static void (*worker)(void *);
static int xSemaphoreTake(int m,int t) { if (!available) return 0; available=0; return 1; }
static void xSemaphoreGive(int m) { assert(!available); available=1; }
static int hal_audio_open(void) { return 1; }
static void *owned;
static void *heap_caps_malloc(size_t n,int cap) { assert(!owned); return owned=alloc_fail ? NULL : malloc(n); }
static void release(void *p) { if(p) { assert(owned==p); owned=NULL; free(p); } }
#define free release
static int xTaskCreate(void (*w)(void*),const char*n,int s,void*p,int a,void*h) { if(task_fail)return 0; worker=w; return 1; }
static void vTaskDelete(void*p) { worker=NULL; }
static void vTaskDelay(unsigned t) { ticks+=t; if(worker && !delayed) worker(NULL); }
static unsigned xTaskGetTickCount(void) { return ticks; }
static int esp_codec_dev_read(int c,int16_t*b,size_t n) { for(size_t i=0;i<n/2;i++) b[i]=i%2 ? -1 : 257;return 0; }
static int written;
static int esp_codec_dev_write(int c,int16_t*b,size_t n) {
    assert(n<=480 && n%4==0);
    for(size_t i=0;i<n/2;i+=2) { assert(b[i]==written && b[i+1]==written); written++; }
    return 0;
}
static int kfs_write(const char*p,uint8_t*d,size_t n) {
    assert(n==720044 && !memcmp(d,"RIFF",4) && !memcmp(d+36,"data",4));
    assert(d[44]==1 && d[n-1]==1);
    return strcmp(p,"ok");
}
"""
post=r"""
static void idle(void){ assert(!owned && available && rec_state==REC_IDLE && !s_wav && !worker); }
int main(void) {
    int16_t mono[253]; for(int i=0;i<253;i++) mono[i]=i;
    assert(audio_write(mono,253) && written==253);
    assert(audio_read(mono,253)); for(int i=0;i<253;i++) assert(mono[i]==257);
    alloc_fail=1; assert(!hal_rec_start()); idle(); alloc_fail=0;
    task_fail=1; assert(!hal_rec_start()); idle(); task_fail=0;
    for(int i=0;i<100;i++) {
        assert(hal_rec_start()); assert(!hal_rec_start());
        hal_rec_cancel(); assert(!hal_rec_start()); worker(NULL); idle();
        assert(hal_rec_start()); delayed=1; hal_rec_stop();
        assert(!hal_rec_save_wav("ok",NULL)); worker(NULL); idle(); delayed=0;
        assert(hal_rec_start()); hal_rec_stop(); assert(!hal_rec_save_wav("ok",NULL)); idle();
        assert(hal_rec_start()); worker(NULL); hal_rec_cancel(); idle();
        assert(hal_rec_start()); worker(NULL); hal_rec_stop(); assert(hal_rec_limit_hit());
        int ms=0; assert(hal_rec_save_wav(i%2?"err":"ok",&ms)==!(i%2));
        assert(ms==15000 && !hal_rec_save_wav("ok",NULL)); idle();
    }
    puts("PASS 500 recording cycles + allocation and task failures");
}
"""
with tempfile.TemporaryDirectory() as d:
    path=Path(d)/'rec'
    subprocess.run(['cc','-std=c11','-O1','-fsanitize=address,undefined','-no-pie','-x','c','-','-lm','-o',str(path)], input=pre+rec+post,text=True,check=True)
    subprocess.run([str(path)],check=True)
