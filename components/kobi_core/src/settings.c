#include "kobi_core.h"
#include <string.h>
#include <stdio.h>

static void cpy(char *d, size_t cap, const char *s) { if (!cap) return; snprintf(d, cap, "%s", s ? s : ""); }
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
    /* 去掉 Base URL 末尾的 / */
    size_t n = strlen(s->ai_base);
    while (n && s->ai_base[n - 1] == '/') s->ai_base[--n] = 0;
}

#define GS(k, f) do { char tmp[sizeof(s->f)]; if (kv->get_str(k, tmp, sizeof tmp)) cpy(s->f, sizeof s->f, tmp); } while (0)
#define GI(k, f) s->f = kv->get_i32(k, s->f)
#define GB(k, f) s->f = kv->get_i32(k, s->f ? 1 : 0) != 0

void kobi_settings_load(kobi_settings_t *s, const kv_backend_t *kv)
{
    kobi_settings_defaults(s);
    if (!kv) return;
    GI("theme", theme); GI("bright", brightness); GI("vol", volume);
    GB("wifi", wifi_on); GB("bt", bt_on); GB("dnd", dnd);
    GS("kname", kobi_name); GI("shape", shape); GI("persona", personality); GI("voice", voice); GI("lang", lang);
    GS("ai_base", ai_base); GS("ai_key", ai_key); GS("ai_model", ai_model);
    GS("stt_model", stt_model); GS("tts_model", tts_model); GS("tts_voice", tts_voice);
    GB("ltm", ltm_on);
    GS("city", city);
    s->city_lat = kv->get_i32("city_lat", (int32_t)(s->city_lat * 1e5f)) / 1e5f;
    s->city_lon = kv->get_i32("city_lon", (int32_t)(s->city_lon * 1e5f)) / 1e5f;
    GI("idle_off", idle_off_s);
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
    kv->set_str("ai_base", s->ai_base); kv->set_str("ai_key", s->ai_key); kv->set_str("ai_model", s->ai_model);
    kv->set_str("stt_model", s->stt_model); kv->set_str("tts_model", s->tts_model); kv->set_str("tts_voice", s->tts_voice);
    kv->set_i32("ltm", s->ltm_on);
    kv->set_str("city", s->city);
    kv->set_i32("city_lat", (int32_t)(s->city_lat * 1e5f)); kv->set_i32("city_lon", (int32_t)(s->city_lon * 1e5f));
    kv->set_i32("idle_off", s->idle_off_s);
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
