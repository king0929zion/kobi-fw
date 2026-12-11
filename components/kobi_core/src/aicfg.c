/* 多服务商 AI 配置（原型 pages-settings.js 的 PROVIDERS / STT_P / TTS_P / models 列表） */
#include "kobi_core.h"
#include "cJSON.h"
#include "kprov.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* r4.2：预设扩到 11 个（DESIGN-r4.2 §4.2）。前 4 个与 custom 的 id 不变（协议 v1/v1.1 与 ai.json 兼容）；custom 必须在最后 */
const ai_preset_t AI_PRESETS[] = {
    {"openai", "OpenAI", "https://api.openai.com/v1", "gpt-4o-mini"},
    {"deepseek", "DeepSeek", "https://api.deepseek.com/v1", "deepseek-chat"},
    {"qwen", "通义千问", "https://dashscope.aliyuncs.com/compatible-mode/v1", "qwen-plus"},
    {"moonshot", "Kimi", "https://api.moonshot.cn/v1", "moonshot-v1-8k"},
    {"zhipu", "智谱 GLM", "https://open.bigmodel.cn/api/paas/v4", "glm-4-flash"},
    {"doubao", "豆包", "https://ark.cn-beijing.volces.com/api/v3", ""},
    {"siliconflow", "硅基流动", "https://api.siliconflow.cn/v1", "Qwen/Qwen2.5-7B-Instruct"},
    {"openrouter", "OpenRouter", "https://openrouter.ai/api/v1", "deepseek/deepseek-chat"},
    {"anthropic", "Anthropic", "https://api.anthropic.com/v1", "claude-3-5-haiku-latest"},
    {"gemini", "Gemini", "https://generativelanguage.googleapis.com/v1beta", "gemini-2.0-flash"},
    {"custom", "自定义", "", ""},
};
const int AI_PRESET_N = sizeof AI_PRESETS / sizeof AI_PRESETS[0];
/* 设备上没有「浏览器内置」识别/合成，对应位置改为「同对话服务」：沿用默认服务商的地址和 Key */
const ai_preset_t STT_PRESETS[] = {
    {"same", "同对话服务", "", "whisper-1"},
    {"whisper", "OpenAI Whisper", "https://api.openai.com/v1", "whisper-1"},
    {"custom", "自定义", "", ""},
};
const int STT_PRESET_N = sizeof STT_PRESETS / sizeof STT_PRESETS[0];
const ai_preset_t TTS_PRESETS[] = {
    {"same", "同对话服务", "", "tts-1"},
    {"openai", "OpenAI TTS", "https://api.openai.com/v1", "gpt-4o-mini-tts"},
    {"custom", "自定义", "", ""},
};
const int TTS_PRESET_N = sizeof TTS_PRESETS / sizeof TTS_PRESETS[0];

static void cpy(char *d, size_t cap, const char *s) { if (cap) snprintf(d, cap, "%s", s ? s : ""); }
static void trim_slash(char *s) { size_t n = strlen(s); while (n && s[n - 1] == '/') s[--n] = 0; }

void ai_cfg_defaults(ai_cfg_t *c)
{
    memset(c, 0, sizeof *c);
    cpy(c->stt.preset, sizeof c->stt.preset, "same"); cpy(c->stt.model, sizeof c->stt.model, "whisper-1"); c->stt.stream = true;
    cpy(c->tts.preset, sizeof c->tts.preset, "same"); cpy(c->tts.model, sizeof c->tts.model, "tts-1"); c->tts.stream = true;
}

/* r4.2：Key 只存 NVS（kprov）。写 NVS 成功就不进 JSON；失败（NVS 满 / 坏）才留在 JSON 里，下次保存再搬，保证不丢 */
static bool key_to_nvs(int kind, const char *id, const char *key)
{
    char cur[200]; kp_key_get(kind, id, cur, sizeof cur);
    bool same = !strcmp(cur, key ? key : ""); memset(cur, 0, sizeof cur);
    return same || kp_key_set(kind, id, key);
}
static cJSON *voice_json(const ai_voice_cfg_t *v, int kind)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "preset", v->preset); cJSON_AddStringToObject(o, "base", v->base);
    if (!key_to_nvs(kind, "_txt", v->key)) cJSON_AddStringToObject(o, "key", v->key);
    cJSON_AddStringToObject(o, "model", v->model);
    cJSON_AddBoolToObject(o, "stream", v->stream);
    return o;
}
static void gs(const cJSON *o, const char *k, char *d, size_t cap)
{
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(o, k);
    if (cJSON_IsString(x)) cpy(d, cap, x->valuestring);
}
static void voice_parse(const cJSON *o, ai_voice_cfg_t *v)
{
    if (!cJSON_IsObject(o)) return;
    gs(o, "preset", v->preset, sizeof v->preset); gs(o, "base", v->base, sizeof v->base);
    gs(o, "key", v->key, sizeof v->key); gs(o, "model", v->model, sizeof v->model);
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(o, "stream"); if (cJSON_IsBool(s)) v->stream = cJSON_IsTrue(s);
}

