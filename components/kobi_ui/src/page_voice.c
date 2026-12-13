/* r4 语音对话：设置页（设置 › AI 服务 › 语音服务 › 语音对话）、配置组装、事件与工具的 UI 线程桥接。
 * Key 只从现有凭据存储（/data/ai.json 的服务商）读到内存，用完即清；不写日志、不进备份导出。 */
#include "kui.h"
#include "kobi_voice.h"
#include "kv_core.h"
#include "kobi_deco.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include "cJSON.h"
#include "kprov.h"
#include "kapi.h"
#include "ktools.h"

kv_settings_t g_kvset;
static bool s_kv_ok;

/* ---------------- 设置（NVS，无凭据） ---------------- */
void kvui_settings_load(void)
{
    kv_settings_defaults(&g_kvset);
    g_kvset.mode = KV_MODE_PIPE;
    hal_kv_get_str("v_stt", g_kvset.stt_model, sizeof g_kvset.stt_model);
    hal_kv_get_str("v_tts", g_kvset.tts_model, sizeof g_kvset.tts_model);
    hal_kv_get_str("v_voice", g_kvset.tts_voice, sizeof g_kvset.tts_voice);
    hal_kv_get_str("v_rtm", g_kvset.rt_model, sizeof g_kvset.rt_model);
    hal_kv_get_str("v_rtv", g_kvset.rt_voice, sizeof g_kvset.rt_voice);
    hal_kv_get_str("v_host", g_kvset.ds_host, sizeof g_kvset.ds_host);
    g_kvset.wake = hal_kv_get_i32("v_wake", 0) != 0;
    g_kvset.continuous = hal_kv_get_i32("v_cont", 1) != 0;
    g_kvset.tts_speed = hal_kv_get_i32("x_tspeed", 50);   /* r4.0 语速：协议 voice.ttsSpeed（kapi_ext 存同一个键），越界由 sanitize 回 50 */
    kv_settings_sanitize(&g_kvset);
}
void kvui_settings_save(void)
{
    hal_kv_set_i32_nc("v_mode", g_kvset.mode);
    hal_kv_set_str_nc("v_stt", g_kvset.stt_model); hal_kv_set_str_nc("v_tts", g_kvset.tts_model);
    hal_kv_set_str_nc("v_voice", g_kvset.tts_voice); hal_kv_set_str_nc("v_rtm", g_kvset.rt_model);
    hal_kv_set_str_nc("v_rtv", g_kvset.rt_voice); hal_kv_set_str_nc("v_host", g_kvset.ds_host);
    hal_kv_set_i32_nc("v_wake", g_kvset.wake); hal_kv_set_i32_nc("v_cont", g_kvset.continuous);
    hal_kv_commit();
    { extern void kapi_sync(const char *src); kapi_sync("device"); }   /* r4.0：设备上改了语音设置 → 推给 App */
}
int kvui_lang(void) { return g_set.ui_lang >= 0 && g_set.ui_lang < KV_LANG_N ? g_set.ui_lang : 0; }
#define S(id) kv_str(id, kvui_lang())

bool kvui_ds_ready(void) { kui_ai_load(); char k[200]; bool ok = kp_ds_key(&g_ai, k, sizeof k); memset(k, 0, sizeof k); return ok; }   /* r4.3.2：含 App 单独存的百炼 Key */
/* r4.3.2：语音是否配好 —— 与 GET /ai 的 voiceReady、GET /voice/status 同一判定（kapi_voice_missing → kp_voice_missing）。
 * 以前只看「LLM 列表里有没有通义千问 Key」：App 单独存的百炼 Key、选 openai / 火山识别都被判成未配置，
 * 按麦克风时退回旧的整段录音路径，失败又统一提示「麦克风不可用」。读文件有成本：缓存 3 秒，配置变化时立即作废。 */
