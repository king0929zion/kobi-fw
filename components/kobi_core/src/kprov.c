/* Kobi OS r4.2：供应商抽象层（纯逻辑） —— 预设、Key 存储、语音配置、迁移、错误/重试、语音 HTTP 适配器 */
#include "kprov.h"
#include "kapi.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

static void cpy(char *d, size_t cap, const char *s) { if (cap) snprintf(d, cap, "%s", s ? s : ""); }
static const char *gs(const cJSON *o, const char *k) { const cJSON *x = cJSON_GetObjectItemCaseSensitive(o, k); return cJSON_IsString(x) ? x->valuestring : NULL; }

/* ======================= 预设 ======================= */
int kp_llm_api(const char *preset, const char *base)
{
    if (preset && !strcmp(preset, "anthropic")) return KPA_ANTHROPIC;
    if (preset && !strcmp(preset, "gemini")) return KPA_GEMINI;
    if (preset && strcmp(preset, "custom")) return KPA_OPENAI;
    if (base && strstr(base, "anthropic.com")) return KPA_ANTHROPIC;
    if (base && strstr(base, "generativelanguage.googleapis.com")) return KPA_GEMINI;
    return KPA_OPENAI;
}
const char *kp_api_name(int a) { static const char *const N[] = {"openai", "anthropic", "gemini", "dashscope", "volc"}; return a >= 0 && a <= 4 ? N[a] : "openai"; }

const kp_speech_preset_t KP_ASR_PRESETS[] = {
    {"dashscope", "通义 Paraformer", KPA_DASHSCOPE, "", "paraformer-realtime-v2", "", false, true},
    {"openai", "OpenAI 兼容 Whisper", KPA_OPENAI, "https://api.openai.com/v1", "whisper-1", "", false, false},
    {"volc", "火山引擎 · 豆包语音识别", KPA_VOLC, "https://openspeech.bytedance.com", "volc.bigasr.auc_turbo", "", true, false},
    {"deepseek", "DeepSeek", KPA_DEEPSEEK, "https://api.deepseek.com/v1", "asr", "", false, false},
};
const kp_speech_preset_t KP_TTS_PRESETS[] = {
    {"dashscope", "通义 CosyVoice", KPA_DASHSCOPE, "", "cosyvoice-v3-flash", "longxiaochun_v3", false, true},
    {"openai", "OpenAI 兼容 TTS", KPA_OPENAI, "https://api.openai.com/v1", "gpt-4o-mini-tts", "alloy", false, false},
    {"volc", "火山引擎 · 豆包语音合成", KPA_VOLC, "https://openspeech.bytedance.com", "volcano_tts", "zh_female_wanwanxiaohe_moon_bigtts", true, false},
    {"deepseek", "DeepSeek", KPA_DEEPSEEK, "https://api.deepseek.com/v1", "tts", "stella", false, true},
};
const int KP_ASR_N = 3, KP_TTS_N = 3;
int kp_speech_index(int kind, const char *id)
{
    const kp_speech_preset_t *P = kind == KP_ASR ? KP_ASR_PRESETS : KP_TTS_PRESETS;
    if (id) for (int i = 0; i < KP_SPEECH_COUNT; i++) if (!strcmp(P[i].id, id)) return i;
    return -1;
}
const kp_speech_preset_t *kp_speech_preset(int kind, const char *id) { int i = kp_speech_index(kind, id); return i < 0 ? NULL : (kind == KP_ASR ? &KP_ASR_PRESETS[i] : &KP_TTS_PRESETS[i]); }

/* ======================= Key：只存 NVS ======================= */
static const kv_backend_t *KV;
void kp_keys_backend(const kv_backend_t *kv) { KV = kv; }
void kp_key_name(int kind, const char *id, char *o, size_t cap) { snprintf(o, cap, "pk_%c_%.9s", kind == KP_LLM ? 'l' : kind == KP_ASR ? 'a' : 't', id ? id : ""); }   /* NVS 键 ≤ 15 字节 */
bool kp_key_get(int kind, const char *id, char *out, size_t cap)
{
    if (cap) out[0] = 0;
    if (!KV || !KV->get_str || !id || !*id) return false;
    char k[16]; kp_key_name(kind, id, k, sizeof k);
    return KV->get_str(k, out, cap) && out[0];
}
bool kp_key_set(int kind, const char *id, const char *key)
{
    if (!KV || !KV->set_str || !id || !*id) return false;
    char k[16]; kp_key_name(kind, id, k, sizeof k);
    if (!key || !*key) { if (KV->erase) KV->erase(k); else KV->set_str(k, ""); }
    else KV->set_str(k, key);
    if (KV->commit) KV->commit();
    char rb[200] = "";
    bool present = KV->get_str && KV->get_str(k, rb, sizeof rb) && rb[0];
    bool ok = KV->get_str && ((!key || !*key) ? !present : present && !strcmp(rb, key));   /* 读回核对：写失败（NVS 满）不当成功 */
    memset(rb, 0, sizeof rb); return ok;
}
bool kp_key_has(int kind, const char *id) { char b[200]; bool r = kp_key_get(kind, id, b, sizeof b); memset(b, 0, sizeof b); return r; }
void kp_mask(const char *key, char *out, size_t cap)
{
    size_t n = key ? strlen(key) : 0;
    if (n < 10) { cpy(out, cap, n ? "…" : ""); return; }
    snprintf(out, cap, "%.3s…%s", key, key + n - 4);
}