char *ai_cfg_to_json(const ai_cfg_t *c)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "default", c->def_id);
    cJSON *a = cJSON_AddArrayToObject(o, "providers");
    for (int i = 0; i < c->n; i++) {
        const ai_prov_t *p = &c->p[i];
        cJSON *x = cJSON_CreateObject();
        cJSON_AddStringToObject(x, "id", p->id); cJSON_AddStringToObject(x, "preset", p->preset);
        cJSON_AddStringToObject(x, "name", p->name); cJSON_AddStringToObject(x, "base", p->base);
        if (!key_to_nvs(KP_LLM, p->id, p->key)) cJSON_AddStringToObject(x, "key", p->key);
        cJSON_AddStringToObject(x, "model", p->model);
        cJSON_AddBoolToObject(x, "tested", p->tested);
        if (p->tools) cJSON_AddNumberToObject(x, "tools", p->tools);
        if (p->tools_fb) cJSON_AddTrueToObject(x, "toolsFb");
        cJSON_AddItemToArray(a, x);
    }
    cJSON_AddItemToObject(o, "stt", voice_json(&c->stt, KP_ASR));
    cJSON_AddItemToObject(o, "tts", voice_json(&c->tts, KP_TTS));
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

bool ai_cfg_from_json(ai_cfg_t *c, const char *json)
{
    ai_cfg_defaults(c);
    cJSON *o = json ? cJSON_Parse(json) : NULL;
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return false; }
    gs(o, "default", c->def_id, sizeof c->def_id);
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(o, "providers"), *x;
    cJSON_ArrayForEach(x, a) {
        if (c->n >= PROV_MAX || !cJSON_IsObject(x)) continue;
        ai_prov_t *p = &c->p[c->n];
        memset(p, 0, sizeof *p);
        gs(x, "id", p->id, sizeof p->id); gs(x, "preset", p->preset, sizeof p->preset);
        gs(x, "name", p->name, sizeof p->name); gs(x, "base", p->base, sizeof p->base);
        gs(x, "key", p->key, sizeof p->key); gs(x, "model", p->model, sizeof p->model);
        const cJSON *t = cJSON_GetObjectItemCaseSensitive(x, "tested"); p->tested = cJSON_IsTrue(t);
        const cJSON *tm = cJSON_GetObjectItemCaseSensitive(x, "tools"); p->tools = cJSON_IsNumber(tm) && tm->valueint >= 0 && tm->valueint <= 2 ? (uint8_t)tm->valueint : 0;
        p->tools_fb = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(x, "toolsFb"));
        if (p->key[0]) c->had_plain_keys = true;
        if (!p->id[0]) continue;
        trim_slash(p->base);
        c->n++;
    }
    voice_parse(cJSON_GetObjectItemCaseSensitive(o, "stt"), &c->stt);
    voice_parse(cJSON_GetObjectItemCaseSensitive(o, "tts"), &c->tts);
    if (c->stt.key[0] || c->tts.key[0]) c->had_plain_keys = true;
    cJSON_Delete(o);
    kp_load_keys(c);   /* r4.2：Key 从 NVS 装回内存（JSON 里还有明文 = r4.1 旧档，had_plain_keys 置位，调用方随即重写） */
    return true;
}

const ai_prov_t *ai_cfg_find(const ai_cfg_t *c, const char *id)
{
    if (!id || !*id) return NULL;
    for (int i = 0; i < c->n; i++) if (!strcmp(c->p[i].id, id)) return &c->p[i];
    return NULL;
}

int ai_cfg_upsert(ai_cfg_t *c, ai_prov_t *p, uint32_t seed)
{
    trim_slash(p->base);
    if (p->id[0]) for (int i = 0; i < c->n; i++) if (!strcmp(c->p[i].id, p->id)) { c->p[i] = *p; return i; }
    if (c->n >= PROV_MAX) return -1;
    if (!p->id[0]) {
        uint32_t x = seed ? seed : 0x9e3779b9u;
        do { x = x * 1664525u + 1013904223u; snprintf(p->id, sizeof p->id, "p%07x", (unsigned)(x >> 4) & 0xfffffff); } while (ai_cfg_find(c, p->id));
    }
    c->p[c->n] = *p;
    if (!c->def_id[0] && ai_prov_ready(p)) cpy(c->def_id, sizeof c->def_id, p->id);
    return c->n++;
}

