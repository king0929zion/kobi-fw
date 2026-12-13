#include "kobi_core.h"
#include "kobi_deco_catalog.h"
#include <string.h>
#include <stdio.h>
#include <math.h>

static void cpy(char *d, size_t cap, const char *s) { if (!cap) return; snprintf(d, cap, "%s", s ? s : ""); }
/* 经纬度以 1e-5 度整数存 NVS；四舍五入，避免读写往返时截断丢 1e-5（r4.0 修正） */
static int32_t E5(float v) { return (int32_t)lroundf(v * 1e5f); }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void kobi_settings_defaults(kobi_settings_t *s)
{
    memset(s, 0, sizeof(*s));
    s->theme = 0; s->brightness = 100;   /* 与原型 Sys.bright 默认值一致 */ s->volume = 60;
    s->wifi_on = true; s->bt_on = false; s->dnd = false;
    cpy(s->kobi_name, sizeof s->kobi_name, "Kobi");
    s->shape = 0; s->personality = 1; s->voice = 0;
    cpy(s->ai_base, sizeof s->ai_base, "https://api.openai.com/v1");
    cpy(s->ai_model, sizeof s->ai_model, "gpt-4o-mini");
    cpy(s->stt_model, sizeof s->stt_model, "whisper-1");
    cpy(s->tts_model, sizeof s->tts_model, "tts-1");
    cpy(s->tts_voice, sizeof s->tts_voice, "nova");
    s->ltm_on = true;
    cpy(s->city, sizeof s->city, "上海");
    s->city_lat = 31.2222f; s->city_lon = 121.4581f;
    s->idle_off_s = 120;
    s->ui_lang = 0; s->dnd_alarm = true; s->keep_on_timer = false; s->ctx_budget = 6000; s->max_tokens = 0; s->tz = 480;
    s->ota_url[0] = 0; s->demo = false; s->deco = 0;
}

void kobi_settings_sanitize(kobi_settings_t *s)
{
    s->theme = s->theme ? 1 : 0;
    s->brightness = clampi(s->brightness, 8, 100);
    s->volume = clampi(s->volume, 0, 100);
    s->shape = clampi(s->shape, 0, 5);
    s->personality = clampi(s->personality, 0, 3);
    s->voice = clampi(s->voice, 0, 3);
    s->lang = clampi(s->lang, 0, 2);
    if (!s->kobi_name[0]) cpy(s->kobi_name, sizeof s->kobi_name, "Kobi");
    if (!(s->city_lat >= -90 && s->city_lat <= 90) || !(s->city_lon >= -180 && s->city_lon <= 180)) {
        cpy(s->city, sizeof s->city, "上海"); s->city_lat = 31.2222f; s->city_lon = 121.4581f;
    }
    if (s->idle_off_s != 0 && s->idle_off_s < 15) s->idle_off_s = 15;
    s->ui_lang = clampi(s->ui_lang, 0, 1);
    s->ctx_budget = s->ctx_budget ? clampi(s->ctx_budget, 1000, 32000) : 6000;
    s->max_tokens = clampi(s->max_tokens, 0, 8192);
    s->tz = clampi(s->tz, -720, 840);
    s->deco = clampi(s->deco, 0, KOBI_DECO_N);
    /* 去掉 Base URL 末尾的 / */
    size_t n = strlen(s->ai_base);
    while (n && s->ai_base[n - 1] == '/') s->ai_base[--n] = 0;
}

#define GS(k, f) do { char tmp[sizeof(s->f)]; if (kv->get_str(k, tmp, sizeof tmp)) cpy(s->f, sizeof s->f, tmp); } while (0)
/* 读入时越界（NVS 损坏、异常写入）回默认值；保存路径仍用 sanitize 夹到范围内 */
#define GR(k, f, lo, hi) do { int32_t v_ = kv->get_i32(k, s->f); if (v_ >= (lo) && v_ <= (hi)) s->f = v_; } while (0)
#define GB(k, f) do { int32_t v_ = kv->get_i32(k, s->f ? 1 : 0); if (v_ == 0 || v_ == 1) s->f = v_ != 0; } while (0)

void kobi_settings_load(kobi_settings_t *s, const kv_backend_t *kv)
{
    kobi_settings_defaults(s);
    if (!kv) return;
    GR("theme", theme, 0, 1); GR("bright", brightness, 8, 100); GR("vol", volume, 0, 100);
    GB("wifi", wifi_on); GB("bt", bt_on); GB("dnd", dnd);
    GS("kname", kobi_name); GR("shape", shape, 0, 5); GR("persona", personality, 0, 3); GR("voice", voice, 0, 3); GR("lang", lang, 0, 2);
    GS("ai_base", ai_base); GS("ai_key", ai_key); GS("ai_model", ai_model);
    GS("stt_model", stt_model); GS("tts_model", tts_model); GS("tts_voice", tts_voice);
    GB("ltm", ltm_on);
    GS("city", city);
    s->city_lat = kv->get_i32("city_lat", (int32_t)(s->city_lat * 1e5f)) / 1e5f;
    s->city_lon = kv->get_i32("city_lon", (int32_t)(s->city_lon * 1e5f)) / 1e5f;
    { int32_t v = kv->get_i32("idle_off", s->idle_off_s); if (v == 0 || (v >= 15 && v <= 86400)) s->idle_off_s = v; }
    GR("ui_lang", ui_lang, 0, 1); GB("dnd_alarm", dnd_alarm); GB("keep_on", keep_on_timer); GR("ctx_b", ctx_budget, 0, 32000); GR("max_tok", max_tokens, 0, 8192);
    GR("tz", tz, -720, 840); GS("ota_url", ota_url); GB("demo", demo); GR("deco", deco, 0, KOBI_DECO_N);
    kobi_settings_sanitize(s);
}

