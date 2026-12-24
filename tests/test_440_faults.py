"""Compile the release C paths with fake flash, timing and RTOS backends; no board writes."""
import os,subprocess,tempfile
from pathlib import Path
root=Path(__file__).resolve().parents[1]
os.chdir(root)
u=Path("components/kobi_ui/src")
h=Path("main/hal_esp.c")
n=Path("main/hal_esp_net.c")
def part(file,begin,end):
    c=file.read_text()
    i=c.index(begin)
    return c[i:c.index(end,i+len(begin))]+"\n"
src=r"""
#include "kobi_r41.h"
#include "kobi_core.h"
#include "kobi_engine.h"
#include <stdio.h>
#include <math.h>
#include <assert.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>
#define ESP_OK 0
#define ESP_LOGE(...)
#define ESP_LOGW(...)
#define LV_CLAMP(a,v,b) fminf((b),fmaxf((a),(v)))
static uint32_t tick;
#define lv_tick_get() tick
static int writes,commits,stored=100,notified,fail_commit;
static uint32_t fails;
static void set_i(const char*k,int32_t v){
    if (!strcmp(k,"bright")) {if (++writes==1) fails++; else stored=v;}
}
static void set_s(const char*k,const char*v){}
static void commit(void){commits++;if(fail_commit)fails++;}
static uint32_t errors(void){return fails;}
static const kv_backend_t KV={.set_i32=set_i,.set_str=set_s,.commit=commit,.failures=errors};
static kobi_settings_t g_set,s_saved;
#define kui_toast(...)
#define kapi_sync(x) notified++
"""+part(u/'app.c','static bool s_unsaved;', 'const kv_backend_t *kui_kv')+r"""
typedef int wl_handle_t,esp_err_t;
typedef struct {int format_if_mount_failed,max_files,allocation_unit_size;} esp_vfs_fat_mount_config_t;
typedef struct {int size;} esp_partition_t;
static int had_volume,format,nonempty,readerr,ok;
#define WL_INVALID_HANDLE -1
#define hal_kv_get_i32(...) had_volume
#define hal_kv_set_i32(...)
#define esp_partition_find_first(...) (&testpart)
#define vTaskDelay(...)
#define nvs_ok() true
static esp_partition_t testpart={.size=0xBE0000};
static int esp_partition_read(const esp_partition_t*p,int off,void*buf,int len){
    memset(buf,255,len);
    if(off<=nonempty && off+len>nonempty)((char*)buf)[nonempty-off]=42;
    return off==readerr?-1:0;
}
static int esp_vfs_fat_spiflash_mount_rw_wl(const char*a,const char*b,esp_vfs_fat_mount_config_t*c,int*d){
    format=c->format_if_mount_failed;return ok?0:-1;
}
"""+part(h,'static wl_handle_t s_wl','bool hal_data_readonly')+r"""
static int test_status=1,mark_ok,marked,healthy,timers,fail_timer;
#define hal_ota_state() test_status
#define hal_ota_mark_valid() (marked++,mark_ok)
#define hal_boot_healthy() healthy++
#define pdTICKS_TO_MS(x) (x)
#define xTaskGetTickCount() 92000
#define nvs_open(...) (-1)
#define nvs_set_i32(...)
#define nvs_set_str(...)
#define nvs_commit(...)
#define nvs_close(...)
#define esp_timer_start_once(...) (timers++,fail_timer)
#define esp_ota_mark_app_invalid_rollback_and_reboot() -1
#define kui_toast_safe(...)
#define data_rw_ok() true
typedef int nvs_handle_t;
static int s_hb_tick=91000,s_degraded;
static char s_hstate[16]="pending",s_hreason[96];
"""+part(h,'static int s_health_round','/* ================= r4 语音')+r"""
typedef void (*hal_ota_cb_t)(int,int,const char*,void*);
typedef struct {char version[16];unsigned size;} kota_manifest_t;
static char url[160]="https://A";
static kota_manifest_t *s_km;
static int s_km_key,cb_error;
static bool s_km_ok;
#define kapi_ota_url() url
#define esp_ota_get_next_update_partition(x) (&testpart)
#define kota_parse(body,m) (strcpy((m)->version,body),1)
#define kota_check(...) NULL
#define kota_verify(...) 1
#define kota_key_policy(...) NULL
#define KOTA_KEY_DEV 2
static void *queued;
#define hal_http_get_async(a,b,data) queued=data
static void cb(int stage,int pct,const char*m,void*ud){cb_error=stage;}
"""+part(n,'typedef struct {hal_ota_cb_t cb; void *ud; uint32_t seq;', 'int hal_ota_checked(')+r"""
typedef struct {uint32_t phase_us;float clock;kobi_engine_t eng;} mini;
static void advance(mini *k,float dt){
"""+part(u/'kobi.c','    k->phase_us+=','    k->breath_phase +=')+'}\n'+part(u/'page_desk.c','static double desk_time','static double s_last[')+part(u/'page_desk.c','static float drag_speed','static imu_det_t')+part(u/'r42_diag.c','typedef struct { uint64_t frames,','/* r4.3.1 性能窗口')+part(u/'r42_diag.c','static int render_ms_avg','void r42_perf_get')+r"""
typedef int lv_timer_t;
#define lv_timer_create(...) ((lv_timer_t*)1)
#define lv_timer_pause(...)
#define lv_timer_resume(...)
#define lv_timer_ready(...)
#define bsp_display_lock(...) true
#define bsp_display_unlock(...)
#define pdMS_TO_TICKS(x) x
#define lv_async_call(...) 1
#define LV_RESULT_OK 0
"""+part(h,'typedef struct { void (*fn)(void *);','uint32_t hal_rand(')+r"""
static int ordered;
static void order(void *arg){assert(ordered++==(int)(uintptr_t)arg);}
int main(void){
    kobi_settings_defaults(&g_set);s_saved=g_set;
    g_set.brightness=55;kui_settings_save();
    assert(s_unsaved && stored==100 && s_saved.brightness==100 && notified==0);
    save_settings(true);assert(!s_unsaved && stored==55 && notified==1 && writes==2);
    fail_commit=1;g_set.brightness=81;kui_settings_save();assert(s_unsaved && s_saved.brightness==55);
    fail_commit=0;g_set.brightness=55;kui_settings_save();assert(!s_unsaved && stored==55);
    nonempty=0x20000;readerr=-1;data_mount();assert(!format && s_data_ro);
    nonempty=testpart.size-1;data_mount();assert(!format);
    nonempty=-1;readerr=1024;data_mount();assert(!format);
    readerr=-1;had_volume=1;data_mount();assert(!format);
    had_volume=0;ok=1;data_mount();assert(format && !s_data_ro);
    puts("PASS settings write/commit recovery and five flash layouts");
    health_cb(NULL);assert(marked==1 && !healthy && !strcmp(s_hstate,"unknown") && timers==1);
    mark_ok=1;health_cb(NULL);assert(marked==2 && healthy==1 && !strcmp(s_hstate,"confirmed"));
    test_status=-1;fail_timer=1;health_cb(NULL);assert(!strcmp(s_hstate,"unknown") && marked==2);
    test_status=1;s_hb_tick=1;s_health_round=1;health_cb(NULL);assert(!strcmp(s_hstate,"unknown") && healthy==1);
    hal_ota_check_async(url,cb,NULL);void *a=queued;
    strcpy(url,"https://B");hal_ota_invalidate();assert(!hal_ota_ticket());
    hal_ota_check_async(url,cb,NULL);ota_meta_got(200,"B",1,queued);uint32_t b=hal_ota_ticket();
    assert(b && !cb_error);
    ota_meta_got(200,"A",1,a);assert(cb_error<0 && hal_ota_ticket()==b && !strcmp(s_km->version,"B"));
    strcpy(url,"https://C");assert(!hal_ota_ticket());
    hal_ota_check_async(url,cb,NULL);assert(!hal_ota_ticket());ota_meta_got(404,NULL,0,queued);assert(!hal_ota_ticket());
    free(s_km);puts("PASS OTA A/B late response, stale ticket, confirmation failure/retry, unknown, timer/rollback failure");
    tick=UINT32_MAX-500;double t=desk_time();tick=1700;assert(fabs(desk_time()-t-2.201)<1e-5);
    assert(drag_gate("ai",-43,0,0)==54 && drag_gate("ai",-43,0,1)==38 && drag_gate("ai",-43,41,1)==54);
    assert(!strcmp(drag_target(40,-41,"apps"),"apps") && !strcmp(drag_target(40,-52,"apps"),"control"));
    assert(drag_speed("ai",-1,0)==1 && drag_target(4,17,NULL)==NULL);
    for(int speed=75;speed<=125;speed+=25){
        mini k={0};kobi_engine_init(&k.eng,0,0);
        float dt=.033f*speed/100.f;
        for(unsigned j=0;j<78545455u;j++) advance(&k,dt);
        uint64_t expected=(uint64_t)78545455*330*speed;
        assert(k.phase_us==expected%898000000);
        kobi_engine_set_shape(&k.eng,1,k.clock);
        for(int j=0;j<60;j++)advance(&k,dt);
        assert(kobi_engine_shape_mix(&k.eng,k.clock)==1);
        k.phase_us=897990000; k.clock=897.99f;
        kobi_engine_set_shape(&k.eng,2,k.clock);kobi_engine_set_expr(&k.eng,&KOBI_EXPRS[3],3,k.clock);
        advance(&k,.033f);assert(fabsf(k.clock-k.eng.expr_at-.033f)<.001f);
        assert(kobi_engine_shape_mix(&k.eng,k.clock)>0 && kobi_engine_shape_mix(&k.eng,k.clock)<1);
    }
    puts("PASS 3 x 30 days of active motion, phase rollover, tick wrap, direction and speed gates");
    for (int j=0;j<1000000;j++) { FS.frames++;FS.render_us_sum+=10000;assert(render_ms_avg()==10);}
    for(int j=1;j<=100;j++) sample_us(&touch_samples,j*1000);
    assert(p95_ms(&touch_samples)==95);
    assert(hal_delivery_init());
    for(uintptr_t j=0;j<48;j++) assert(hal_ui_post_fragment(order,(void*)j));
    assert(!hal_ui_post_fragment(order,NULL));
    for(uintptr_t j=48;j<56;j++) assert(hal_ui_post_result(order,(void*)j));
    for(uintptr_t j=56;j<64;j++) assert(hal_ui_post_chat_ordered(order,(void*)j));
    while(post_count) deliver(delivery);
    assert(ordered==64);puts("PASS 1M frame mean, P95 and saturated UI FIFO with reserved completions");
}
"""
with tempfile.TemporaryDirectory() as folder:
    path=Path(folder)
    (path/'faults.c').write_text(src)
    cj=Path(os.environ['IDF_PATH'])/'components/json/cJSON'
    subprocess.run(['gcc','-O2','-g','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-Icomponents/kobi_core/include','-I'+str(u),'-I'+str(cj),path/'faults.c',u/'kobi_engine.c',u/'kobi_tables.c',*['components/kobi_core/src/'+f+'.c' for f in ['settings','r3_store','r41_logic']],'-lm','-o',path/'faults'],check=True)
    subprocess.run([path/'faults'],check=True)
