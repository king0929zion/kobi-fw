/* r3 新页面：硬件自检、备份与恢复、手机配网、网页管理、语音备忘、启动与诊断、高级设置、已保存的网络。
 * 风格沿用原型 M3E：大圆角容器、色块按钮、无阴影无光晕。 */
#include "kui.h"
#include "kapi.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <math.h>

extern const char WEB_PROV_HTML[], WEB_MGR_HTML[];
extern void kui_ai_reload(void);
extern bool kui_ai_apply_prov(const char *base, const char *model, const char *key, const char *stt_model);

static void time_str(char *o, size_t c, const char *fmt) { struct tm t; hal_time_now(&t); strftime(o, c, fmt, &t); }
static lv_obj_t *hint(lv_obj_t *p, const char *t)
{
    lv_obj_t *l = kui_label(p, t, F_BODY_S, T.on_surface_var);
    lv_obj_set_width(l, lv_pct(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_text_line_space(l, 3, 0);
    return l;
}
static lv_obj_t *card(lv_obj_t *p)
{
    lv_obj_t *c = kui_obj(p); lv_obj_set_size(c, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_radius(c, 20, 0); lv_obj_set_style_bg_color(c, T.sc_low, 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(c, 12, 0); lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(c, 6, 0);
    return c;
}
static lv_obj_t *btn_row(lv_obj_t *p)
{
    lv_obj_t *r = kui_obj(p); lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_style_pad_column(r, 8, 0); lv_obj_set_style_pad_row(r, 6, 0);
    return r;
}

/* ============================== 硬件自检 ============================== */
enum { ST_LCD, ST_TOUCH, ST_MIC, ST_SPK, ST_IMU, ST_ENV, ST_RTC, ST_WIFI, ST_BLE, ST_SD, ST_MEM, ST_N };
static st_item_t SI[ST_N] = {
    {"lcd", "屏幕四色", ST_PENDING, ""}, {"touch", "触摸四角", ST_PENDING, ""}, {"mic", "麦克风录音", ST_PENDING, ""}, {"speaker", "扬声器回放", ST_PENDING, ""},
    {"imu", "IMU 三轴", ST_PENDING, ""}, {"env", "温湿度", ST_PENDING, ""}, {"rtc", "RTC 时钟", ST_PENDING, ""}, {"wifi", "Wi-Fi", ST_PENDING, ""},
    {"ble", "蓝牙 BLE", ST_PENDING, ""}, {"sd", "SD 读写", ST_PENDING, ""}, {"mem", "内存水位", ST_PENDING, ""}};
static lv_obj_t *s_stb, *s_full; static lv_timer_t *s_stt; static int s_step = -1, s_sub, s_corner_mask;
static void st_draw(void);
static void st_next(void);
void selftest_api_get(cJSON *o);
static void st_set(int i, st_res_t r, const char *d) { SI[i].r = r; snprintf(SI[i].detail, sizeof SI[i].detail, "%s", d ? d : ""); }
static void full_close(void) { if (s_full) { lv_obj_delete(s_full); s_full = NULL; } }
static void ask_cb(int i, void *ud) { int it = (int)(intptr_t)ud; st_set(it, i == 1 ? ST_PASS : ST_FAIL, i == 1 ? "用户确认正常" : "用户判定异常"); st_next(); }
static void ask(int it, const char *q) { static const char *const L[] = {"不正常", "正常"}; static const btn_style_t S[] = {BTN_TEXT, BTN_PTONAL}; kui_dialog_show(kui_dialog(SI[it].name, q, L, S, 2, ask_cb, (void *)(intptr_t)it)); }
/* 屏幕四色：红绿蓝白依次铺满，点一下切下一色 */
static void lcd_tap(lv_event_t *e)
{
    (void)e;
    static const uint32_t C[] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF};
    if (++s_sub < 4) { lv_obj_set_style_bg_color(s_full, lv_color_hex(C[s_sub]), 0); return; }
    full_close(); ask(ST_LCD, "红、绿、蓝、白四色都铺满且没有坏点、偏色或花屏吗？");
}
/* 触摸四角：点中四个角上的目标；15 秒超时 */
static void corner_tap(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_target(e); int k = (int)(intptr_t)lv_event_get_user_data(e);
    s_corner_mask |= 1 << k; lv_obj_set_style_bg_color(t, T.tertiary, 0);
    if (s_corner_mask == 15) { if (s_stt) { lv_timer_delete(s_stt); s_stt = NULL; } full_close(); st_set(ST_TOUCH, ST_PASS, "四角都能点中"); st_next(); }
}
static void touch_timeout(lv_timer_t *t)
{
    (void)t; s_stt = NULL; full_close();
    char d[48]; snprintf(d, sizeof d, "超时，点中 %d/4 个角", __builtin_popcount(s_corner_mask)); st_set(ST_TOUCH, ST_FAIL, d); st_next();
}
static bool s_st_api;   /* r4.0：App 远程发起（设备上没人看）时，需要人眼/人耳确认的项记为跳过 */
static void spk_done(bool ok, const char *m, void *ud) { (void)m; (void)ud; if (!ok) { st_set(ST_SPK, ST_FAIL, "无法播放"); st_next(); return; }
    if (s_st_api && !s_stb) { st_set(ST_SPK, ST_SKIP, "已播放回放，是否听到需在设备上确认"); st_next(); return; }
    ask(ST_SPK, "刚才听到了自己的录音回放吗？（只响提示音不算）"); }
static void mic_stop(lv_timer_t *t)
{
    (void)t; s_stt = NULL; full_close();
    hal_rec_stop();
    float pk = hal_rec_peak(); char p[96], d[48]; kui_data_path(p, sizeof p, "selftest.wav");
    int ms = 0; bool saved = hal_rec_save_wav(p, &ms);
    snprintf(d, sizeof d, "峰值 %.0f%% · %d ms", pk * 100, ms);
    st_set(ST_MIC, saved && pk > .02f ? ST_PASS : ST_FAIL, saved ? d : "没有录到数据");
    if (!saved) { st_set(ST_SPK, ST_SKIP, "没有录音可回放"); s_step = ST_SPK; st_next(); return; }
    s_step = ST_SPK; st_draw();
    hal_play_wav_async(p, spk_done, NULL);
}
static void ble_got(const hal_ble_dev_t *d, int n, bool done, void *ud)
{
    (void)d; (void)ud;
    if (!done || s_step != ST_BLE) return;
    char t[48]; snprintf(t, sizeof t, "扫描到 %d 个设备", n);
    st_set(ST_BLE, n >= 0 ? ST_PASS : ST_FAIL, t); st_next();
}
static lv_obj_t *fullscreen(uint32_t col)
{
    s_full = kui_obj(lv_layer_top()); lv_obj_set_size(s_full, KUI_W, KUI_H);
    lv_obj_set_style_bg_color(s_full, lv_color_hex(col), 0); lv_obj_set_style_bg_opa(s_full, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_full, LV_OBJ_FLAG_CLICKABLE);
    return s_full;
}
static void st_run(int i)
{
    s_step = i; st_draw();
    if (s_st_api && !s_stb && (i == ST_LCD || i == ST_TOUCH)) { st_set(i, ST_SKIP, "需在设备上操作"); st_next(); return; }
    char d[80]; float a, b, c;
    switch (i) {
    case ST_LCD: s_sub = 0; fullscreen(0xFF0000); lv_obj_add_event_cb(s_full, lcd_tap, LV_EVENT_CLICKED, NULL);
        { lv_obj_t *l = kui_label(s_full, "点按屏幕切换颜色", F_BODY_M, lv_color_white()); lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -10); } return;
    case ST_TOUCH: s_corner_mask = 0; fullscreen(0xFFFFFF); lv_obj_set_style_bg_color(s_full, T.bg, 0);
        { lv_obj_t *l = kui_label(s_full, "依次点按四个角的圆点", F_BODY_M, T.on_surface); lv_obj_center(l); }
        for (int k = 0; k < 4; k++) {
            lv_obj_t *t = kui_obj(s_full); lv_obj_set_size(t, 36, 36); lv_obj_set_style_radius(t, 18, 0);
            lv_obj_set_style_bg_color(t, T.primary, 0); lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0); lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
            static const lv_align_t AL[] = {LV_ALIGN_TOP_LEFT, LV_ALIGN_TOP_RIGHT, LV_ALIGN_BOTTOM_LEFT, LV_ALIGN_BOTTOM_RIGHT};
            lv_obj_align(t, AL[k], 0, 0); lv_obj_add_event_cb(t, corner_tap, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        }
        s_stt = lv_timer_create(touch_timeout, 15000, NULL); lv_timer_set_repeat_count(s_stt, 1); return;
    case ST_MIC:
        if (!hal_rec_start()) { st_set(ST_MIC, ST_FAIL, "麦克风无法启动"); st_set(ST_SPK, ST_SKIP, "没有录音可回放"); s_step = ST_SPK; st_next(); return; }
        fullscreen(0x1F1B24); { lv_obj_t *l = kui_label(s_full, "正在录音 3 秒，请对着设备说话…", F_BODY_M, lv_color_white()); lv_obj_center(l); }
        s_stt = lv_timer_create(mic_stop, 3000, NULL); lv_timer_set_repeat_count(s_stt, 1); return;
    case ST_SPK: return;
    case ST_IMU:
        if (hal_imu_read(&a, &b, &c)) { float m = sqrtf(a * a + b * b + c * c); snprintf(d, sizeof d, "x %.2f y %.2f z %.2f g", a, b, c); st_set(i, m > .7f && m < 1.3f ? ST_PASS : ST_FAIL, d); }
        else st_set(i, ST_FAIL, "读不到数据"); break;
    case ST_ENV:
        if (hal_env_read(&a, &b)) { snprintf(d, sizeof d, "%.1f°C · %.0f%%RH", a, b); st_set(i, a > -20 && a < 70 && b >= 0 && b <= 100 ? ST_PASS : ST_FAIL, d); }
        else st_set(i, ST_FAIL, "读不到数据"); break;
    case ST_RTC: { struct tm t; if (hal_rtc_read(&t)) { strftime(d, sizeof d, "%Y-%m-%d %H:%M:%S（UTC）", &t); st_set(i, ST_PASS, d); } else st_set(i, ST_FAIL, "未读到有效时间"); } break;
    case ST_WIFI: { char ss[33] = ""; hal_wifi_state_t w = hal_wifi_state(ss, sizeof ss); if (w == HAL_WIFI_CONNECTED) { snprintf(d, sizeof d, "已连接 %s", ss); st_set(i, ST_PASS, d); } else st_set(i, w == HAL_WIFI_OFF ? ST_SKIP : ST_FAIL, w == HAL_WIFI_OFF ? "Wi-Fi 已关闭" : "未连接网络"); } break;
    case ST_BLE: hal_ble_scan_async(3, ble_got, NULL); return;
    case ST_SD: {
        const char *sd = hal_sd_dir();
        if (!sd) { st_set(i, ST_SKIP, "未插入 SD 卡"); break; }
        char p[96]; snprintf(p, sizeof p, "%s/kobi_selftest.tmp", sd);
        char w[256]; for (int k = 0; k < 255; k++) w[k] = (char)('A' + k % 26); w[255] = 0;
        bool ok = kfs_write_str(p, w) == KFS_OK; char *r = ok ? kfs_read(p, 1024, NULL, NULL) : NULL;
        ok = r && !strcmp(r, w); free(r); remove(p); hal_sd_release();
        st_set(i, ok ? ST_PASS : ST_FAIL, ok ? "写入并读回一致" : "读写不一致");
    } break;
    case ST_MEM: {
        uint32_t f, mn, pf, pm; hal_heap_info(&f, &mn, &pf, &pm);
        snprintf(d, sizeof d, "内部 %u/%u KB · PSRAM %u/%u KB（当前/最低）", (unsigned)(f / 1024), (unsigned)(mn / 1024), (unsigned)(pf / 1024), (unsigned)(pm / 1024));
        st_set(i, mn > 16 * 1024 ? ST_PASS : ST_FAIL, d);
    } break;
    }
    st_next();
}
static void st_next(void) { if (s_step + 1 < ST_N) st_run(s_step + 1); else { s_step = -1; st_draw(); if (s_st_api) { s_st_api = false; cJSON *o = cJSON_CreateObject(); selftest_api_get(o); kapi_emit("selftest", cJSON_Duplicate(o, true)); kapi_task_done("selftest", true, NULL, NULL, o); } } }
static void st_start(lv_event_t *e) { (void)e; for (int i = 0; i < ST_N; i++) st_set(i, ST_PENDING, ""); s_step = -1; st_next(); }
/* r4.0 App 远程自检：同一套步骤；需要人看的项（屏幕四色、触摸四角）在没打开自检页时记为跳过 */
static int64_t s_st_ts;
int selftest_api_start(void) { if (s_step >= 0) return 409; s_st_ts = 0; s_st_api = true; st_start(NULL); return 0; }
void selftest_api_get(cJSON *o)
{
    static const char *const ID[ST_N] = {"screen", "touch", "mic", "spk", "imu", "env", "rtc", "wifi", "bt", "sd", "storage"};
    static const char *const RS[] = {"wait", "pass", "fail", "skip"};
    bool run = s_step >= 0; if (!run && !s_st_ts) s_st_ts = (int64_t)time(NULL);
    cJSON_AddBoolToObject(o, "running", run); cJSON_AddNumberToObject(o, "ts", (double)s_st_ts);
    cJSON *a = cJSON_AddArrayToObject(o, "items");
    for (int i = 0; i < ST_N; i++) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "id", ID[i]); cJSON_AddStringToObject(x, "s", i == s_step ? "run" : RS[SI[i].r]); cJSON_AddStringToObject(x, "d", SI[i].detail); cJSON_AddItemToArray(a, x); }
}
static void st_export(lv_event_t *e)
{
    (void)e;
    char when[32], fn[48], p[128]; time_str(when, sizeof when, "%Y-%m-%d %H:%M"); time_str(fn, sizeof fn, "kobi-selftest-%Y%m%d-%H%M.json");
    char *r = selftest_report(SI, ST_N, KOBI_FW_VERSION, KOBI_BOARD_ID, when);
    const char *sd = hal_sd_dir(); bool ok = false;
    if (sd) { snprintf(p, sizeof p, "%s/%s", sd, fn); ok = kfs_write_str(p, r) == KFS_OK; hal_sd_release(); }
    kui_save_file("selftest.json", r); free(r);
    char m[96]; snprintf(m, sizeof m, ok ? "已导出到 SD：%s" : "未插 SD 卡，结果已存本机（网页管理可下载）", fn); kui_toast(m);
}
static void st_draw(void)
{
    if (!s_stb) return;
    lv_obj_clean(s_stb);
    lv_obj_t *br = btn_row(s_stb);
    kui_btn(br, "play", s_step >= 0 ? "检测中…" : "开始自检", BTN_FILLED, st_start, NULL);
    kui_btn(br, "save", "导出结果", BTN_TONAL, st_export, NULL);
    lv_obj_t *l = kui_list(s_stb);
    static const char *const RS[] = {"待测", "通过", "未通过", "跳过"};
    for (int i = 0; i < ST_N; i++) {
        lv_obj_t *r = kui_row(l, NULL, SI[i].name, NULL, false, NULL, NULL); lv_obj_set_height(r, SI[i].detail[0] ? 46 : 36);
        if (SI[i].detail[0]) { lv_obj_t *d = kui_label(r, SI[i].detail, &kobi_font_r11, T.on_surface_var); lv_obj_add_flag(d, LV_OBJ_FLAG_IGNORE_LAYOUT); lv_obj_align(d, LV_ALIGN_BOTTOM_LEFT, 0, -3); lv_obj_set_width(d, 210); lv_label_set_long_mode(d, LV_LABEL_LONG_DOT); }
        lv_color_t c = SI[i].r == ST_PASS ? T.tertiary : SI[i].r == ST_FAIL ? T.error : T.on_surface_var;
        kui_label(r, i == s_step ? "进行中" : RS[SI[i].r], &kobi_font_b12, i == s_step ? T.primary : c);
    }
    kui_list_done(l);
    hint(s_stb, "麦克风与扬声器分开判定：先录 3 秒再回放，听到自己的声音才算扬声器通过。结果导出为 JSON，含固件版本与板型。");
}
static void st_create(lv_obj_t *root, void *p) { (void)p; kui_bar(root, "硬件自检", NULL); s_stb = kui_scroll_body(root, 40); lv_obj_set_style_pad_row(s_stb, 8, 0); st_draw(); }
static void st_destroy(void) { if (s_stt) { lv_timer_delete(s_stt); s_stt = NULL; } full_close(); s_stb = NULL; s_step = -1; }
const kui_page_def_t PAGE_SELFTEST = {"selftest", st_create, st_destroy, false};