void kobi_settings_save(const kobi_settings_t *in, const kv_backend_t *kv)
{
    if (!kv) return;
    kobi_settings_t c = *in; kobi_settings_sanitize(&c);
    const kobi_settings_t *s = &c;
    kv->set_i32("theme", s->theme); kv->set_i32("bright", s->brightness); kv->set_i32("vol", s->volume);
    kv->set_i32("wifi", s->wifi_on); kv->set_i32("bt", s->bt_on); kv->set_i32("dnd", s->dnd);
    kv->set_str("kname", s->kobi_name); kv->set_i32("shape", s->shape); kv->set_i32("persona", s->personality); kv->set_i32("voice", s->voice); kv->set_i32("lang", s->lang);
    kv->set_str("ai_base", s->ai_base); kv->set_str("ai_model", s->ai_model);   /* r3：Key 不进 NVS */
    kv->set_str("stt_model", s->stt_model); kv->set_str("tts_model", s->tts_model); kv->set_str("tts_voice", s->tts_voice);
    kv->set_i32("ltm", s->ltm_on);
    kv->set_str("city", s->city);
    kv->set_i32("city_lat", E5(s->city_lat)); kv->set_i32("city_lon", E5(s->city_lon));
    kv->set_i32("idle_off", s->idle_off_s);
    kv->set_i32("ui_lang", s->ui_lang); kv->set_i32("dnd_alarm", s->dnd_alarm); kv->set_i32("keep_on", s->keep_on_timer);
    kv->set_i32("ctx_b", s->ctx_budget); kv->set_i32("max_tok", s->max_tokens); kv->set_i32("tz", s->tz); kv->set_str("ota_url", s->ota_url); kv->set_i32("demo", s->demo); kv->set_i32("deco", s->deco);
    if (kv->commit) kv->commit();
}

int kobi_settings_save_diff(const kobi_settings_t *o_in, const kobi_settings_t *in, const kv_backend_t *kv)
{
    if (!kv) return 0;
    kobi_settings_t o = *o_in, c = *in; kobi_settings_sanitize(&o); kobi_settings_sanitize(&c);
    int n = 0;
#define DI(k, f) if (o.f != c.f) { kv->set_i32(k, (int32_t)c.f); n++; }
#define DS(k, f) if (strcmp(o.f, c.f)) { kv->set_str(k, c.f); n++; }
    DI("theme", theme) DI("bright", brightness) DI("vol", volume) DI("wifi", wifi_on) DI("bt", bt_on) DI("dnd", dnd)
    DS("kname", kobi_name) DI("shape", shape) DI("persona", personality) DI("voice", voice) DI("lang", lang)
    DS("ai_base", ai_base) DS("ai_model", ai_model) DS("stt_model", stt_model) DS("tts_model", tts_model) DS("tts_voice", tts_voice)
    DI("ltm", ltm_on) DS("city", city)
    if (E5(o.city_lat) != E5(c.city_lat)) { kv->set_i32("city_lat", E5(c.city_lat)); n++; }
    if (E5(o.city_lon) != E5(c.city_lon)) { kv->set_i32("city_lon", E5(c.city_lon)); n++; }
    DI("idle_off", idle_off_s) DI("ui_lang", ui_lang) DI("dnd_alarm", dnd_alarm) DI("keep_on", keep_on_timer)
    DI("ctx_b", ctx_budget) DI("max_tok", max_tokens) DI("tz", tz) DS("ota_url", ota_url) DI("demo", demo) DI("deco", deco)
#undef DI
#undef DS
    if (n && kv->commit) kv->commit();
    return n;
}
bool kobi_settings_drop_legacy_key(const kv_backend_t *kv)
{
    char tmp[8];
    if (!kv || !kv->erase || !kv->get_str("ai_key", tmp, sizeof tmp)) return false;
    kv->erase("ai_key");
    if (kv->commit) kv->commit();
    return true;
}

bool kobi_settings_ai_ready(const kobi_settings_t *s)
{
    return s->ai_base[0] && s->ai_key[0] && s->ai_model[0] &&
           (strncmp(s->ai_base, "http://", 7) == 0 || strncmp(s->ai_base, "https://", 8) == 0);
}

void kobi_mask_key(const char *key, char *out, size_t cap)
{
    size_t n = key ? strlen(key) : 0;
    if (!n) { cpy(out, cap, "未配置"); return; }
    if (n <= 8) { cpy(out, cap, "••••"); return; }
    char pre[4] = {0}; memcpy(pre, key, 3);
    snprintf(out, cap, "%s…%s", pre, key + n - 4);
}