static int s_vr = -1; static const char *s_vmiss; static uint32_t s_vr_at;
static void vready_dirty(void) { s_vr = -1; }
const char *kvui_missing(void)
{
    uint32_t now = lv_tick_get();
    if (s_vr < 0 || now - s_vr_at > 3000) { s_vmiss = kapi_voice_missing(); s_vr = s_vmiss == NULL; s_vr_at = now; }
    return s_vmiss;
}
bool kvui_ready(void) { return kvui_missing() == NULL; }
static void sys_prompt(char *out, size_t cap)
{
    out[0] = 0;
    extern int r43_persona_sys(char *out, size_t cap);
    r43_persona_sys(out, cap > 200 ? cap - 200 : cap);   /* r4.3：实时模式同一份人设与称呼（留出下面语音附加说明的空间） */
    strncat(out, " 你在用语音和用户对话：回答口语化、简短（一般不超过三句），不要用 Markdown、列表或表情符号。需要调音量、亮度、外观、番茄钟/计时、打开天气日历时钟、换装饰时调用工具。", cap - strlen(out) - 1);
}
/* r4.3.2：当前识别 / 合成服务商的唯一真相是 g_ext.asr_prov / tts_prov（NVS x_asr / x_tts，App 的 PATCH /providers 与
 * voice.asrProvider 写的就是它）；speech.json 里的 asr / tts 只做镜像。以前设备运行时读 speech.json → App 切换不生效。 */
void kvui_speech_load(kp_speech_t *sp)
{
    bool bad = false; char *j = kui_load_file("speech.json", 16 * 1024, &bad);
    if (!kp_speech_from_json(sp, j)) kp_speech_defaults(sp);
    free(j);
    snprintf(sp->asr, sizeof sp->asr, "%s", kp_speech_id(KP_ASR, g_ext.asr_prov));
    snprintf(sp->tts, sizeof sp->tts, "%s", kp_speech_id(KP_TTS, g_ext.tts_prov));
}
bool kvui_build_cfg(kv_config_t *c)
{
    memset(c, 0, sizeof *c);
    c->set = g_kvset;
    kui_ai_load();
    c->set.mode = KV_MODE_PIPE;
    c->asr_api = c->tts_api = KV_SP_DEEPSEEK;
    const ai_prov_t *p = ai_cfg_default(&g_ai);
    if (p) { snprintf(c->chat_base, sizeof c->chat_base, "%s", p->base); snprintf(c->chat_key, sizeof c->chat_key, "%s", p->key); snprintf(c->chat_model, sizeof c->chat_model, "%s", p->model); snprintf(c->chat_preset, sizeof c->chat_preset, "%s", p->preset); }
    kp_speech_t *sp = (kp_speech_t *)malloc(sizeof *sp);
    if (sp) {
        kvui_speech_load(sp);
        const int ai = KP_DEEPSEEK, ti = KP_DEEPSEEK;
        char kf[16];
        if (ai > 0) { const kp_speech_cfg_t *x = &sp->a[ai]; kp_speech_ready(sp, &g_ai, KP_ASR, sp->asr, c->asr_key, sizeof c->asr_key, kf, sizeof kf);
            snprintf(c->asr_base, sizeof c->asr_base, "%s", x->base); snprintf(c->asr_model, sizeof c->asr_model, "%s", x->model); snprintf(c->asr_app, sizeof c->asr_app, "%s", x->app_id); }
        if (ti > 0) { const kp_speech_cfg_t *x = &sp->t[ti]; kp_speech_ready(sp, &g_ai, KP_TTS, sp->tts, c->tts_key, sizeof c->tts_key, kf, sizeof kf);
            snprintf(c->tts_base, sizeof c->tts_base, "%s", x->base); snprintf(c->tts_model, sizeof c->tts_model, "%s", x->model);
            snprintf(c->tts_voice, sizeof c->tts_voice, "%s", x->voice); snprintf(c->tts_app, sizeof c->tts_app, "%s", x->app_id); }
        free(sp);
    }
    c->max_tokens = g_set.max_tokens > 0 ? g_set.max_tokens : 400;
    snprintf(c->lang_hint, sizeof c->lang_hint, "%s", g_set.lang == 0 ? "zh" : g_set.lang == 1 ? "en" : "");
    sys_prompt(c->instructions, sizeof c->instructions);
    return kv_config_check(c, NULL) == KV_OK;
}
static void cfg_wipe(kv_config_t *c) { volatile char *p = (volatile char *)c; for (size_t i = 0; i < sizeof *c; i++) p[i] = 0; }
kv_err_t kvui_say(const char *text)
{
    if (!s_kv_ok) return KV_E_AUDIO;
    kv_config_t *cfg = malloc(sizeof *cfg);
    if (!cfg) return KV_E_MEM;
    kvui_build_cfg(cfg);
    cfg->set.mode = KV_MODE_PIPE;
    kv_err_t err = kv_say(cfg, text);
    cfg_wipe(cfg); free(cfg);
    return err;
}
kv_err_t kvui_start(bool ptt)
{
    if (!s_kv_ok) return KV_E_AUDIO;
    kv_config_t *c = malloc(sizeof *c);
    if (!c) return KV_E_MEM;
    kvui_build_cfg(c);
    kv_err_t e = kv_start(c, ptt);
    cfg_wipe(c); free(c);
    return e;
}
static kv_err_t run_test(void)
{
    if (!s_kv_ok) return KV_E_AUDIO;
    kv_config_t *c = malloc(sizeof *c);
    if (!c) return KV_E_MEM;
    kvui_build_cfg(c);
    kv_err_t e = kv_test(c);
    cfg_wipe(c); free(c);
    return e;
}

