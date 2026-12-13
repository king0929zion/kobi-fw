/* DeepSeek recognition/synthesis editor. Same records as App /providers;
 * only dirty fields are committed, and inherited keys are never exposed. */
#include "kui.h"
#include "kapi.h"
#include "kprov.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern void kvui_speech_load(kp_speech_t *sp);
static struct {
    lv_obj_t *body;
    int kind;
    bool voice_dirty, key_clear;
    char voice[8], key[200];
} S;

static bool en(void) { return g_set.ui_lang == 1; }
static bool tts(void) { return S.kind == KP_TTS; }
static void draw(void);

void kvui_speech_summary(char *voice, size_t cap, bool *asr_ready, bool *tts_ready)
{
    *asr_ready = *tts_ready = false;
    if (cap) voice[0] = 0;
    kp_speech_t *sp = malloc(sizeof *sp);
    if (!sp) return;
    kvui_speech_load(sp);
    kui_ai_load();
    char k[200], from[16];
    *asr_ready = kp_speech_ready(sp, &g_ai, KP_ASR, "deepseek", k, sizeof k, from, sizeof from);
    *tts_ready = kp_speech_ready(sp, &g_ai, KP_TTS, "deepseek", k, sizeof k, from, sizeof from);
    const char *v = sp->t[KP_DEEPSEEK].voice;
    if (cap && (!strcmp(v, "stella") || !strcmp(v, "tide"))) snprintf(voice, cap, "%s", v);
    memset(k, 0, sizeof k); free(sp);
}

static void read_voice(void)
{
    char voice[8]; bool a, t;
    if (!S.voice_dirty && tts()) {
        kvui_speech_summary(voice, sizeof voice, &a, &t);
        snprintf(S.voice, sizeof S.voice, "%s", *voice ? voice : "stella");
    }
}
void kvui_speech_refresh(void)
{
    const char *id = nav_top_id();
    if (!S.body || kui_keyboard_is_open() || (strcmp(id, "spprov") && strcmp(id, "stt") && strcmp(id, "tts"))) return;
    read_voice();
    draw();
}
static void voice_pick(int i)
{
    if (!S.body) return;
    snprintf(S.voice, sizeof S.voice, "%s", i ? "tide" : "stella");
    S.voice_dirty = true;
}

static void key_done(const char *t, void *ud)
{
    (void)ud;
    if (!S.body || !t || !*t) return;
    if (strlen(t) >= sizeof S.key || strpbrk(t, " \t\r\n")) {
        kui_toast(en() ? "Key cannot contain spaces" : "Key 不能包含空白"); return;
    }
    snprintf(S.key, sizeof S.key, "%s", t);
    S.key_clear = false;
    draw();
}
static void key_open(lv_event_t *e)
{
    (void)e;
    /* Deliberately start blank: stored keys are write-only. */
    kui_keyboard_open_ex("API Key", "", KB_KEY, 199, key_done, NULL);
}
static void clear_confirm(bool yes, void *ud)
{
    (void)ud;
    if (!yes || !S.body) return;
    memset(S.key, 0, sizeof S.key);
    S.key_clear = true;
    draw();
}
static void clear_key(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    kui_confirm(en() ? "Clear this key?" : "清除单独的语音 Key？",
                en() ? "The official DeepSeek chat key can still be inherited." : "保存后仍可沿用官方 DeepSeek 对话 Key。",
                en() ? "Clear" : "清除", true, clear_confirm, NULL);
}
static void save_cb(lv_event_t *e)
{
    (void)e;
    const char *key = S.key_clear ? "" : S.key[0] ? S.key : NULL;
    bool ok = kapi_local_deepseek_speech(S.kind, S.voice_dirty ? S.voice : NULL, key);
    if (!ok) { kui_toast(en() ? "Could not save voice settings" : "无法保存语音配置，原档已保留"); return; }
    memset(S.key, 0, sizeof S.key);
    kui_toast(en() ? "Saved" : "已保存");
    nav_back();
}

static void draw(void)
{
    if (!S.body) return;
    int y = lv_obj_get_scroll_y(S.body);
    lv_obj_clean(S.body);
    kui_label(S.body, "DeepSeek", F_BODY_M, T.on_surface);
    if (tts()) {
        static const char *const names[] = {"Stella", "Tide"};
        kui_seg(S.body, names, NULL, 2, !strcmp(S.voice, "tide"), 38, voice_pick);
    }
    char stored[200] = "", mask[24] = "";
    bool had_key = kp_key_get(S.kind, "deepseek", stored, sizeof stored);
    if (S.key[0]) kp_mask(S.key, mask, sizeof mask);
    else if (had_key && !S.key_clear) kp_mask(stored, mask, sizeof mask);
    memset(stored, 0, sizeof stored);
    const char *value = mask[0] ? mask : S.key_clear ? (en() ? "Will clear on save" : "保存后清除") :
                        (en() ? "Use DeepSeek chat key" : "沿用 DeepSeek 对话 Key");
    bool clear = !S.key_clear && (S.key[0] || had_key);
    kui_field(S.body, "API Key", value, !mask[0], clear ? (en() ? "Clear" : "清除") : NULL,
              key_open, NULL, clear ? clear_key : NULL);
    lv_obj_update_layout(S.body);
    lv_obj_scroll_to_y(S.body, y, LV_ANIM_OFF);
}
static void create(lv_obj_t *root, int kind)
{
    memset(&S, 0, sizeof S);
    S.kind = kind;
    lv_obj_t *right;
    kui_bar(root, tts() ? (en() ? "Text to speech" : "语音合成") : (en() ? "Speech to text" : "语音识别"), &right);
    kui_ibtn(right, "check", 20, IB_FILLED, save_cb, NULL);
    S.body = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(S.body, 12, 0);
    lv_obj_set_style_pad_row(S.body, 8, 0);
    lv_obj_set_style_pad_bottom(S.body, 14, 0);
    read_voice();
    draw();
}
static void sp_create(lv_obj_t *root, void *param) { create(root, (int)(intptr_t)param == KP_TTS ? KP_TTS : KP_ASR); }
static void stt_create(lv_obj_t *root, void *param) { (void)param; create(root, KP_ASR); }
static void tts_create(lv_obj_t *root, void *param) { (void)param; create(root, KP_TTS); }
static void destroy(void) { memset(&S, 0, sizeof S); }
const kui_page_def_t PAGE_SPPROV = {"spprov", sp_create, destroy, false};
const kui_page_def_t PAGE_STT = {"stt", stt_create, destroy, false};
const kui_page_def_t PAGE_TTS = {"tts", tts_create, destroy, false};