/* ============================== 备份与恢复（SD） ============================== */
static lv_obj_t *s_bkb; static int s_bkmask = BK_NOTES | BK_EVENTS | BK_ARTS | BK_CHATS; static char s_bk_sel[64];
static void bk_draw(void);
static void reload_all(void) { notes_reload(); calendar_reload(); chats_reload(); ltm_reload(); draw_reload(); kui_ai_reload(); }
static void bk_chip(lv_event_t *e) { int m = (int)(intptr_t)lv_event_get_user_data(e); s_bkmask ^= m; bk_draw(); }
static void bk_now(lv_event_t *e)
{
    (void)e;
    const char *sd = hal_sd_dir();
    if (!sd) { kui_toast("未插入 SD 卡"); return; }
    char root[96], dst[128], ts[24]; snprintf(root, sizeof root, "%s/kobi-backup", sd); mkdir(root, 0755);
    time_str(ts, sizeof ts, "%Y%m%d-%H%M%S"); snprintf(dst, sizeof dst, "%s/%s", root, ts);
    int n = bk_create(hal_data_dir(), dst, s_bkmask, (int64_t)time(NULL));
    hal_sd_release();
    char m[64]; if (n >= 0) snprintf(m, sizeof m, "已备份 %d 个文件", n); else snprintf(m, sizeof m, "备份失败（未写清单，不会被当成可用备份）");
    kui_toast(m); bk_draw();
}
static void bk_restore_yes(bool y, void *ud)
{
    (void)ud; if (!y) return;
    const char *sd = hal_sd_dir(); if (!sd) { kui_toast("未插入 SD 卡"); return; }
    char src[128], err[96] = ""; snprintf(src, sizeof src, "%s/kobi-backup/%s", sd, s_bk_sel);
    int n = bk_restore(src, hal_data_dir(), s_bkmask, err, sizeof err);
    hal_sd_release();
    if (n < 0) { kui_toast(err); return; }
    reload_all();
    char m[96]; snprintf(m, sizeof m, err[0] ? "已恢复 %d 个文件；%s" : "已恢复 %d 个文件", n, err); kui_toast(m);
}
static void bk_pick(lv_event_t *e)
{
    snprintf(s_bk_sel, sizeof s_bk_sel, "%s", (const char *)lv_event_get_user_data(e));
    kui_confirm("从这份备份恢复？", "先校验全部文件，通过后才覆盖所选类别；当前数据会保留一份 .bak。", "恢复", true, bk_restore_yes, NULL);
}
static char s_bk_names[8][24];
static void bk_draw(void)
{
    if (!s_bkb) return;
    lv_obj_clean(s_bkb);
    lv_obj_t *c = card(s_bkb);
    kui_label(c, "要备份 / 恢复的内容", &kobi_font_b12, T.on_surface);
    lv_obj_t *cr = btn_row(c);
    static const char *const CN[] = {"便签", "日程", "画作", "聊天与记忆", "API Key"}; static const int CM[] = {BK_NOTES, BK_EVENTS, BK_ARTS, BK_CHATS, BK_CREDS};
    for (int i = 0; i < 5; i++) kui_chip(cr, CN[i], (s_bkmask & CM[i]) != 0, bk_chip, (void *)(intptr_t)CM[i]);
    hint(c, "默认不含 API Key 等凭据。");
    kui_btn(c, "save", "立即备份到 SD", BTN_FILLED, bk_now, NULL);
    const char *sd = hal_sd_dir();
    if (!sd) { hint(s_bkb, "未插入 SD 卡。插卡后回到此页。"); return; }
    char root[96]; snprintf(root, sizeof root, "%s/kobi-backup", sd);
    DIR *d = opendir(root); int n = 0; struct dirent *de;
    while (d && (de = readdir(d)) && n < 8) { if (de->d_name[0] == '.') continue; snprintf(s_bk_names[n++], 24, "%.23s", de->d_name); }
    if (d) closedir(d);
    /* 新的在前 */
    for (int i = 0; i < n; i++) for (int k = i + 1; k < n; k++) if (strcmp(s_bk_names[i], s_bk_names[k]) < 0) { char t[24]; memcpy(t, s_bk_names[i], 24); memcpy(s_bk_names[i], s_bk_names[k], 24); memcpy(s_bk_names[k], t, 24); }
    if (n) kui_sec(s_bkb, "SD 卡上的备份");
    lv_obj_t *l = n ? kui_list(s_bkb) : NULL;
    for (int i = 0; i < n; i++) {
        char dir[128]; snprintf(dir, sizeof dir, "%s/%s", root, s_bk_names[i]);
        bk_manifest_t m; bool ok = bk_read_manifest(dir, &m);
        char v[64] = "未完成（缺清单）";
        if (ok) { int notes = 0, ev = 0, ch = 0; for (int k = 0; k < m.n; k++) { if (!strcmp(m.f[k].name, "notes.json")) notes = m.f[k].count; if (!strcmp(m.f[k].name, "events.json")) ev = m.f[k].count; if (!strncmp(m.f[k].name, "chats/s", 7)) ch++; }
            snprintf(v, sizeof v, "便签 %d · 日程 %d · 会话 %d", notes, ev, ch); }
        lv_obj_t *r = kui_row(l, "save", s_bk_names[i], NULL, ok, ok ? bk_pick : NULL, s_bk_names[i]); lv_obj_set_height(r, 46);
        lv_obj_t *dl = kui_label(r, v, &kobi_font_r11, T.on_surface_var); lv_obj_add_flag(dl, LV_OBJ_FLAG_IGNORE_LAYOUT); lv_obj_align(dl, LV_ALIGN_BOTTOM_LEFT, 28, -3);
    }
    if (l) kui_list_done(l);
    hal_sd_release();
}
static void bk_create_pg(lv_obj_t *root, void *p) { (void)p; kui_bar(root, "备份与恢复", NULL); s_bkb = kui_scroll_body(root, 40); lv_obj_set_style_pad_row(s_bkb, 8, 0); bk_draw(); }
static void bk_destroy(void) { s_bkb = NULL; }
const kui_page_def_t PAGE_BACKUP = {"backup", bk_create_pg, bk_destroy, false};

