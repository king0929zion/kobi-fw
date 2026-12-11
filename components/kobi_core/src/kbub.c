/* Kobi OS r4.2：桌面消息气泡调度（纯逻辑） */
#include "kbub.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static kb_host_t H;
static kb_cfg_t CFG;
/* 条目缓冲约 6.5 KB：堆上分配（真机走 PSRAM），不占内部 SRAM 的 .bss */
static struct { kb_item_t cur, q[KB_QUEUE_MAX], rec[KB_RECENT_MAX], ret; } *M;
#define CUR (M->cur)
#define Q (M->q)
#define REC (M->rec)
#define s_ret (M->ret)
static bool s_cur; static int s_qn;
static int s_rn, s_rh;   /* 最近 20 条（环形） */
#define SHOWN_LOG 64
static int64_t s_shown[SHOWN_LOG]; static int s_sh;          /* 显示时刻（环形） */
static int64_t s_last_thought = -1;
static uint32_t s_idn;

static const char *const SRC[] = {"sched", "env", "weather", "thought", "app", "ai", "mood"};
static const char *const ST[] = {"queued", "shown", "dismissed", "expired", "tapped", "dropped"};
const char *kbub_src_name(int s) { return s >= 0 && s < KB_SRC_N ? SRC[s] : "app"; }
const char *kbub_state_name(int s) { return s >= 0 && s <= KB_DROPPED ? ST[s] : "dropped"; }
static int64_t now_s(void) { return H.now ? H.now() : 0; }

void kbub_cfg_defaults(kb_cfg_t *c) { memset(c, 0, sizeof *c); c->enabled = true; c->freq = KB_FREQ_NORMAL; c->quiet_night = true; for (int i = 0; i < KB_SRC_N; i++) c->src[i] = true; }
void kbub_set_cfg(const kb_cfg_t *c) { CFG = *c; if (CFG.freq < 0 || CFG.freq > 2) CFG.freq = 1; if (!CFG.enabled && s_cur) kbub_dismiss(CUR.id, KB_DISMISSED, "api"); }
const kb_cfg_t *kbub_cfg(void) { return &CFG; }
int kbub_per_hour(int f) { static const int v[] = {1, 3, 6}; return v[f < 0 || f > 2 ? 1 : f]; }
int kbub_per_day(int f) { static const int v[] = {12, 30, 60}; return v[f < 0 || f > 2 ? 1 : f]; }
int kbub_min_gap(int f) { static const int v[] = {1800, 600, 300}; return v[f < 0 || f > 2 ? 1 : f]; }
int kbub_thought_gap(int f) { static const int v[] = {6 * 3600, 3 * 3600, 3600}; return v[f < 0 || f > 2 ? 1 : f]; }

void kbub_reset(void) { s_cur = false; s_qn = 0; s_rn = s_rh = 0; s_sh = 0; memset(s_shown, 0, sizeof s_shown); s_last_thought = -1; kbub_cfg_defaults(&CFG); }
void kbub_init(const kb_host_t *h) { if (h) H = *h; else memset(&H, 0, sizeof H); if (!M) M = calloc(1, sizeof *M); kbub_reset(); }