/* ======================= 语音配置 ======================= */
void kp_speech_defaults(kp_speech_t *s)
{
    memset(s, 0, sizeof *s);
    cpy(s->asr, sizeof s->asr, "deepseek"); cpy(s->tts, sizeof s->tts, "deepseek");
    for (int i = 0; i < KP_SPEECH_COUNT; i++) {
        cpy(s->a[i].base, sizeof s->a[i].base, KP_ASR_PRESETS[i].base); cpy(s->a[i].model, sizeof s->a[i].model, KP_ASR_PRESETS[i].model);
        cpy(s->t[i].base, sizeof s->t[i].base, KP_TTS_PRESETS[i].base); cpy(s->t[i].model, sizeof s->t[i].model, KP_TTS_PRESETS[i].model);
        cpy(s->t[i].voice, sizeof s->t[i].voice, KP_TTS_PRESETS[i].voice);
    }
    s->a_saved[KP_DEEPSEEK] = s->t_saved[KP_DEEPSEEK] = true;
    s->a_saved[0] = s->t_saved[0] = true;   /* dashscope 默认存在（Key 可沿用通义） */
}
static cJSON *sc_json(const kp_speech_cfg_t *c)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "base", c->base); cJSON_AddStringToObject(o, "model", c->model);
    cJSON_AddStringToObject(o, "voice", c->voice); cJSON_AddStringToObject(o, "appId", c->app_id);
    return o;
}
static void sc_parse(const cJSON *o, kp_speech_cfg_t *c)
{
    const char *v;
    if ((v = gs(o, "base"))) cpy(c->base, sizeof c->base, v);
    if ((v = gs(o, "model"))) cpy(c->model, sizeof c->model, v);
    if ((v = gs(o, "voice"))) cpy(c->voice, sizeof c->voice, v);
    if ((v = gs(o, "appId"))) cpy(c->app_id, sizeof c->app_id, v);
}
char *kp_speech_to_json(const kp_speech_t *s)
{
    cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "v", 1);
    cJSON_AddStringToObject(o, "asr", s->asr); cJSON_AddStringToObject(o, "tts", s->tts);
    cJSON *a = cJSON_AddObjectToObject(o, "a"), *t = cJSON_AddObjectToObject(o, "t");
    for (int i = 0; i < KP_SPEECH_COUNT; i++) { if (s->a_saved[i]) cJSON_AddItemToObject(a, KP_ASR_PRESETS[i].id, sc_json(&s->a[i])); if (s->t_saved[i]) cJSON_AddItemToObject(t, KP_TTS_PRESETS[i].id, sc_json(&s->t[i])); }
    char *r = cJSON_PrintUnformatted(o); cJSON_Delete(o); return r;
}
bool kp_speech_from_json(kp_speech_t *s, const char *json)
{
    kp_speech_defaults(s);
    cJSON *o = json ? cJSON_Parse(json) : NULL;
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return false; }
    const char *v;
    if ((v = gs(o, "asr")) && kp_speech_index(KP_ASR, v) >= 0) cpy(s->asr, sizeof s->asr, v);
    if ((v = gs(o, "tts")) && kp_speech_index(KP_TTS, v) >= 0) cpy(s->tts, sizeof s->tts, v);
    for (int i = 0; i < KP_SPEECH_COUNT; i++) {
        const cJSON *x = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(o, "a"), KP_ASR_PRESETS[i].id); if (cJSON_IsObject(x)) { sc_parse(x, &s->a[i]); s->a_saved[i] = true; }
        x = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(o, "t"), KP_TTS_PRESETS[i].id); if (cJSON_IsObject(x)) { sc_parse(x, &s->t[i]); s->t_saved[i] = true; }
    }
    cJSON_Delete(o); return true;
}
static const ai_prov_t *qwen_prov(const ai_cfg_t *ai)
{
    if (ai) for (int i = 0; i < ai->n; i++) { const ai_prov_t *p = &ai->p[i]; if (!p->key[0]) continue;
        if (!strcmp(p->preset, "qwen") || strstr(p->base, "dashscope") || strstr(p->base, "maas.aliyuncs")) return p; }
    return NULL;
}
bool kp_speech_ready(const kp_speech_t *s, const ai_cfg_t *ai, int kind, const char *id, char *key, size_t kc, char *kf, size_t kfc)
{
    if (kc) key[0] = 0; if (kfc) kf[0] = 0;
    int i = kp_speech_index(kind, id); if (i < 0) return false;
    const kp_speech_cfg_t *c = kind == KP_ASR ? &s->a[i] : &s->t[i];
    bool saved = kind == KP_ASR ? s->a_saved[i] : s->t_saved[i];
    if (!saved) return false;
    char k[200] = ""; kp_key_get(kind, id, k, sizeof k);
    if (!k[0] && i == 0) { const ai_prov_t *q = qwen_prov(ai); if (q) { cpy(k, sizeof k, q->key); cpy(kf, kfc, "llm:qwen"); } }
    if (!k[0] && i == KP_DEEPSEEK && ai) {
        for (int j = 0; j < ai->n; j++) {
            const ai_prov_t *p = &ai->p[j];
            if (!strcmp(p->preset, "deepseek") && p->key[0] &&
                (!strcmp(p->base,"https://api.deepseek.com/v1") || !strcmp(p->base,"https://api.deepseek.com"))) {
                cpy(k, sizeof k, p->key); cpy(kf, kfc, "llm:deepseek"); break;
            }
        }
    }
    bool ok = k[0] && c->model[0];
    if (i == KP_DEEPSEEK && kind == KP_TTS) ok = ok && (!strcmp(c->voice,"stella") || !strcmp(c->voice,"tide"));
    if (i == 1) ok = ok && (!strncmp(c->base, "http://", 7) || !strncmp(c->base, "https://", 8));
    if (i == 2) ok = ok && c->app_id[0];
    if (kind == KP_TTS && i != 0) ok = ok && c->voice[0];
    cpy(key, kc, k); memset(k, 0, sizeof k);
    return ok;
}

/* ======================= r4.3.2 语音就绪 ======================= */
const char *kp_speech_id(int kind, int idx)
{
    (void)kind;
    return idx >= 0 && idx < KP_SPEECH_COUNT ? KP_ASR_PRESETS[idx].id : KP_ASR_PRESETS[0].id;   /* ASR / TTS 预设 id 顺序相同 */
}
bool kp_ds_key(const ai_cfg_t *ai, char *out, size_t cap)
{
    if (!cap) return false;
    out[0] = 0;
    kp_key_get(KP_ASR, "dashscope", out, cap);
    if (!out[0]) kp_key_get(KP_TTS, "dashscope", out, cap);
    if (!out[0]) { const ai_prov_t *q = qwen_prov(ai); if (q) cpy(out, cap, q->key); }
    return out[0] != 0;
}
const char *kp_voice_missing(const kp_voice_sel_t *v, const kp_speech_t *s, const ai_cfg_t *ai)
{
    int asr = v->asr >= 0 && v->asr < KP_SPEECH_COUNT ? v->asr : 0, tts = v->tts >= 0 && v->tts < KP_SPEECH_COUNT ? v->tts : 0;
    bool need_ds = v->mode != 0 || asr == 0 || tts == 0;
    char k[200];
    bool ds = kp_ds_key(ai, k, sizeof k); memset(k, 0, sizeof k);
    if (need_ds && !ds) return "DashScope Key";
    if (v->mode != 0) return v->rt_model && v->rt_model[0] ? NULL : "realtime model";
    const ai_prov_t *p = ai ? ai_cfg_default(ai) : NULL;
    if (!p || !ai_prov_ready(p)) return "chat";
    char kf[16];
    if (asr == 0) { if (!v->stt_model || !v->stt_model[0]) return "stt"; }
    else { bool ok = s && kp_speech_ready(s, ai, KP_ASR, kp_speech_id(KP_ASR, asr), k, sizeof k, kf, sizeof kf); memset(k, 0, sizeof k); if (!ok) return "stt"; }
    if (tts == 0) { if (!v->tts_model || !v->tts_model[0] || !v->tts_voice || !v->tts_voice[0]) return "tts"; }
    else { bool ok = s && kp_speech_ready(s, ai, KP_TTS, kp_speech_id(KP_TTS, tts), k, sizeof k, kf, sizeof kf); memset(k, 0, sizeof k); if (!ok) return "tts"; }
    return NULL;
}
const char *kp_voice_missing_text(const char *m)
{
    if (!m) return "";
    if (!strcmp(m, "DashScope Key")) return "百炼 Key";
    if (!strcmp(m, "chat")) return "对话模型";
    if (!strcmp(m, "stt")) return "识别服务";
    if (!strcmp(m, "tts")) return "合成服务";
    if (!strcmp(m, "realtime model")) return "实时模型";
    return m;
}