/* ============================== 手机配网 ============================== */
static lv_obj_t *s_pvb; static char s_code[7]; static prov_form_t s_pf; static bool s_pf_pending, s_pv_done;
static const char *const PSN[] = {"联网", "服务鉴权", "模型存在", "语音识别"};
static int s_ps[4]; static char s_pd[4][48];   /* 0 待测 1 进行中 2 通过 3 失败 4 跳过 */
static char s_pv_msg[64] = "等待手机提交";
static void pv_draw(void);
static void pv_verify(int step);
static char *dupstr(const char *s) { return strdup(s ? s : ""); }
static void set_step(int i, int st, const char *d) { s_ps[i] = st; snprintf(s_pd[i], sizeof s_pd[i], "%s", d ? d : ""); if (s_pvb) pv_draw(); }
static void wifi_res(bool ok, const char *msg, void *ud) { (void)ud; set_step(0, ok ? 2 : 3, ok ? "" : msg); if (ok || !s_pf.base[0]) pv_verify(1); }
static void models_got(int st, const char *body, size_t len, void *ud)
{
    (void)len; (void)ud;
    ai_err_t e = ai_classify(st, false, st < 0);
    if (st != 200) { set_step(1, 3, st == -2 ? "响应过大" : ai_err_text(e)); set_step(2, 4, "鉴权未通过"); set_step(3, 4, ""); s_pv_done = true; return; }
    set_step(1, 2, "");
    char (*ids)[64] = (char (*)[64])malloc(64 * 200); int n = ids ? ai_parse_models(body, ids, 200) : 0; bool has = false, has_stt = false;
    for (int i = 0; i < n; i++) { if (!strcmp(ids[i], s_pf.model)) has = true; if (s_pf.stt_model[0] && !strcmp(ids[i], s_pf.stt_model)) has_stt = true; }
    free(ids);
    set_step(2, has ? 2 : (n ? 3 : 4), has ? "" : n ? "列表里没有这个模型" : "服务未提供模型列表");
    if (!s_pf.stt_model[0]) set_step(3, 4, "未填写，跳过");
    else set_step(3, has_stt ? 2 : (n ? 3 : 4), has_stt ? "" : n ? "列表里没有这个模型" : "无法确认");
    s_pv_done = true; snprintf(s_pv_msg, sizeof s_pv_msg, "验证完成");
}
static void pv_verify(int step)
{
    if (step == 0) {
        if (!s_pf.ssid[0]) { set_step(0, 4, "未填写"); pv_verify(1); return; }
        set_step(0, 1, ""); hal_wifi_connect_async(s_pf.ssid, s_pf.pass, wifi_res, NULL); return;
    }
    if (!s_pf.base[0]) { for (int i = 1; i < 4; i++) set_step(i, 4, "未填写"); s_pv_done = true; return; }
    set_step(1, 1, ""); set_step(2, 0, ""); set_step(3, 0, "");
    char url[220]; ai_join_url(url, sizeof url, s_pf.base, "/models");
    hal_http_get_auth_async(url, s_pf.key, models_got, NULL);
}
static void pv_apply(int i, void *ud)
{
    (void)ud; s_pf_pending = false;
    if (i != 1) { snprintf(s_pv_msg, sizeof s_pv_msg, "设备上已拒绝"); s_pv_done = true; pv_draw(); return; }
    if (s_pf.base[0] && !kui_ai_apply_prov(s_pf.base, s_pf.model, s_pf.key, s_pf.stt_model)) { snprintf(s_pv_msg, sizeof s_pv_msg, "服务商已满（最多 8 个）"); s_pv_done = true; pv_draw(); return; }
    snprintf(s_pv_msg, sizeof s_pv_msg, "已应用，正在逐项验证"); s_pv_done = false;
    pv_verify(0);
}
static void pv_confirm_ui(void)
{
    char t[200], host[64] = "";
    if (s_pf.base[0]) ai_host_of(s_pf.base, host, sizeof host);
    snprintf(t, sizeof t, "Wi-Fi：%s\n服务：%s\n模型：%s", s_pf.ssid[0] ? s_pf.ssid : "（不改）", host[0] ? host : "（不改）", s_pf.model[0] ? s_pf.model : "—");
    static const char *const L[] = {"拒绝", "应用"}; static const btn_style_t S[] = {BTN_TEXT, BTN_PTONAL};
    kui_dialog_show(kui_dialog("手机提交了配置", t, L, S, 2, pv_apply, NULL));
}
static char *status_json(void)
{
    cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "msg", s_pv_msg); cJSON_AddBoolToObject(o, "done", s_pv_done);
    /* r4.3.1：结果写进回执——Wi-Fi 步骤通过后带新网络名与 IP。设备连上家里路由后热点会跟着换信道（单射频），
     * 手机可能短暂掉线；热点保留到 App POST /api/prov/ack 或 10 分钟窗口到期，App 重连热点后仍能读到这份结果。 */
    { char ss[40] = ""; hal_wifi_state_t ws = hal_wifi_state(ss, sizeof ss);
      cJSON_AddBoolToObject(o, "wifiOk", s_ps[0] == 2 && ws == HAL_WIFI_CONNECTED);
      if (s_ps[0] == 2 && ws == HAL_WIFI_CONNECTED) { char ip[20] = ""; hal_ip_str(ip, sizeof ip); cJSON_AddStringToObject(o, "ssid", ss); cJSON_AddStringToObject(o, "ip", ip); } }
    cJSON *a = cJSON_AddArrayToObject(o, "steps");
    static const char *const SS[] = {"待测", "进行中", "通过", "失败", "跳过"};
    for (int i = 0; i < 4; i++) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "n", PSN[i]); cJSON_AddStringToObject(x, "s", SS[s_ps[i]]); cJSON_AddStringToObject(x, "d", s_pd[i]); cJSON_AddItemToArray(a, x); }
    char *s = cJSON_PrintUnformatted(o); cJSON_Delete(o); return s;
}
static void pv_draw(void);
static void pv_ack_close(lv_timer_t *t) { (void)t; hal_web_stop(); pv_draw(); }
static void prov_req(const char *method, const char *path, const char *body, char **resp, const char **ctype, int *status)
{
    if (!strcmp(method, "GET") && (!strcmp(path, "/") || !strncmp(path, "/?", 2))) { *resp = dupstr(WEB_PROV_HTML); *ctype = "text/html; charset=utf-8"; return; }
    if (!strcmp(path, "/api/status")) { *resp = status_json(); return; }
    if (!strcmp(method, "POST") && !strcmp(path, "/api/prov")) {
        prov_form_t f; prov_parse_form(body, &f);
        const char *e = prov_form_check(&f);
        if (e) { *status = 400; cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "err", e); const char *ec = prov_form_code(&f); if (ec) cJSON_AddStringToObject(o, "code", ec);
                 *resp = cJSON_PrintUnformatted(o); cJSON_Delete(o); memset(&f, 0, sizeof f); return; }
        s_pf = f; s_pf_pending = true; s_pv_done = false; for (int i = 0; i < 4; i++) set_step(i, 0, "");
        snprintf(s_pv_msg, sizeof s_pv_msg, "请在设备上确认");
        pv_confirm_ui();
        *status = 202; *resp = status_json(); return;
    }
    if (!strcmp(method, "POST") && !strcmp(path, "/api/prov/ack")) {   /* r4.3.1：App 已读到结果 → 3 秒后关热点（给这次响应留出发送时间） */
        lv_timer_t *t = lv_timer_create(pv_ack_close, 3000, NULL); lv_timer_set_repeat_count(t, 1);
        *resp = dupstr("{\"ok\":true}"); return;
    }
    *status = 404; *resp = dupstr("{\"err\":\"not found\"}");
}
static void pv_start(lv_event_t *e)
{
    (void)e;
    pair_code_gen(hal_rand(), s_code);
    if (!hal_web_start(true, 10, s_code, prov_req)) { kui_toast("无法开启配网热点"); return; }
    snprintf(s_pv_msg, sizeof s_pv_msg, "等待手机提交"); s_pv_done = false;
    for (int i = 0; i < 4; i++) set_step(i, 0, "");
    pv_draw();
}
static void pv_stop(lv_event_t *e) { (void)e; hal_web_stop(); pv_draw(); }
static void pv_retry(lv_event_t *e) { int i = (int)(intptr_t)lv_event_get_user_data(e); pv_verify(i == 0 ? 0 : 1); }
static void pv_draw(void)
{
    if (!s_pvb) return;
    lv_obj_clean(s_pvb);
    char addr[24] = "", t[160];
    bool on = hal_web_running(addr, sizeof addr);
    lv_obj_t *c = card(s_pvb);
    if (!on) {
        kui_label(c, "用手机填写 Wi-Fi 和 AI 服务", &kobi_font_b14, T.on_surface);
        hint(c, "设备会开一个 10 分钟的热点。手机连上后在浏览器里填写，比在小屏上逐字输入 Key 更省事。");
        kui_btn(c, "phone", "开始配网", BTN_FILLED, pv_start, NULL);
    } else {
        uint8_t m[6] = {0}; hal_devinfo_t di; hal_device_info(&di); unsigned v[6] = {0}; sscanf(di.mac, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]); (void)m;
        snprintf(t, sizeof t, "1  手机连接 Wi-Fi「Kobi-%02X%02X」\n    密码 %s\n2  浏览器打开 http://%s\n3  输入配对码", v[4], v[5], hal_softap_pass(), addr[0] ? addr : "192.168.4.1");   /* r4.0：WPA2 热点 */
        lv_obj_t *l = kui_label(c, t, F_BODY_M, T.on_surface); lv_obj_set_style_text_line_space(l, 4, 0);
        kui_label(c, s_code, &kobi_font_d24, T.primary);
        kui_btn(c, "close", "结束配网", BTN_TONAL, pv_stop, NULL);
    }
    lv_obj_t *l = kui_list(s_pvb);
    static const char *const SS[] = {"待测", "进行中", "通过", "失败", "跳过"};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *r = kui_row(l, NULL, PSN[i], NULL, false, NULL, NULL);
        char v[64]; snprintf(v, sizeof v, "%s%s%s", SS[s_ps[i]], s_pd[i][0] ? " · " : "", s_pd[i]);
        lv_obj_t *vl = kui_label(r, v, F_BODY_S, s_ps[i] == 2 ? T.tertiary : s_ps[i] == 3 ? T.error : T.on_surface_var); lv_label_set_long_mode(vl, LV_LABEL_LONG_DOT); lv_obj_set_style_max_width(vl, 150, 0);
        if (s_ps[i] == 3) { lv_obj_t *b = kui_btn(r, NULL, "重试", BTN_TEXT, pv_retry, (void *)(intptr_t)i); lv_obj_set_height(b, 28); }   /* 哪项失败只重试哪项 */
    }
    kui_list_done(l);
    hint(s_pvb, s_pv_msg);
}
static void pv_create(lv_obj_t *root, void *p) { (void)p; kui_bar(root, "手机配网", NULL); s_pvb = kui_scroll_body(root, 40); lv_obj_set_style_pad_row(s_pvb, 8, 0); pv_draw(); }
static void pv_destroy(void) { s_pvb = NULL; }
const kui_page_def_t PAGE_PROVISION = {"provision", pv_create, pv_destroy, false};