static void rec(const kb_item_t *it) { REC[s_rh] = *it; s_rh = (s_rh + 1) % KB_RECENT_MAX; if (s_rn < KB_RECENT_MAX) s_rn++; }
static void rec_update(const kb_item_t *it) { for (int i = 0; i < s_rn; i++) if (!strcmp(REC[i].id, it->id)) { REC[i] = *it; return; } rec(it); }
static int count_since(int64_t t) { int n = 0; for (int i = 0; i < SHOWN_LOG; i++) if (s_shown[i] && s_shown[i] > t) n++; return n; }
int kbub_shown_last_hour(void) { return count_since(now_s() - 3600); }
static int64_t last_shown(void) { int64_t m = 0; for (int i = 0; i < SHOWN_LOG; i++) if (s_shown[i] > m) m = s_shown[i]; return m; }
/* 频率：每小时、每天、最小间隔 */
static bool rate_ok(void)
{
    int64_t n = now_s(), ls = last_shown();
    if (ls && n - ls < kbub_min_gap(CFG.freq)) return false;
    if (count_since(n - 3600) >= kbub_per_hour(CFG.freq)) return false;
    if (count_since(n - 86400) >= kbub_per_day(CFG.freq)) return false;
    return true;
}
static int quiet(void) { int q = H.quiet ? H.quiet() : 0; if (q == KB_Q_NIGHT && !CFG.quiet_night) q = 0; return q; }
static void show(kb_item_t *it)
{
    it->state = KB_SHOWN; it->shown_at = now_s();
    CUR = *it; s_cur = true;
    s_shown[s_sh] = it->shown_at; s_sh = (s_sh + 1) % SHOWN_LOG;
    rec_update(&CUR);
    if (H.show) H.show(&CUR);
    if (H.event) H.event("bubble.shown", &CUR, NULL);
}
/* 规范化文字：去首尾空白、换行变空格、连续空白折叠；1..60 字、合法 UTF-8 */
static bool norm(const char *in, char *out, size_t cap)
{
    if (!in) return false;
    size_t n = 0; int ch = 0; bool sp = false; const unsigned char *p = (const unsigned char *)in;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    while (*p) {
        if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') { sp = true; p++; continue; }
        if (sp && n) { if (n + 1 >= cap) return false; out[n++] = ' '; ch++; } sp = false;
        int l = *p < 0x80 ? 1 : (*p & 0xE0) == 0xC0 ? 2 : (*p & 0xF0) == 0xE0 ? 3 : (*p & 0xF8) == 0xF0 ? 4 : 0;
        if (!l || *p < 0x20) return false;
        for (int i = 1; i < l; i++) if ((p[i] & 0xC0) != 0x80) return false;
        if (n + l >= cap) return false;
        memcpy(out + n, p, l); n += l; p += l; ch++;
    }
    out[n] = 0;
    return ch >= 1 && ch <= KB_TEXT_MAX;
}
const kb_item_t *kbub_post2(int src, const char *text, int ttl, bool important, const char *page, char *why, size_t wc, bool *queued)
{
    if (why && wc) why[0] = 0; if (queued) *queued = false;
    if (!M) { if (why) snprintf(why, wc, "disabled"); return NULL; }
    kb_item_t it; memset(&it, 0, sizeof it);
    if (src < 0 || src >= KB_SRC_N || !norm(text, it.text, sizeof it.text)) { if (why) snprintf(why, wc, "bad"); return NULL; }
    uint32_t r = H.rand ? H.rand() : (++s_idn * 2654435761u);
    snprintf(it.id, sizeof it.id, "b%08x", (unsigned)r);
    it.src = (uint8_t)src; it.important = important; it.at = now_s(); it.ttl = ttl < 4 ? (ttl <= 0 ? 8 : 4) : ttl > 30 ? 30 : ttl;
    if (page) snprintf(it.page, sizeof it.page, "%s", page);
    const char *w = NULL;
    if (!CFG.enabled) w = "disabled";
    else if (!CFG.src[src]) w = "source_off";
    if (w) { it.state = KB_DROPPED; rec(&it); if (why) snprintf(why, wc, "%s", w); s_ret = it; return &s_ret; }
    int q = quiet();
    if (!q && !s_cur && rate_ok()) { show(&it); s_ret = CUR; return &s_ret; }
    w = q ? "quiet" : s_cur ? "busy" : "rate";
    bool can_q = (q || s_cur) ? (important || (s_cur && !q)) : false;   /* 静默：只有 important 排队；正在显示别的：排队；超频：丢弃 */
    if (can_q && s_qn < KB_QUEUE_MAX) { it.state = KB_QUEUED; Q[s_qn++] = it; rec(&it); if (queued) *queued = true; }
    else { it.state = KB_DROPPED; rec(&it); }
    if (why) snprintf(why, wc, "%s", w);
    s_ret = it; return &s_ret;
}
const kb_item_t *kbub_post(int src, const char *text, int ttl, bool important, const char *page, char *why, size_t wc) { return kbub_post2(src, text, ttl, important, page, why, wc, NULL); }