/* ---------------- UI 线程同步调用（工具执行、组装消息都要读写 UI 状态） ---------------- */
enum { SYNC_WAITING, SYNC_RUNNING, SYNC_DONE, SYNC_EXPIRED };
typedef struct {
    int kind; char *a, *b; char out[1300]; char *ret; atomic_int state, refs; bool ok;
} sync_t;
extern char *ai_voice_build_msgs(const char *user_text);
extern void ai_voice_event(const kv_event_t *e);
extern bool ai_voice_tool(const char *name, const char *args, char *res, size_t cap);
static void sync_release(sync_t *s)
{
    if (atomic_fetch_sub(&s->refs, 1) != 1) return;
    free(s->a); free(s->b); free(s->ret); free(s);
}
static void sync_ui(void *p)
{
    sync_t *s = p;
    int waiting = SYNC_WAITING;
    /* 若 3 秒超时时工具尚未执行，迟到的 UI 回调不能再执行它。 */
    if (atomic_compare_exchange_strong(&s->state, &waiting, SYNC_RUNNING)) {
        if (s->kind == 0) s->ok = ai_voice_tool(s->a, s->b, s->out, sizeof s->out);
        else s->ret = ai_voice_build_msgs(s->a);
        atomic_store(&s->state, SYNC_DONE);
    }
    sync_release(s);
}
static bool sync_wait(sync_t *s)
{
    atomic_fetch_add(&s->refs, 1);
    if (!hal_ui_post(sync_ui, s)) { sync_release(s); return false; }
    for (int i = 0; i < 300 && atomic_load(&s->state) != SYNC_DONE; i++) kv_os()->sleep_ms(10);
    int waiting = SYNC_WAITING;
    atomic_compare_exchange_strong(&s->state, &waiting, SYNC_EXPIRED);
    return atomic_load(&s->state) == SYNC_DONE;
}
static sync_t *sync_make(int kind, const char *a, const char *b)
{
    sync_t *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    atomic_init(&s->refs, 1); atomic_init(&s->state, SYNC_WAITING);
    s->kind = kind; s->a = strdup(a); s->b = b ? strdup(b) : NULL;
    if (!s->a || (b && !s->b)) { sync_release(s); return NULL; }
    return s;
}
static bool h_tool(const char *name, const char *args, char *res, size_t cap, void *ud)
{
    (void)ud;
    sync_t *s = sync_make(0, name, args ? args : "{}");
    if (!s) return false;
    bool done = sync_wait(s), ok = done && s->ok;
    if (done) snprintf(res, cap, "%s", s->out);
    else snprintf(res, cap, "%s", atomic_load(&s->state) == SYNC_RUNNING || atomic_load(&s->state) == SYNC_DONE
        ? "{\"ok\":false,\"status\":\"unknown_result\"}" : "{\"ok\":false,\"error\":\"tool_timeout\"}");
    sync_release(s);
    return ok;
}
static char *h_msgs(const char *user, void *ud)
{
    (void)ud;
    sync_t *s = sync_make(1, user ? user : "", NULL);
    if (!s) return NULL;
    char *r = NULL;
    if (sync_wait(s)) { r = s->ret; s->ret = NULL; }
    sync_release(s);
    return r;
}

/* r4.2：语音也用 ktools 注册表（35 个内置应用工具）；ai.tools 总开关关闭或当前服务商设为不用工具时不下发（返回空 = 组件不带工具） */
static char *h_tools(void *ud)
{
    (void)ud;
    if (!ktools_enabled()) return strdup("[]");
    const ai_prov_t *p = ai_cfg_default(&g_ai);
    if (p && p->tools == 2) return strdup("[]");
    return ktools_openai_json();
}