/* ======================= 迁移 ======================= */
int kp_migrate_keys(ai_cfg_t *c)
{
    int n = 0;
    for (int i = 0; i < c->n; i++) if (c->p[i].key[0]) { kp_key_set(KP_LLM, c->p[i].id, c->p[i].key); n++; }
    if (c->stt.key[0]) { kp_key_set(KP_ASR, "_txt", c->stt.key); n++; }
    if (c->tts.key[0]) { kp_key_set(KP_TTS, "_txt", c->tts.key); n++; }
    return n;
}
void kp_load_keys(ai_cfg_t *c)
{
    for (int i = 0; i < c->n; i++) if (!c->p[i].key[0]) kp_key_get(KP_LLM, c->p[i].id, c->p[i].key, sizeof c->p[i].key);
    if (!c->stt.key[0]) kp_key_get(KP_ASR, "_txt", c->stt.key, sizeof c->stt.key);
    if (!c->tts.key[0]) kp_key_get(KP_TTS, "_txt", c->tts.key, sizeof c->tts.key);
}

/* ======================= 错误与重试 ======================= */
static bool ci_has(const char *h, const char *n)
{
    if (!h) return false; size_t ln = strlen(n);
    for (; *h; h++) { size_t i = 0; while (i < ln && h[i] && tolower((unsigned char)h[i]) == n[i]) i++; if (i == ln) return true; }
    return false;
}
ai_err_t kp_classify(int st, const char *body, char *msg, size_t mc)
{
    if (mc) msg[0] = 0;
    if (body && mc) {   /* 服务端原因：error.message / message / error 字符串 */
        cJSON *o = cJSON_Parse(body), *e = o ? cJSON_GetObjectItem(o, "error") : NULL;
        const char *m = cJSON_IsObject(e) ? gs(e, "message") : cJSON_IsString(e) ? e->valuestring : gs(o, "message");
        if (!m && cJSON_IsArray(o)) { cJSON *f = cJSON_GetArrayItem(o, 0); e = cJSON_GetObjectItem(f, "error"); m = gs(e, "message"); }   /* Gemini 有时返回数组 */
        if (m) { snprintf(msg, mc, "%.100s", m); /* 不回显疑似 Key 的片段 */ char *k = strstr(msg, "sk-"); if (k) *k = 0; }
        cJSON_Delete(o);
    }
    if (st == 401 || st == 403) return AE_AUTH;
    if (st == 429) return AE_RATE;
    if (st == 402 || (st == 400 && (ci_has(body, "insufficient") || ci_has(body, "balance") || ci_has(body, "quota")))) return AE_RATE;
    if (st == 404 || (st == 400 && ci_has(body, "model"))) return AE_MODEL;
    if (st == 408 || st == 504) return AE_TIMEOUT;
    if (st >= 500) return AE_SERVER;
    if (st == -2) return AE_TIMEOUT;
    if (st < 0) return AE_NET;
    if (st >= 400) return AE_OTHER;
    return AE_NONE;
}
int kp_retry_delay(ai_err_t e, int attempt, bool started)
{
    if (started || attempt >= 1) return -1;
    if (e == AE_RATE) return 2000;
    if (e == AE_SERVER || e == AE_TIMEOUT || e == AE_NET) return 800;
    return -1;
}
bool kp_tools_unsupported(int st, const char *body)
{
    return st == 400 && body && (ci_has(body, "tool") || ci_has(body, "function")) && !ci_has(body, "insufficient") && !ci_has(body, "reasoning_content");
}

/* ======================= 请求 ======================= */
void kp_req_free(kp_req_t *r) { if (r->body) { memset(r->body, 0, r->body_len); free(r->body); } memset(r, 0, sizeof *r); }
static void hdr(kp_req_t *r, const char *name, const char *v) { size_t n = strlen(r->headers); snprintf(r->headers + n, sizeof r->headers - n, "%s: %s\r\n", name, v); }
static void join(char *o, size_t cap, const char *base, const char *path)
{
    snprintf(o, cap, "%s", base); size_t n = strlen(o); while (n && o[n - 1] == '/') o[--n] = 0;
    snprintf(o + n, cap - n, "%s", path);
}
static void set_body(kp_req_t *r, cJSON *o) { r->body = cJSON_PrintUnformatted(o); r->body_len = r->body ? strlen(r->body) : 0; cJSON_Delete(o); }
static void tmo(kp_req_t *r, bool reason) { r->connect_ms = 10000; r->first_ms = reason ? 60000 : 30000; r->idle_ms = 45000; r->total_ms = 180000; }

/* Gemini 不认的 Schema 关键字：additionalProperties、pattern、minLength/maxLength（保守起见都去掉） */
static void gem_clean(cJSON *s)
{
    if (!cJSON_IsObject(s)) return;
    static const char *const K[] = {"additionalProperties", "pattern", "minLength", "maxLength"};
    for (int i = 0; i < 4; i++) cJSON_DeleteItemFromObjectCaseSensitive(s, K[i]);
    cJSON *it; cJSON_ArrayForEach(it, cJSON_GetObjectItem(s, "properties")) gem_clean(it);
}
/* OpenAI 的 tool_calls[].function.arguments（字符串）→ 对象 */
static cJSON *args_obj(const cJSON *fn)
{
    const char *a = gs(fn, "arguments"); cJSON *o = a ? cJSON_Parse(a) : NULL;
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); o = cJSON_CreateObject(); }
    return o;
}
static const char *tc_name_by_id(const cJSON *msgs, const char *id)
{
    const cJSON *m, *tc;
    cJSON_ArrayForEach(m, msgs) cJSON_ArrayForEach(tc, cJSON_GetObjectItem(m, "tool_calls"))
        if (id && gs(tc, "id") && !strcmp(gs(tc, "id"), id)) return gs(cJSON_GetObjectItem(tc, "function"), "name");
    return "tool";
}

bool kp_llm_needs_tool_reasoning(const char *base)
{
    static const char host[] = "https://api.deepseek.com";
    size_t n = sizeof host - 1;
    return base && !strncmp(base, host, n) && (base[n] == 0 || base[n] == '/');
}

