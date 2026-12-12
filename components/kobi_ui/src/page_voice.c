/* r4 语音对话：设置页（设置 › AI 服务 › 语音服务 › 语音对话）、配置组装、事件与工具的 UI 线程桥接。
 * Key 只从现有凭据存储（/data/ai.json 的服务商）读到内存，用完即清；不写日志、不进备份导出。 */
#include "kui.h"
#include "kobi_voice.h"
#include "kv_core.h"
#include "kobi_deco.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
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
    g_kvset.mode = hal_kv_get_i32("v_mode", g_kvset.mode);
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

/* ---------------- 凭据：百炼 DashScope Key 取自「模型与 API」里的通义千问服务商 ---------------- */
static const ai_prov_t *ds_prov(void)
{
    kui_ai_load();
    for (int i = 0; i < g_ai.n; i++) {
        const ai_prov_t *p = &g_ai.p[i];
        if (!p->key[0]) continue;
        if (!strcmp(p->preset, "qwen") || strstr(p->base, "dashscope") || strstr(p->base, "maas.aliyuncs")) return p;
    }
    return NULL;
}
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
static void vready_dirty(void);
bool kvui_speech_save(const kp_speech_t *sp)
{
    char *j = kp_speech_to_json(sp); if (!j) return false;
    bool ok = kui_save_file("speech.json", j); free(j);
    int a = kp_speech_index(KP_ASR, sp->asr), t = kp_speech_index(KP_TTS, sp->tts);
    if (a >= 0 && t >= 0 && (a != g_ext.asr_prov || t != g_ext.tts_prov)) {   /* 设备设置页选了别的服务商 → 写唯一真相并推给 App */
        g_ext.asr_prov = a; g_ext.tts_prov = t; kapi_ext_save(&g_ext, kui_kv());
        extern void kapi_sync(const char *src); kapi_sync("device");
    }
    vready_dirty(); kapi_voice_recheck();
    return ok;
}
bool kvui_build_cfg(kv_config_t *c)
{
    memset(c, 0, sizeof *c);
    c->set = g_kvset;
    const ai_prov_t *dp = ds_prov();
    if (dp) snprintf(c->ds_key, sizeof c->ds_key, "%s", dp->key);
    const ai_prov_t *p = ai_cfg_default(&g_ai);
    if (p) { snprintf(c->chat_base, sizeof c->chat_base, "%s", p->base); snprintf(c->chat_key, sizeof c->chat_key, "%s", p->key); snprintf(c->chat_model, sizeof c->chat_model, "%s", p->model); snprintf(c->chat_preset, sizeof c->chat_preset, "%s", p->preset); }
    /* r4.2：识别 / 合成供应商（/data/speech.json + NVS Key）；dashscope 保持原 WebSocket 流式实现与原设置项 */
    kp_speech_t *sp = (kp_speech_t *)malloc(sizeof *sp);
    if (sp) {
        kvui_speech_load(sp);
        int ai = kp_speech_index(KP_ASR, sp->asr), ti = kp_speech_index(KP_TTS, sp->tts);
        c->asr_api = ai == KP_DEEPSEEK ? KV_SP_DEEPSEEK : ai == 1 ? KV_SP_OPENAI : ai == 2 ? KV_SP_VOLC : KV_SP_DASHSCOPE;
        c->tts_api = ti == KP_DEEPSEEK ? KV_SP_DEEPSEEK : ti == 1 ? KV_SP_OPENAI : ti == 2 ? KV_SP_VOLC : KV_SP_DASHSCOPE;
        char kf[16];
        if (ai > 0) { const kp_speech_cfg_t *x = &sp->a[ai]; kp_speech_ready(sp, &g_ai, KP_ASR, sp->asr, c->asr_key, sizeof c->asr_key, kf, sizeof kf);
            snprintf(c->asr_base, sizeof c->asr_base, "%s", x->base); snprintf(c->asr_model, sizeof c->asr_model, "%s", x->model); snprintf(c->asr_app, sizeof c->asr_app, "%s", x->app_id); }
        if (ti > 0) { const kp_speech_cfg_t *x = &sp->t[ti]; kp_speech_ready(sp, &g_ai, KP_TTS, sp->tts, c->tts_key, sizeof c->tts_key, kf, sizeof kf);
            snprintf(c->tts_base, sizeof c->tts_base, "%s", x->base); snprintf(c->tts_model, sizeof c->tts_model, "%s", x->model);
            snprintf(c->tts_voice, sizeof c->tts_voice, "%s", x->voice); snprintf(c->tts_app, sizeof c->tts_app, "%s", x->app_id); }
        /* dashscope 自己的 Key（App 或「识别服务」里单独填的）优先于沿用通义千问的 Key */
        if (c->asr_api == KV_SP_DASHSCOPE || c->tts_api == KV_SP_DASHSCOPE || c->set.mode != KV_MODE_PIPE) {
            char k[200] = ""; kp_key_get(KP_ASR, "dashscope", k, sizeof k); if (!k[0]) kp_key_get(KP_TTS, "dashscope", k, sizeof k);
            if (k[0]) snprintf(c->ds_key, sizeof c->ds_key, "%s", k);
            memset(k, 0, sizeof k);
        }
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
    kv_config_t c; kvui_build_cfg(&c);
    kv_err_t e = kv_start(&c, ptt);
    cfg_wipe(&c);
    return e;
}

/* ---------------- UI 线程同步调用（工具执行、组装消息都要读写 UI 状态） ---------------- */
typedef struct { int kind; char *a, *b; char out[512]; char *ret; volatile bool done; bool ok; } sync_t;   /* 自带输入副本与输出缓冲：超时后 UI 迟到执行也不碰调用方内存 */
extern char *ai_voice_build_msgs(const char *user_text);   /* page_ai.c */
extern void ai_voice_event(const kv_event_t *e);           /* page_ai.c */
extern bool ai_voice_tool(const char *name, const char *args, char *res, size_t cap);   /* 本文件下方 */
static void sync_ui(void *p)
{
    sync_t *s = (sync_t *)p;
    if (s->kind == 0) s->ok = ai_voice_tool(s->a, s->b, s->out, sizeof s->out);
    else s->ret = ai_voice_build_msgs(s->a);
    s->done = true;
}
static bool sync_wait(sync_t *s)
{
    hal_ui_post(sync_ui, s);
    for (int i = 0; i < 300 && !s->done; i++) kv_os()->sleep_ms(10);   /* 最多 3 秒 */
    return s->done;
}
static bool h_tool(const char *name, const char *args, char *res, size_t cap, void *ud)
{
    (void)ud;
    sync_t *s = (sync_t *)calloc(1, sizeof *s); if (!s) return false;
    s->kind = 0; s->a = strdup(name); s->b = strdup(args ? args : "{}");
    bool ok = sync_wait(s) && s->ok;
    if (s->done) { snprintf(res, cap, "%s", s->out); free(s->a); free(s->b); free(s); }   /* 超时：结构体留给迟到的 UI 回调（只泄漏一次，不悬空） */
    return ok;
}
static char *h_msgs(const char *user, void *ud)
{
    (void)ud;
    sync_t *s = (sync_t *)calloc(1, sizeof *s); if (!s) return NULL;
    s->kind = 1; s->a = strdup(user ? user : "");
    char *r = sync_wait(s) ? s->ret : NULL;
    if (s->done) { free(s->a); free(s); }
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
    hal_ui_post(ev_ui, c);
}
void kvui_init(void)
{
    kvui_settings_load();
    kv_host_t h = {.on_event = h_event, .tool_exec = h_tool, .build_msgs = h_msgs, .ud = NULL, .tools_json = h_tools};
    s_kv_ok = kv_init(&h);
    if (s_kv_ok && g_kvset.wake) kv_wake_enable(true);
}
bool kvui_available(void) { return s_kv_ok; }
static void wake_go(void *p) { (void)p; if (!kv_busy()) kvui_start(false); }
static void wake_hit(void)
{
    if (kv_busy()) return;
    if (kui_screen_is_off()) kui_screen_off(false);
    kui_user_activity();
    const char *top = nav_top_id();
    if (!top || strcmp(top, "ai")) nav_go(&PAGE_AI, NULL, VIA_FADE);
    lv_async_call(wake_go, NULL);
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
static char s_msgtxt[96];
static void vc_draw(void);
static void mode_cb(int i) { g_kvset.mode = i ? KV_MODE_REALTIME : KV_MODE_PIPE; kvui_settings_save(); s_msgtxt[0] = 0; vc_draw(); }
static void voice_pick(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (g_kvset.mode == KV_MODE_REALTIME) snprintf(g_kvset.rt_voice, sizeof g_kvset.rt_voice, "%s", KV_RT_VOICES[i].id);
    else snprintf(g_kvset.tts_voice, sizeof g_kvset.tts_voice, "%s", KV_TTS_VOICES[i].id);
    kvui_settings_save(); vc_draw();
}
static void rtm_pick(lv_event_t *e) { int i = (int)(intptr_t)lv_event_get_user_data(e); snprintf(g_kvset.rt_model, sizeof g_kvset.rt_model, "%s", KV_RT_MODELS[i].id); kvui_settings_save(); vc_draw(); }
static void wake_sw(lv_event_t *e)
{
    (void)e;
    if (!kv_wake_available()) { kui_toast(S(KS_WAKE_NA)); vc_draw(); return; }
    g_kvset.wake = !g_kvset.wake; kvui_settings_save(); kv_wake_enable(g_kvset.wake); vc_draw();
}
static void cont_sw(lv_event_t *e) { (void)e; g_kvset.continuous = !g_kvset.continuous; kvui_settings_save(); vc_draw(); }
static void key_row(lv_event_t *e) { (void)e; nav_go(&PAGE_MODELS, NULL, VIA_SUB); }
/* 三段式的对话模型 = AI 服务里的默认模型：DeepSeek 与 Qwen 在「默认模型」页切换（不擅自自动切换） */
static void chat_row(lv_event_t *e) { (void)e; nav_go(&PAGE_DEFMODEL, NULL, VIA_SUB); }
extern const char *kvui_speech_label(int kind, bool *ready);   /* page_speech.c */
static void asr_row(lv_event_t *e) { (void)e; nav_go(&PAGE_SPPROV, (void *)(intptr_t)KP_ASR, VIA_SUB); }
static void tts_row(lv_event_t *e) { (void)e; nav_go(&PAGE_SPPROV, (void *)(intptr_t)KP_TTS, VIA_SUB); }
static void test_cb(lv_event_t *e)
{
    (void)e;
    kv_config_t c; kvui_build_cfg(&c);
    kv_err_t r = s_kv_ok ? kv_test(&c) : KV_E_AUDIO;
    cfg_wipe(&c);
    if (r == KV_E_NOCFG) snprintf(s_msgtxt, sizeof s_msgtxt, "%s", S(KS_NOCFG));
    else if (r) snprintf(s_msgtxt, sizeof s_msgtxt, "%s · %s", S(KS_ERROR), kv_err_reason(r));
    else snprintf(s_msgtxt, sizeof s_msgtxt, "%s", S(KS_TESTING));
    if (s_msg) lv_label_set_text(s_msg, s_msgtxt);
}
static void (*s_api_test)(bool ok, const char *why);
static void (*s_api_test2)(int err, const char *why);
bool kvui_test_start(void (*done)(bool ok, const char *why))
{
    kv_config_t c; kvui_build_cfg(&c);
    kv_err_t r = s_kv_ok ? kv_test(&c) : KV_E_AUDIO;
    cfg_wipe(&c);
    if (r) return false;
    s_api_test = done; s_api_test2 = NULL; return true;
}
/* r4.1：App 远程自检用 —— 回调带错误码（区分录音不可用 / 网络 / 合成失败），同步失败时 sync_err 给出原因 */
bool kvui_test_start2(void (*done)(int err, const char *why), int *sync_err)
{
    kv_config_t c; kvui_build_cfg(&c);
    kv_err_t r = s_kv_ok ? kv_test(&c) : KV_E_AUDIO;
    cfg_wipe(&c);
    if (sync_err) *sync_err = r;
    if (r) return false;
    s_api_test = NULL; s_api_test2 = done; return true;
}
bool kvui_busy_state(int *st) { *st = s_kv_ok ? (int)kv_state() : 0; return true; }
void kvui_apply(void) { kvui_settings_load(); vready_dirty(); if (s_kv_ok && kv_wake_available()) kv_wake_enable(g_kvset.wake); }
void kvui_cfg_changed(void) { vready_dirty(); }   /* AI 服务商（Key / 模型）变了：kapi_dev changed("ai") 调用 */
static void test_result(const kv_event_t *e)
{
    if (s_api_test) { s_api_test(e->err == KV_OK, e->err ? kv_err_reason(e->err) : NULL); s_api_test = NULL; }
    if (s_api_test2) { void (*f)(int, const char *) = s_api_test2; s_api_test2 = NULL; f((int)e->err, e->err ? kv_err_reason(e->err) : NULL); }
    if (e->err == KV_E_NOCFG) snprintf(s_msgtxt, sizeof s_msgtxt, "%s", S(KS_NOCFG));
    else if (e->err) snprintf(s_msgtxt, sizeof s_msgtxt, "%s · %s", S(KS_ERROR), kv_err_reason(e->err));
    else snprintf(s_msgtxt, sizeof s_msgtxt, "%s", S(KS_TEST_OK));
    if (s_msg) lv_label_set_text(s_msg, s_msgtxt);
}
static lv_obj_t *sw_row(lv_obj_t *parent, const char *t, bool on, lv_event_cb_t cb)
{
    lv_obj_t *r = kui_obj(parent);
    lv_obj_set_size(r, lv_pct(100), 40);
    lv_obj_set_style_radius(r, 12, 0); lv_obj_set_style_bg_color(r, T.sc_high, 0); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(r, 12, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = kui_label(r, t, F_BODY_M, T.on_surface); lv_obj_set_flex_grow(l, 1);
    kui_switch(r, on, cb, NULL);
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
static lv_obj_t *chips(lv_obj_t *b)
{
    lv_obj_t *w = kui_obj(b);
    lv_obj_set_size(w, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(w, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_style_pad_column(w, 6, 0); lv_obj_set_style_pad_row(w, 6, 0);
    return w;
}
static void vc_draw(void)
{
    if (!s_body) return;
    lv_obj_clean(s_body);
    static const char *L[2];
    L[0] = S(KS_MODE_PIPE); L[1] = S(KS_MODE_RT);
    sec(s_body, S(KS_MODE));
    kui_seg(s_body, L, NULL, 2, g_kvset.mode == KV_MODE_REALTIME, 34, mode_cb);
    bool ds = kvui_ds_ready();
    char v[96];
    if (g_kvset.mode == KV_MODE_PIPE) {
        /* r4.2：识别 / 合成各自选供应商（PAGE_SPPROV）；百炼 Key 行只在用到 dashscope 时显示 */
        bool ar, tr_; const char *an = kvui_speech_label(KP_ASR, &ar), *tn = kvui_speech_label(KP_TTS, &tr_);
        kp_speech_t *sp = (kp_speech_t *)malloc(sizeof *sp); bool uses_ds = true, tts_ds = true;
        if (sp) { kvui_speech_load(sp); tts_ds = !strcmp(sp->tts, "dashscope"); uses_ds = !strcmp(sp->asr, "dashscope") || tts_ds; free(sp); }
        if (uses_ds) info_row(s_body, S(KS_KEY), ds ? S(KS_KEY_SET) : S(KS_NOCFG), !ds, key_row);
        snprintf(v, sizeof v, "%s%s", an, ar ? "" : " · 未配置");
        info_row(s_body, S(KS_STT), v, !ar, asr_row);
        const ai_prov_t *p = ai_cfg_default(&g_ai);
        if (p) snprintf(v, sizeof v, "%s · %s", p->name, p->model); else snprintf(v, sizeof v, "%s", S(KS_NOCFG));
        info_row(s_body, S(KS_CHAT), v, !p, chat_row);
        snprintf(v, sizeof v, "%s%s", tn, tr_ ? "" : " · 未配置");
        info_row(s_body, S(KS_TTS), v, !tr_, tts_row);
        if (tts_ds) {
            sec(s_body, S(KS_VOICE));
            lv_obj_t *w = chips(s_body);
            for (int i = 0; i < KV_TTS_VOICE_N; i++) kui_chip(w, KV_TTS_VOICES[i].name, !strcmp(g_kvset.tts_voice, KV_TTS_VOICES[i].id), voice_pick, (void *)(intptr_t)i);
        }
    } else {
        info_row(s_body, S(KS_KEY), ds ? S(KS_KEY_SET) : S(KS_NOCFG), !ds, key_row);
        sec(s_body, S(KS_RT_MODEL));
        lv_obj_t *w = chips(s_body);
        for (int i = 0; i < KV_RT_MODEL_N; i++) kui_chip(w, KV_RT_MODELS[i].name, !strcmp(g_kvset.rt_model, KV_RT_MODELS[i].id), rtm_pick, (void *)(intptr_t)i);
        sec(s_body, S(KS_RT_VOICE));
        w = chips(s_body);
        for (int i = 0; i < KV_RT_VOICE_N; i++) kui_chip(w, KV_RT_VOICES[i].name, !strcmp(g_kvset.rt_voice, KV_RT_VOICES[i].id), voice_pick, (void *)(intptr_t)i);
    }
    snprintf(v, sizeof v, "%s「%s」", S(KS_WAKE), kv_wake_word());
    sw_row(s_body, v, g_kvset.wake && kv_wake_available(), wake_sw);
    lv_obj_t *h = kui_label(s_body, kv_wake_available() ? S(KS_WAKE_HINT) : S(KS_WAKE_NA), F_BODY_S, T.on_surface_var);
    lv_obj_set_width(h, lv_pct(100)); lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_hor(h, 4, 0);
    sw_row(s_body, S(KS_CONTINUOUS), g_kvset.continuous, cont_sw);
    lv_obj_t *tr = kui_obj(s_body);
    lv_obj_set_size(tr, lv_pct(100), 40);
    lv_obj_set_flex_flow(tr, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(tr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(tr, 8, 0);
    kui_btn(tr, "api", S(KS_TEST), BTN_TONAL, test_cb, NULL);
    s_msg = kui_label(tr, s_msgtxt, F_BODY_S, T.on_surface_var);
    lv_obj_set_flex_grow(s_msg, 1); lv_label_set_long_mode(s_msg, LV_LABEL_LONG_DOT);
}
static void vc_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, S(KS_TITLE), NULL);
    s_body = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(s_body, 12, 0);
    lv_obj_set_style_pad_row(s_body, 6, 0);
    lv_obj_set_style_pad_bottom(s_body, 14, 0);
    vc_draw();
}
static void vc_destroy(void) { s_body = s_msg = NULL; }
const kui_page_def_t PAGE_VOICECHAT = {"voicechat", vc_create, vc_destroy, false};
