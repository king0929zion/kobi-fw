/* r4.2 语音供应商设置（设备端）：语音对话三段式的「识别服务」「合成服务」各自选择
 *   dashscope（通义 Paraformer / CosyVoice，WebSocket 流式，原实现；Key 缺省沿用通义千问的 Key）
 *   openai（OpenAI 兼容 Whisper / TTS，HTTP；适用于 OpenAI、硅基流动等）
 *   volc（火山引擎 · 豆包语音，HTTP 整句；App ID + Access Token）
 * 配置存 /data/speech.json（不含 Key），Key 只存 NVS（kprov：pk_a_<id> / pk_t_<id>），界面只显示掩码。
 * 与 App 协议 /api/v1/providers 读写同一份数据。 */
#include "kui.h"
#include "kprov.h"
#include "kobi_voice.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

extern void kvui_speech_load(kp_speech_t *sp);
extern bool kvui_speech_save(const kp_speech_t *sp);

typedef struct {
    int kind;                 /* KP_ASR / KP_TTS */
    int sel;                  /* 预设下标 0 dashscope 1 openai 2 volc */
    kp_speech_t sp;
    char key[200];            /* 本次新填的 Key（空 = 不改） */
    bool key_clear;
    lv_obj_t *body, *msg;
} sp_form_t;
static sp_form_t *S;

static const kp_speech_preset_t *pre(int kind, int i) { return kind == KP_ASR ? &KP_ASR_PRESETS[i] : &KP_TTS_PRESETS[i]; }
static kp_speech_cfg_t *cur(void) { return S->kind == KP_ASR ? &S->sp.a[S->sel] : &S->sp.t[S->sel]; }
static void sp_draw(void);

