/* r4.2 设备自检 / 诊断（在 r3「启动与诊断」页上扩展）
 *   内存（当前 / 开机以来最低水位 / 最大块）、复位原因、帧率与渲染耗时、Wi-Fi、存储、传感器、供应商连通性、固件分区与资源包、
 *   诊断包导出（脱敏 JSON 写 SD；同一份内容经协议 GET /api/v1/diag 给 App）。
 * 脱敏规则：不含任何 Key / Token / 密码 / 配对密钥 / 会话令牌；SSID 只给 SHA-256 前 8 位与长度；IP 只给前两段；MAC 只给后 3 字节；
 * 不含便签、日程、聊天正文。 */
#include "kui.h"
#include "kapi.h"
#include "kres.h"
#include "kenv.h"
#include "kprov.h"
#include "kobi_voice.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif
#ifndef KOBI_PERFLOG_DEFAULT
#ifdef CONFIG_KOBI_PERF_LOG
#define KOBI_PERFLOG_DEFAULT 1
#else
#define KOBI_PERFLOG_DEFAULT 0
#endif
#endif

/* ---------------- 帧统计（LVGL 显示刷新事件） ---------------- */
typedef struct { uint64_t frames, render_us_sum; uint32_t sec_frames, fps_now, render_us_max, t_sec; uint32_t active_s, active_frames; uint32_t t0; } fstat_t;
static fstat_t FS;
typedef struct {uint16_t v[128]; unsigned n,pos;} sample_t;
static sample_t frame_samples,touch_samples;
static uint64_t stalls;
static void sample_us(sample_t *s,uint32_t us)
{
    s->v[s->pos++%128]=(uint16_t)(us>65535000?65535:(us+999)/1000);
    if (s->n<128) s->n++;
}
static int cmp_ms(const void *a,const void *b) {return *(const uint16_t*)a-*(const uint16_t*)b;}
static unsigned p95_ms(const sample_t *s)
{
    if (!s->n) return 0;
    uint16_t sorted[128];
    memcpy(sorted,s->v,s->n*sizeof *sorted);
    qsort(sorted,s->n,sizeof *sorted,cmp_ms);
    return sorted[(s->n*95-1)/100];
}
/* r4.3.1 性能窗口（串口性能日志用，每 2 秒一行后清零）：只统计真正画了东西的刷新 */
typedef struct { uint32_t frames, refr_us, refr_max, wait_us, flushes, px, touch_n, touch_us, touch_max; } pwin_t;
static pwin_t PW; static bool s_rendered; static uint32_t s_wait_t0, s_touch_t0; static bool s_perflog; static uint8_t s_plog_div;
extern uint32_t g_kobi_rend_us, g_kobi_rend_n, g_kobi_rend_max;
static void refr_start(lv_event_t *e) { (void)e; FS.t0 = hal_us(); s_rendered = false; }
static void render_start(lv_event_t *e) { (void)e; s_rendered = true; }
static void flush_start(lv_event_t *e)
{
    const lv_area_t *a = (const lv_area_t *)lv_event_get_param(e);
    PW.flushes++; if (a) PW.px += (uint32_t)lv_area_get_size(a);
}
static void wait_start(lv_event_t *e) { (void)e; s_wait_t0 = hal_us(); }
static void wait_finish(lv_event_t *e) { (void)e; PW.wait_us += hal_us() - s_wait_t0; }
static void refr_ready(lv_event_t *e)
{
    (void)e;
    uint32_t us = hal_us() - FS.t0;
    if (!s_rendered) return;   /* r4.3.1：没有重绘的空刷新不计（以前会把帧率与平均耗时都算错） */
    sample_us(&frame_samples,us); if (us>50000) stalls++;
    FS.frames++; FS.sec_frames++; FS.render_us_sum += us; if (us > FS.render_us_max) FS.render_us_max = us;
    PW.frames++; PW.refr_us += us; if (us > PW.refr_max) PW.refr_max = us;
    if (s_touch_t0) { uint32_t l = hal_us() - s_touch_t0; sample_us(&touch_samples,l); PW.touch_n++; PW.touch_us += l; if (l > PW.touch_max) PW.touch_max = l; s_touch_t0 = 0; }
}
/* 触摸延迟：按下（LVGL 读到触点）到下一次画完并送出的时间；不含触摸芯片自身扫描与屏幕响应 */
static void indev_pressed(lv_event_t *e) { (void)e; if (!s_touch_t0) s_touch_t0 = hal_us(); }
static void perf_line(void)
{
    uint32_t inf, inm, psf, psm; hal_heap_info(&inf, &inm, &psf, &psm);
    char b[256];
    uint32_t f = PW.frames;
    snprintf(b, sizeof b, "fps=%u refr=%u/%ums(avg/max) spiwait=%ums flush=%u px=%u(%u.%u屏) touch=%u/%ums(n=%u) kobi=%u/%ums(n=%u) cpu=%uMHz int=%uK(min %uK) ps=%uK",
             (unsigned)(f / 2), (unsigned)(f ? PW.refr_us / f / 1000 : 0), (unsigned)(PW.refr_max / 1000), (unsigned)(PW.wait_us / 1000),
             (unsigned)PW.flushes, (unsigned)PW.px, (unsigned)(PW.px / 76800), (unsigned)(PW.px % 76800 * 10 / 76800),
             (unsigned)(PW.touch_n ? PW.touch_us / PW.touch_n / 1000 : 0), (unsigned)(PW.touch_max / 1000), (unsigned)PW.touch_n,
             (unsigned)(g_kobi_rend_n ? g_kobi_rend_us / g_kobi_rend_n / 1000 : 0), (unsigned)(g_kobi_rend_max / 1000), (unsigned)g_kobi_rend_n,
             (unsigned)hal_cpu_mhz(), (unsigned)(inf / 1024), (unsigned)(inm / 1024), (unsigned)(psf / 1024));
    hal_perf_line(b);
}
bool r43_perflog_get(void) { return s_perflog; }
void r43_perflog_set(bool on) { s_perflog = on; hal_kv_set_i32("perflog", on); memset(&PW, 0, sizeof PW); g_kobi_rend_us = g_kobi_rend_n = g_kobi_rend_max = 0; }
static void fs_tick(lv_timer_t *t)
{
    (void)t;
    FS.fps_now = FS.sec_frames;
    if (FS.sec_frames >= 5) { FS.active_s++; FS.active_frames += FS.sec_frames; }   /* 有动画的秒（≥5 帧）才计入平均帧率 */
    if (FS.active_s >= 60) { FS.active_s /= 2; FS.active_frames /= 2; }            /* 指数衰减：约代表最近一分钟 */
    FS.sec_frames = 0;
    if (s_perflog && ++s_plog_div >= 2) {   /* 每 2 秒一行 */
        s_plog_div = 0; perf_line(); memset(&PW, 0, sizeof PW); g_kobi_rend_us = g_kobi_rend_n = g_kobi_rend_max = 0;
    }
}
void r42_diag_init(void)
{
    static bool done; if (done) return; done = true;
    lv_display_t *d = lv_display_get_default(); if (!d) return;
    lv_display_add_event_cb(d, refr_start, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(d, refr_ready, LV_EVENT_REFR_READY, NULL);
    lv_display_add_event_cb(d, render_start, LV_EVENT_RENDER_START, NULL);
    lv_display_add_event_cb(d, flush_start, LV_EVENT_FLUSH_START, NULL);
    lv_display_add_event_cb(d, wait_start, LV_EVENT_FLUSH_WAIT_START, NULL);
    lv_display_add_event_cb(d, wait_finish, LV_EVENT_FLUSH_WAIT_FINISH, NULL);
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in))
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) lv_indev_add_event_cb(in, indev_pressed, LV_EVENT_PRESSED, NULL);
    s_perflog = hal_kv_get_i32("perflog", KOBI_PERFLOG_DEFAULT) != 0;   /* 串口性能日志：默认关，诊断页可开（掉电保持） */
    lv_timer_create(fs_tick, 1000, NULL);
}
static int fps_active(void) { return FS.active_s ? (int)(FS.active_frames / FS.active_s) : 0; }
static int render_ms_avg(void) { return FS.frames ? (int)(FS.render_us_sum / FS.frames / 1000) : 0; }
void r42_perf_get(cJSON *o)
{
    cJSON_AddNumberToObject(o, "fpsNow", FS.fps_now); cJSON_AddNumberToObject(o, "fpsActive", fps_active());
    cJSON_AddNumberToObject(o, "renderMsAvg", render_ms_avg()); cJSON_AddNumberToObject(o, "renderMsMax", FS.render_us_max / 1000);
    cJSON_AddNumberToObject(o, "frames", FS.frames);
    cJSON_AddNumberToObject(o,"renderP95Ms",p95_ms(&frame_samples));
    cJSON_AddNumberToObject(o,"touchP95Ms",p95_ms(&touch_samples));
    cJSON_AddNumberToObject(o,"framesOver50Ms",stalls);
    hal_bootinfo_t info={0};hal_boot_info(&info);
    cJSON_AddNumberToObject(o,"largestInternal",info.largest_int);
#ifdef ESP_PLATFORM
    cJSON_AddNumberToObject(o,"uiStackMinBytes",uxTaskGetStackHighWaterMark(NULL));
#endif
}