bool kp_llm_request(const ai_prov_t *p, const char *messages_json, const char *tools_json, int max_tokens, bool low_latency, kp_req_t *r)
{
    memset(r, 0, sizeof *r);
    if (!p || !p->key[0] || !p->model[0] || !p->base[0]) return false;
    int api = kp_llm_api(p->preset, p->base); r->api = api;
    cJSON *msgs = cJSON_Parse(messages_json ? messages_json : "[]"); if (!cJSON_IsArray(msgs)) { cJSON_Delete(msgs); msgs = cJSON_CreateArray(); }
    cJSON *tools = tools_json && *tools_json ? cJSON_Parse(tools_json) : NULL;
    cJSON *o = cJSON_CreateObject();
    char auth[230];
    hdr(r, "Content-Type", "application/json");
    if (api == KPA_OPENAI) {
        join(r->url, sizeof r->url, p->base, "/chat/completions");
        snprintf(auth, sizeof auth, "Bearer %s", p->key); hdr(r, "Authorization", auth);
        if (strstr(p->base, "openrouter.ai")) { hdr(r, "HTTP-Referer", "https://kobi.local"); hdr(r, "X-Title", "Kobi"); }
        cJSON_AddStringToObject(o, "model", p->model);
        cJSON_AddItemToObject(o, "messages", msgs); msgs = NULL;
        cJSON_AddBoolToObject(o, "stream", true);
        if (max_tokens > 0) cJSON_AddNumberToObject(o, "max_tokens", max_tokens);
        if (cJSON_IsArray(tools) && cJSON_GetArraySize(tools)) { cJSON_AddItemToObject(o, "tools", tools); tools = NULL; }
        /* 低延迟（语音、工具轮）：关闭思考。DeepSeek thinking.type=disabled；百炼 enable_thinking=false；智谱 thinking.type=disabled */
        if (low_latency) {
            if (strstr(p->base, "deepseek") || strstr(p->base, "bigmodel.cn")) { cJSON *th = cJSON_AddObjectToObject(o, "thinking"); cJSON_AddStringToObject(th, "type", "disabled"); }
            else if (strstr(p->base, "dashscope") || strstr(p->base, "aliyuncs")) cJSON_AddBoolToObject(o, "enable_thinking", false);
        }
    } else if (api == KPA_ANTHROPIC) {
        join(r->url, sizeof r->url, p->base, "/messages");
        hdr(r, "x-api-key", p->key); hdr(r, "anthropic-version", "2023-06-01");
        cJSON_AddStringToObject(o, "model", p->model);
        cJSON_AddNumberToObject(o, "max_tokens", max_tokens > 0 ? max_tokens : 1024);
        cJSON_AddBoolToObject(o, "stream", true);
        cJSON *out = cJSON_AddArrayToObject(o, "messages"), *m; char *sys = NULL; size_t sl = 0;
        cJSON_ArrayForEach(m, msgs) {
            const char *role = gs(m, "role"), *ct = gs(m, "content"); if (!role) continue;
            if (!strcmp(role, "system")) { size_t l = ct ? strlen(ct) : 0; char *ns = realloc(sys, sl + l + 2); if (ns) { sys = ns; if (sl) sys[sl++] = '\n'; memcpy(sys + sl, ct ? ct : "", l); sl += l; sys[sl] = 0; } continue; }
            cJSON *x = cJSON_CreateObject(), *c = cJSON_CreateArray();
            if (!strcmp(role, "tool")) {
                cJSON_AddStringToObject(x, "role", "user");
                cJSON *b = cJSON_CreateObject(); cJSON_AddStringToObject(b, "type", "tool_result"); cJSON_AddStringToObject(b, "tool_use_id", gs(m, "tool_call_id") ? gs(m, "tool_call_id") : "");
                cJSON_AddStringToObject(b, "content", ct ? ct : ""); cJSON_AddItemToArray(c, b);
            } else {
                cJSON_AddStringToObject(x, "role", !strcmp(role, "assistant") ? "assistant" : "user");
                if (ct && *ct) { cJSON *b = cJSON_CreateObject(); cJSON_AddStringToObject(b, "type", "text"); cJSON_AddStringToObject(b, "text", ct); cJSON_AddItemToArray(c, b); }
                cJSON *tc; cJSON_ArrayForEach(tc, cJSON_GetObjectItem(m, "tool_calls")) {
                    const cJSON *fn = cJSON_GetObjectItem(tc, "function");
                    cJSON *b = cJSON_CreateObject(); cJSON_AddStringToObject(b, "type", "tool_use"); cJSON_AddStringToObject(b, "id", gs(tc, "id") ? gs(tc, "id") : "t");
                    cJSON_AddStringToObject(b, "name", gs(fn, "name") ? gs(fn, "name") : ""); cJSON_AddItemToObject(b, "input", args_obj(fn)); cJSON_AddItemToArray(c, b);
                }
            }
            /* Anthropic 要求相邻同角色合并（多个 tool_result 合进一条 user） */
            cJSON *last = cJSON_GetArrayItem(out, cJSON_GetArraySize(out) - 1);
            if (last && !strcmp(gs(last, "role"), gs(x, "role"))) { cJSON *lc = cJSON_GetObjectItem(last, "content"), *b; while ((b = cJSON_DetachItemFromArray(c, 0))) cJSON_AddItemToArray(lc, b); cJSON_Delete(c); cJSON_Delete(x); }
            else { cJSON_AddItemToObject(x, "content", c); cJSON_AddItemToArray(out, x); }
        }
        if (sys) { cJSON_AddStringToObject(o, "system", sys); free(sys); }
        if (cJSON_IsArray(tools) && cJSON_GetArraySize(tools)) {
            cJSON *ta = cJSON_AddArrayToObject(o, "tools"), *t;
            cJSON_ArrayForEach(t, tools) { const cJSON *fn = cJSON_GetObjectItem(t, "function"); cJSON *x = cJSON_CreateObject();
                cJSON_AddStringToObject(x, "name", gs(fn, "name") ? gs(fn, "name") : ""); cJSON_AddStringToObject(x, "description", gs(fn, "description") ? gs(fn, "description") : "");
                cJSON_AddItemToObject(x, "input_schema", cJSON_Duplicate(cJSON_GetObjectItem(fn, "parameters"), true)); cJSON_AddItemToArray(ta, x); }
        }
    } else {   /* Gemini */
        char path[200]; snprintf(path, sizeof path, "/models/%s:streamGenerateContent?alt=sse", p->model);
        join(r->url, sizeof r->url, p->base, path);
        hdr(r, "x-goog-api-key", p->key);
        cJSON *cts = cJSON_AddArrayToObject(o, "contents"), *m; char *sys = NULL; size_t sl = 0;
        cJSON_ArrayForEach(m, msgs) {
            const char *role = gs(m, "role"), *ct = gs(m, "content"); if (!role) continue;
            if (!strcmp(role, "system")) { size_t l = ct ? strlen(ct) : 0; char *ns = realloc(sys, sl + l + 2); if (ns) { sys = ns; if (sl) sys[sl++] = '\n'; memcpy(sys + sl, ct ? ct : "", l); sl += l; sys[sl] = 0; } continue; }
            cJSON *x = cJSON_CreateObject(), *parts = cJSON_CreateArray();
            cJSON_AddStringToObject(x, "role", !strcmp(role, "assistant") ? "model" : "user");
            if (!strcmp(role, "tool")) {
                cJSON *b = cJSON_CreateObject(), *fr = cJSON_AddObjectToObject(b, "functionResponse");
                cJSON_AddStringToObject(fr, "name", tc_name_by_id(msgs, gs(m, "tool_call_id")));
                cJSON *rv = ct ? cJSON_Parse(ct) : NULL; cJSON *resp = cJSON_AddObjectToObject(fr, "response");
                cJSON_AddItemToObject(resp, "content", rv ? rv : cJSON_CreateString(ct ? ct : ""));
                cJSON_AddItemToArray(parts, b);
            } else {
                if (ct && *ct) { cJSON *b = cJSON_CreateObject(); cJSON_AddStringToObject(b, "text", ct); cJSON_AddItemToArray(parts, b); }
                cJSON *tc; cJSON_ArrayForEach(tc, cJSON_GetObjectItem(m, "tool_calls")) {
                    const cJSON *fn = cJSON_GetObjectItem(tc, "function"); cJSON *b = cJSON_CreateObject(), *fc = cJSON_AddObjectToObject(b, "functionCall");
                    cJSON_AddStringToObject(fc, "name", gs(fn, "name") ? gs(fn, "name") : ""); cJSON_AddItemToObject(fc, "args", args_obj(fn)); cJSON_AddItemToArray(parts, b);
                }
            }
            cJSON *last = cJSON_GetArrayItem(cts, cJSON_GetArraySize(cts) - 1);
            if (last && !strcmp(gs(last, "role"), gs(x, "role"))) { cJSON *lp = cJSON_GetObjectItem(last, "parts"), *b; while ((b = cJSON_DetachItemFromArray(parts, 0))) cJSON_AddItemToArray(lp, b); cJSON_Delete(parts); cJSON_Delete(x); }
            else { cJSON_AddItemToObject(x, "parts", parts); cJSON_AddItemToArray(cts, x); }
        }
        if (sys) { cJSON *si = cJSON_AddObjectToObject(o, "systemInstruction"), *pa = cJSON_AddArrayToObject(si, "parts"), *b = cJSON_CreateObject(); cJSON_AddStringToObject(b, "text", sys); cJSON_AddItemToArray(pa, b); free(sys); }
        if (cJSON_IsArray(tools) && cJSON_GetArraySize(tools)) {
            cJSON *ta = cJSON_AddArrayToObject(o, "tools"), *fd = cJSON_CreateArray(), *t, *w = cJSON_CreateObject();
            cJSON_ArrayForEach(t, tools) { const cJSON *fn = cJSON_GetObjectItem(t, "function"); cJSON *x = cJSON_CreateObject();
                cJSON_AddStringToObject(x, "name", gs(fn, "name") ? gs(fn, "name") : ""); cJSON_AddStringToObject(x, "description", gs(fn, "description") ? gs(fn, "description") : "");
                cJSON *ps = cJSON_Duplicate(cJSON_GetObjectItem(fn, "parameters"), true); gem_clean(ps);
                if (ps && cJSON_GetArraySize(cJSON_GetObjectItem(ps, "properties"))) cJSON_AddItemToObject(x, "parameters", ps); else cJSON_Delete(ps);   /* 无参数工具不带 parameters */
                cJSON_AddItemToArray(fd, x); }
            cJSON_AddItemToObject(w, "functionDeclarations", fd); cJSON_AddItemToArray(ta, w);
        }
        cJSON *gc = cJSON_AddObjectToObject(o, "generationConfig");
        if (max_tokens > 0) cJSON_AddNumberToObject(gc, "maxOutputTokens", max_tokens);
        if (low_latency) { cJSON *tc = cJSON_AddObjectToObject(gc, "thinkingConfig"); cJSON_AddNumberToObject(tc, "thinkingBudget", 0); }
    }
    cJSON_Delete(msgs); cJSON_Delete(tools);
    set_body(r, o);
    memset(auth, 0, sizeof auth);
    tmo(r, !low_latency);
    return r->body != NULL;
}