/* ---------------- 事件桥：复制后转投 UI 线程 ---------------- */
typedef struct { kv_event_t e; char *text, *detail; } evcopy_t;
static void test_result(const kv_event_t *e);
static void wake_hit(void);
static void ev_ui(void *p)
{
    evcopy_t *c = (evcopy_t *)p;
    c->e.text = c->text; c->e.detail = c->detail;
    if (c->e.type == KV_EV_TEST) test_result(&c->e);
    else if (c->e.type == KV_EV_WAKE) wake_hit();
    else ai_voice_event(&c->e);
    free(c->text); free(c->detail); free(c);
}
static void h_event(const kv_event_t *e, void *ud)
{
    (void)ud;
    evcopy_t *c = (evcopy_t *)calloc(1, sizeof *c); if (!c) return;
    c->e = *e;
    c->text = e->text ? strdup(e->text) : NULL; c->detail = e->detail ? strdup(e->detail) : NULL;
    bool posted = e->type == KV_EV_LEVEL ? hal_ui_post(ev_ui, c) : hal_ui_post_chat_ordered(ev_ui, c);
    if (!posted) { free(c->text); free(c->detail); free(c); }
}
void kvui_init(void)
{
    kvui_settings_load();
    kv_host_t h = {.on_event = h_event, .tool_exec = h_tool, .build_msgs = h_msgs, .ud = NULL, .tools_json = h_tools};
    s_kv_ok = kv_init(&h);
    if (s_kv_ok && g_kvset.wake) kv_wake_enable(true);
}
bool kvui_available(void) { return s_kv_ok; }
static void wake_go(void *p)
{
    (void)p;
    extern void ai_start_wake_capture(void);
    if (nav_top_id() && !strcmp(nav_top_id(),"ai") && !kv_busy()) ai_start_wake_capture();
}
static void wake_hit(void)
{
    if (kv_busy()) return;
    if (kui_screen_is_off()) kui_screen_off(false);
    kui_user_activity();
    const char *top = nav_top_id();
    if (!top || strcmp(top, "ai")) nav_go(&PAGE_AI, NULL, VIA_FADE);
    if (lv_async_call(wake_go, NULL)!=LV_RESULT_OK) wake_go(NULL);
}