/* ============================== 网页管理（局域网） ============================== */
static lv_obj_t *s_wmb; static char s_wcode[7]; static char *s_pend_notes, *s_pend_restore; static char s_wmsg[96] = "";
static bool s_wdone = true;
static void wm_draw(void);
static void notes_yes(bool y, void *ud)
{
    (void)ud; int n = 0;
    if (y && s_pend_notes && notes_import_json(s_pend_notes, &n)) snprintf(s_wmsg, sizeof s_wmsg, "已保存 %d 条便签", n);
    else snprintf(s_wmsg, sizeof s_wmsg, y ? "便签格式不正确" : "设备上已拒绝");
    free(s_pend_notes); s_pend_notes = NULL; s_wdone = true; wm_draw();
}
static void restore_yes(bool y, void *ud)
{
    (void)ud; int n = 0;
    if (y && s_pend_restore) {
        cJSON *o = cJSON_Parse(s_pend_restore), *f = o ? cJSON_GetObjectItem(o, "files") : NULL, *x;
        cJSON_ArrayForEach(x, f) {
            if (!cJSON_IsString(x) || strstr(x->string, "..") || strstr(x->string, "ai.json")) continue;   /* 网页导入不碰凭据 */
            if (!kfs_json_valid(x->valuestring, strlen(x->valuestring))) continue;
            if (!strncmp(x->string, "chats/", 6)) { char p[96]; kui_data_path(p, sizeof p, "chats"); mkdir(p, 0755); }
            if (kui_save_file(x->string, x->valuestring)) n++;
        }
        cJSON_Delete(o);
        notes_reload(); calendar_reload(); chats_reload(); ltm_reload(); draw_reload();
        snprintf(s_wmsg, sizeof s_wmsg, "已恢复 %d 个文件", n);
    } else snprintf(s_wmsg, sizeof s_wmsg, "设备上已拒绝");
    free(s_pend_restore); s_pend_restore = NULL; s_wdone = true; wm_draw();
}
static char *msg_json(const char *m, bool done) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "msg", m); cJSON_AddBoolToObject(o, "done", done); char *s = cJSON_PrintUnformatted(o); cJSON_Delete(o); return s; }
static char *backup_bundle(void)
{
    cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "kobi", KOBI_FW_VERSION); cJSON_AddNumberToObject(o, "ts", (double)time(NULL));
    cJSON *f = cJSON_AddObjectToObject(o, "files");
    static const char *const FN[] = {"notes.json", "events.json", "arts.json", "ltm.json", "chats/index.json", NULL};
    for (int i = 0; FN[i]; i++) { char *s = kui_load_file(FN[i], 4 * 1024 * 1024, NULL); if (s) { cJSON_AddStringToObject(f, FN[i], s); free(s); } }
    kui_chats_load();
    for (int i = 0; i < g_chats.n; i++) { char nm[32]; snprintf(nm, sizeof nm, "chats/s%u.json", (unsigned)g_chats.s[i]->id); char *s = kui_load_file(nm, CL_SESS_READ_MAX, NULL); if (s) { cJSON_AddStringToObject(f, nm, s); free(s); } }
    char *s = cJSON_PrintUnformatted(o); cJSON_Delete(o); return s;
}
static void mgr_req(const char *method, const char *path, const char *body, char **resp, const char **ctype, int *status)
{
    bool post = !strcmp(method, "POST");
    if (!post && (!strcmp(path, "/") || !strncmp(path, "/?", 2))) { *resp = dupstr(WEB_MGR_HTML); *ctype = "text/html; charset=utf-8"; return; }
    if (!post && !strcmp(path, "/api/notes")) { *resp = notes_export_json(); return; }
    if (!post && !strcmp(path, "/api/arts")) { *resp = draw_export_json(); return; }
    if (!post && !strcmp(path, "/api/backup")) { *resp = backup_bundle(); return; }
    if (!post && !strcmp(path, "/api/pending")) { *resp = msg_json(s_wmsg, s_wdone); return; }
    if (post && !strcmp(path, "/api/notes")) {
        cJSON *a = cJSON_Parse(body); int n = cJSON_IsArray(a) ? cJSON_GetArraySize(a) : -1; cJSON_Delete(a);
        if (n < 0) { *status = 400; *resp = dupstr("{\"err\":\"便签格式不正确\"}"); return; }
        free(s_pend_notes); s_pend_notes = strdup(body); s_wdone = false; snprintf(s_wmsg, sizeof s_wmsg, "请在设备上确认");
        char t[64]; snprintf(t, sizeof t, "共 %d 条，会替换设备上现有的便签。", n);
        kui_confirm("网页要保存便签", t, "允许", false, notes_yes, NULL);
        *status = 202; *resp = msg_json(s_wmsg, false); return;
    }
    if (post && !strcmp(path, "/api/restore")) {
        cJSON *o = cJSON_Parse(body); cJSON *f = o ? cJSON_GetObjectItem(o, "files") : NULL; int n = cJSON_GetArraySize(f); cJSON_Delete(o);
        if (n <= 0) { *status = 400; *resp = dupstr("{\"err\":\"不是 Kobi 备份文件\"}"); return; }
        free(s_pend_restore); s_pend_restore = strdup(body); s_wdone = false; snprintf(s_wmsg, sizeof s_wmsg, "请在设备上确认");
        char t[80]; snprintf(t, sizeof t, "备份里有 %d 个文件，会覆盖同名数据（不含 API Key）。", n);
        kui_confirm("网页要恢复备份", t, "恢复", true, restore_yes, NULL);
        *status = 202; *resp = msg_json(s_wmsg, false); return;
    }
    *status = 404; *resp = dupstr("{\"err\":\"not found\"}");
}
static void wm_start(lv_event_t *e)
{
    (void)e;
    if (hal_wifi_state(NULL, 0) != HAL_WIFI_CONNECTED) { kui_toast("请先连接 Wi-Fi"); return; }
    pair_code_gen(hal_rand(), s_wcode);
    if (!hal_web_start(false, 10, s_wcode, mgr_req)) { kui_toast("无法启动网页服务"); return; }
    wm_draw();
}
static void wm_stop(lv_event_t *e) { (void)e; hal_web_stop(); wm_draw(); }
static void wm_draw(void)
{
    if (!s_wmb) return;
    lv_obj_clean(s_wmb);
    char addr[24] = "", t[128];
    lv_obj_t *c = card(s_wmb);
    if (!hal_web_running(addr, sizeof addr)) {
        kui_label(c, "在电脑或手机浏览器里管理", &kobi_font_b14, T.on_surface);
        hint(c, "编辑便签、导出画作、下载或恢复备份。服务只在 10 分钟内有效，需要配对码，导入前会在设备上确认。");
        kui_btn(c, "globe", "开启网页管理", BTN_FILLED, wm_start, NULL);
    } else {
        snprintf(t, sizeof t, "浏览器打开 http://%s\n输入配对码", addr);
        lv_obj_t *l = kui_label(c, t, F_BODY_M, T.on_surface); lv_obj_set_style_text_line_space(l, 4, 0);
        kui_label(c, s_wcode, &kobi_font_d24, T.primary);
        kui_btn(c, "close", "结束", BTN_TONAL, wm_stop, NULL);
    }
    if (s_wmsg[0]) hint(s_wmb, s_wmsg);
}
static void wm_create(lv_obj_t *root, void *p) { (void)p; kui_bar(root, "网页管理", NULL); s_wmb = kui_scroll_body(root, 40); lv_obj_set_style_pad_row(s_wmb, 8, 0); wm_draw(); }
static void wm_destroy(void) { s_wmb = NULL; }
const kui_page_def_t PAGE_WEBMGR = {"webmgr", wm_create, wm_destroy, false};