/* ======================= 流解析 ======================= */
#define KP_LINE_MAX (64 * 1024)
#define KP_TOOL_REASON_MAX (16 * 1024)
void kp_stream_init(kp_stream_t *s, int api, void (*on_text)(const char *, void *), void (*on_reason)(void *), void *ud)
{
    memset(s, 0, sizeof *s); s->api = api; s->on_text = on_text; s->on_reason = on_reason; s->ud = ud; s->cur_block = -1;
}
void kp_stream_free(kp_stream_t *s) { free(s->line); free(s->raw); free(s->tool_reasoning); for (int i = 0; i < s->n_tc; i++) free(s->tc[i].args); memset(s, 0, sizeof *s); }
static void tc_append(kp_tc_t *t, const char *d, size_t n)
{
    if (!d || !n) return;
    char *na = realloc(t->args, t->len + n + 1); if (!na) return;
    t->args = na; memcpy(t->args + t->len, d, n); t->len += n; t->args[t->len] = 0;
}
static kp_tc_t *tc_at(kp_stream_t *s, int idx)
{
    if (idx < 0 || idx >= KP_TC_MAX) return NULL;
    while (s->n_tc <= idx) { memset(&s->tc[s->n_tc], 0, sizeof s->tc[0]); s->n_tc++; }
    return &s->tc[idx];
}
static void text(kp_stream_t *s, const char *t) { if (t && *t) { s->n_text++; if (s->on_text) s->on_text(t, s->ud); } }
static void reason(kp_stream_t *s) { s->n_reason++; if (s->on_reason) s->on_reason(s->ud); }
/* DeepSeek requires its own reasoning fragments back on the tool continuation.
 * Keep them in RAM only, never pass them to UI/log/persistence. */
