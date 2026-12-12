/* r3：Wi-Fi 退避重连与多网络、请求序号、按住说话、BLE 配对终态、配网表单、OTA 元数据 */
#include "kobi_r3.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>

/* ---------------- Wi-Fi 退避 ---------------- */
void wr_init(wr_t *w) { memset(w, 0, sizeof *w); w->st = WR_OFF; }
uint32_t wr_backoff_ms(int a)
{
    static const uint32_t T[] = {1000, 2000, 4000, 8000, 16000, 32000, 60000};
    if (a < 0) a = 0;
    return a < 7 ? T[a] : 60000;
}
static bool do_connect(wr_t *w) { w->st = WR_CONNECTING; w->connects++; return true; }
bool wr_start(wr_t *w, bool has_cfg, uint32_t now)
{
    (void)now;
    w->want = has_cfg; w->attempt = 0;
    if (!has_cfg) { w->st = WR_IDLE; return false; }
    return do_connect(w);
}
bool wr_disconnected(wr_t *w, uint32_t now)
{
    if (!w->want || w->st == WR_OFF) return false;
    if (w->st == WR_CONNECTED) { w->attempt = 0; return do_connect(w); }   /* 刚掉线：立即重连一次 */
    w->st = WR_WAIT; w->next_at = now + wr_backoff_ms(w->attempt); w->attempt++;
    return false;
}
void wr_got_ip(wr_t *w) { w->st = WR_CONNECTED; w->attempt = 0; }
void wr_stop(wr_t *w) { w->want = false; w->st = WR_OFF; w->attempt = 0; }
bool wr_tick(wr_t *w, uint32_t now)
{
    if (w->st != WR_WAIT || !w->want) return false;
    if ((int32_t)(now - w->next_at) >= 0) return do_connect(w);
    return false;
}

/* ---------------- 已存网络 ---------------- */
void wl_init(wl_list_t *l) { memset(l, 0, sizeof *l); }
const wl_net_t *wl_find(const wl_list_t *l, const char *ssid) { for (int i = 0; i < l->cnt; i++) if (!strcmp(l->n[i].ssid, ssid)) return &l->n[i]; return NULL; }
bool wl_forget(wl_list_t *l, const char *ssid)
{
    for (int i = 0; i < l->cnt; i++) if (!strcmp(l->n[i].ssid, ssid)) { memmove(&l->n[i], &l->n[i + 1], sizeof(wl_net_t) * (l->cnt - i - 1)); l->cnt--; return true; }
    return false;
}
void wl_commit(wl_list_t *l, const char *ssid, const char *pass)
{
    wl_forget(l, ssid);
    if (l->cnt == WL_MAX) l->cnt--;
    memmove(&l->n[1], &l->n[0], sizeof(wl_net_t) * l->cnt);
    snprintf(l->n[0].ssid, sizeof l->n[0].ssid, "%s", ssid); snprintf(l->n[0].pass, sizeof l->n[0].pass, "%s", pass ? pass : "");
    l->cnt++;
}
char *wl_to_json(const wl_list_t *l)
{
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < l->cnt; i++) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "s", l->n[i].ssid); cJSON_AddStringToObject(o, "p", l->n[i].pass); cJSON_AddItemToArray(a, o); }
    char *s = cJSON_PrintUnformatted(a); cJSON_Delete(a); return s;
}
bool wl_from_json(wl_list_t *l, const char *json)
{
    wl_init(l);
    cJSON *a = cJSON_Parse(json), *o; if (!cJSON_IsArray(a)) { cJSON_Delete(a); return false; }
    cJSON_ArrayForEach(o, a) {
        cJSON *s = cJSON_GetObjectItem(o, "s"), *p = cJSON_GetObjectItem(o, "p");
        if (!cJSON_IsString(s) || !s->valuestring[0] || l->cnt >= WL_MAX) continue;
        snprintf(l->n[l->cnt].ssid, 33, "%s", s->valuestring); snprintf(l->n[l->cnt].pass, 65, "%s", cJSON_IsString(p) ? p->valuestring : ""); l->cnt++;
    }
    cJSON_Delete(a); return true;
}