static void chip_cb(lv_event_t *e)
{
    S->sel = (int)(intptr_t)lv_event_get_user_data(e);
    memset(S->key, 0, sizeof S->key); S->key_clear = false;
    sp_draw();
}
enum { SF_BASE, SF_MODEL, SF_VOICE, SF_APP, SF_KEY };
static int s_fld;
static void fld_done(const char *t, void *ud)
{
    (void)ud;
    if (!t || !S) return;
    char v[200]; snprintf(v, sizeof v, "%s", t);
    char *a = v; while (*a == ' ') a++;
    size_t n = strlen(a); while (n && a[n - 1] == ' ') a[--n] = 0;
    kp_speech_cfg_t *c = cur();
    switch (s_fld) {
    case SF_BASE: snprintf(c->base, sizeof c->base, "%s", a); break;
    case SF_MODEL: snprintf(c->model, sizeof c->model, "%s", a); break;
    case SF_VOICE: if (S->sel == KP_DEEPSEEK && strcmp(a,"tide") && strcmp(a,"stella")) { kui_toast("请填 stella 或 tide"); return; } snprintf(c->voice, sizeof c->voice, "%s", a); break;
    case SF_APP: snprintf(c->app_id, sizeof c->app_id, "%s", a); break;
    default: if (*a) { snprintf(S->key, sizeof S->key, "%s", a); S->key_clear = false; } break;
    }
    memset(v, 0, sizeof v);
    sp_draw();
}
static void fld_cb(lv_event_t *e)
{
    s_fld = (int)(intptr_t)lv_event_get_user_data(e);
    kp_speech_cfg_t *c = cur();
    static const char *const T_[] = {"接口地址", "模型 / 资源", "音色", "App ID", "Key / Access Token"};
    const char *init = s_fld == SF_BASE ? c->base : s_fld == SF_MODEL ? c->model : s_fld == SF_VOICE ? c->voice : s_fld == SF_APP ? c->app_id : "";
    kui_keyboard_open_ex(T_[s_fld], init, s_fld == SF_KEY ? KB_KEY : s_fld == SF_BASE ? KB_URL : KB_TEXT, s_fld == SF_KEY ? 190 : 150, fld_done, NULL);
}
static void field(const char *label, const char *val, const char *ph, int id)
{
    bool empty = !val || !val[0];
    kui_field(S->body, label, empty ? (ph ? ph : "未填写") : val, empty, NULL, fld_cb, (void *)(intptr_t)id, NULL);
}
static void save_cb(lv_event_t *e)
{
    (void)e;
    const kp_speech_preset_t *p = pre(S->kind, S->sel);
    if (S->kind == KP_ASR) { snprintf(S->sp.asr, sizeof S->sp.asr, "%s", p->id); S->sp.a_saved[S->sel] = true; }
    else { snprintf(S->sp.tts, sizeof S->sp.tts, "%s", p->id); S->sp.t_saved[S->sel] = true; }
    bool ok = true;
    if (S->key[0]) ok = kp_key_set(S->kind, p->id, S->key);
    memset(S->key, 0, sizeof S->key);
    ok = kvui_speech_save(&S->sp) && ok;
    kui_toast(ok ? "已保存" : "保存失败：存储不可用");
    if (ok) nav_back();
}
static void clear_key(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    kp_key_set(S->kind, pre(S->kind, S->sel)->id, NULL);
    memset(S->key, 0, sizeof S->key);
    kui_toast("已清除 Key");
    sp_draw();
}
static void sp_draw(void)
{
    if (!S || !S->body) return;
    int sy = lv_obj_get_scroll_y(S->body);
    lv_obj_clean(S->body);
    lv_obj_t *hs = kui_obj(S->body);
    lv_obj_set_size(hs, lv_pct(100), 36);
    lv_obj_add_flag(hs, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(hs, LV_DIR_HOR); lv_obj_set_scrollbar_mode(hs, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(hs, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(hs, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hs, 6, 0);
    for (int i = 0; i < KP_SPEECH_COUNT; i++) kui_chip(hs, pre(S->kind, i)->name, i == S->sel, chip_cb, (void *)(intptr_t)i);
    const kp_speech_preset_t *p = pre(S->kind, S->sel);
    kp_speech_cfg_t *c = cur();
    if (S->sel == 1) field("接口地址", c->base, "https://…/v1", SF_BASE);
    if (S->sel != 0 && S->sel != KP_DEEPSEEK) field(S->sel == 2 && S->kind == KP_TTS ? "集群" : S->sel == 2 ? "资源 ID" : "模型", c->model, NULL, SF_MODEL);
    if (S->kind == KP_TTS && S->sel != 0) field("音色", c->voice, S->sel == KP_DEEPSEEK ? "stella / tide" : S->sel == 1 ? "alloy" : "zh_female_…", SF_VOICE);
    if (p->need_app_id) field("App ID", c->app_id, NULL, SF_APP);
    char shown[64] = "";
    if (S->key[0]) kp_mask(S->key, shown, sizeof shown);
    else { char k[200]; if (kp_key_get(S->kind, p->id, k, sizeof k) && k[0]) kp_mask(k, shown, sizeof shown); memset(k, 0, sizeof k); }
    const char *ph = S->sel == 0 ? "未填写（沿用通义千问的 Key）" : "未填写";
    kui_field(S->body, S->sel == 2 ? "Access Token" : "API Key", shown[0] ? shown : ph, !shown[0], shown[0] ? "清除" : NULL, fld_cb, (void *)(intptr_t)SF_KEY, shown[0] ? clear_key : NULL);
    const char *hint = S->sel == KP_DEEPSEEK ? "默认沿用官方 DeepSeek 对话 Key。音色 stella 女声、tide 男声。" : S->sel == 0 ? "通义（百炼）WebSocket 流式：边说边识别、边生成边合成，延迟最低。"
                     : S->sel == 1 ? (S->kind == KP_ASR ? "整句上传（说完再识别），适用于 OpenAI、硅基流动等兼容接口。" : "按句合成，24 kHz PCM 边收边播。")
                     : (S->kind == KP_ASR ? "火山引擎大模型录音文件极速版，整句识别，比流式慢 0.5–1.5 秒。" : "火山引擎语音合成 HTTP 接口，按句合成。");
    lv_obj_t *hl = kui_label(S->body, hint, F_BODY_S, T.on_surface_var);
    lv_obj_set_width(hl, lv_pct(100)); lv_label_set_long_mode(hl, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_hor(hl, 4, 0);
    lv_obj_update_layout(S->body);
    lv_obj_scroll_to_y(S->body, sy, LV_ANIM_OFF);
}
static void sp_create(lv_obj_t *root, void *param)
{
    if (!S) S = (sp_form_t *)calloc(1, sizeof *S);
    if (!S) return;
    memset(S, 0, sizeof *S);
    S->kind = (int)(intptr_t)param == KP_TTS ? KP_TTS : KP_ASR;
    kvui_speech_load(&S->sp);
    int i = kp_speech_index(S->kind, S->kind == KP_ASR ? S->sp.asr : S->sp.tts);
    S->sel = i < 0 ? 0 : i;
    lv_obj_t *right;
    kui_bar(root, S->kind == KP_ASR ? "识别服务" : "合成服务", &right);
    kui_ibtn(right, "check", 20, IB_FILLED, save_cb, NULL);
    S->body = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(S->body, 12, 0); lv_obj_set_style_pad_row(S->body, 6, 0); lv_obj_set_style_pad_bottom(S->body, 14, 0);
    sp_draw();
}
static void sp_destroy(void) { if (S) { memset(S->key, 0, sizeof S->key); S->body = NULL; } }
const kui_page_def_t PAGE_SPPROV = {"spprov", sp_create, sp_destroy, false};

/* 语音对话设置页上显示用：当前识别 / 合成供应商名称与是否就绪 */
const char *kvui_speech_label(int kind, bool *ready)
{
    static char buf[2][48];
    kp_speech_t *sp = (kp_speech_t *)malloc(sizeof *sp);
    if (!sp) { *ready = false; return ""; }
    kvui_speech_load(sp);
    const char *id = kind == KP_ASR ? sp->asr : sp->tts;
    const kp_speech_preset_t *p = kp_speech_preset(kind, id);
    char key[200], kf[16];
    kui_ai_load();
    *ready = kp_speech_ready(sp, &g_ai, kind, id, key, sizeof key, kf, sizeof kf);
    memset(key, 0, sizeof key);
    snprintf(buf[kind == KP_TTS], sizeof buf[0], "%s", p ? p->name : id);
    free(sp);
    return buf[kind == KP_TTS];
}
