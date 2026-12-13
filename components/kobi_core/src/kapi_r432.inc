/* r4.3.2（协议 v1.3 纯增量）：语音就绪统一判定、/voice/status、/config 统一读回、/time 对时；
 * 语音服务商「当前」唯一真相 = NVS x_asr / x_tts（H->ext->asr_prov / tts_prov），speech.json 的 asr/tts 只做镜像。
 * 契约：/workspace/work/kobi-voice-cfg-contract.md、kobi-settings-contract.md；protocol/CHANGES-r4.3.2.md */

/* 返回 NULL = 就绪；否则缺的项（见 kp_voice_missing） */
const char *kapi_voice_missing(void)
{
    if (!H || !H->ext) return "chat";
    ai_cfg_t *c = malloc(sizeof *c); kp_speech_t *s = malloc(sizeof *s);
    if (!c || !s) { free(c); free(s); return "chat"; }
    ai_load(c); sp_load(s);
    kp_voice_sel_t v = {H->ext->v_mode, H->ext->v_stt, H->ext->v_tts, H->ext->v_voice, H->ext->v_rtm, H->ext->asr_prov, H->ext->tts_prov};
    const char *m = kp_voice_missing(&v, s, c);
    memset(c, 0, sizeof *c); free(c); free(s);
    return m;
}
static cJSON *voice_status_json(void)
{
    const char *m = kapi_voice_missing();
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ready", m == NULL);
    if (m) cJSON_AddStringToObject(o, "missing", m); else cJSON_AddNullToObject(o, "missing");
    cJSON_AddStringToObject(o, "mode", H->ext->v_mode ? "realtime" : "pipeline");
    ai_cfg_t *c = malloc(sizeof *c); kp_speech_t *s = malloc(sizeof *s);
    if (c && s) {
        ai_load(c); sp_load(s); char k[200], kf[16];
        for (int kind = KP_ASR; kind <= KP_TTS; kind++) {
            int idx = kind == KP_ASR ? H->ext->asr_prov : H->ext->tts_prov; const char *id = kp_speech_id(kind, idx);
            cJSON *x = cJSON_AddObjectToObject(o, kind == KP_ASR ? "asr" : "tts"); cJSON_AddStringToObject(x, "id", id);
            bool r = kp_speech_ready(s, c, kind, id, k, sizeof k, kf, sizeof kf); memset(k, 0, sizeof k);
            if (idx == 0) r = kp_ds_key(c, k, sizeof k) && (kind == KP_ASR ? H->ext->v_stt[0] : (H->ext->v_tts[0] && H->ext->v_voice[0])); memset(k, 0, sizeof k);
            cJSON_AddBoolToObject(x, "ready", r);
        }
        const ai_prov_t *d = ai_cfg_default(c); cJSON *l = cJSON_AddObjectToObject(o, "llm");
        cJSON_AddStringToObject(l, "id", d ? d->preset : ""); cJSON_AddBoolToObject(l, "ready", d && ai_prov_ready(d));
        memset(c, 0, sizeof *c);
    }
    free(c); free(s);
    cJSON_AddStringToObject(o, "mic", H->mic_state ? H->mic_state() : "unknown");
    return o;
}
/* 就绪状态变化时推一次 voice.ready（首次调用只记录，不推） */
static int s_vready = -1;
void kapi_voice_recheck(void)
{
    if (!H || !H->ext) return;
    const char *m = kapi_voice_missing(); int now = m == NULL;
    if (s_vready >= 0 && now != s_vready) {
        cJSON *d = cJSON_CreateObject(); cJSON_AddBoolToObject(d, "ready", now);
        if (m) cJSON_AddStringToObject(d, "missing", m); else cJSON_AddNullToObject(d, "missing");
        kapi_emit("voice.ready", d);
    }
    s_vready = now;
}
/* 当前服务商写入 NVS 后镜像到 speech.json（旧固件回退时仍一致；设备运行时不读它） */
static void sp_mirror_active(void)
{
    kp_speech_t *s = malloc(sizeof *s); if (!s) return;
    if (!sp_load(s)) { free(s); return; }    /* 损坏原档不覆盖 */
    const char *a = kp_speech_id(KP_ASR, H->ext->asr_prov), *t = kp_speech_id(KP_TTS, H->ext->tts_prov);
    if (strcmp(s->asr, a) || strcmp(s->tts, t)) { cpy(s->asr, sizeof s->asr, a); cpy(s->tts, sizeof s->tts, t); sp_store(s); }
    free(s);
}
/* 升级迁移（开机一次）：NVS 从没写过 x_asr / x_tts 时采用 speech.json 里设备设置页选的值 */
void kapi_voice_migrate(void)
{
    if (!H || !H->ext || !H->kv) return;
    if (H->deepseek_speech_only) {
        if (H->ext->v_mode || H->ext->asr_prov != KP_DEEPSEEK || H->ext->tts_prov != KP_DEEPSEEK) {
            H->ext->v_mode = 0;
            H->ext->asr_prov = H->ext->tts_prov = KP_DEEPSEEK;
            kapi_ext_save(H->ext, H->kv);
            diff_emit("device");
        }
        sp_mirror_active();
        s_vready = -1;
        kapi_voice_recheck();
        return;
    }
    kp_speech_t *s = malloc(sizeof *s); if (!s) return;
    sp_load(s); bool ch = false;
    if (H->kv->get_i32("x_asr", -1) < 0) { int i = kp_speech_index(KP_ASR, s->asr); if (i > 0) { H->ext->asr_prov = i; ch = true; } }
    if (H->kv->get_i32("x_tts", -1) < 0) { int i = kp_speech_index(KP_TTS, s->tts); if (i > 0) { H->ext->tts_prov = i; ch = true; } }
    /* Old firmware persisted default zero even on unrelated settings saves. Keep usable DashScope installations. */
    if (!H->kv->get_i32("x_sp433", 0)) {
        ai_cfg_t *a = calloc(1,sizeof *a);
        if (a) {
            ai_load(a); char key[200];
            if (!kp_ds_key(a,key,sizeof key)) {
                if (!H->ext->asr_prov) { H->ext->asr_prov = KP_DEEPSEEK; ch = true; }
                if (!H->ext->tts_prov) { H->ext->tts_prov = KP_DEEPSEEK; ch = true; }
            }
            memset(key,0,sizeof key); memset(a,0,sizeof *a); free(a);
            H->kv->set_i32("x_sp433",1); H->kv->commit();
        }
    }
    free(s);
    if (ch) kapi_ext_save(H->ext, H->kv);
    s_vready = -1; kapi_voice_recheck();
}
static void time_json(cJSON *o)
{
    cJSON_AddNumberToObject(o, "now", (double)NOW());
    cJSON_AddStringToObject(o, "tz", KAPI_TZ_ID[H->ext->tz_idx >= 0 && H->ext->tz_idx < KAPI_TZ_N ? H->ext->tz_idx : 0]);
    cJSON_AddBoolToObject(o, "ntp", H->ext->ntp);
    cJSON_AddBoolToObject(o, "synced", H->time_synced ? H->time_synced() : NOW() > 1704067200);
}
void kapi_time_changed(const char *source)
{
    if (!H) return;
    cJSON *d = cJSON_CreateObject(); time_json(d); cJSON_AddStringToObject(d, "source", source ? source : "device"); kapi_emit("time.changed", d);
}
static bool route_r432(const kapi_req_t *rq, kapi_resp_t *rs, const char *p)
{
    if (!strcmp(p, "/api/v1/voice/status")) { NEEDB("GET"); rs_json(rs, 200, voice_status_json()); return true; }
    if (!strcmp(p, "/api/v1/time")) {
        if (M(rq, "GET")) { cJSON *o = cJSON_CreateObject(); time_json(o); rs_json(rs, 200, o); return true; }
        NEEDB("POST"); cJSON *b = parse_body(rq, rs, true); if (!b) return true;
        const cJSON *n = cJSON_GetObjectItem(b, "now"); const cJSON *it;
        cJSON_ArrayForEach(it, b) if (strcmp(it->string, "now")) { char f[32]; cpy(f, sizeof f, it->string); cJSON_Delete(b); err(rs, 400, "unknown_field", "只能是 now", f); return true; }
        if (!cJSON_IsNumber(n) || n->valuedouble < 1704067200.0 || n->valuedouble > 4102444799.0) { cJSON_Delete(b); err(rs, 400, "bad_value", "Unix 秒，2024-01-01..2099-12-31", "now"); return true; }
        int64_t t = (int64_t)n->valuedouble; cJSON_Delete(b);
        int64_t d = t - NOW(); if (d < 0) d = -d;
        if (d >= 2) { if (!H->time_set || !H->time_set(t)) { err(rs, 503, "unavailable", "设备不能设置时间", NULL); return true; } kapi_time_changed(s_internal ? "device" : "app"); }
        cJSON *o = cJSON_CreateObject(); time_json(o); cJSON_AddBoolToObject(o, "changed", d >= 2); rs_json(rs, 200, o); return true;
    }
    if (!strcmp(p, "/api/v1/config")) {
        NEEDB("GET");
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "proto", s_v13 ? "1.3" : s_v12 ? "1.2" : "1.1");
        cJSON_AddNumberToObject(o, "rev", s_rev); cJSON_AddNumberToObject(o, "cfgSeq", s_seq);
        cJSON *st = cJSON_Duplicate(s_snap, true); v12_filter(st); cJSON_AddItemToObject(o, "settings", st);
        cJSON_AddItemToObject(o, "providers", prov_view());
        cJSON_AddItemToObject(o, "voice", voice_status_json());
        cJSON *w = cJSON_AddObjectToObject(o, "wifi"); if (H->wifi_get) H->wifi_get(w);
        cJSON *t = cJSON_AddObjectToObject(o, "time"); time_json(t);
        cJSON *wx = cJSON_AddObjectToObject(o, "weather"); cJSON *ws = cJSON_GetObjectItem(st, "weather");
        if (ws) { cJSON *ci = cJSON_GetObjectItem(ws, "city"), *un = cJSON_GetObjectItem(ws, "unit"); if (ci) cJSON_AddItemToObject(wx, "city", cJSON_Duplicate(ci, true)); if (un) cJSON_AddItemToObject(wx, "unit", cJSON_Duplicate(un, true)); }
        rs_json(rs, 200, o); return true;
    }
    return false;
}