bool kbub_dismiss(const char *id, int how, const char *how_text)
{
    if (!M) return false;
    if (s_cur && id && !strcmp(id, CUR.id)) {
        CUR.state = (uint8_t)how; s_cur = false; rec_update(&CUR);
        if (H.hide) H.hide(CUR.id, how);
        if (H.event) H.event("bubble.dismissed", &CUR, how_text ? how_text : "api");
        return true;
    }
    for (int i = 0; i < s_qn; i++) if (id && !strcmp(Q[i].id, id)) {
        Q[i].state = KB_DISMISSED; rec_update(&Q[i]);
        memmove(&Q[i], &Q[i + 1], sizeof(kb_item_t) * (s_qn - i - 1)); s_qn--;
        return true;
    }
    return false;
}
const kb_item_t *kbub_current(void) { return s_cur ? &CUR : NULL; }
void kbub_tick(void)
{
    if (!M) return;
    int64_t n = now_s();
    if (s_cur && n - CUR.shown_at >= CUR.ttl) kbub_dismiss(CUR.id, KB_EXPIRED, "expired");
    if (s_cur && quiet() && quiet() != KB_Q_BUSY_UI) kbub_dismiss(CUR.id, KB_DISMISSED, "nav");   /* 离开桌面 / 熄屏：收起 */
    /* 队列：过期（提交后 30 分钟）丢弃；可显示时按顺序显示 */
    for (int i = 0; i < s_qn;) if (n - Q[i].at > 1800) { Q[i].state = KB_DROPPED; rec_update(&Q[i]); memmove(&Q[i], &Q[i + 1], sizeof(kb_item_t) * (s_qn - i - 1)); s_qn--; } else i++;
    if (!s_cur && s_qn && CFG.enabled && !quiet() && rate_ok()) { kb_item_t it = Q[0]; memmove(&Q[0], &Q[1], sizeof(kb_item_t) * (s_qn - 1)); s_qn--; show(&it); }
}
bool kbub_thought_due(void)
{
    if (!CFG.enabled || !CFG.src[KB_SRC_THOUGHT]) return false;
    if (s_last_thought >= 0 && now_s() - s_last_thought < kbub_thought_gap(CFG.freq)) return false;
    return !quiet() && !s_cur && rate_ok();
}
void kbub_thought_mark(void) { s_last_thought = now_s(); }

static cJSON *item_json(const kb_item_t *it)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", it->id); cJSON_AddStringToObject(o, "text", it->text); cJSON_AddStringToObject(o, "source", kbub_src_name(it->src));
    cJSON_AddNumberToObject(o, "at", (double)it->at); cJSON_AddNumberToObject(o, "ttl", it->ttl); cJSON_AddStringToObject(o, "state", kbub_state_name(it->state));
    cJSON_AddBoolToObject(o, "important", it->important);
    if (it->page[0]) { cJSON *a = cJSON_AddObjectToObject(o, "action"); cJSON_AddStringToObject(a, "page", it->page); } else cJSON_AddNullToObject(o, "action");
    return o;
}
cJSON *kbub_json(void)
{
    cJSON *o = cJSON_CreateObject();
    if (!M) { cJSON_AddNullToObject(o, "current"); cJSON_AddArrayToObject(o, "queue"); cJSON_AddArrayToObject(o, "recent"); return o; }
    cJSON_AddItemToObject(o, "current", s_cur ? item_json(&CUR) : cJSON_CreateNull());
    cJSON *q = cJSON_AddArrayToObject(o, "queue"); for (int i = 0; i < s_qn; i++) cJSON_AddItemToArray(q, item_json(&Q[i]));
    cJSON *r = cJSON_AddArrayToObject(o, "recent");
    for (int i = 0; i < s_rn; i++) { int k = (s_rh - 1 - i + KB_RECENT_MAX) % KB_RECENT_MAX; cJSON_AddItemToArray(r, item_json(&REC[k])); }
    return o;
}