/* ============================== 语音备忘（离线） ============================== */
static vm_item_t VM[VM_MAX]; static int NVM = -1; static lv_obj_t *s_vmb, *s_vrec; static vp_t s_vvp; static int s_vsel;
static void vm_draw(void);
static void vm_load(void)
{
    if (NVM >= 0) return;
    NVM = 0; char *s = kui_load_file("voicememo.json", 64 * 1024, NULL);
    if (s) { NVM = vm_from_json(s, VM, VM_MAX); free(s); }
}
static void vm_save(void) { char *s = vm_to_json(VM, NVM); kui_save_file("voicememo.json", s); free(s); }
static void vm_path(char *o, size_t c, uint32_t id) { char n[32]; snprintf(n, sizeof n, "memos/m%u.wav", (unsigned)id); kui_data_path(o, c, n); }
static void vrec_ev(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) {
        bool ok = hal_rec_start(); vp_press(&s_vvp, ok, lv_tick_get());
        if (!ok) { int ms = hal_mic_state(); kui_toast(ms == HAL_MIC_BUSY ? "麦克风正被占用，稍后再试" : ms == HAL_MIC_CODEC ? "麦克风不可用：音频芯片初始化失败" : "麦克风不可用"); return; }
        lv_obj_set_style_bg_color(s_vrec, T.error, 0); lv_label_set_text(lv_obj_get_child(s_vrec, 1), "松开保存");
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        lv_obj_set_style_bg_color(s_vrec, T.primary, 0); lv_label_set_text(lv_obj_get_child(s_vrec, 1), "按住录音");
        vp_act_t a = vp_release(&s_vvp, false, lv_tick_get());
        if (a == VP_ACT_NONE) return;
        if (a == VP_ACT_CANCEL) { hal_rec_cancel(); kui_toast("太短了"); return; }
        hal_rec_stop();
        vm_load();
        if (NVM >= VM_MAX) { hal_rec_cancel(); kui_toast("备忘已满（32 条），先删掉一些"); return; }
        uint32_t id = 1; for (int i = 0; i < NVM; i++) if (VM[i].id >= id) id = VM[i].id + 1;
        char p[128], d[96]; kui_data_path(d, sizeof d, "memos"); mkdir(d, 0755); vm_path(p, sizeof p, id);
        int ms = 0;
        if (!hal_rec_save_wav(p, &ms)) { kui_toast("保存失败"); return; }   /* 先本地保存，联网与否都不丢 */
        memmove(&VM[1], &VM[0], sizeof(vm_item_t) * NVM); NVM++;
        memset(&VM[0], 0, sizeof VM[0]); VM[0].id = id; VM[0].ts = (int64_t)time(NULL); VM[0].ms = ms; VM[0].state = 0;
        vm_save(); vm_draw();
    }
}
static void vm_check_limit(lv_timer_t *t) { (void)t; if (s_vvp.st == VP_RECORDING && (vp_tick(&s_vvp, lv_tick_get()) || hal_rec_limit_hit())) { kui_toast("已到 15 秒上限"); lv_obj_send_event(s_vrec, LV_EVENT_RELEASED, NULL); } }
static lv_timer_t *s_vlim;
static int vm_find(uint32_t id) { for (int i = 0; i < NVM; i++) if (VM[i].id == id) return i; return -1; }
static void stt_done(const char *text, const char *err, void *ud)
{
    int i = vm_find((uint32_t)(uintptr_t)ud); if (i < 0) return;
    if (err || !text) { VM[i].state = 2; kui_toast(err ? err : "转写失败，录音已保留"); }
    else { VM[i].state = 1; snprintf(VM[i].text, sizeof VM[i].text, "%s", text); }
    vm_save(); vm_draw();
}
static void del_yes(bool y, void *ud) { (void)ud; if (!y) return; int i = vm_find((uint32_t)s_vsel); if (i < 0) return; char p[128]; vm_path(p, sizeof p, VM[i].id); remove(p); memmove(&VM[i], &VM[i + 1], sizeof(vm_item_t) * (NVM - i - 1)); NVM--; vm_save(); vm_draw(); }
static void vm_menu(int k, void *ud)
{
    (void)ud; int i = vm_find((uint32_t)s_vsel); if (i < 0) return;
    char p[128]; vm_path(p, sizeof p, VM[i].id);
    if (k == 0) hal_play_wav_async(p, NULL, NULL);
    else if (k == 1) {
        hal_ai_cfg_t c; kui_ai_load();
        if (!ai_voice_resolve(&g_ai, &g_ai.stt, c.base, sizeof c.base, c.key, sizeof c.key, c.model, sizeof c.model)) { kui_toast("语音识别未配置"); return; }
        if (hal_wifi_state(NULL, 0) != HAL_WIFI_CONNECTED) { kui_toast("离线：录音已保存，联网后再转写"); return; }
        kui_toast("正在转写…"); hal_stt_file_async(&c, p, stt_lang_code(g_set.lang), stt_done, (void *)(uintptr_t)VM[i].id);
    } else if (k == 2) {
        char t[64]; struct tm tm; time_t ts = (time_t)VM[i].ts; localtime_r(&ts, &tm); strftime(t, sizeof t, "语音备忘 %m-%d %H:%M", &tm);
        notes_add_text(t, VM[i].state == 1 ? VM[i].text : "（未转写的录音，可在语音备忘里回听）"); kui_toast("已转为便签");
    } else if (k == 3) calendar_new_with_title(VM[i].state == 1 ? VM[i].text : "语音备忘");   /* 打开新日程，由用户确认时间 */
    else if (k == 4) kui_confirm("删除这条备忘？", "录音文件一起删除。", "删除", true, del_yes, NULL);
}
static void vm_click(lv_event_t *e)
{
    s_vsel = (int)(intptr_t)lv_event_get_user_data(e);
    static const char *const L[] = {"回听", "转写", "转为便签", "建提醒", "删除"};
    static const char *const I[] = {"play", "text", "note", "bell", "del"};
    int x, y; kui_tap_point(&x, &y); kui_menu(x, y, L, I, 5, 4, vm_menu, NULL);
}
static void vm_draw(void)
{
    if (!s_vmb) return;
    lv_obj_clean(s_vmb); vm_load();
    if (!NVM) { hint(s_vmb, "按住下方按钮说话，松手先存在本机。联网后可以转写，再变成便签或提醒。"); return; }
    lv_obj_t *l = kui_list(s_vmb);
    static const char *const SS[] = {"未转写", "", "转写失败 · 录音已保留"};
    for (int i = 0; i < NVM; i++) {
        char t[40], sub[120]; time_t ts = (time_t)VM[i].ts; kui_rel_time(ts, t, sizeof t);
        snprintf(sub, sizeof sub, "%s · %d 秒%s%s", t, (VM[i].ms + 500) / 1000, VM[i].state == 1 ? "" : " · ", SS[VM[i].state]);
        lv_obj_t *r = kui_row(l, "mic", VM[i].state == 1 ? VM[i].text : "语音备忘", NULL, false, vm_click, (void *)(intptr_t)VM[i].id);
        lv_obj_set_height(r, 46);
        lv_obj_t *s = kui_label(r, sub, &kobi_font_r11, T.on_surface_var); lv_obj_add_flag(s, LV_OBJ_FLAG_IGNORE_LAYOUT); lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 28, -3);
    }
    kui_list_done(l);
}
static void vm_create(lv_obj_t *root, void *p)
{
    (void)p; kui_bar(root, "语音备忘", NULL);
    s_vmb = kui_scroll_body(root, 40); lv_obj_set_height(s_vmb, 240 - 40 - 52);
    s_vrec = kui_obj(root); lv_obj_add_flag(s_vrec, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_set_size(s_vrec, 296, 40); lv_obj_align(s_vrec, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_radius(s_vrec, 20, 0); lv_obj_set_style_bg_color(s_vrec, T.primary, 0); lv_obj_set_style_bg_opa(s_vrec, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(s_vrec, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(s_vrec, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_column(s_vrec, 6, 0);
    kui_icon(s_vrec, "mic", 20, T.on_primary); kui_label(s_vrec, "按住录音", F_LABEL, T.on_primary);
    lv_obj_add_event_cb(s_vrec, vrec_ev, LV_EVENT_PRESSED, NULL); lv_obj_add_event_cb(s_vrec, vrec_ev, LV_EVENT_RELEASED, NULL); lv_obj_add_event_cb(s_vrec, vrec_ev, LV_EVENT_PRESS_LOST, NULL);
    s_vlim = lv_timer_create(vm_check_limit, 200, NULL);
    vm_draw();
}
static void vm_destroy(void) { if (s_vvp.st == VP_RECORDING) { hal_rec_cancel(); vp_release(&s_vvp, true, 0); } if (s_vlim) { lv_timer_delete(s_vlim); s_vlim = NULL; } s_vmb = s_vrec = NULL; }
const kui_page_def_t PAGE_VMEMO = {"vmemo", vm_create, vm_destroy, false};

/* ============================== 启动与诊断 ============================== */
static lv_obj_t *s_dgb;
static void dg_draw(void);
static void cd_export(lv_event_t *e)
{
    (void)e; const char *sd = hal_sd_dir(); if (!sd) { kui_toast("未插入 SD 卡"); return; }
    char p[96], fn[48]; time_str(fn, sizeof fn, "kobi-coredump-%Y%m%d-%H%M.elf"); snprintf(p, sizeof p, "%s/%s", sd, fn);
    bool ok = hal_coredump_export(p); hal_sd_release(); kui_toast(ok ? "已导出到 SD 卡" : "导出失败"); dg_draw();
}
static void fmt2(int i, void *ud) { (void)ud; if (i != 1) return; kui_toast(hal_data_format() ? "已格式化数据分区" : "格式化失败"); dg_draw(); }
static void fmt1(bool y, void *ud) { (void)ud; if (!y) return; static const char *const L[] = {"取消", "格式化"}; static const btn_style_t S[] = {BTN_TEXT, BTN_DANGER}; kui_dialog_show(kui_dialog("再次确认", "分区里的便签、日程、画作、聊天将全部清空。建议先用 USB 读出分区。", L, S, 2, fmt2, NULL)); }
static void fmt_cb(lv_event_t *e) { (void)e; kui_confirm("格式化数据分区？", "数据分区挂载异常，系统已停写以保护原有数据。", "继续", true, fmt1, NULL); }
static void dkv(lv_obj_t *l, const char *k, const char *v)
{
    lv_obj_t *r = kui_row(l, NULL, k, NULL, false, NULL, NULL); lv_obj_set_height(r, 34);
    lv_obj_t *vl = kui_label(r, v, &kobi_font_b12, T.on_surface); lv_label_set_long_mode(vl, LV_LABEL_LONG_DOT); lv_obj_set_style_max_width(vl, 170, 0);
}
static void dg_draw(void)
{
    if (!s_dgb) return;
    lv_obj_clean(s_dgb);
    hal_bootinfo_t b; hal_boot_info(&b); char v[64];
    lv_obj_t *l = kui_list(s_dgb);
    dkv(l, "固件", "Kobi OS " KOBI_FW_VERSION);
    dkv(l, "上次启动停在", boot_stage_name(b.last_stage));
    dkv(l, "复位原因", hal_reset_reason_text(b.reset_reason));
    snprintf(v, sizeof v, "%d 次%s", b.crash_streak, b.safe_mode ? " · 安全模式" : ""); dkv(l, "连续异常", v);
    dkv(l, "崩溃转储", b.coredump ? "有（可导出）" : "无");
    snprintf(v, sizeof v, "%u KB · 最大块 %u KB", (unsigned)(b.heap_min_int / 1024), (unsigned)(b.largest_int / 1024)); dkv(l, "内部 RAM 最低", v);
    snprintf(v, sizeof v, "%u KB", (unsigned)(b.heap_min_psram / 1024)); dkv(l, "PSRAM 最低", v);
    dkv(l, "数据分区", hal_data_readonly() ? "挂载异常 · 已停写" : "正常");
    dkv(l, "新固件", hal_ota_state()<0 ? "状态未知" : hal_ota_pending_verify() ? "待确认（运行正常后自动确认）" : "已确认");
    kui_list_done(l);
    lv_obj_t *br = btn_row(s_dgb);
    if (b.coredump) kui_btn(br, "save", "导出崩溃转储到 SD", BTN_TONAL, cd_export, NULL);
    if (hal_data_readonly()) kui_btn(br, "del", "格式化数据分区", BTN_DANGER, fmt_cb, NULL);
    hint(s_dgb, "启动阶段与复位原因同时打印到串口；屏幕不可用时用串口日志定位。连续 3 次异常会进入安全模式（跳过可选传感器、不自动联网）。");
    { extern void r42_diag_draw(lv_obj_t *body, void (*redraw)(void)); r42_diag_draw(s_dgb, dg_draw); }   /* r4.2：内存/帧率/网络/存储/传感器/分区/供应商测试/诊断包 */
}
static void dg_create(lv_obj_t *root, void *p) { (void)p; kui_bar(root, "启动与诊断", NULL); s_dgb = kui_scroll_body(root, 40); lv_obj_set_style_pad_row(s_dgb, 8, 0); dg_draw(); }
static void dg_destroy(void) { s_dgb = NULL; extern void r42_diag_detach(void); r42_diag_detach(); }
const kui_page_def_t PAGE_DIAG = {"diag", dg_create, dg_destroy, false};

/* ============================== 高级设置 ============================== */
static lv_obj_t *s_adb;
static void ad_draw(void);
static void sw_dnd(lv_event_t *e) { g_set.dnd_alarm = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); kui_settings_save(); }
static void sw_keep(lv_event_t *e) { g_set.keep_on_timer = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); kui_settings_save(); }
static void sw_demo(lv_event_t *e)
{
    g_set.demo = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); kui_settings_save();
    notes_reload(); calendar_reload(); ltm_reload();
    kui_toast(g_set.demo ? "已打开演示数据（只在没有自己的数据时出现）" : "已关闭演示数据");
}
static const char *const UL[] = {"简体中文", "English"};
static const int TZV[] = {480, 540, 420, 330, 0, 60, -300, -480};
static const char *const TZL[] = {"UTC+8 北京", "UTC+9 东京", "UTC+7 曼谷", "UTC+5:30 新德里", "UTC 伦敦（冬）", "UTC+1 巴黎（冬）", "UTC−5 纽约（冬）", "UTC−8 洛杉矶（冬）"};
static const int CBV[] = {2000, 6000, 12000, 24000}; static const char *const CBL[] = {"短（2000 字）", "默认（6000 字）", "长（12000 字）", "很长（24000 字）"};
static const int MTV[] = {0, 256, 512, 1024}; static const char *const MTL[] = {"不限", "256", "512", "1024"};
static void m_ui(int k, void *ud) { (void)ud; g_set.ui_lang = k; kui_settings_save(); kui_toast(k ? "Interface language: key labels only for now" : "界面语言：简体中文"); ad_draw(); }
static void m_tz(int k, void *ud)
{
    (void)ud; extern kapi_ext_t g_ext; extern void kapi_apply_tz(void);
    for (int i = 0; i < KAPI_TZ_N; i++) if (KAPI_TZ_MIN[i] == TZV[k]) { g_ext.tz_idx = i; break; }   /* r4.0：与协议 clock.tz 同步（含夏令时规则） */
    kapi_ext_save(&g_ext, kui_kv()); g_set.tz = TZV[k]; kui_settings_save(); kapi_apply_tz(); ad_draw();
}
static void m_cb(int k, void *ud) { (void)ud; g_set.ctx_budget = CBV[k]; kui_settings_save(); ad_draw(); }
static void m_mt(int k, void *ud) { (void)ud; g_set.max_tokens = MTV[k]; kui_settings_save(); ad_draw(); }
static void r_ui(lv_event_t *e) { (void)e; int x, y; kui_tap_point(&x, &y); kui_menu(x, y, UL, NULL, 2, -1, m_ui, NULL); }
static void r_tz(lv_event_t *e) { (void)e; int x, y; kui_tap_point(&x, &y); kui_menu(x, 40, TZL, NULL, 8, -1, m_tz, NULL); (void)y; }
static void r_cb(lv_event_t *e) { (void)e; int x, y; kui_tap_point(&x, &y); kui_menu(x, y, CBL, NULL, 4, -1, m_cb, NULL); }
static void r_mt(lv_event_t *e) { (void)e; int x, y; kui_tap_point(&x, &y); kui_menu(x, y, MTL, NULL, 4, -1, m_mt, NULL); }
static void ad_draw(void)
{
    if (!s_adb) return;
    lv_obj_clean(s_adb);
    kui_sec(s_adb, "提醒与屏幕");
    lv_obj_t *l = kui_list(s_adb);
    lv_obj_t *r = kui_row(l, "dnd", "勿扰时到点提醒仍响铃", NULL, false, NULL, NULL); kui_switch(r, g_set.dnd_alarm, sw_dnd, NULL);
    r = kui_row(l, "timer", "计时运行时保持亮屏", NULL, false, NULL, NULL); kui_switch(r, g_set.keep_on_timer, sw_keep, NULL);
    kui_list_done(l);
    hint(s_adb, "勿扰打开时，普通通知只进通知列表；计时器、番茄钟和日程到点按上面的开关决定是否响铃亮屏。");
    kui_sec(s_adb, "语言与时间");
    l = kui_list(s_adb);
    kui_row(l, "globe", "界面语言", UL[g_set.ui_lang], true, r_ui, NULL);
    int ti = 0; for (int i = 0; i < 8; i++) if (TZV[i] == g_set.tz) ti = i;
    kui_row(l, "clock", "时区", TZL[ti], true, r_tz, NULL);
    kui_list_done(l);
    hint(s_adb, "AI 回复语言在「性格与语言」里单独设置，与界面语言分开。");
    kui_sec(s_adb, "AI 预算");
    l = kui_list(s_adb);
    int ci = 1; for (int i = 0; i < 4; i++) if (CBV[i] == g_set.ctx_budget) ci = i;
    int mi = 0; for (int i = 0; i < 4; i++) if (MTV[i] == g_set.max_tokens) mi = i;
    kui_row(l, "chat", "上下文长度", CBL[ci], true, r_cb, NULL);
    kui_row(l, "text", "回复长度上限", MTL[mi], true, r_mt, NULL);
    kui_list_done(l);
    kui_sec(s_adb, "演示");
    l = kui_list(s_adb);
    r = kui_row(l, "sparkle", "演示数据", NULL, false, NULL, NULL); kui_switch(r, g_set.demo, sw_demo, NULL);
    kui_list_done(l);
    hint(s_adb, "新设备默认没有样例便签、日程和记忆；打开后只在还没有自己的数据时显示样例，样例记忆不会发给 AI，除非你确认它。");
}
static void ad_create(lv_obj_t *root, void *p) { (void)p; kui_bar(root, "高级设置", NULL); s_adb = kui_scroll_body(root, 40); lv_obj_set_style_pad_row(s_adb, 6, 0); ad_draw(); }
static void ad_destroy(void) { s_adb = NULL; }
const kui_page_def_t PAGE_ADVANCED = {"advanced", ad_create, ad_destroy, false};

/* ============================== 已保存的网络 ============================== */
static lv_obj_t *s_wsb; static char s_ws[5][33]; static int s_wsn, s_wdel;
static void ws_draw(void);
static void ws_yes(bool y, void *ud) { (void)ud; if (!y || s_wdel >= s_wsn) return; hal_wifi_forget(s_ws[s_wdel]); kui_toast("已删除"); ws_draw(); }
static void ws_del(lv_event_t *e) { s_wdel = (int)(intptr_t)lv_event_get_user_data(e); char t[64]; snprintf(t, sizeof t, "删除「%s」？", s_ws[s_wdel]); kui_confirm(t, "设备不会再自动连接这个网络。", "删除", true, ws_yes, NULL); }
static void ws_draw(void)
{
    if (!s_wsb) return;
    lv_obj_clean(s_wsb);
    s_wsn = hal_wifi_saved(s_ws, 5);
    if (!s_wsn) { hint(s_wsb, "没有已保存的网络。"); return; }
    lv_obj_t *l = kui_list(s_wsb);
    for (int i = 0; i < s_wsn; i++) { lv_obj_t *r = kui_row(l, "wifi", s_ws[i], i == 0 ? "最近" : NULL, false, NULL, NULL); lv_obj_t *d = kui_ibtn(r, "del", 18, IB_PLAIN, ws_del, (void *)(intptr_t)i); lv_obj_set_size(d, 32, 32); }
    kui_list_done(l);
    hint(s_wsb, "新网络只有连通后才会保存；连不上时设备自动回到原来的网络。断线后按 1、2、4…60 秒退避重连。");
}
static void ws_create(lv_obj_t *root, void *p) { (void)p; kui_bar(root, "已保存的网络", NULL); s_wsb = kui_scroll_body(root, 40); ws_draw(); }
static void ws_destroy(void) { s_wsb = NULL; }
const kui_page_def_t PAGE_WIFI_SAVED = {"wifiSaved", ws_create, ws_destroy, false};