/* ---------------- Kobi 工具（UI 线程执行） ---------------- */
extern const char *tools_voice_cmd(int kind, bool start, int minutes);   /* page_tools.c */
extern void ai_voice_defer_page(const kui_page_def_t *pg);              /* page_ai.c */
extern void ai_voice_theme_change(bool dark);                           /* page_ai.c */
static int clampi(int v, int a, int b) { return v < a ? a : v > b ? b : v; }
bool ai_voice_tool(const char *name, const char *args, char *res, size_t cap)
{
    /* r4.2：注册表里的工具一律经 ktools（参数校验、权限、破坏性操作机身确认、tool.called 事件、经 kapi 改数据并同步界面） */
    if (ktools_find(name)) {
        char *r = NULL, id[16] = "";
        kt_status_t st = ktools_call(KT_BY_VOICE, name, args, &r, id);
        if (st == KT_AWAIT) snprintf(res, cap, "{\"ok\":false,\"status\":\"awaiting_confirm\",\"message\":\"已在 Kobi 屏幕上弹出确认，用户点确认后才会执行。请告诉用户去屏幕上确认。\"}");
        else snprintf(res, cap, "%s", r ? r : "{\"ok\":false}");
        bool ok = st == KT_OK && r && !strstr(r, "\"ok\":false");
        free(r);
        return ok || st == KT_AWAIT;
    }
    cJSON *a = cJSON_Parse(args ? args : "{}");
    const cJSON *lv = cJSON_GetObjectItemCaseSensitive(a, "level");
    bool ok = true;
    if (!strcmp(name, "set_volume") && cJSON_IsNumber(lv)) {
        g_set.volume = clampi(lv->valueint, 0, 100); hal_volume_set(g_set.volume); kui_settings_save();
        snprintf(res, cap, "{\"ok\":true,\"volume\":%d}", g_set.volume);
    } else if (!strcmp(name, "set_brightness") && cJSON_IsNumber(lv)) {
        g_set.brightness = clampi(lv->valueint, 8, 100); hal_backlight_set(g_set.brightness); kui_settings_save();
        snprintf(res, cap, "{\"ok\":true,\"brightness\":%d}", g_set.brightness);
    } else if (!strcmp(name, "set_theme")) {
        const cJSON *m = cJSON_GetObjectItemCaseSensitive(a, "mode");
        bool dark = cJSON_IsString(m) && !strcmp(m->valuestring, "dark");
        ai_voice_theme_change(dark);
        snprintf(res, cap, "{\"ok\":true,\"mode\":\"%s\"}", dark ? "dark" : "light");
    } else if (!strcmp(name, "timer_control")) {
        const cJSON *k = cJSON_GetObjectItemCaseSensitive(a, "kind"), *ac = cJSON_GetObjectItemCaseSensitive(a, "action"), *mi = cJSON_GetObjectItemCaseSensitive(a, "minutes");
        int kind = cJSON_IsString(k) && !strcmp(k->valuestring, "timer") ? 1 : 0;
        bool start = !(cJSON_IsString(ac) && !strcmp(ac->valuestring, "stop"));
        int min = cJSON_IsNumber(mi) ? clampi(mi->valueint, 1, 180) : 0;
        const char *r = tools_voice_cmd(kind, start, min);
        snprintf(res, cap, "{\"ok\":true,\"state\":\"%s\"}", r);
    } else if (!strcmp(name, "open_page")) {
        const cJSON *pg = cJSON_GetObjectItemCaseSensitive(a, "page");
        const char *id = cJSON_IsString(pg) ? pg->valuestring : "";
        const kui_page_def_t *d = !strcmp(id, "weather") ? &PAGE_WEATHER : !strcmp(id, "calendar") ? &PAGE_CALENDAR : !strcmp(id, "clock") ? &PAGE_CLOCK : NULL;
        if (d) { ai_voice_defer_page(d); snprintf(res, cap, "{\"ok\":true,\"note\":\"opens after this reply\"}"); }
        else { ok = false; snprintf(res, cap, "{\"ok\":false,\"error\":\"unknown page\"}"); }
    } else if (!strcmp(name, "set_decoration")) {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(a, "name");
        int idx = -1;
        if (cJSON_IsString(n)) {
            if (!strcmp(n->valuestring, "none")) idx = 0;
            for (int i = 0; i < KOBI_DECO_N; i++) if (!strcmp(n->valuestring, KOBI_DECOS[i].id)) idx = i + 1;
        }
        if (idx >= 0) { g_set.deco = idx; kui_settings_save(); snprintf(res, cap, "{\"ok\":true,\"decoration\":\"%s\"}", idx ? KOBI_DECOS[idx - 1].id : "none"); }
        else { ok = false; snprintf(res, cap, "{\"ok\":false,\"error\":\"unknown decoration\"}"); }
    } else { ok = false; snprintf(res, cap, "{\"ok\":false,\"error\":\"bad arguments\"}"); }
    cJSON_Delete(a);
    return ok;
}