bool ai_prov_ready(const ai_prov_t *p)
{
    return p && p->base[0] && p->key[0] && p->model[0] &&
           (!strncmp(p->base, "http://", 7) || !strncmp(p->base, "https://", 8));
}

const ai_prov_t *ai_cfg_default(const ai_cfg_t *c)
{
    const ai_prov_t *d = ai_cfg_find(c, c->def_id);
    if (ai_prov_ready(d)) return d;
    for (int i = 0; i < c->n; i++) if (ai_prov_ready(&c->p[i])) return &c->p[i];
    return NULL;
}

bool ai_cfg_remove(ai_cfg_t *c, const char *id)
{
    for (int i = 0; i < c->n; i++) if (!strcmp(c->p[i].id, id)) {
        kp_key_set(KP_LLM, id, NULL);   /* r4.2：删服务商同时删 NVS 里的 Key */
        memmove(&c->p[i], &c->p[i + 1], sizeof(ai_prov_t) * (c->n - i - 1));
        c->n--;
        if (!strcmp(c->def_id, id)) {
            c->def_id[0] = 0;
            const ai_prov_t *d = ai_cfg_default(c);
            if (d) cpy(c->def_id, sizeof c->def_id, d->id);
        }
        return true;
    }
    return false;
}

bool ai_cfg_migrate(ai_cfg_t *c, const char *base, const char *key, const char *model)
{
    if (c->n || !key || !key[0]) return false;
    ai_prov_t p; memset(&p, 0, sizeof p);
    const ai_preset_t *ps = &AI_PRESETS[AI_PRESET_N - 1];
    for (int i = 0; i < AI_PRESET_N - 1; i++) if (base && !strncmp(base, AI_PRESETS[i].base, strlen(AI_PRESETS[i].base))) { ps = &AI_PRESETS[i]; break; }
    cpy(p.preset, sizeof p.preset, ps->id);
    cpy(p.name, sizeof p.name, ps->name);
    cpy(p.base, sizeof p.base, base); cpy(p.key, sizeof p.key, key); cpy(p.model, sizeof p.model, model);
    cpy(p.id, sizeof p.id, "legacy");
    ai_cfg_upsert(c, &p, 1);
    cpy(c->def_id, sizeof c->def_id, "legacy");
    return true;
}

bool ai_voice_resolve(const ai_cfg_t *c, const ai_voice_cfg_t *v, char *base, size_t bc, char *key, size_t kc, char *model, size_t mc)
{
    if (!strcmp(v->preset, "same")) {
        const ai_prov_t *d = ai_cfg_default(c);
        if (!d) return false;
        cpy(base, bc, d->base); cpy(key, kc, d->key);
        cpy(model, mc, v->model[0] ? v->model : "");
    } else {
        cpy(base, bc, v->base); cpy(key, kc, v->key); cpy(model, mc, v->model);
        /* 只填了地址没填 Key 时，同域名沿用默认服务商的 Key */
        const ai_prov_t *d = ai_cfg_default(c);
        if (!key[0] && d && !strcmp(d->base, base)) cpy(key, kc, d->key);
    }
    trim_slash(base);
    return base[0] && key[0] && model[0] && (!strncmp(base, "http://", 7) || !strncmp(base, "https://", 8));
}

void ai_cfg_apply_preset(ai_prov_t *p, const ai_preset_t *ps)
{
    bool name_is_preset = !p->name[0];
    for (int i = 0; i < AI_PRESET_N; i++) if (!strcmp(p->name, AI_PRESETS[i].name)) name_is_preset = true;
    cpy(p->preset, sizeof p->preset, ps->id);
    if (ps->base[0] || !strcmp(ps->id, "custom")) cpy(p->base, sizeof p->base, ps->base);
    if (ps->model[0] || !strcmp(ps->id, "custom")) cpy(p->model, sizeof p->model, ps->model);
    if (name_is_preset) cpy(p->name, sizeof p->name, ps->name);
    p->tested = false;
}

const char *ai_host_of(const char *url, char *out, size_t cap)
{
    const char *s = url ? url : "";
    const char *h = strstr(s, "://"); h = h ? h + 3 : s;
    size_t n = strcspn(h, "/");
    if (n >= cap) n = cap - 1;
    memcpy(out, h, n); out[n] = 0;
    return out;
}

int ai_parse_models(const char *json, char (*out)[64], int max)
{
    cJSON *o = json ? cJSON_Parse(json) : NULL;
    int n = 0;
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(o, "data"), *x;
    cJSON_ArrayForEach(x, d) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(x, "id");
        if (cJSON_IsString(id) && n < max) cpy(out[n++], 64, id->valuestring);
    }
    cJSON_Delete(o);
    return n;
}
