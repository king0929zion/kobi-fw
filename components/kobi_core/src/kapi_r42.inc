/* Kobi OS r4.2：协议 v1.2 新接口（CHANGES-r4.2.md D1）—— 被 kapi.c 在 route() 之前 #include，共用其静态工具函数。
 *   /api/v1/tools、/tools/call  ·  /env、/env/history  ·  /bubbles  ·  /providers（读 / 写 / 删 / 当前 / 测试）
 *   设备内部请求 kapi_internal（AI 工具执行器用）、工具确认与任务回执、设置变更后同步 kbub / kenv / ktools。 */
#include "ktools.h"
#include "kenv.h"
#include "kbub.h"
#include "kprov.h"

int64_t kapi_now(void) { return NOW(); }

int kapi_internal(const char *method, const char *path, const char *query, const char *body, cJSON **resp)
{
    if (resp) *resp = NULL;
    if (!H) return 500;
    kapi_req_t rq; memset(&rq, 0, sizeof rq);
    rq.method = method; rq.path = path; rq.query = query; rq.body = body; rq.body_len = body ? strlen(body) : 0; rq.proto = "1.3";
    kapi_resp_t rs;
    bool was = s_internal, wv = s_v12, w3 = s_v13; int wc = s_cur;
    s_internal = true;
    kapi_handle(&rq, &rs);
    s_internal = was; s_v12 = wv; s_v13 = w3; s_cur = wc;
    if (resp && rs.body && rs.len) *resp = cJSON_ParseWithLength(rs.body, rs.len);
    free(rs.body);
    return rs.status;
}

/* ---------- 旧客户端视图过滤：去掉 1.2 字段与组；新预设报 custom ---------- */
static void v12_filter(cJSON *st)
{
    if (!st) return;
    if (!s_v13) {   /* r4.3：1.2 及更早客户端看不到 1.3 的组与字段 */
        for (int i = NG_V12; i < NG; i++) cJSON_DeleteItemFromObjectCaseSensitive(st, GROUPS[i]);
        for (int i = 0; i < NF; i++) if (F[i].v13) cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(st, F[i].g), F[i].k);
    }
    if (s_v12) return;
    for (int i = NG_OLD; i < NG; i++) cJSON_DeleteItemFromObjectCaseSensitive(st, GROUPS[i]);
    for (int i = 0; i < NF; i++) if (F[i].v12) cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(st, F[i].g), F[i].k);
    cJSON *ai = cJSON_GetObjectItemCaseSensitive(st, "ai"), *pv = cJSON_GetObjectItemCaseSensitive(ai, "provider");
    if (cJSON_IsString(pv)) { bool old = false; for (int i = 0; i < NPRE_OLD; i++) if (!strcmp(PRESETS[i], pv->valuestring)) old = true; if (!old) cJSON_ReplaceItemInObjectCaseSensitive(ai, "provider", cJSON_CreateString("custom")); }
}

/* ---------- 设置 → 各模块 ---------- */
static void r42_apply(void)
{
    kapi_ext_t *x = H->ext;
    kb_cfg_t c; kbub_cfg_defaults(&c);
    c.enabled = x->bub_on; c.freq = x->bub_freq; c.quiet_night = x->bub_quiet;
    for (int i = 0; i < 5; i++) c.src[i] = x->bub_src[i];   /* sched env weather thought app；ai（工具）跟随总开关 */
    c.src[KB_SRC_MOOD] = x->bub_src_mood;                   /* r4.3 */
    kbub_set_cfg(&c);
    kenv_set_offset(x->env_off10 / 10.f); kenv_set_alerts(x->env_alerts);
    ktools_set_enabled(x->ai_tools);
}

/* ---------- 工具：确认走 r4.1 的任务 + 机身确认框 ---------- */
static struct { char task[12], kt[12]; } s_tmap[NTASK];
static void tmap_set(const char *task, const char *kt) { for (int i = 0; i < NTASK; i++) if (!s_tmap[i].task[0] || !tk_find(s_tmap[i].task)) { cpy(s_tmap[i].task, 12, task); cpy(s_tmap[i].kt, 12, kt); return; } cpy(s_tmap[0].task, 12, task); cpy(s_tmap[0].kt, 12, kt); }
static task_t *tmap_task(const char *kt) { for (int i = 0; i < NTASK; i++) if (s_tmap[i].kt[0] && !strcmp(s_tmap[i].kt, kt)) return tk_find(s_tmap[i].task); return NULL; }
static const char *tmap_kt(const char *task) { for (int i = 0; i < NTASK; i++) if (s_tmap[i].task[0] && !strcmp(s_tmap[i].task, task)) return s_tmap[i].kt; return NULL; }
static void kt_confirm_hook(const char *kt_id, const char *text)
{
    if (!kt_id) { if (H->confirm_request) H->confirm_request(NULL, "tool", NULL); return; }
    task_t *t = tk_new("tool"); t->st = TK_AWAIT; t->deadline = NOW() + KTOOLS_CONFIRM_SEC; tmap_set(t->id, kt_id); tk_emit(t);
    if (H->confirm_request) H->confirm_request(t->id, "tool", text);
}
static void kt_done_hook(const char *kt_id, int st, const char *result)
{
    task_t *t = tmap_task(kt_id); if (!t) return;
    cJSON_Delete(t->result); t->result = result ? cJSON_Parse(result) : NULL;
    if (st == 0) tk_set(t, TK_OK, NULL, NULL);
    else if (st == 1) { const cJSON *e = cJSON_GetObjectItem(t->result, "error"); tk_set(t, TK_FAIL, cJSON_IsString(e) ? e->valuestring : "failed", "工具执行失败"); }
    else if (st == 2) tk_set(t, TK_CANCEL, "cancelled", "已在设备上取消");
    else tk_set(t, TK_EXPIRED, "timeout", "设备上 60 秒内没有确认");
}
static void kt_event_hook(const char *name, kt_caller_t by, bool ok, const char *e)
{
    cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "name", name);
    cJSON_AddStringToObject(d, "by", by == KT_BY_APP ? "app" : by == KT_BY_VOICE ? "voice" : "ai");
    cJSON_AddBoolToObject(d, "ok", ok); if (e) cJSON_AddStringToObject(d, "error", e); else cJSON_AddNullToObject(d, "error");
    kapi_emit("tool.called", d);
}
static void r42_tool_confirm(task_t *t, bool yes) { const char *kt = tmap_kt(t->id); if (!kt || !ktools_confirm(kt, yes)) tk_set(t, TK_FAIL, "not_found", "确认项已结束"); }
void kapi_r42_reapply(void) { if (H) r42_apply(); }
static int64_t kt_now(void) { return NOW(); }
static void r42_init(void)
{
    kt_host_t th = {.exec = ktools_exec_default, .confirm = kt_confirm_hook, .done = kt_done_hook, .event = kt_event_hook, .now = kt_now};
    ktools_init(&th);
    memset(s_tmap, 0, sizeof s_tmap);
    kp_keys_backend(H->kv);
    r42_apply();
}