/* ================= 设置页：语音对话 ================= */
static lv_obj_t *s_body, *s_msg;
static char s_msgtxt[160];
static void vc_draw(void);
static const char *txt(const char *zh, const char *en) { return kvui_lang() == 1 ? en : zh; }
static bool bool_setting(const char *field, bool on)
{
    char body[48];
    snprintf(body, sizeof body, "{\"%s\":%s}", field, on ? "true" : "false");
    return kapi_internal("PATCH", "/api/v1/settings/voice", NULL, body, NULL) == 200;
}
static void wake_sw(lv_event_t *e)
{
    (void)e;
    if (!kv_wake_available()) { kui_toast(S(KS_WAKE_NA)); return; }
    if (!bool_setting("wake", !g_kvset.wake)) kui_toast(txt("未能保存唤醒设置", "Could not save wake setting"));
}
static void cont_sw(lv_event_t *e)
{
    (void)e;
    if (!bool_setting("continuous", !g_kvset.continuous)) kui_toast(txt("未能保存连续对话设置", "Could not save continuous listening"));
}
static void asr_row(lv_event_t *e) { (void)e; nav_go(&PAGE_STT, NULL, VIA_SUB); }
static void tts_row(lv_event_t *e) { (void)e; nav_go(&PAGE_TTS, NULL, VIA_SUB); }
extern void kvui_speech_summary(char *voice, size_t cap, bool *asr_ready, bool *tts_ready);
extern void kvui_speech_refresh(void);
static void test_cb(lv_event_t *e)
{
    (void)e;
    kv_err_t r = run_test();
    if (r == KV_E_NOCFG) snprintf(s_msgtxt, sizeof s_msgtxt, "%s", S(KS_NOCFG));
    else if (r) snprintf(s_msgtxt, sizeof s_msgtxt, "%s · %s", S(KS_ERROR), kv_err_reason(r));
    else snprintf(s_msgtxt, sizeof s_msgtxt, "%s", S(KS_TESTING));
    if (s_msg) lv_label_set_text(s_msg, s_msgtxt);
}
static void (*s_api_test)(bool ok, const char *why);
static void (*s_api_test2)(int err, const char *why);
bool kvui_test_start(void (*done)(bool ok, const char *why))
{
    kv_err_t r = run_test();
    if (r) return false;
    s_api_test = done; s_api_test2 = NULL; return true;
}
/* r4.1：App 远程自检用 —— 回调带错误码（区分录音不可用 / 网络 / 合成失败），同步失败时 sync_err 给出原因 */
bool kvui_test_start2(void (*done)(int err, const char *why), int *sync_err)
{
    kv_err_t r = run_test();
    if (sync_err) *sync_err = r;
    if (r) return false;
    s_api_test = NULL; s_api_test2 = done; return true;
}
bool kvui_busy_state(int *st) { *st = s_kv_ok ? (int)kv_state() : 0; return true; }
static bool s_refresh_queued;
static void refresh(void *ud)
{
    (void)ud; s_refresh_queued = false;
    /* API changes arrive on the UI thread, but never destroy controls in their own event. */
    const char *id = nav_top_id();
    if (s_body && (!strcmp(id, "voicechat") || !strcmp(id, "voicesvc") || !strcmp(id, "voice"))) vc_draw();
    kvui_speech_refresh();
}
void kvui_cfg_changed(void)
{
    vready_dirty();
    if (!s_refresh_queued && lv_async_call(refresh, NULL) == LV_RESULT_OK) s_refresh_queued = true;
}
void kvui_apply(void)
{
    kvui_settings_load();
    if (s_kv_ok && kv_wake_available()) kv_wake_enable(g_kvset.wake);
    kvui_cfg_changed();
}
static void test_result(const kv_event_t *e)
{
    if (s_api_test) { s_api_test(e->err == KV_OK, e->err ? kv_err_reason(e->err) : NULL); s_api_test = NULL; }
    if (s_api_test2) { void (*f)(int, const char *) = s_api_test2; s_api_test2 = NULL; f((int)e->err, e->err ? kv_err_reason(e->err) : NULL); }
    if (e->err == KV_E_NOCFG) snprintf(s_msgtxt, sizeof s_msgtxt, "%s", S(KS_NOCFG));
    else if (e->err) snprintf(s_msgtxt, sizeof s_msgtxt, "%s · %s", S(KS_ERROR), kv_err_reason(e->err));
    else snprintf(s_msgtxt, sizeof s_msgtxt, "%s", S(KS_TEST_OK));
    if (s_msg) lv_label_set_text(s_msg, s_msgtxt);
}
static lv_obj_t *sw_row(lv_obj_t *parent, const char *t, bool on, bool enabled, lv_event_cb_t cb)
{
    lv_obj_t *r = kui_obj(parent);
    lv_obj_set_size(r, lv_pct(100), 40);
    lv_obj_set_style_radius(r, 12, 0); lv_obj_set_style_bg_color(r, T.sc_high, 0); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(r, 12, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = kui_label(r, t, F_BODY_M, T.on_surface); lv_obj_set_flex_grow(l, 1);
    lv_obj_t *sw = kui_switch(r, on, cb, NULL);
    if (!enabled) { lv_obj_remove_flag(sw, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_style_opa(sw, LV_OPA_50, 0); }
    return r;
}
static lv_obj_t *info_row(lv_obj_t *parent, const char *t, const char *v, bool warn, lv_event_cb_t cb)
{
    lv_obj_t *r = kui_obj(parent);
    lv_obj_set_size(r, lv_pct(100), 40);
    lv_obj_set_style_radius(r, 12, 0); lv_obj_set_style_bg_color(r, T.sc_high, 0); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(r, 12, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 8, 0);
    lv_obj_t *l = kui_label(r, t, F_BODY_M, T.on_surface); lv_obj_set_flex_grow(l, 1);
    lv_obj_t *vl = kui_label(r, v, F_BODY_S, warn ? T.error : T.on_surface_var);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_DOT); lv_obj_set_style_max_width(vl, 150, 0);
    lv_obj_set_height(vl, lv_font_get_line_height(F_BODY_S));   /* 单行：长服务商名 · 模型名用省略号，不折行 */
    if (cb) { lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, NULL); kui_icon(r, "chev", 16, T.outline); }
    return r;
}
static lv_obj_t *sec(lv_obj_t *b, const char *t)
{
    lv_obj_t *l = kui_label(b, t, &kobi_font_b11, T.on_surface_var);
    lv_obj_set_style_pad_left(l, 2, 0); lv_obj_set_style_pad_top(l, 4, 0);
    return l;
}
static void vc_draw(void)
{
    if (!s_body) return;
    int y = lv_obj_get_scroll_y(s_body);
    lv_obj_clean(s_body);
    char voice[8], status[72];
    bool asr_ready, tts_ready;
    kvui_speech_summary(voice, sizeof voice, &asr_ready, &tts_ready);
    const char *m = kvui_missing();
    snprintf(status, sizeof status, "%s", !m ? txt("语音已就绪", "Voice ready") :
             !strcmp(m, "chat") ? txt("先配置对话模型", "Set a chat model first") :
             !strcmp(m, "stt") ? txt("请配置语音识别", "Set up speech to text") :
             !strcmp(m, "tts") ? txt("请配置语音合成", "Set up text to speech") :
             S(KS_NOCFG));
    lv_obj_t *st = kui_label(s_body, status, &kobi_font_b12, m ? T.error : T.tertiary);
    lv_obj_set_style_pad_left(st, 4, 0);
    lv_obj_set_style_pad_top(st, 3, 0);
    info_row(s_body, S(KS_STT), asr_ready ? "DeepSeek" : txt("DeepSeek · 未配置", "DeepSeek · Not set"), !asr_ready, asr_row);
    info_row(s_body, S(KS_TTS), tts_ready ? "DeepSeek" : txt("DeepSeek · 未配置", "DeepSeek · Not set"), !tts_ready, tts_row);
    info_row(s_body, S(KS_VOICE), !strcmp(voice, "tide") ? "Tide" : !strcmp(voice, "stella") ? "Stella" : "—", false, tts_row);
    sec(s_body, txt("对话与唤醒", "Conversation & wake"));
    sw_row(s_body, S(KS_CONTINUOUS), g_kvset.continuous, true, cont_sw);
    bool wake = kv_wake_available();
    sw_row(s_body, txt("语音唤醒", "Voice wake"), g_kvset.wake && wake, wake, wake_sw);
    info_row(s_body, S(KS_WAKE), wake ? kv_wake_word() : S(KS_WAKE_NA), !wake, NULL);
    lv_obj_t *tr = kui_obj(s_body);
    lv_obj_set_size(tr, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tr, 4, 0);
    kui_btn(tr, "api", S(KS_TEST), BTN_TONAL, test_cb, NULL);
    s_msg = kui_label(tr, s_msgtxt, F_BODY_S, T.on_surface_var);
    lv_obj_set_width(s_msg, lv_pct(100)); lv_label_set_long_mode(s_msg, LV_LABEL_LONG_WRAP);
    lv_obj_update_layout(s_body);
    lv_obj_scroll_to_y(s_body, y, LV_ANIM_OFF);
}
static void vc_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, txt("语音", "Voice"), NULL);
    s_body = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(s_body, 12, 0);
    lv_obj_set_style_pad_row(s_body, 6, 0);
    lv_obj_set_style_pad_bottom(s_body, 14, 0);
    vc_draw();
}
static void vc_destroy(void) { s_body = s_msg = NULL; }
const kui_page_def_t PAGE_VOICECHAT = {"voicechat", vc_create, vc_destroy, false};
/* Legacy page IDs remain navigable, but all show the same live settings. */
const kui_page_def_t PAGE_VOICESVC = {"voicesvc", vc_create, vc_destroy, false};
const kui_page_def_t PAGE_VOICE = {"voice", vc_create, vc_destroy, false};