/* ---------------- 请求序号 ---------------- */
void rq_init(rq_reg_t *r) { memset(r, 0, sizeof *r); r->next = 1; }
uint32_t rq_begin(rq_reg_t *r)
{
    uint32_t id = r->next++; if (!r->next) r->next = 1;
    int slot = -1;
    for (int i = 0; i < RQ_SLOTS; i++) if (!r->id[i]) { slot = i; break; }
    if (slot < 0) {   /* 都在途：挤掉最旧的（视为已取消） */
        slot = 0; for (int i = 1; i < RQ_SLOTS; i++) if (r->id[i] < r->id[slot]) slot = i;
    }
    r->id[slot] = id; r->cancel[slot] = false;
    return id;
}
static int rq_slot(const rq_reg_t *r, uint32_t id) { for (int i = 0; i < RQ_SLOTS; i++) if (id && r->id[i] == id) return i; return -1; }
void rq_cancel(rq_reg_t *r, uint32_t id) { int s = rq_slot(r, id); if (s >= 0) r->cancel[s] = true; }
bool rq_cancelled(const rq_reg_t *r, uint32_t id) { int s = rq_slot(r, id); return s < 0 || r->cancel[s]; }
void rq_end(rq_reg_t *r, uint32_t id) { int s = rq_slot(r, id); if (s >= 0) { r->id[s] = 0; r->cancel[s] = false; } }

/* ---------------- 按住说话 ---------------- */
void vp_press(vp_t *v, bool ok, uint32_t now) { v->st = ok ? VP_RECORDING : VP_FAILED; v->t0 = now; v->limit_hit = false; }
bool vp_tick(vp_t *v, uint32_t now)
{
    if (v->st == VP_RECORDING && !v->limit_hit && now - v->t0 >= VP_MAX_MS) { v->limit_hit = true; return true; }
    return false;
}
vp_act_t vp_release(vp_t *v, bool cancel, uint32_t now)
{
    vp_state_t st = v->st; v->st = VP_IDLE;
    if (st == VP_FAILED || st == VP_IDLE) return VP_ACT_NONE;   /* 启动失败：本次按压结束，不上传 */
    if (cancel || now - v->t0 < VP_MIN_MS) return VP_ACT_CANCEL;
    return VP_ACT_UPLOAD;
}
bool clip_take(audio_clip_t *c, const int16_t *src, size_t n)
{
    c->pcm = NULL; c->n = 0;
    if (!src || !n) return false;
    c->pcm = (int16_t *)malloc(n * 2); if (!c->pcm) return false;
    memcpy(c->pcm, src, n * 2); c->n = n; return true;
}
void clip_free(audio_clip_t *c) { free(c->pcm); c->pcm = NULL; c->n = 0; }
const char *stt_lang_code(int lang) { return lang == 0 ? "zh" : lang == 1 ? "en" : NULL; }