static void sp_mirror_active(void);   /* r4.3.2，kapi_r432.inc */
/* ---------- 语音供应商配置（/data/speech.json） ---------- */
static bool sp_load(kp_speech_t *s)
{
    char p[256]; kfs_err_t e;
    char *j = kfs_read_valid(dpath(p, sizeof p, "speech.json"), 16 * 1024, kfs_json_valid, NULL, &e, NULL);
    bool parsed = kp_speech_from_json(s, j);
    free(j);
    return parsed || e == KFS_NOTFOUND;
}
static bool sp_store(const kp_speech_t *s) { char p[256]; char *j = kp_speech_to_json(s); bool ok = j && kfs_write_str(dpath(p, sizeof p, "speech.json"), j) == KFS_OK; free(j); return ok; }
static const char *const ASR_ID[] = {"dashscope", "openai", "volc", "deepseek"};
static cJSON *prov_llm_view(ai_cfg_t *c)
{
    cJSON *o = cJSON_CreateObject(), *it = cJSON_CreateArray();
    const ai_prov_t *d = ai_cfg_find(c, c->def_id);
    cJSON_AddStringToObject(o, "active", d ? d->preset : "");
    for (int i = 0; i < c->n; i++) {
        const ai_prov_t *p = &c->p[i]; cJSON *x = cJSON_CreateObject(); char m[24];
        cJSON_AddStringToObject(x, "id", p->preset); cJSON_AddStringToObject(x, "name", p->name);
        cJSON_AddStringToObject(x, "kind", kp_api_name(kp_llm_api(p->preset, p->base)));
        cJSON_AddStringToObject(x, "baseUrl", p->base); cJSON_AddStringToObject(x, "model", p->model);
        cJSON_AddBoolToObject(x, "hasKey", p->key[0] != 0); kp_mask(p->key, m, sizeof m); cJSON_AddStringToObject(x, "keyMask", m);
        cJSON_AddBoolToObject(x, "ready", ai_prov_ready(p));
        static const char *const TM[] = {"auto", "on", "off"}; cJSON_AddStringToObject(x, "tools", TM[p->tools <= 2 ? p->tools : 0]);
        cJSON_AddStringToObject(x, "toolsEffective", p->tools == 2 ? "off" : (p->tools == 0 && p->tools_fb) ? "fallback" : "native");
        cJSON_AddBoolToObject(x, "preset", strcmp(p->preset, "custom") != 0);
        cJSON_AddItemToArray(it, x);
    }
    cJSON_AddItemToObject(o, "items", it);
    return o;
}
static cJSON *prov_speech_view(int kind, const kp_speech_t *s, const ai_cfg_t *ai)
{
    cJSON *o = cJSON_CreateObject(), *it = cJSON_AddArrayToObject(o, "items");
    cJSON_AddStringToObject(o, "active", ASR_ID[kind == KP_ASR ? H->ext->asr_prov : H->ext->tts_prov]);
    const kp_speech_preset_t *P = kind == KP_ASR ? KP_ASR_PRESETS : KP_TTS_PRESETS;
    for (int i = 0; i < KP_SPEECH_COUNT; i++) {
        if (H->deepseek_speech_only && i != KP_DEEPSEEK) continue;

        if (!(kind == KP_ASR ? s->a_saved[i] : s->t_saved[i])) continue;
        const kp_speech_cfg_t *c = kind == KP_ASR ? &s->a[i] : &s->t[i];
        cJSON *x = cJSON_CreateObject(); char key[200], kf[16], m[24];
        bool ready = kp_speech_ready(s, ai, kind, P[i].id, key, sizeof key, kf, sizeof kf);
        cJSON_AddStringToObject(x, "id", P[i].id); cJSON_AddStringToObject(x, "name", P[i].name);
        if (i == 1) cJSON_AddStringToObject(x, "baseUrl", c->base);
        cJSON_AddStringToObject(x, "model", i == 0 ? (kind == KP_ASR ? H->ext->v_stt : H->ext->v_tts) : c->model);   /* r4.3.2：dashscope 实际用的是 voice.sttModel / ttsModel */
        if (kind == KP_TTS) cJSON_AddStringToObject(x, "voice", i == 0 ? H->ext->v_voice : c->voice);
        if (i == 2) cJSON_AddStringToObject(x, "appId", c->app_id);
        /* DeepSeek separates explicit credentials from inheritance. Keep DashScope’s older compatibility view. */
        bool visible_key = key[0] && (i != KP_DEEPSEEK || !kf[0]);
        cJSON_AddBoolToObject(x, "hasKey", visible_key); kp_mask(visible_key ? key : NULL, m, sizeof m); cJSON_AddStringToObject(x, "keyMask", m);
        if (kf[0]) cJSON_AddStringToObject(x, "keyFrom", kf); else cJSON_AddNullToObject(x, "keyFrom");
        cJSON_AddBoolToObject(x, "ready", ready); cJSON_AddBoolToObject(x, "streaming", P[i].streaming);
        memset(key, 0, sizeof key);
        cJSON_AddItemToArray(it, x);
    }
    return o;
}
static cJSON *prov_view(void)
{
    ai_cfg_t *c = malloc(sizeof *c); kp_speech_t *s = malloc(sizeof *s); if (!c || !s) { free(c); free(s); return cJSON_CreateObject(); }
    ai_load(c); sp_load(s);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "llm", prov_llm_view(c));
    cJSON_AddItemToObject(o, "asr", prov_speech_view(KP_ASR, s, c));
    cJSON_AddItemToObject(o, "tts", prov_speech_view(KP_TTS, s, c));
    cJSON *pr = cJSON_AddObjectToObject(o, "presets"), *l = cJSON_AddArrayToObject(pr, "llm");
    for (int i = 0; i < AI_PRESET_N; i++) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "id", AI_PRESETS[i].id); cJSON_AddStringToObject(x, "name", AI_PRESETS[i].name);
        cJSON_AddStringToObject(x, "kind", kp_api_name(kp_llm_api(AI_PRESETS[i].id, AI_PRESETS[i].base))); cJSON_AddStringToObject(x, "baseUrl", AI_PRESETS[i].base); cJSON_AddStringToObject(x, "model", AI_PRESETS[i].model); cJSON_AddItemToArray(l, x); }
    for (int k = 1; k <= 2; k++) {
        cJSON *a = cJSON_AddArrayToObject(pr, k == KP_ASR ? "asr" : "tts"); const kp_speech_preset_t *P = k == KP_ASR ? KP_ASR_PRESETS : KP_TTS_PRESETS;
        for (int i = 0; i < KP_SPEECH_COUNT; i++) {
        if (H->deepseek_speech_only && i != KP_DEEPSEEK) continue;
        cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "id", P[i].id); cJSON_AddStringToObject(x, "name", P[i].name);
            cJSON *f = cJSON_AddArrayToObject(x, "fields"); if (i == 1) cJSON_AddItemToArray(f, cJSON_CreateString("baseUrl")); if (i != 0 && i != KP_DEEPSEEK) cJSON_AddItemToArray(f, cJSON_CreateString("model"));   /* r4.3.2：dashscope 模型走 voice.sttModel / ttsModel */
            if (k == KP_TTS) cJSON_AddItemToArray(f, cJSON_CreateString("voice")); if (i == 2) cJSON_AddItemToArray(f, cJSON_CreateString("appId")); cJSON_AddItemToArray(f, cJSON_CreateString("key"));
            cJSON_AddStringToObject(x, "model", P[i].model); cJSON_AddStringToObject(x, "voice", P[i].voice); cJSON_AddBoolToObject(x, "streaming", P[i].streaming); cJSON_AddItemToArray(a, x); }
    }
    memset(c, 0, sizeof *c); free(c); free(s);
    return o;
}
static bool url_ok(const cJSON *v) { return cJSON_IsString(v) && (!strncmp(v->valuestring, "http://", 7) || !strncmp(v->valuestring, "https://", 8)) && strlen(v->valuestring) <= 159 && !strpbrk(v->valuestring, " \t\r\n"); }
static bool str_len(const cJSON *v, size_t lo, size_t hi) { return cJSON_IsString(v) && strlen(v->valuestring) >= lo && strlen(v->valuestring) <= hi && !strpbrk(v->valuestring, "\r\n"); }
static void emit_prov_changed(const char *kind, const char *source)
{
    cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "kind", kind); cJSON_AddStringToObject(d, "source", source);
    kapi_emit("providers.changed", d);
}
static void prov_changed(const char *kind)
{
    emit_prov_changed(kind, s_internal ? "ai" : "app");
    if (H->changed) H->changed(!strcmp(kind, "llm") ? "ai" : "speech");
    kapi_voice_recheck();
}
void kapi_local_llm_saved(void)
{
    if (!H || !s_snap) return;
    emit_prov_changed("llm", "device");
    kapi_voice_recheck();
}
static bool deepseek_voice_ok(const char *v) { return v && (!strcmp(v, "stella") || !strcmp(v, "tide")); }
static bool store_deepseek_speech(int kind, const char *voice, const char *key)
{
    /* Load at commit, not when the editor opens. Never re-save another provider's stale draft. */
    kp_speech_t *s = malloc(sizeof *s);
    if (!s) return false;
    if (!sp_load(s)) { free(s); return false; }
    char previous[200] = "";
    bool had_key = key && kp_key_get(kind, "deepseek", previous, sizeof previous);
    bool ok = !key || kp_key_set(kind, "deepseek", key);
    if (ok && voice && (strcmp(s->t[KP_DEEPSEEK].voice, voice) || !s->t_saved[KP_DEEPSEEK])) {
        cpy(s->t[KP_DEEPSEEK].voice, sizeof s->t[KP_DEEPSEEK].voice, voice);
        s->t_saved[KP_DEEPSEEK] = true;
        ok = sp_store(s);
    }
    if (!ok && key) kp_key_set(kind, "deepseek", had_key ? previous : NULL);
    memset(previous, 0, sizeof previous); free(s);
    return ok;
}
bool kapi_local_deepseek_speech(int kind, const char *voice, const char *key)
{
    if (!H || !s_snap || (kind != KP_ASR && kind != KP_TTS)) return false;
    if (voice && (kind != KP_TTS || !deepseek_voice_ok(voice))) return false;
    if (key && (strlen(key) > 199 || strpbrk(key, " \t\r\n"))) return false;
    if (!voice && !key) return true;
    if (!store_deepseek_speech(kind, voice, key)) return false;
    emit_prov_changed(kind == KP_ASR ? "asr" : "tts", "device");
    if (H->changed) H->changed("speech");
    kapi_voice_recheck();
    return true;
}
#define NEEDB(m) do { if (!M(rq, m)) { err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; } } while (0)
static bool r42_put_llm(const char *id, const kapi_req_t *rq, kapi_resp_t *rs, const uint8_t *SK)
{
    int pi = -1; for (int j = 0; j < AI_PRESET_N; j++) if (!strcmp(AI_PRESETS[j].id, id)) pi = j;
    if (pi < 0) { err(rs, 404, "not_found", "没有这个服务商预设", NULL); return true; }
    ai_cfg_t *c = malloc(sizeof *c); if (!c) { err(rs, 500, "internal", "内存不足", NULL); return true; }
    ai_load(c); int i = ai_find_preset(c, id);
    if (M(rq, "DELETE")) {
        if (i < 0) { free(c); err(rs, 404, "not_found", "没有保存这个服务商", NULL); return true; }
        bool was = !strcmp(c->p[i].id, c->def_id); ai_cfg_remove(c, c->p[i].id);
        if (was) { c->def_id[0] = 0; const ai_prov_t *d = ai_cfg_default(c); if (d) cpy(c->def_id, sizeof c->def_id, d->id); }
        bool ok = ai_store(c); memset(c, 0, sizeof *c); free(c);
        if (!ok) { err(rs, 507, "storage_readonly", "写入失败", NULL); return true; }
        prov_changed("llm"); diff_emit("app"); rs_json(rs, 200, prov_view()); return true;
    }
    if (!M(rq, "PUT")) { free(c); err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
    cJSON *b = parse_body(rq, rs, true); if (!b) { free(c); return true; }
    ai_prov_t pv; memset(&pv, 0, sizeof pv);
    if (i >= 0) pv = c->p[i];
    else { cpy(pv.preset, sizeof pv.preset, id); cpy(pv.name, sizeof pv.name, AI_PRESETS[pi].name); cpy(pv.base, sizeof pv.base, AI_PRESETS[pi].base); cpy(pv.model, sizeof pv.model, AI_PRESETS[pi].model); }
    const cJSON *bu = cJSON_GetObjectItem(b, "baseUrl"), *mo = cJSON_GetObjectItem(b, "model"), *ky = cJSON_GetObjectItem(b, "key"), *tl = cJSON_GetObjectItem(b, "tools"), *nm = cJSON_GetObjectItem(b, "name");
    kerr_t e; bool ok = true;
    if (bu) { ok = url_ok(bu); if (!ok) ferr(&e, 400, "bad_value", "baseUrl", "http(s):// 开头，≤ 159"); else { cpy(pv.base, sizeof pv.base, bu->valuestring); size_t n = strlen(pv.base); while (n && pv.base[n - 1] == '/') pv.base[--n] = 0; } }
    if (ok && mo) { ok = str_len(mo, 1, 63); if (!ok) ferr(&e, 400, "bad_value", "model", "1..63"); else cpy(pv.model, sizeof pv.model, mo->valuestring); }
    if (ok && tl) { int k = !cJSON_IsString(tl) ? -1 : !strcmp(tl->valuestring, "auto") ? 0 : !strcmp(tl->valuestring, "on") ? 1 : !strcmp(tl->valuestring, "off") ? 2 : -1;
        ok = k >= 0; if (!ok) ferr(&e, 400, "bad_value", "tools", "auto|on|off"); else { pv.tools = (uint8_t)k; pv.tools_fb = 0; } }
    if (ok && nm) { ok = !strcmp(id, "custom") && cJSON_IsString(nm) && u8valid(nm->valuestring) && u8len(nm->valuestring) >= 1 && u8len(nm->valuestring) <= 20; if (!ok) ferr(&e, 400, "bad_value", "name", "只有 custom 能改名，1..20 字"); else cpy(pv.name, sizeof pv.name, nm->valuestring); }
    if (ok && ky) {
        if (cJSON_IsNull(ky)) pv.key[0] = 0;
        else { char *k2 = s_internal ? NULL : kc_unseal(SK, ky); ok = k2 && strlen(k2) >= 1 && strlen(k2) <= 199 && !strpbrk(k2, " \t\r\n");
            if (!ok) ferr(&e, 400, "bad_value", "key", k2 ? "1..199 字符，无空白" : "解密失败（ks1）"); else cpy(pv.key, sizeof pv.key, k2);
            if (k2) { memset(k2, 0, strlen(k2)); free(k2); } }
    }
    if (ok && !strcmp(id, "custom") && !pv.base[0]) { ok = false; ferr(&e, 400, "bad_value", "baseUrl", "自定义服务商必须填 baseUrl"); }
    cJSON_Delete(b);
    if (!ok) { memset(&pv, 0, sizeof pv); memset(c, 0, sizeof *c); free(c); rs_err(rs, &e, NULL); return true; }
    uint8_t sd[4]; kapi_rand(sd, 4);
    int ni = ai_cfg_upsert(c, &pv, (uint32_t)sd[0] << 24 | sd[1] << 16 | sd[2] << 8 | sd[3]);
    if (ni < 0) { memset(c, 0, sizeof *c); free(c); err(rs, 409, "full", "服务商已满（最多 8 个）", NULL); return true; }
    if (!c->def_id[0] && ai_prov_ready(&c->p[ni])) cpy(c->def_id, sizeof c->def_id, c->p[ni].id);
    bool sv = ai_store(c); memset(&pv, 0, sizeof pv); memset(c, 0, sizeof *c); free(c);
    if (!sv) { err(rs, 507, "storage_readonly", "写入失败", NULL); return true; }
    prov_changed("llm"); diff_emit("app"); rs_json(rs, 200, prov_view()); return true;
}
static bool r42_put_speech(int kind, const char *id, const kapi_req_t *rq, kapi_resp_t *rs, const uint8_t *SK)
{
    int i = kp_speech_index(kind, id);
    if (H->deepseek_speech_only && i >= 0 && i != KP_DEEPSEEK && !M(rq,"DELETE")) { err(rs, 400, "unsupported", "仅支持 DeepSeek", NULL); return true; }
    if (i < 0) { err(rs, 404, "not_found", "没有这个语音服务商", NULL); return true; }
    kp_speech_t *s = malloc(sizeof *s); if (!s) { err(rs, 500, "internal", "内存不足", NULL); return true; }
    if (!sp_load(s)) { free(s); err(rs, 507, "storage_readonly", "语音配置无法读取，已保留原档", NULL); return true; }
    bool *saved = kind == KP_ASR ? &s->a_saved[i] : &s->t_saved[i]; kp_speech_cfg_t *c = kind == KP_ASR ? &s->a[i] : &s->t[i];
    int *act = kind == KP_ASR ? &H->ext->asr_prov : &H->ext->tts_prov;
    if (M(rq, "DELETE")) {
        if (H->deepseek_speech_only && i == KP_DEEPSEEK) {
            free(s);
            if (!store_deepseek_speech(kind, NULL, "")) { err(rs, 507, "storage_readonly", "写入失败", NULL); return true; }
            prov_changed(kind == KP_ASR ? "asr" : "tts"); rs_json(rs, 200, prov_view()); return true;
        }
        if (i == 0 || i == KP_DEEPSEEK) { kp_key_set(kind, id, NULL); }   /* dashscope 只删自己的 Key（之后沿用通义千问的 Key） */
        else if (!*saved) { free(s); err(rs, 404, "not_found", "没有保存这个语音服务商", NULL); return true; }
        else { *saved = false; kp_key_set(kind, id, NULL); const kp_speech_preset_t *P = kind == KP_ASR ? KP_ASR_PRESETS : KP_TTS_PRESETS;
            cpy(c->base, sizeof c->base, P[i].base); cpy(c->model, sizeof c->model, P[i].model); cpy(c->voice, sizeof c->voice, P[i].voice); c->app_id[0] = 0; }
        bool ok = sp_store(s); free(s);
        if (!ok) { err(rs, 507, "storage_readonly", "写入失败", NULL); return true; }
        if (*act == i && i != 0 && i != KP_DEEPSEEK) { *act = KP_DEEPSEEK; if (H->kv) kapi_ext_save(H->ext, H->kv); sp_mirror_active(); diff_emit("app"); if (H->apply) H->apply("voice"); }
        prov_changed(kind == KP_ASR ? "asr" : "tts"); rs_json(rs, 200, prov_view()); return true;
    }
    if (!M(rq, "PUT")) { free(s); err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
    cJSON *b = parse_body(rq, rs, true); if (!b) { free(s); return true; }
    const cJSON *bu = cJSON_GetObjectItem(b, "baseUrl"), *mo = cJSON_GetObjectItem(b, "model"), *vo = cJSON_GetObjectItem(b, "voice"), *ap = cJSON_GetObjectItem(b, "appId"), *ky = cJSON_GetObjectItem(b, "key");
    kerr_t e; bool ok = true; char *k2 = NULL; bool kdel = false;
    /* Android 1.1.2 sends back the displayed model even on key-only edits. */
    if (i == KP_DEEPSEEK && mo && (!cJSON_IsString(mo) || strcmp(mo->valuestring,kind==KP_ASR ? "asr":"tts"))) { ok = false; ferr(&e,400,"bad_value","model","DeepSeek 固定接口"); }
    if (bu) { ok = i == 1 && url_ok(bu); if (!ok) ferr(&e, 400, "bad_value", "baseUrl", i == 1 ? "http(s):// 开头，≤ 159" : "这个服务商不能改地址"); else { cpy(c->base, sizeof c->base, bu->valuestring); size_t n = strlen(c->base); while (n && c->base[n - 1] == '/') c->base[--n] = 0; } }
    char o_stt[sizeof H->ext->v_stt], o_tts[sizeof H->ext->v_tts], o_vo[sizeof H->ext->v_voice];
    memcpy(o_stt, H->ext->v_stt, sizeof o_stt); memcpy(o_tts, H->ext->v_tts, sizeof o_tts); memcpy(o_vo, H->ext->v_voice, sizeof o_vo);
    bool ds_ext = false;   /* r4.3.2：dashscope 的 model / voice 写到 voice.* 设置（按枚举校验），与 PATCH /settings 同一份 */
    if (ok && mo) {
        if (i == 0) { const char *const *L = kind == KP_ASR ? STT_M : TTS_M; int nl = kind == KP_ASR ? 1 : 1; ok = false;
            for (int j = 0; j < nl; j++) if (cJSON_IsString(mo) && !strcmp(mo->valuestring, L[j])) ok = true;
            if (!ok) ferr(&e, 400, "bad_value", "model", "dashscope 模型见 capabilities.enums voice.sttModel / ttsModel");
            else { if (kind == KP_ASR) cpy(H->ext->v_stt, sizeof H->ext->v_stt, mo->valuestring); else cpy(H->ext->v_tts, sizeof H->ext->v_tts, mo->valuestring); ds_ext = true; } }
        else { ok = str_len(mo, 1, 63); if (!ok) ferr(&e, 400, "bad_value", "model", "1..63"); else cpy(c->model, sizeof c->model, mo->valuestring); }
    }
    if (ok && vo) {
        if (kind != KP_TTS) { ok = false; ferr(&e, 400, "bad_value", "voice", "只有 TTS"); }
        else if (i == 0) { ok = false; for (int j = 0; j < 6; j++) if (cJSON_IsString(vo) && !strcmp(vo->valuestring, TTS_V[j])) ok = true;
            if (!ok) ferr(&e, 400, "bad_value", "voice", "dashscope 音色见 capabilities.enums voice.ttsVoice"); else { cpy(H->ext->v_voice, sizeof H->ext->v_voice, vo->valuestring); ds_ext = true; } }
        else { ok = str_len(vo, 1, 63) && (i != KP_DEEPSEEK || deepseek_voice_ok(vo->valuestring)); if (!ok) ferr(&e, 400, "bad_value", "voice", "1..63"); else cpy(c->voice, sizeof c->voice, vo->valuestring); }
    }
    if (ok && ap) { ok = i == 2 && str_len(ap, 1, 32); if (!ok) ferr(&e, 400, "bad_value", "appId", "1..32（只有火山引擎）"); else cpy(c->app_id, sizeof c->app_id, ap->valuestring); }
    if (ok && ky) {
        if (cJSON_IsNull(ky)) kdel = true;
        else { k2 = s_internal ? NULL : kc_unseal(SK, ky); ok = k2 && strlen(k2) >= 1 && strlen(k2) <= 199 && !strpbrk(k2, " \t\r\n");
            if (!ok) { ferr(&e, 400, "bad_value", "key", k2 ? "1..199 字符，无空白" : "解密失败（ks1）"); if (k2) { memset(k2, 0, strlen(k2)); free(k2); k2 = NULL; } } }
    }
    bool update_voice = vo != NULL;
    cJSON_Delete(b);
    if (!ok) { memcpy(H->ext->v_stt, o_stt, sizeof o_stt); memcpy(H->ext->v_tts, o_tts, sizeof o_tts); memcpy(H->ext->v_voice, o_vo, sizeof o_vo); free(s); rs_err(rs, &e, NULL); return true; }
    if (H->deepseek_speech_only && i == KP_DEEPSEEK) {
        char voice[sizeof c->voice];
        if (update_voice) cpy(voice, sizeof voice, c->voice);
        free(s);
        bool sv = store_deepseek_speech(kind, update_voice ? voice : NULL, kdel ? "" : k2);
        if (k2) { memset(k2, 0, strlen(k2)); free(k2); }
        if (!sv) { err(rs, 507, "storage_readonly", "写入失败", NULL); return true; }
        prov_changed(kind == KP_ASR ? "asr" : "tts"); rs_json(rs, 200, prov_view()); return true;
    }
    *saved = true;
    bool sv = sp_store(s);
    if (sv && k2) sv = kp_key_set(kind, id, k2);
    if (sv && kdel) kp_key_set(kind, id, NULL);
    if (k2) { memset(k2, 0, strlen(k2)); free(k2); }
    free(s);
    if (!sv) { err(rs, 507, "storage_readonly", "写入失败", NULL); return true; }
    bool ext_dirty = ds_ext;
    /* r4.3.2：当前服务商没配好而这个已就绪 → 自动设为当前（App 只 PUT 不 PATCH 时设备照旧用 dashscope 的问题） */
    if (*act != i) {
        ai_cfg_t *ac = malloc(sizeof *ac); kp_speech_t *s2 = malloc(sizeof *s2);
        if (ac && s2) {
            ai_load(ac); sp_load(s2); char k[200], kf[16];
            bool cur_ok = kp_speech_ready(s2, ac, kind, kp_speech_id(kind, *act), k, sizeof k, kf, sizeof kf);
            if (*act == 0) cur_ok = kp_ds_key(ac, k, sizeof k);
            bool me_ok = kp_speech_ready(s2, ac, kind, id, k, sizeof k, kf, sizeof kf); memset(k, 0, sizeof k);
            if (!cur_ok && me_ok) { *act = i; ext_dirty = true; }
            memset(ac, 0, sizeof *ac);
        }
        free(ac); free(s2);
    }
    if (ext_dirty && H->kv) { kapi_ext_save(H->ext, H->kv); sp_mirror_active(); diff_emit(s_internal ? "device" : "app"); if (H->apply) H->apply("voice"); }
    prov_changed(kind == KP_ASR ? "asr" : "tts"); rs_json(rs, 200, prov_view()); return true;
}

/* ---------- r4.2 正式 OTA：更新源、检查、安装（设备拉取；App 直推仍是 /ota/begin…） ---------- */
const char *kapi_ota_url(void)
{
    const char *custom = H && H->set ? H->set->ota_url : NULL;
    /* Normalize the exact mobile bridge used to select CDN on older firmware. */
    return !custom || !*custom || !strcmp(custom, KOBI_OTA_DEFAULT_URL "?kobi-source=cdn")
           ? KOBI_OTA_DEFAULT_URL : custom;
}
static bool ota_url_ok(const char *u) { size_t n = u ? strlen(u) : 0; return n > 8 && n < sizeof(((kobi_settings_t *)0)->ota_url) && !strncmp(u, "https://", 8) && !strpbrk(u, " \r\n\"<>"); }
static void ota_src_view(cJSON *o)
{
    cJSON_AddStringToObject(o, "url", kapi_ota_url()); cJSON_AddStringToObject(o, "default", KOBI_OTA_DEFAULT_URL); cJSON_AddStringToObject(o, "sourcePage", KOBI_OTA_SOURCE_PAGE);
    cJSON_AddBoolToObject(o, "placeholder", false);
    cJSON_AddBoolToObject(o, "isDefault", !strcmp(kapi_ota_url(), KOBI_OTA_DEFAULT_URL));
    cJSON_AddNumberToObject(o, "secureVersion", KOBI_SECURE_VERSION); cJSON_AddStringToObject(o, "ptab", KOBI_PTAB_ID); cJSON_AddStringToObject(o, "fw", KOBI_FW_VERSION);
}
static bool r42_ota(const kapi_req_t *rq, kapi_resp_t *rs, const char *r)
{
    if (!strcmp(r, "source")) {
        if (!strcmp(rq->method, "GET")) { cJSON *o = cJSON_CreateObject(); ota_src_view(o); rs_json(rs, 200, o); return true; }
        NEEDB("PUT"); cJSON *b = parse_body(rq, rs, false); if (!b) return true;
        const cJSON *u = cJSON_GetObjectItem(b, "url");
        char prior[sizeof(((kobi_settings_t*)0)->ota_url)]="";
        if (H->set) cpy(prior,sizeof prior,H->set->ota_url);
        if (cJSON_IsNull(u)) { if (H->set) H->set->ota_url[0] = 0; }
        else if (!cJSON_IsString(u) || !ota_url_ok(u->valuestring)) { cJSON_Delete(b); err(rs, 400, "bad_value", "更新源必须是 https:// 地址（≤159 字节），或 null 恢复默认", "url"); return true; }
        else if (H->set) cpy(H->set->ota_url, sizeof H->set->ota_url, u->valuestring);
        cJSON_Delete(b);
        if (H->set && H->kv) {
            uint32_t failures=kv_failures(H->kv);
            H->kv->set_str("ota_url",H->set->ota_url);
            if (H->kv->commit) H->kv->commit();
            if (kv_failures(H->kv)!=failures) {
                cpy(H->set->ota_url,sizeof H->set->ota_url,prior);
                err(rs,507,"storage_error","更新源写入失败",NULL); return true;
            }
        }
        if (H->apply) H->apply("ota");
        cJSON *o = cJSON_CreateObject(); ota_src_view(o); kapi_emit("ota.source", cJSON_Duplicate(o, true)); rs_json(rs, 200, o); return true;
    }
    if (!strcmp(r, "check")) {
        NEEDB("POST");
        if (tk_active("ota_check") || tk_active("ota_install") || s_ota.on) { err(rs, 409, "busy", "正在检查或升级", NULL); return true; }
        int st = H->ota_pull_check ? H->ota_pull_check(kapi_ota_url()) : 501;
        if (st == 501) { err(rs, 501, "not_supported", "设备不支持", NULL); return true; }
        if (st) { err(rs, 409, "busy", "设备忙", NULL); return true; }
        task_t *t = tk_new("ota_check"); tk_set(t, TK_RUNNING, NULL, NULL);
        cJSON *o = cJSON_CreateObject(); tk_attach(o, t); rs_json(rs, 202, o); return true;
    }
    if (!strcmp(r, "install")) {
        NEEDB("POST");
        if (tk_active("ota_check") || tk_active("ota_install") || s_ota.on) { err(rs, 409, "busy", "正在检查或升级", NULL); return true; }
        if (!H->ota_pull_install) { err(rs, 501, "not_supported", "设备不支持", NULL); return true; }
        task_t *t = tk_new("ota_install"); t->deadline = NOW() + TK_CONFIRM_SEC; tk_set(t, TK_AWAIT, NULL, NULL);
        if (H->confirm_request) H->confirm_request(t->id, t->kind, "App 请求从更新源下载并安装新固件");
        cJSON *o = cJSON_CreateObject(); tk_attach(o, t); rs_json(rs, 202, o); return true;
    }
    return false;
}
static void r42_ota_confirmed(task_t *t)
{
    int st = H->ota_pull_install ? H->ota_pull_install() : 501;
    if (st) { tk_set(t, TK_FAIL, st == 412 ? "not_checked" : "busy", st == 412 ? "请先检查更新（没有检查通过的新版本）" : "设备忙"); return; }
    t->prog = 0; tk_set(t, TK_RUNNING, NULL, NULL);
}
void kapi_ota_pull_progress(int stage, int pct, const char *msg)
{
    task_t *t = tk_active("ota_install");
    cJSON *e = cJSON_CreateObject(); cJSON_AddStringToObject(e, "source", "pull");
    cJSON_AddStringToObject(e, "state", stage == 1 ? "downloading" : stage == 2 ? "rebooting" : "failed"); cJSON_AddNumberToObject(e, "pct", pct); cJSON_AddStringToObject(e, "msg", msg ? msg : "");
    kapi_emit("ota", e);
    if (!t) return;
    if (stage == 1) { int pr = pct * 95 / 100; bool step = pr / 25 != t->prog / 25; t->prog = pr; if (step) tk_set(t, TK_RUNNING, NULL, NULL); }
    else if (stage == 2) { t->prog = 100; cJSON_Delete(t->result); t->result = cJSON_CreateObject(); cJSON_AddTrueToObject(t->result, "rebooting"); tk_set(t, TK_OK, NULL, NULL); }
    else tk_set(t, TK_FAIL, "install_failed", msg);
}

static bool route_r42(const kapi_req_t *rq, kapi_resp_t *rs, const char *p, const uint8_t *SK)
{
    const char *r;
    if (!strcmp(p, "/api/v1/diag")) { NEEDB("GET"); cJSON *o = cJSON_CreateObject(); if (H->diag_get) H->diag_get(o); else cJSON_AddNumberToObject(o, "v", 1); rs_json(rs, 200, o); return true; }
    if (!strncmp(p, "/api/v1/ota/", 12) && r42_ota(rq, rs, p + 12)) return true;
    if (strncmp(p, "/api/v1/tools", 13) && strncmp(p, "/api/v1/env", 11) && strncmp(p, "/api/v1/bubbles", 15) && strncmp(p, "/api/v1/providers", 17)) return false;
    /* ---- 工具 ---- */
    if (!strcmp(p, "/api/v1/tools")) { NEEDB("GET"); cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "rev", KTOOLS_REV); cJSON_AddItemToObject(o, "items", ktools_list_json()); rs_json(rs, 200, o); return true; }
    if (!strcmp(p, "/api/v1/tools/call")) {
        NEEDB("POST"); cJSON *b = parse_body(rq, rs, true); if (!b) return true;
        const char *nm = gstr(b, "name"); cJSON *a = cJSON_GetObjectItem(b, "args");
        if (!nm) { cJSON_Delete(b); err(rs, 400, "bad_value", "需要工具名", "name"); return true; }
        if (a && !cJSON_IsObject(a)) { cJSON_Delete(b); err(rs, 400, "bad_args", "args 必须是对象", "args"); return true; }
        char *aj = a ? cJSON_PrintUnformatted(a) : NULL, *res = NULL, kid[12];
        kt_status_t st = ktools_call(s_internal ? KT_BY_AI : KT_BY_APP, nm, aj, &res, kid);
        free(aj); cJSON_Delete(b);
        cJSON *rj = res ? cJSON_Parse(res) : NULL; free(res);
        if (st == KT_E_UNKNOWN) { cJSON_Delete(rj); err(rs, 404, "unknown_tool", "没有这个工具", NULL); return true; }
        if (st == KT_E_FORBIDDEN) { cJSON_Delete(rj); err(rs, 403, "forbidden", "这个工具不对 App 开放", NULL); return true; }
        if (st == KT_E_BUSY) { cJSON_Delete(rj); err(rs, 409, "busy", "已有一个操作在等待机身确认", NULL); return true; }
        if (st == KT_E_ARGS) { const char *f = gstr(rj, "field"), *m = gstr(rj, "message"); char fb[32], mb[96]; cpy(fb, sizeof fb, f); cpy(mb, sizeof mb, m ? m : "参数不合法"); cJSON_Delete(rj); err(rs, 400, "bad_args", mb, fb); return true; }
        if (st == KT_AWAIT) {
            cJSON *o = cJSON_CreateObject(); cJSON_AddFalseToObject(o, "ok"); cJSON_AddStringToObject(o, "status", "awaiting_confirm");
            task_t *t = tmap_task(kid); tk_attach(o, t); cJSON_Delete(rj); rs_json(rs, 202, o); return true;
        }
        cJSON *o = cJSON_CreateObject(); cJSON_AddBoolToObject(o, "ok", cJSON_IsTrue(cJSON_GetObjectItem(rj, "ok")));
        cJSON_AddItemToObject(o, "result", rj ? rj : cJSON_CreateNull()); rs_json(rs, 200, o); return true;
    }
    /* ---- 温湿度 ---- */
    if (!strcmp(p, "/api/v1/env")) { NEEDB("GET"); rs_json(rs, 200, kenv_json()); return true; }
    if (!strcmp(p, "/api/v1/env/history")) {
        NEEDB("GET"); char hv[8]; long h = 24;
        if (qget(rq->query, "hours", hv, sizeof hv) && (!parse_int(hv, &h) || h < 1 || h > 24)) { err(rs, 400, "bad_value", "1..24", "hours"); return true; }
        rs_json(rs, 200, kenv_history_json((int)h)); return true;
    }
    /* ---- 气泡 ---- */
    if (seg(p, "/api/v1/bubbles", &r)) {
        if (!r) {
            if (M(rq, "GET")) { rs_json(rs, 200, kbub_json()); return true; }
            NEEDB("POST"); cJSON *b = parse_body(rq, rs, true); if (!b) return true;
            const cJSON *tx = cJSON_GetObjectItem(b, "text"), *tl = cJSON_GetObjectItem(b, "ttl"), *im = cJSON_GetObjectItem(b, "important"), *ac = cJSON_GetObjectItem(b, "action");
            const char *pg = gstr(ac, "page");
            static const char *const PG[] = {"clock", "alarms", "weather", "notes", "timer", "calendar", "calc", "pomo", "draw", "vmemo", "env", "settings"};
            if (!str_ok(tx, 1, KB_TEXT_MAX, KB_TEXT_MAX * 4 + 1) || strpbrk(tx->valuestring, "\r\n")) { cJSON_Delete(b); err(rs, 400, "bad_value", "1..60 字，不能有换行", "text"); return true; }
            if (tl && (!cJSON_IsNumber(tl) || tl->valuedouble != (int)tl->valuedouble || tl->valueint < 4 || tl->valueint > 30)) { cJSON_Delete(b); err(rs, 400, "bad_value", "4..30 秒", "ttl"); return true; }
            if (im && !cJSON_IsBool(im)) { cJSON_Delete(b); err(rs, 400, "bad_value", "true/false", "important"); return true; }
            if (ac && !(cJSON_IsObject(ac) && pg && sidx(PG, 12, pg) >= 0)) { cJSON_Delete(b); err(rs, 400, "bad_value", "{page} 取值同 open_page", "action"); return true; }
            char why[16]; bool q = false;
            const kb_item_t *it = kbub_post2(KB_SRC_APP, tx->valuestring, tl ? tl->valueint : 8, cJSON_IsTrue(im), pg, why, sizeof why, &q);
            cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "id", it ? it->id : "");
            cJSON_AddBoolToObject(o, "shown", it && !why[0]); cJSON_AddBoolToObject(o, "queued", q);
            if (why[0]) cJSON_AddStringToObject(o, "reason", why); else cJSON_AddNullToObject(o, "reason");
            cJSON_Delete(b); rs_json(rs, 200, o); return true;
        }
        NEEDB("DELETE"); char id[16]; cpy(id, sizeof id, r);
        if (!kbub_dismiss(id, KB_DISMISSED, "api")) { err(rs, 404, "not_found", "这个气泡已经结束", NULL); return true; }
        rs_json(rs, 200, ok_obj()); return true;
    }
    /* ---- 供应商 ---- */
    if (!strcmp(p, "/api/v1/providers")) {
        if (M(rq, "GET")) { rs_json(rs, 200, prov_view()); return true; }
        NEEDB("PATCH"); cJSON *b = parse_body(rq, rs, true); if (!b) return true;
        const char *l = gstr(b, "llm"), *a = gstr(b, "asr"), *t = gstr(b, "tts"); const cJSON *it;
        cJSON_ArrayForEach(it, b) if (strcmp(it->string, "llm") && strcmp(it->string, "asr") && strcmp(it->string, "tts")) { char f[32]; cpy(f, sizeof f, it->string); cJSON_Delete(b); err(rs, 400, "unknown_field", "只能是 llm / asr / tts", f); return true; }
        ai_cfg_t *c = malloc(sizeof *c); kp_speech_t *s = malloc(sizeof *s); if (!c || !s) { free(c); free(s); cJSON_Delete(b); err(rs, 500, "internal", "内存不足", NULL); return true; }
        ai_load(c); sp_load(s); const char *bad = NULL; char key[200], kf[16];
        int li = -1, ai = -1, ti = -1;
        if (cJSON_GetObjectItem(b, "llm")) { li = l ? ai_find_preset(c, l) : -1; if (li < 0 || !ai_prov_ready(&c->p[li])) bad = "llm"; }
        if (!bad && cJSON_GetObjectItem(b, "asr")) { ai = kp_speech_index(KP_ASR, a); if (ai < 0 || (H->deepseek_speech_only && ai != KP_DEEPSEEK) || !kp_speech_ready(s, c, KP_ASR, a, key, sizeof key, kf, sizeof kf)) bad = "asr"; }
        if (!bad && cJSON_GetObjectItem(b, "tts")) { ti = kp_speech_index(KP_TTS, t); if (ti < 0 || (H->deepseek_speech_only && ti != KP_DEEPSEEK) || !kp_speech_ready(s, c, KP_TTS, t, key, sizeof key, kf, sizeof kf)) bad = "tts"; }
        memset(key, 0, sizeof key); cJSON_Delete(b);
        if (bad) { memset(c, 0, sizeof *c); free(c); free(s); err(rs, 409, "not_configured", "目标服务商还没配好", bad); return true; }
        if (li >= 0) { cpy(c->def_id, sizeof c->def_id, c->p[li].id); ai_store(c); prov_changed("llm"); }
        if (ai >= 0) H->ext->asr_prov = ai;
        if (ti >= 0) H->ext->tts_prov = ti;
        if ((ai >= 0 || ti >= 0) && H->kv) kapi_ext_save(H->ext, H->kv);
        if (ai >= 0 || ti >= 0) sp_mirror_active();   /* r4.3.2：speech.json 只做镜像 */
        if (ai >= 0 || ti >= 0) { prov_changed(ai >= 0 ? "asr" : "tts"); if (H->apply) H->apply("voice"); }
        memset(c, 0, sizeof *c); free(c); free(s);
        diff_emit(s_internal ? "ai" : "app"); rs_json(rs, 200, prov_view()); return true;
    }
    if (!strcmp(p, "/api/v1/providers/test")) {
        NEEDB("POST"); cJSON *b = parse_body(rq, rs, false); if (!b) return true;
        const char *k = gstr(b, "kind"), *id = gstr(b, "id"); int kind = k ? (!strcmp(k, "llm") ? KP_LLM : !strcmp(k, "asr") ? KP_ASR : !strcmp(k, "tts") ? KP_TTS : -1) : -1;
        if (kind < 0) { cJSON_Delete(b); err(rs, 400, "bad_value", "llm|asr|tts", "kind"); return true; }
        char idb[16]; cpy(idb, sizeof idb, id); cJSON_Delete(b);
        if (tk_active("provider_test")) { err(rs, 409, "busy", "正在测试", NULL); return true; }
        int st = H->provider_test ? H->provider_test(kind, idb[0] ? idb : NULL) : 409;
        if (st == 404) { err(rs, 404, "not_found", "没有保存这个服务商", NULL); return true; }
        if (st) { err(rs, 409, st == 412 ? "not_configured" : "busy", st == 412 ? "未配置" : "正在测试", NULL); return true; }
        task_t *t = tk_new("provider_test"); tk_set(t, TK_RUNNING, NULL, NULL);
        cJSON *o = cJSON_CreateObject(); tk_attach(o, t); rs_json(rs, 202, o); return true;
    }
    if (seg(p, "/api/v1/providers", &r) && r) {
        char kd[8] = "", id[16] = ""; const char *sl = strchr(r, '/');
        if (!sl || sl - r >= (long)sizeof kd || strchr(sl + 1, '/')) { err(rs, 404, "not_found", "路径 /providers/{llm|asr|tts}/{id}", NULL); return true; }
        memcpy(kd, r, sl - r); kd[sl - r] = 0; cpy(id, sizeof id, sl + 1);
        if (!strcmp(kd, "llm")) return r42_put_llm(id, rq, rs, SK);
        if (!strcmp(kd, "asr")) return r42_put_speech(KP_ASR, id, rq, rs, SK);
        if (!strcmp(kd, "tts")) return r42_put_speech(KP_TTS, id, rq, rs, SK);
        err(rs, 404, "not_found", "类别只能是 llm / asr / tts", NULL); return true;
    }
    err(rs, 404, "not_found", "没有这个接口", NULL); return true;
}