/* ---------------- 诊断 JSON（脱敏） ---------------- */
static void hex8(const char *s, char out[17]) { uint8_t d[32]; kc_sha256(s, strlen(s), d); for (int i = 0; i < 8; i++) sprintf(out + i * 2, "%02x", d[i]); out[16] = 0; }
void r42_diag_json(cJSON *o)
{
    hal_bootinfo_t b; hal_boot_info(&b);
    hal_devinfo_t d; hal_device_info(&d);
    hal_storage_t s; hal_storage_info(&s);
    uint32_t inf, inm, psf, psm; hal_heap_info(&inf, &inm, &psf, &psm);
    cJSON_AddNumberToObject(o, "v", 1);
    cJSON_AddStringToObject(o, "fw", KOBI_FW_VERSION); cJSON_AddStringToObject(o, "board", KOBI_BOARD_ID); cJSON_AddStringToObject(o, "idf", d.idf); cJSON_AddStringToObject(o, "chip", d.chip);
    { size_t ml = strlen(d.mac); cJSON_AddStringToObject(o, "macTail", ml >= 8 ? d.mac + ml - 8 : ""); }
    cJSON_AddNumberToObject(o, "uptime", (double)(lv_tick_get() / 1000));
    cJSON *bt = cJSON_AddObjectToObject(o, "boot");
    cJSON_AddStringToObject(bt, "resetReason", hal_reset_reason_text(b.reset_reason)); cJSON_AddNumberToObject(bt, "lastStage", b.last_stage);
    cJSON_AddNumberToObject(bt, "crashStreak", b.crash_streak); cJSON_AddBoolToObject(bt, "safeMode", b.safe_mode); cJSON_AddBoolToObject(bt, "coredump", b.coredump);
    { hal_health_t hh; hal_health_get(&hh); cJSON_AddStringToObject(bt, "ota", hh.ota); cJSON_AddStringToObject(bt, "healthReason", hh.reason); cJSON_AddNumberToObject(bt, "degraded", hh.degraded); }
    cJSON *m = cJSON_AddObjectToObject(o, "mem");
    cJSON_AddNumberToObject(m, "internalFree", inf); cJSON_AddNumberToObject(m, "internalMin", inm); cJSON_AddNumberToObject(m, "internalLargest", b.largest_int);
    cJSON_AddNumberToObject(m, "psramTotal", d.psram_total); cJSON_AddNumberToObject(m, "psramFree", psf); cJSON_AddNumberToObject(m, "psramMin", psm);
    r42_perf_get(cJSON_AddObjectToObject(o, "perf"));
    cJSON *w = cJSON_AddObjectToObject(o, "wifi");
    { char ssid[40] = ""; hal_wifi_state_t ws = hal_wifi_state(ssid, sizeof ssid); static const char *const WN[] = {"off", "idle", "connecting", "connected", "failed"};
      cJSON_AddStringToObject(w, "state", WN[ws]);
      if (ssid[0]) { char h[17]; hex8(ssid, h); cJSON_AddStringToObject(w, "ssidHash", h); cJSON_AddNumberToObject(w, "ssidLen", (double)strlen(ssid)); }
      if (ws == HAL_WIFI_CONNECTED) { cJSON_AddNumberToObject(w, "rssi", hal_wifi_rssi()); char ip[20] = ""; hal_ip_str(ip, sizeof ip); char *p = strchr(ip, '.'); if (p) p = strchr(p + 1, '.'); if (p) strcpy(p, ".x.x"); cJSON_AddStringToObject(w, "ip", ip); } }
    cJSON *st = cJSON_AddObjectToObject(o, "storage");
    cJSON_AddNumberToObject(st, "flash", s.flash_total); cJSON_AddNumberToObject(st, "appSize", s.app_size); cJSON_AddNumberToObject(st, "appPart", s.app_part);
    cJSON_AddNumberToObject(st, "dataTotal", s.data_total); cJSON_AddNumberToObject(st, "dataUsed", s.data_used); cJSON_AddBoolToObject(st, "dataReadonly", hal_data_readonly());
    cJSON_AddBoolToObject(st, "sd", s.sd_present); if (s.sd_present) { cJSON_AddNumberToObject(st, "sdTotal", (double)s.sd_total); cJSON_AddNumberToObject(st, "sdFree", (double)s.sd_free); }
    cJSON *pt = cJSON_AddObjectToObject(o, "partitions");
    { hal_partinfo_t pi; hal_part_info(&pi); cJSON_AddStringToObject(pt, "running", pi.running); cJSON_AddStringToObject(pt, "next", pi.next); cJSON_AddStringToObject(pt, "state", pi.state);
      cJSON_AddNumberToObject(pt, "runningAddr", pi.run_addr); cJSON_AddNumberToObject(pt, "runningSize", pi.run_size); cJSON_AddNumberToObject(pt, "resAddr", pi.res_addr); cJSON_AddNumberToObject(pt, "resSize", pi.res_size);
      cJSON_AddStringToObject(pt, "table", KOBI_PTAB_ID); }
    cJSON *r = cJSON_AddObjectToObject(o, "res");
    { char sh[65]; kres_sha_hex(sh); cJSON_AddStringToObject(r, "status", kres_status_name(kres_status())); cJSON_AddNumberToObject(r, "version", kres_version());
      cJSON_AddStringToObject(r, "tag", kres_tag()); cJSON_AddNumberToObject(r, "size", (double)kres_size()); cJSON_AddNumberToObject(r, "fonts", kres_font_count()); sh[16] = 0; cJSON_AddStringToObject(r, "sha256Prefix", sh); }
    cJSON *se = cJSON_AddObjectToObject(o, "sensors");
    { float t = 0, h = 0; bool ok = kenv_now(&t, &h); static const char *const EN[] = {"unknown", "ok", "warming", "missing"};
      cJSON_AddStringToObject(se, "env", EN[kenv_state()]); if (ok) { cJSON_AddNumberToObject(se, "tempC", (int)(t * 10) / 10.0); cJSON_AddNumberToObject(se, "rh", (int)h); } }
    cJSON *pv = cJSON_AddObjectToObject(o, "providers");   /* 只有 id 与是否就绪，不含地址与 Key */
    { kui_ai_load(); const ai_prov_t *dp = ai_cfg_default(&g_ai); cJSON_AddStringToObject(pv, "llm", dp ? dp->preset : ""); cJSON_AddBoolToObject(pv, "llmReady", dp && dp->key[0] && dp->model[0]);
      extern void kvui_speech_load(kp_speech_t *sp); kp_speech_t *sp = (kp_speech_t *)malloc(sizeof *sp);
      if (sp) { kvui_speech_load(sp); cJSON_AddStringToObject(pv, "asr", sp->asr); cJSON_AddStringToObject(pv, "tts", sp->tts);
                char k[200], kf[16]; cJSON_AddBoolToObject(pv, "asrReady", kp_speech_ready(sp, &g_ai, KP_ASR, sp->asr, k, sizeof k, kf, sizeof kf));
                cJSON_AddBoolToObject(pv, "ttsReady", kp_speech_ready(sp, &g_ai, KP_TTS, sp->tts, k, sizeof k, kf, sizeof kf)); memset(k, 0, sizeof k); free(sp); } }
    cJSON_AddNumberToObject(o, "generatedAt", (double)hal_unix_now());
}