/* ---------------- BLE 配对 ---------------- */
void bp_begin(bp_t *p, uint32_t seq) { memset(p, 0, sizeof *p); p->active = true; p->seq = seq; }
bool bp_event(bp_t *p, bp_ev_t ev)
{
    if (!p->active || p->final) return false;
    p->final = true;
    switch (ev) {
    case BP_EV_ENC_OK: p->ok = true; p->msg[0] = 0; break;
    case BP_EV_ENC_FAIL: snprintf(p->msg, sizeof p->msg, "配对被拒绝"); break;
    case BP_EV_DISCONNECT: snprintf(p->msg, sizeof p->msg, "连接已断开"); break;
    case BP_EV_TIMEOUT: snprintf(p->msg, sizeof p->msg, "确认超时"); break;
    case BP_EV_REJECT: snprintf(p->msg, sizeof p->msg, "已取消配对"); break;
    default: snprintf(p->msg, sizeof p->msg, "连接失败"); break;
    }
    return true;
}
int bt_reconcile(bt_entry_t *l, int n, int max, const char (*bonds)[18], int nb)
{
    int k = 0;
    for (int i = 0; i < n; i++) {
        bool has = false; for (int j = 0; j < nb; j++) if (!strcasecmp(l[i].addr, bonds[j])) has = true;
        if (has) l[k++] = l[i];
    }
    for (int j = 0; j < nb && k < max; j++) {
        bool in = false; for (int i = 0; i < k; i++) if (!strcasecmp(l[i].addr, bonds[j])) in = true;
        if (!in) { memset(&l[k], 0, sizeof l[k]); snprintf(l[k].name, 32, "未知设备"); snprintf(l[k].addr, 18, "%s", bonds[j]); k++; }
    }
    return k;
}

/* ---------------- 配网表单 ---------------- */
void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '+') *o++ = ' ';
        else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) { char h[3] = {s[1], s[2], 0}; *o++ = (char)strtol(h, NULL, 16); s += 2; }
        else *o++ = *s;
    }
    *o = 0;
}
static void trim(char *s) { size_t n = strlen(s); while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0; size_t i = 0; while (s[i] && isspace((unsigned char)s[i])) i++; if (i) memmove(s, s + i, n - i + 1); }
bool prov_parse_form(const char *body, prov_form_t *f)
{
    memset(f, 0, sizeof *f);
    if (!body) return false;
    char *b = strdup(body), *save = NULL;
    for (char *kv = strtok_r(b, "&", &save); kv; kv = strtok_r(NULL, "&", &save)) {
        char *eq = strchr(kv, '='); if (!eq) continue;
        *eq = 0; char *k = kv, *v = eq + 1; url_decode(k); url_decode(v);
        struct { const char *k; char *d; size_t c; bool tr; } M[] = {
            {"ssid", f->ssid, sizeof f->ssid, false}, {"pass", f->pass, sizeof f->pass, false}, {"base", f->base, sizeof f->base, true},
            {"model", f->model, sizeof f->model, true}, {"key", f->key, sizeof f->key, true}, {"stt", f->stt_model, sizeof f->stt_model, true}};
        for (unsigned i = 0; i < sizeof M / sizeof M[0]; i++) if (!strcmp(k, M[i].k)) { if (strlen(v) >= M[i].c && i < 2) f->too_long |= (uint8_t)(1u << i); snprintf(M[i].d, M[i].c, "%s", v); if (M[i].tr) trim(M[i].d); }
    }
    free(b);
    size_t n = strlen(f->base); while (n && f->base[n - 1] == '/') f->base[--n] = 0;
    return true;
}
const char *prov_form_code(const prov_form_t *f)
{
    if (!f->ssid[0] && !f->base[0]) return "need_input";
    if (f->too_long & 1) return "ssid_length";
    if ((f->too_long & 2) || (f->pass[0] && strlen(f->pass) < 8)) return "pass_length";
    if (f->base[0] && strncmp(f->base, "https://", 8) && strncmp(f->base, "http://", 7)) return "bad_base";
    if (f->base[0] && !f->model[0]) return "need_model";
    if (f->base[0] && !f->key[0]) return "need_key";
    return NULL;
}
const char *prov_form_check(const prov_form_t *f)
{
    if (!f->ssid[0] && !f->base[0]) return "请至少填写 Wi-Fi 或 AI 服务";
    if (f->too_long & 1) return "Wi-Fi 名称最长 32 字节";
    if ((f->too_long & 2) || (f->pass[0] && strlen(f->pass) < 8)) return "Wi-Fi 密码须为 8–64 字节（开放网络留空）";
    if (f->base[0] && strncmp(f->base, "https://", 8) && strncmp(f->base, "http://", 7)) return "服务地址需以 http:// 或 https:// 开头";
    if (f->base[0] && !f->model[0]) return "请填写模型";
    if (f->base[0] && !f->key[0]) return "请填写 API Key";
    return NULL;
}
void pair_code_gen(uint32_t seed, char out[7])
{
    uint32_t x = seed ? seed : 0x9E3779B9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    snprintf(out, 7, "%06u", (unsigned)(x % 1000000u));
}