static void remember_tool_reason(kp_stream_t *s, const char *d)
{
    if (!s->capture_tool_reasoning || s->reasoning_lost) return;
    size_t n = strlen(d);
    if (n > KP_TOOL_REASON_MAX - s->reasoning_len) goto lost;
    size_t need = s->reasoning_len + n + 1;
    if (need > s->reasoning_cap) {
        size_t cap = s->reasoning_cap ? s->reasoning_cap : 256;
        while (cap < need) cap *= 2;
        if (cap > KP_TOOL_REASON_MAX + 1) cap = KP_TOOL_REASON_MAX + 1;
        char *next = realloc(s->tool_reasoning, cap);
        if (!next) goto lost;
        s->tool_reasoning = next;
        s->reasoning_cap = cap;
    }
    memcpy(s->tool_reasoning + s->reasoning_len, d, n + 1);
    s->reasoning_len += n;
    return;
lost:
    free(s->tool_reasoning);
    s->tool_reasoning = NULL;
    s->reasoning_len = s->reasoning_cap = 0;
    s->reasoning_lost = true;
}
static void api_err(kp_stream_t *s, const cJSON *e)
{
    s->api_error = true;
    const char *m = cJSON_IsObject(e) ? gs(e, "message") : cJSON_IsString(e) ? e->valuestring : NULL;
    snprintf(s->err_msg, sizeof s->err_msg, "%.150s", m ? m : "服务端错误");
}
static void on_json(kp_stream_t *s, cJSON *j)
{
    const cJSON *e = cJSON_GetObjectItem(j, "error");
    if (e && !cJSON_IsNull(e)) { api_err(s, e); return; }
    if (s->api == KPA_OPENAI) {
        const cJSON *c0 = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "choices"), 0), *d = cJSON_GetObjectItem(c0, "delta");
        const char *ct = gs(d, "content"); text(s, ct);
        const char *rc = gs(d, "reasoning_content");
        if (rc && *rc) { remember_tool_reason(s, rc); reason(s); }
        const cJSON *tc; cJSON_ArrayForEach(tc, cJSON_GetObjectItem(d, "tool_calls")) {
            const cJSON *ix = cJSON_GetObjectItem(tc, "index"); kp_tc_t *t = tc_at(s, cJSON_IsNumber(ix) ? ix->valueint : 0); if (!t) continue;
            if (gs(tc, "id")) cpy(t->id, sizeof t->id, gs(tc, "id"));
            const cJSON *fn = cJSON_GetObjectItem(tc, "function");
            if (gs(fn, "name")) cpy(t->name, sizeof t->name, gs(fn, "name"));
            const char *ar = gs(fn, "arguments"); if (ar) tc_append(t, ar, strlen(ar));
        }
        const char *fr = gs(c0, "finish_reason"); if (fr) cpy(s->finish, sizeof s->finish, fr);
    } else if (s->api == KPA_ANTHROPIC) {
        const char *ty = gs(j, "type"); if (!ty) return;
        if (!strcmp(ty, "content_block_start")) {
            const cJSON *cb = cJSON_GetObjectItem(j, "content_block"); s->cur_block = -1;
            if (gs(cb, "type") && !strcmp(gs(cb, "type"), "tool_use")) { kp_tc_t *t = tc_at(s, s->n_tc); if (t) { cpy(t->id, sizeof t->id, gs(cb, "id")); cpy(t->name, sizeof t->name, gs(cb, "name")); s->cur_block = s->n_tc - 1; } }
        } else if (!strcmp(ty, "content_block_delta")) {
            const cJSON *d = cJSON_GetObjectItem(j, "delta"); const char *dt = gs(d, "type");
            if (dt && !strcmp(dt, "text_delta")) text(s, gs(d, "text"));
            else if (dt && !strcmp(dt, "input_json_delta") && s->cur_block >= 0) { const char *pj = gs(d, "partial_json"); if (pj) tc_append(&s->tc[s->cur_block], pj, strlen(pj)); }
            else if (dt && !strcmp(dt, "thinking_delta")) reason(s);
        } else if (!strcmp(ty, "content_block_stop")) s->cur_block = -1;
        else if (!strcmp(ty, "message_delta")) { const char *sr = gs(cJSON_GetObjectItem(j, "delta"), "stop_reason"); if (sr) cpy(s->finish, sizeof s->finish, sr); }
        else if (!strcmp(ty, "message_stop")) s->done = true;
        else if (!strcmp(ty, "error")) api_err(s, cJSON_GetObjectItem(j, "error"));
    } else if (s->api == KPA_GEMINI) {
        const cJSON *c0 = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "candidates"), 0), *pt;
        cJSON_ArrayForEach(pt, cJSON_GetObjectItem(cJSON_GetObjectItem(c0, "content"), "parts")) {
            if (cJSON_IsTrue(cJSON_GetObjectItem(pt, "thought"))) { reason(s); continue; }
            text(s, gs(pt, "text"));
            const cJSON *fc = cJSON_GetObjectItem(pt, "functionCall");
            if (fc) { kp_tc_t *t = tc_at(s, s->n_tc); if (t) { snprintf(t->id, sizeof t->id, "g%d", s->n_tc); cpy(t->name, sizeof t->name, gs(fc, "name"));
                char *a = cJSON_PrintUnformatted(cJSON_GetObjectItem(fc, "args")); if (a) { tc_append(t, a, strlen(a)); free(a); } else tc_append(t, "{}", 2); } }
        }
        const char *fr = gs(c0, "finishReason"); if (fr) { cpy(s->finish, sizeof s->finish, fr); s->done = true; }
    }
}
static void on_line(kp_stream_t *s, char *ln, size_t n)
{
    while (n && (ln[n - 1] == '\r' || ln[n - 1] == ' ')) ln[--n] = 0;
    if (n >= 5 && !strncmp(ln, "data:", 5)) {
        char *d = ln + 5; while (*d == ' ') d++;
        if (!strcmp(d, "[DONE]")) { s->done = true; return; }
        cJSON *j = cJSON_Parse(d); if (!j) { s->bad_json++; return; }
        on_json(s, j); cJSON_Delete(j);
    } else if (n && ln[0] != ':' && strncmp(ln, "event:", 6) && strncmp(ln, "id:", 3) && strncmp(ln, "retry:", 6)) {
        /* 非 SSE（HTTP 200 却返回了 JSON 错误等）：留前 2 KB 给 kp_stream_end 判断 */
        if (s->rlen < 2048) { size_t k = n + 1 < 2048 - s->rlen ? n : 2048 - s->rlen - 1; char *nr = realloc(s->raw, s->rlen + k + 2); if (nr) { s->raw = nr; memcpy(s->raw + s->rlen, ln, k); s->rlen += k; s->raw[s->rlen++] = '\n'; s->raw[s->rlen] = 0; } }
    }
}
void kp_stream_feed(kp_stream_t *s, const char *d, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = d[i];
        if (c == '\n') { if (s->line) { s->line[s->llen] = 0; on_line(s, s->line, s->llen); } s->llen = 0; continue; }
        if (s->llen + 2 > s->lcap) {
            if (s->lcap >= KP_LINE_MAX) { s->overflow = true; continue; }
            size_t nc = s->lcap ? s->lcap * 2 : 1024; if (nc > KP_LINE_MAX) nc = KP_LINE_MAX;
            char *nl = realloc(s->line, nc); if (!nl) { s->overflow = true; continue; } s->line = nl; s->lcap = nc;
        }
        s->line[s->llen++] = c;
    }
}
void kp_stream_end(kp_stream_t *s)
{
    if (s->llen && s->line) { s->line[s->llen] = 0; on_line(s, s->line, s->llen); s->llen = 0; }
    if (s->raw && !s->n_text && !s->n_tc) { cJSON *j = cJSON_Parse(s->raw); const cJSON *e = j ? cJSON_GetObjectItem(cJSON_IsArray(j) ? cJSON_GetArrayItem(j, 0) : j, "error") : NULL; if (e) api_err(s, e); cJSON_Delete(j); }
    if (s->api == KPA_GEMINI && (s->n_text || s->n_tc) && !s->api_error) s->done = true;   /* Gemini 流正常结束即完成 */
}
ai_err_t kp_stream_status(const kp_stream_t *s)
{
    if (s->api_error) return AE_SERVER;
    if (s->overflow || (s->n_tc && s->reasoning_lost)) return AE_TOOLONG;
    if (!s->done && !s->finish[0]) return AE_CUT;
    return AE_NONE;
}
char *kp_msgs_add_tools(const char *msgs, const kp_stream_t *s, const char *const *results)
{
    if (s->reasoning_lost) return NULL;
    cJSON *a = cJSON_Parse(msgs ? msgs : "[]"); if (!cJSON_IsArray(a)) { cJSON_Delete(a); a = cJSON_CreateArray(); }
    cJSON *m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "role", "assistant"); cJSON_AddStringToObject(m, "content", "");
    if (s->tool_reasoning) cJSON_AddStringToObject(m, "reasoning_content", s->tool_reasoning);
    cJSON *tcs = cJSON_AddArrayToObject(m, "tool_calls");
    for (int i = 0; i < s->n_tc; i++) {
        cJSON *t = cJSON_CreateObject(); char id[64]; if (s->tc[i].id[0]) cpy(id, sizeof id, s->tc[i].id); else snprintf(id, sizeof id, "call_%d", i);
        cJSON_AddStringToObject(t, "id", id); cJSON_AddStringToObject(t, "type", "function");
        cJSON *f = cJSON_AddObjectToObject(t, "function"); cJSON_AddStringToObject(f, "name", s->tc[i].name); cJSON_AddStringToObject(f, "arguments", s->tc[i].args ? s->tc[i].args : "{}");
        cJSON_AddItemToArray(tcs, t);
    }
    cJSON_AddItemToArray(a, m);
    for (int i = 0; i < s->n_tc; i++) {
        cJSON *t = cJSON_CreateObject(); char id[64]; if (s->tc[i].id[0]) cpy(id, sizeof id, s->tc[i].id); else snprintf(id, sizeof id, "call_%d", i);
        cJSON_AddStringToObject(t, "role", "tool"); cJSON_AddStringToObject(t, "tool_call_id", id); cJSON_AddStringToObject(t, "content", results && results[i] ? results[i] : "{\"ok\":false}");
        cJSON_AddItemToArray(a, t);
    }
    char *r = cJSON_PrintUnformatted(a); cJSON_Delete(a); return r;
}
char *kp_msgs_add_text(const char *msgs, const char *role, const char *txt)
{
    cJSON *a = cJSON_Parse(msgs ? msgs : "[]"); if (!cJSON_IsArray(a)) { cJSON_Delete(a); a = cJSON_CreateArray(); }
    cJSON *m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "role", role); cJSON_AddStringToObject(m, "content", txt ? txt : ""); cJSON_AddItemToArray(a, m);
    char *r = cJSON_PrintUnformatted(a); cJSON_Delete(a); return r;
}