/* ---------------- 界面：在「启动与诊断」页追加的部分 ---------------- */
static lv_obj_t *s_body; static void (*s_redraw)(void);
static char s_pt[3][64];
static void ptest_done(int kind, const char *id, bool ok, const char *why, int ms)
{
    if (kind < 0 || kind > 2) return;
    if (ok) snprintf(s_pt[kind], sizeof s_pt[0], "%s · 通过 · %d ms", id, ms);
    else snprintf(s_pt[kind], sizeof s_pt[0], "%s · 失败 · %s", id, why ? why : "");
    if (s_redraw) s_redraw();
}
extern int r42_provider_test_ex(int kind, const char *id, bool api, void (*ui)(int, const char *, bool, const char *, int));
static void ptest_cb(lv_event_t *e)
{
    int kind = (int)(intptr_t)lv_event_get_user_data(e);
    int r = r42_provider_test_ex(kind, NULL, false, ptest_done);
    snprintf(s_pt[kind], sizeof s_pt[0], "%s", r == 0 ? "测试中…" : r == 412 ? "未配置" : r == 404 ? "没有这个服务商" : "正在测试其它项");
    if (s_redraw) s_redraw();
}
static void perflog_cb(lv_event_t *e)
{
    (void)e; r43_perflog_set(!s_perflog);
    kui_toast(s_perflog ? "串口性能日志已开（115200，每 2 秒一行 [perf]）" : "串口性能日志已关");
    if (s_redraw) s_redraw();
}
static void export_cb(lv_event_t *e)
{
    (void)e;
    const char *sd = hal_sd_dir(); if (!sd) { kui_toast("未插入 SD 卡"); return; }
    cJSON *o = cJSON_CreateObject(); r42_diag_json(o); char *j = cJSON_Print(o); cJSON_Delete(o);
    char p[96]; time_t t = (time_t)hal_unix_now(); struct tm tm; localtime_r(&t, &tm);
    char fn[40]; strftime(fn, sizeof fn, "kobi-diag-%Y%m%d-%H%M.json", &tm); snprintf(p, sizeof p, "%s/%s", sd, fn);
    FILE *f = j ? fopen(p, "w") : NULL; bool ok = f && fputs(j, f) >= 0; if (f) ok = fclose(f) == 0 && ok;
    hal_sd_release(); free(j);
    kui_toast(ok ? "诊断包已导出到 SD 卡（已脱敏）" : "导出失败");
}
static void kv_row(lv_obj_t *l, const char *k, const char *v)
{
    lv_obj_t *r = kui_row(l, NULL, k, NULL, false, NULL, NULL); lv_obj_set_height(r, 34);
    lv_obj_t *vl = kui_label(r, v, &kobi_font_b12, T.on_surface); lv_label_set_long_mode(vl, LV_LABEL_LONG_DOT); lv_obj_set_style_max_width(vl, 170, 0);
}
static void sec(lv_obj_t *b, const char *t) { lv_obj_t *l = kui_label(b, t, &kobi_font_b11, T.on_surface_var); lv_obj_set_style_pad_left(l, 6, 0); lv_obj_set_style_pad_top(l, 4, 0); }
void r42_diag_draw(lv_obj_t *body, void (*redraw)(void))
{
    s_body = body; s_redraw = redraw;
    char v[80];
    uint32_t inf, inm, psf, psm; hal_heap_info(&inf, &inm, &psf, &psm); hal_bootinfo_t b; hal_boot_info(&b);
    sec(body, "内存与帧率");
    lv_obj_t *l = kui_list(body);
    snprintf(v, sizeof v, "%u KB · 最低 %u KB", (unsigned)(inf / 1024), (unsigned)(inm / 1024)); kv_row(l, "内部 RAM", v);
    snprintf(v, sizeof v, "%u KB", (unsigned)(b.largest_int / 1024)); kv_row(l, "内部最大块", v);
    snprintf(v, sizeof v, "%u KB · 最低 %u KB", (unsigned)(psf / 1024), (unsigned)(psm / 1024)); kv_row(l, "PSRAM", v);
    snprintf(v, sizeof v, "%d fps · 动画 %d fps", (int)FS.fps_now, fps_active()); kv_row(l, "帧率", v);
    snprintf(v, sizeof v, "平均 %d ms · 最长 %d ms", render_ms_avg(), (int)(FS.render_us_max / 1000)); kv_row(l, "单帧渲染", v);
    { lv_obj_t *r = kui_row(l, NULL, "串口性能日志", NULL, false, perflog_cb, NULL); lv_obj_set_height(r, 34);   /* r4.3.1：每 2 秒一行，115200 串口 */
      kui_label(r, s_perflog ? "开 · 每 2 秒" : "关", &kobi_font_b12, s_perflog ? T.primary : T.on_surface); }
    kui_list_done(l);
    sec(body, "网络与存储");
    l = kui_list(body);
    { char ssid[40] = ""; hal_wifi_state_t ws = hal_wifi_state(ssid, sizeof ssid);
      if (ws == HAL_WIFI_CONNECTED) snprintf(v, sizeof v, "%s · %d dBm", ssid, hal_wifi_rssi()); else snprintf(v, sizeof v, "%s", ws == HAL_WIFI_OFF ? "已关闭" : ws == HAL_WIFI_CONNECTING ? "连接中" : "未连接");
      kv_row(l, "Wi-Fi", v); }
    { hal_storage_t s; hal_storage_info(&s);
      snprintf(v, sizeof v, "%.1f / %.1f MB%s", s.data_used / 1048576.0, s.data_total / 1048576.0, hal_data_readonly() ? " · 停写" : ""); kv_row(l, "数据分区", v);
      if (s.sd_present) snprintf(v, sizeof v, "剩余 %.1f / %.1f GB", s.sd_free / 1073741824.0, s.sd_total / 1073741824.0); else snprintf(v, sizeof v, "未插入");
      kv_row(l, "SD 卡", v); }
    { float t = 0, h = 0; kenv_state_t es = kenv_state();
      if (kenv_now(&t, &h)) snprintf(v, sizeof v, "%.1f° · %d%%%s", t, (int)h, es == KENV_WARMING ? " · 补偿中" : ""); else snprintf(v, sizeof v, "%s", es == KENV_MISSING ? "未检测到" : "读取中");
      kv_row(l, "温湿度传感器", v); }
    kui_list_done(l);
    sec(body, "固件分区与资源");
    l = kui_list(body);
    { hal_partinfo_t pi; hal_part_info(&pi); hal_storage_t s; hal_storage_info(&s);
      snprintf(v, sizeof v, "%s · %s", pi.running, pi.state); kv_row(l, "运行分区", v);
      snprintf(v, sizeof v, "%.2f / %.0f MB（%u%%）", s.app_size / 1048576.0, s.app_part / 1048576.0, s.app_part ? (unsigned)((uint64_t)s.app_size * 100 / s.app_part) : 0); kv_row(l, "应用镜像", v);
      char sh[65]; kres_sha_hex(sh); sh[8] = 0;
      if (kres_status() == KRES_OK) snprintf(v, sizeof v, "v%u · %s · %s", (unsigned)kres_version(), kres_tag(), sh); else snprintf(v, sizeof v, "异常（%s）", kres_status_name(kres_status()));
      kv_row(l, "资源包", v); }
    kui_list_done(l);
    sec(body, "供应商连通性");
    l = kui_list(body);
    static const char *const KN[] = {"对话模型", "语音识别", "语音合成"};
    for (int k = 0; k < 3; k++) {
        lv_obj_t *r = kui_row(l, NULL, KN[k], NULL, false, ptest_cb, (void *)(intptr_t)k); lv_obj_set_height(r, 34);
        lv_obj_t *vl = kui_label(r, s_pt[k][0] ? s_pt[k] : "点按测试", &kobi_font_b12, s_pt[k][0] && strstr(s_pt[k], "失败") ? T.error : T.on_surface);
        lv_label_set_long_mode(vl, LV_LABEL_LONG_DOT); lv_obj_set_style_max_width(vl, 170, 0);
    }
    kui_list_done(l);
    lv_obj_t *br = kui_obj(body); lv_obj_set_size(br, lv_pct(100), LV_SIZE_CONTENT); lv_obj_set_flex_flow(br, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_style_pad_column(br, 8, 0); lv_obj_set_style_pad_hor(br, 12, 0);
    kui_btn(br, "save", "导出诊断包到 SD", BTN_TONAL, export_cb, NULL);
}
void r42_diag_detach(void) { s_body = NULL; s_redraw = NULL; }