/* ---------------- OTA 元数据 ---------------- */
bool ota_meta_parse(const char *json, ota_meta_t *m)
{
    memset(m, 0, sizeof *m);
    cJSON *o = cJSON_Parse(json); if (!o) return false;
    cJSON *b = cJSON_GetObjectItem(o, "board"), *v = cJSON_GetObjectItem(o, "version"), *s = cJSON_GetObjectItem(o, "size"),
          *h = cJSON_GetObjectItem(o, "sha256"), *g = cJSON_GetObjectItem(o, "sig"), *u = cJSON_GetObjectItem(o, "url");
    bool ok = cJSON_IsString(b) && cJSON_IsString(v) && cJSON_IsNumber(s) && cJSON_IsString(h) && cJSON_IsString(g) && cJSON_IsString(u);
    if (ok) {
        snprintf(m->board, sizeof m->board, "%s", b->valuestring); snprintf(m->version, sizeof m->version, "%s", v->valuestring);
        m->size = (uint32_t)s->valuedouble; snprintf(m->sha256, sizeof m->sha256, "%s", h->valuestring);
        snprintf(m->sig, sizeof m->sig, "%s", g->valuestring); snprintf(m->url, sizeof m->url, "%s", u->valuestring);
    }
    cJSON_Delete(o); return ok;
}
int ota_ver_cmp(const char *a, const char *b)
{
    while (*a && !isdigit((unsigned char)*a)) a++;
    while (*b && !isdigit((unsigned char)*b)) b++;
    for (;;) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.' ) a++;
        if (*b == '.' ) b++;
        if (!isdigit((unsigned char)*a) && !isdigit((unsigned char)*b)) return 0;
    }
}
const char *ota_push_check(const ota_meta_t *m, const char *board, const char *cur, uint32_t part)
{
    if (strcmp(m->board, board)) return "板型不匹配";
    if (ota_ver_cmp(m->version, cur) <= 0) return "已是最新版本";
    if (!m->size || m->size > part) return "镜像大小不合理";
    if (strlen(m->sha256) != 64) return "缺少镜像哈希";
    for (int i = 0; i < 64; i++) if (!isxdigit((unsigned char)m->sha256[i])) return "镜像哈希格式错误";
    if (strlen(m->sig) < 64) return "缺少签名";
    return NULL;
}
const char *ota_meta_check(const ota_meta_t *m, const char *board, const char *cur, uint32_t part)
{
    const char *problem = ota_push_check(m, board, cur, part);
    if (problem) return problem;
    if (strncmp(m->url, "https://", 8) && strncmp(m->url, "http://", 7)) return "下载地址无效";
    return NULL;
}
int hex_decode(const char *hex, uint8_t *out, int max)
{
    int n = 0;
    while (hex[0] && hex[1] && n < max) { char h[3] = {hex[0], hex[1], 0}; if (!isxdigit((unsigned char)h[0]) || !isxdigit((unsigned char)h[1])) return -1; out[n++] = (uint8_t)strtol(h, NULL, 16); hex += 2; }
    return n;
}
int b64_decode(const char *in, uint8_t *out, int max)
{
    static const char *A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint32_t acc = 0; int bits = 0, n = 0;
    for (; *in && *in != '='; in++) {
        const char *p = strchr(A, *in); if (!p) { if (isspace((unsigned char)*in)) continue; return -1; }
        acc = (acc << 6) | (uint32_t)(p - A); bits += 6;
        if (bits >= 8) { bits -= 8; if (n >= max) return -1; out[n++] = (uint8_t)(acc >> bits); }
    }
    return n;
}