#define KP_TOOL_RESULT_CAP 1300
const char *kp_tool_turn_call(kp_tool_turn_t *t, const char *id, const char *name, const char *args,
                             kp_tool_exec_fn exec, void *ud, bool *attempted)
{
    static const char *invalid = "{\"ok\":false,\"error\":\"invalid_tool_arguments\"}";
    static const char *collision = "{\"ok\":false,\"error\":\"duplicate_call_id\"}";
    static const char *blocked = "{\"ok\":false,\"error\":\"tool_not_executed\"}";
    static const char *unavailable = "{\"ok\":false,\"error\":\"tool_unavailable\"}";
    *attempted = false;
    if (!args || !*args) args = "{}";
    cJSON *a = cJSON_ParseWithOpts(args, NULL, true);
    if (!name || !*name || !cJSON_IsObject(a)) { cJSON_Delete(a); t->failed++; return invalid; }
    int cached = -1;
    for (int i = 0; i < t->n; i++) {
        if (!strcmp(t->r[i].name, name) && cJSON_Compare(t->r[i].args, a, true)) { cached = i; break; }
    }
    bool with_id = id && *id;
    if (with_id) for (int i = 0; i < t->n_ids; i++) {
        if (strcmp(t->ids[i].id, id)) continue;
        cJSON_Delete(a);
        if (cached < 0 || t->ids[i].receipt != cached) { t->failed++; return collision; }
        return t->r[cached].result;
    }
    char *new_id = with_id && t->n_ids < KP_TOOL_CALLS ? strdup(id) : NULL;
    if (with_id && !new_id) { cJSON_Delete(a); t->failed++; return unavailable; }
    if (cached >= 0) {
        if (new_id) { t->ids[t->n_ids].id = new_id; t->ids[t->n_ids++].receipt = cached; }
        cJSON_Delete(a); return t->r[cached].result;
    }
    if (t->failed || t->pending || t->uncertain || t->n >= KP_TOOL_CALLS || !exec) { free(new_id); cJSON_Delete(a); t->failed++; return blocked; }
    kp_tool_receipt_t v = {.name = strdup(name), .args = a, .result = calloc(1, KP_TOOL_RESULT_CAP)};
    /* 在执行前保留抑止重复所需内存；不能先执行再丢账本。 */
    if (!v.name || !v.result) {
        free(new_id); free(v.name); free(v.result); cJSON_Delete(a); t->failed++; return unavailable;
    }
    if (new_id) { t->ids[t->n_ids].id = new_id; t->ids[t->n_ids++].receipt = t->n; }
    t->r[t->n++] = v;
    *attempted = true;
    bool ok = exec(name, args, v.result, KP_TOOL_RESULT_CAP, ud);
    if (!v.result[0]) snprintf(v.result, KP_TOOL_RESULT_CAP, "%s", unavailable);
    cJSON *r = cJSON_ParseWithOpts(v.result, NULL, true);
    const char *status = gs(r, "status");
    if (status && !strcmp(status, "awaiting_confirm")) t->pending++;
    else if (status && !strcmp(status, "unknown_result")) t->uncertain++;
    else if (ok && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ok"))) t->ok++;
    else t->failed++;
    cJSON_Delete(r);
    return v.result;
}
bool kp_tool_stream_safe(const kp_stream_t *s)
{
    if (!s || kp_stream_status(s) != AE_NONE) return false;
    if (s->api == KPA_GEMINI && !s->finish[0]) return false;
    return strcmp(s->finish, "length") && strcmp(s->finish, "content_filter") &&
           strcmp(s->finish, "max_tokens") && strcmp(s->finish, "MAX_TOKENS");
}
void kp_tool_turn_note(const kp_tool_turn_t *t, const char *why, char *out, size_t cap)
{
    if (why && *why) snprintf(out, cap, "%s", why);
    else if (cap) out[0] = 0;
    if (!cap) return;
    const char *sep = out[0] ? "\n" : "";
    if (t->ok) { size_t n = strlen(out); snprintf(out + n, cap - n, "%s已完成 %d 项工具操作。", sep, t->ok); sep = "\n"; }
    if (t->failed) { size_t n = strlen(out); snprintf(out + n, cap - n, "%s有工具操作未完成。", sep); sep = "\n"; }
    if (t->pending) { size_t n = strlen(out); snprintf(out + n, cap - n, "%s有操作等待确认。请在 Kobi 屏幕确认，确认前不会执行。", sep); sep = "\n"; }
    if (t->uncertain) { size_t n = strlen(out); snprintf(out + n, cap - n, "%s一项工具结果未能确认。请先核对设备状态，不要直接重复操作。", sep); }
}
void kp_tool_turn_clear(kp_tool_turn_t *t)
{
    for (int i = 0; i < t->n; i++) {
        free(t->r[i].name); free(t->r[i].result); cJSON_Delete(t->r[i].args);
    }
    for (int i = 0; i < t->n_ids; i++) free(t->ids[i].id);
    memset(t, 0, sizeof *t);
}

/* ======================= 语音 HTTP 适配器 ======================= */
static char *b64(const uint8_t *d, size_t n)
{
    size_t cap = (n + 2) / 3 * 4 + 1; char *o = malloc(cap); if (!o) return NULL;
    if (kc_b64enc(d, n, o, cap, false) < 0) { free(o); return NULL; }
    return o;
}
bool kp_asr_request(int api, const kp_speech_cfg_t *c, const char *key, const uint8_t *wav, size_t wl, const char *lang, const char *uuid, kp_req_t *r)
{
    memset(r, 0, sizeof *r); r->api = api;
    if (!key || !*key || !wav || !wl) return false;
    r->connect_ms = 10000; r->first_ms = 30000; r->idle_ms = 30000; r->total_ms = 60000;
    if (api == KPA_OPENAI || api == KPA_DEEPSEEK) {
        if (api == KPA_DEEPSEEK) cpy(r->url, sizeof r->url, "https://api.deepseek.com/v1/tools/asr");
        else join(r->url, sizeof r->url, c->base, "/audio/transcriptions");
        char auth[230]; snprintf(auth, sizeof auth, "Bearer %s", key); hdr(r, "Authorization", auth); memset(auth, 0, sizeof auth);
        const char *B = "----kobiboundary7d1f";
        char ct[80]; snprintf(ct, sizeof ct, "multipart/form-data; boundary=%s", B); hdr(r, "Content-Type", ct);
        char pre[700]; int pl = snprintf(pre, sizeof pre, "--%s\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n%s\r\n", B, c->model);
        if (api == KPA_DEEPSEEK) pl = 0;
        else if (lang && *lang) pl += snprintf(pre + pl, sizeof pre - pl, "--%s\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\n%s\r\n", B, lang);
        pl += snprintf(pre + pl, sizeof pre - pl, "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"rec.wav\"\r\nContent-Type: audio/wav\r\n\r\n", B);
        char post[64]; int ql = snprintf(post, sizeof post, "\r\n--%s--\r\n", B);
        r->body_len = pl + wl + ql; r->body = malloc(r->body_len + 1); if (!r->body) return false;
        memcpy(r->body, pre, pl); memcpy(r->body + pl, wav, wl); memcpy(r->body + pl + wl, post, ql); r->body[r->body_len] = 0;
        return true;
    }
    if (api == KPA_VOLC) {
        join(r->url, sizeof r->url, c->base[0] ? c->base : "https://openspeech.bytedance.com", "/api/v3/auc/bigmodel/recognize/flash");
        hdr(r, "Content-Type", "application/json");
        hdr(r, "X-Api-App-Key", c->app_id); hdr(r, "X-Api-Access-Key", key);
        hdr(r, "X-Api-Resource-Id", c->model[0] ? c->model : "volc.bigasr.auc_turbo");
        hdr(r, "X-Api-Request-Id", uuid ? uuid : "00000000-0000-0000-0000-000000000000"); hdr(r, "X-Api-Sequence", "-1");
        char *a = b64(wav, wl); if (!a) return false;
        cJSON *o = cJSON_CreateObject(), *u = cJSON_AddObjectToObject(o, "user"); cJSON_AddStringToObject(u, "uid", "kobi");
        cJSON *au = cJSON_AddObjectToObject(o, "audio"); cJSON_AddStringToObject(au, "data", a); free(a);
        cJSON *rq = cJSON_AddObjectToObject(o, "request"); cJSON_AddStringToObject(rq, "model_name", "bigmodel");
        set_body(r, o);
        return r->body != NULL;
    }
    return false;
}
char *kp_asr_parse(int api, int st, const char *sh, const char *body, ai_err_t *err)
{
    *err = AE_NONE;
    if (st != 200) { *err = kp_classify(st, body, NULL, 0); return NULL; }
    if (api == KPA_VOLC && sh && *sh) {
        long code = strtol(sh, NULL, 10);
        if (code == 20000003) return strdup("");                    /* 静音：没听清 */
        if (code != 20000000) { *err = code == 45000001 || code == 45000002 || code == 45000151 ? AE_OTHER : code / 1000000 == 55 ? AE_SERVER : AE_AUTH; return NULL; }
    }
    cJSON *o = body ? cJSON_Parse(body) : NULL;
    const char *t = api == KPA_VOLC ? gs(cJSON_GetObjectItem(o, "result"), "text") : gs(o, "text");
    char *r = t ? strdup(t) : NULL;
    if (!r) *err = AE_SERVER;
    cJSON_Delete(o); return r;
}
bool kp_tts_request(int api, const kp_speech_cfg_t *c, const char *key, const char *text, float speed, const char *uuid, kp_req_t *r)
{
    memset(r, 0, sizeof *r); r->api = api;
    if (!key || !*key || !text || !*text) return false;
    r->connect_ms = 10000; r->first_ms = 20000; r->idle_ms = 20000; r->total_ms = 60000;
    cJSON *o = cJSON_CreateObject();
    if (api == KPA_DEEPSEEK) {
        cpy(r->url, sizeof r->url, "https://api.deepseek.com/v1/tools/tts");
        char auth[230]; snprintf(auth, sizeof auth, "Bearer %s", key); hdr(r,"Authorization",auth); memset(auth,0,sizeof auth);
        hdr(r,"Content-Type","application/json");
        cJSON_AddStringToObject(o,"text",text);
        cJSON_AddStringToObject(o,"voice_id",c->voice[0] ? c->voice : "stella");
        cJSON_AddStringToObject(o,"format","pcm");
    } else if (api == KPA_OPENAI) {
        join(r->url, sizeof r->url, c->base, "/audio/speech");
        char auth[230]; snprintf(auth, sizeof auth, "Bearer %s", key); hdr(r, "Authorization", auth); memset(auth, 0, sizeof auth);
        hdr(r, "Content-Type", "application/json");
        cJSON_AddStringToObject(o, "model", c->model); cJSON_AddStringToObject(o, "input", text); cJSON_AddStringToObject(o, "voice", c->voice[0] ? c->voice : "alloy");
        cJSON_AddStringToObject(o, "response_format", "pcm");   /* 24 kHz 16 bit 单声道，边收边播 */
        if (speed > 0 && (speed < .99f || speed > 1.01f)) cJSON_AddNumberToObject(o, "speed", (double)((int)(speed * 100 + .5f)) / 100);
    } else if (api == KPA_VOLC) {
        join(r->url, sizeof r->url, c->base[0] ? c->base : "https://openspeech.bytedance.com", "/api/v1/tts");
        char auth[230]; snprintf(auth, sizeof auth, "Bearer;%s", key); hdr(r, "Authorization", auth); memset(auth, 0, sizeof auth);   /* 火山：Bearer 与 token 之间是分号 */
        hdr(r, "Content-Type", "application/json");
        cJSON *app = cJSON_AddObjectToObject(o, "app"); cJSON_AddStringToObject(app, "appid", c->app_id); cJSON_AddStringToObject(app, "token", "access_token");
        cJSON_AddStringToObject(app, "cluster", c->model[0] ? c->model : "volcano_tts");
        cJSON *u = cJSON_AddObjectToObject(o, "user"); cJSON_AddStringToObject(u, "uid", "kobi");
        cJSON *au = cJSON_AddObjectToObject(o, "audio"); cJSON_AddStringToObject(au, "voice_type", c->voice); cJSON_AddStringToObject(au, "encoding", "pcm");
        cJSON_AddNumberToObject(au, "rate", 24000); cJSON_AddNumberToObject(au, "speed_ratio", speed > 0 ? (double)((int)(speed * 10 + .5f)) / 10 : 1.0);
        cJSON *rq = cJSON_AddObjectToObject(o, "request"); cJSON_AddStringToObject(rq, "reqid", uuid ? uuid : "kobi"); cJSON_AddStringToObject(rq, "text", text);
        cJSON_AddStringToObject(rq, "text_type", "plain"); cJSON_AddStringToObject(rq, "operation", "query");
    } else { cJSON_Delete(o); return false; }
    set_body(r, o);
    return r->body != NULL;
}
uint8_t *kp_tts_volc_pcm(const char *body, size_t *n, ai_err_t *err)
{
    *n = 0; *err = AE_NONE;
    cJSON *o = body ? cJSON_Parse(body) : NULL;
    const cJSON *code = cJSON_GetObjectItem(o, "code"); const char *d = gs(o, "data");
    if (!cJSON_IsNumber(code) || code->valueint != 3000 || !d) {
        int c = cJSON_IsNumber(code) ? code->valueint : 0;
        *err = c == 3001 || c == 3011 ? AE_OTHER : c == 3003 || c == 3005 ? AE_SERVER : c == 3050 ? AE_MODEL : c ? AE_AUTH : AE_SERVER;
        cJSON_Delete(o); return NULL;
    }
    size_t cap = strlen(d) / 4 * 3 + 4; uint8_t *p = malloc(cap);
    int k = p ? kc_b64dec(d, p, cap) : -1;
    cJSON_Delete(o);
    if (k < 0) { free(p); *err = AE_SERVER; return NULL; }
    *n = (size_t)k; return p;
}
