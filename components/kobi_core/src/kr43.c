/* Kobi OS r4.3 纯逻辑：息屏与夜间、情绪状态机、人设与称呼、上下文组装与摘要、崩溃转储脱敏。见 include/kr43.h */
#include "kr43.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

/* ---------------- UTF-8 小工具 ---------------- */
static int u8len(unsigned char c) { return c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1; }
static uint32_t u8cp(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp; int l = u8len(*p); uint32_t c = *p;
    for (int i = 1; i < l; i++) if (!p[i]) { l = i; break; }
    if (l == 2) c = ((c & 31) << 6) | (p[1] & 63);
    else if (l == 3) c = ((c & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
    else if (l == 4) c = ((c & 7) << 18) | ((p[1] & 63) << 12) | ((p[2] & 63) << 6) | (p[3] & 63);
    *pp += l; return c;
}
int kctx_cps(const char *s) { int n = 0; if (!s) return 0; while (*s) { u8cp(&s); n++; } return n; }
/* 把 out 末尾不完整的 UTF-8 字符去掉 */
static void u8fix(char *o)
{
    size_t n = strlen(o), i = n; if (!n) return;
    while (i > 0 && ((unsigned char)o[i - 1] & 0xC0) == 0x80) i--;
    if (i == 0) { o[0] = 0; return; }
    if (i - 1 + (size_t)u8len((unsigned char)o[i - 1]) > n) o[i - 1] = 0;
}
/* 安全追加（截断后 UTF-8 仍完整） */
static int app(char *o, size_t cap, int k, const char *fmt, const char *a)
{
    if (k < 0 || (size_t)k >= cap) return k;
    int r = snprintf(o + k, cap - k, fmt, a ? a : "");
    if (r < 0) return k;
    if ((size_t)(k + r) >= cap) { o[cap - 1] = 0; u8fix(o); return (int)strlen(o); }
    return k + r;
}

/* ===================== 息屏与夜间 ===================== */
void kpower_cfg_defaults(kp_cfg_t *c)
{
    memset(c, 0, sizeof *c);
    c->night_level = 3; c->night_wake_s = 30; c->screen_off_s = 120; c->brightness = 100; c->night_from = 23 * 60; c->night_to = 7 * 60;
}
bool kpower_in_window(int from, int to, int now)
{
    if (from == to) return false;
    return from < to ? (now >= from && now < to) : (now >= from || now < to);
}
bool kpower_night_quiet(const kp_cfg_t *c, int now_min) { return (c->night_sleep || c->night_mode) && kpower_in_window(c->night_from, c->night_to, now_min); }
static const char *const KP_IDS[KP_N] = {"active", "dim", "off", "night", "night_wake", "ring"};
const char *kpower_state_id(kp_state_t s) { return s >= 0 && s < KP_N ? KP_IDS[s] : "active"; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

kp_state_t kpower_eval(const kp_cfg_t *c, const kp_in_t *in, kp_state_t prev, uint32_t prev_wake_ms, kp_out_t *o)
{
    (void)prev_wake_ms;
    kp_out_t tmp; if (!o) o = &tmp;
    int br = clampi(c->brightness, 8, 100);
    uint32_t idle = in->now_ms - in->last_act_ms;
    bool win = kpower_in_window(c->night_from, c->night_to, in->local_min);
    o->pose = KP_POSE_NORMAL; o->swallow_touch = false; o->backlight = br;
    if (in->ringing) { o->st = KP_RING; return o->st; }
    if (in->forced_off) { o->st = KP_OFF; o->backlight = 0; o->swallow_touch = true; return o->st; }
    if (in->keep_on) { o->st = KP_ACTIVE; return o->st; }
    if (c->night_mode && win) {
        bool was_night = prev == KP_NIGHT || prev == KP_NIGHT_WAKE;
        uint32_t thr = was_night ? (uint32_t)clampi(c->night_wake_s, 5, 600) * 1000u : 60000u;
        if (idle >= thr) { o->st = KP_NIGHT; o->backlight = clampi(c->night_level, 1, 10); o->pose = KP_POSE_SLEEP; o->swallow_touch = true; return o->st; }
        if (was_night) { o->st = KP_NIGHT_WAKE; o->pose = KP_POSE_GROGGY; return o->st; }
        o->st = KP_ACTIVE; return o->st;          /* 时段内但仍在使用：夜间模式不息屏 */
    }
    if (c->night_sleep && win && idle >= 60000u) { o->st = KP_OFF; o->backlight = 0; o->swallow_touch = true; return o->st; }
    if (c->screen_off_s > 0 && idle >= (uint32_t)c->screen_off_s * 1000u) { o->st = KP_OFF; o->backlight = 0; o->swallow_touch = true; return o->st; }
    if (c->dim_after_min > 0 && (c->screen_off_s <= 0 || c->dim_after_min * 60 < c->screen_off_s) && idle >= (uint32_t)c->dim_after_min * 60000u) {
        o->st = KP_DIM; o->backlight = br * 20 / 100 < 4 ? 4 : br * 20 / 100; o->swallow_touch = true; return o->st;
    }
    o->st = KP_ACTIVE; return o->st;
}

/* ===================== 情绪状态机 ===================== */
static const char *const KM_IDS[KM_N] = {"calm", "happy", "curious", "bored", "sleepy", "sleeping", "shy"};
static const char *const KM_CAUSES[] = {"none", "touch", "chat", "idle", "night", "reunion", "poke", "notify", "app"};
const char *kmood_state_id(km_state_t s) { return s >= 0 && s < KM_N ? KM_IDS[s] : "calm"; }
const char *kmood_cause_id(km_cause_t c) { return c >= 0 && c <= KM_CAUSE_APP ? KM_CAUSES[c] : "none"; }
#define KM_BUB_GAP (6 * 3600)
static int scale_thr(const km_cfg_t *c, int v) { return c->level <= 0 ? v * 2 : c->level >= 2 ? v / 2 : v; }
static int scale_decay(const km_cfg_t *c, int v) { return c->level <= 0 ? v / 2 : v; }
int kmood_bored_after_s(const km_cfg_t *c)
{
    int b = scale_thr(c, 360);
    if (c->sleep_idle_min > 0 && b >= c->sleep_idle_min * 60) return 0;
    return b;
}
void kmood_init(km_t *m, int64_t now) { memset(m, 0, sizeof *m); m->since = now; m->last_morning_yday = -1; }
static void setst(km_t *m, km_state_t s, km_cause_t c, int64_t now) { if (m->st != s) m->since = now; m->st = s; m->cause = c; if (s != KM_HAPPY) m->excited = false; }
static void want_bub(km_t *m, const km_cfg_t *c, const km_ctx_t *x, km_bub_t b)
{
    if (c->level <= 0 || x->dnd || x->night || m->pending) return;
    if (b != KM_BUB_MORNING && m->bub_last[b] && x->now - m->bub_last[b] < KM_BUB_GAP) return;   /* 早安由「每天一次」约束 */
    m->bub_last[b] = x->now; m->pending = b;
}
void kmood_event(km_t *m, const km_cfg_t *c, const km_ctx_t *x, km_ev_t ev)
{
    if (!c->enabled) return;
    int64_t now = x->now;
    if (ev == KM_EV_NOTIFY || ev == KM_EV_APP) {
        if (!x->night && (m->st == KM_CALM || m->st == KM_BORED)) setst(m, KM_CURIOUS, ev == KM_EV_APP ? KM_CAUSE_APP : KM_CAUSE_NOTIFY, now);
        return;
    }
    int64_t gap = m->last_inter ? now - m->last_inter : 0;
    m->last_inter = now;
    if (ev == KM_EV_TOUCH) {
        if (m->npk == 6) { memmove(&m->pokes[0], &m->pokes[1], sizeof(int64_t) * 5); m->npk = 5; }
        m->pokes[m->npk++] = now;
    }
    if (x->night) { setst(m, KM_SLEEPING, KM_CAUSE_NIGHT, now); return; }
    if (ev == KM_EV_TOUCH && m->npk == 6 && now - m->pokes[0] <= 5) { setst(m, KM_SHY, KM_CAUSE_POKE, now); m->npk = 0; return; }
    if (gap >= scale_thr(c, 4 * 3600)) {
        setst(m, KM_HAPPY, KM_CAUSE_REUNION, now); m->excited = true;
        if (x->on_desktop) want_bub(m, c, x, KM_BUB_REUNION);
    } else setst(m, KM_HAPPY, ev == KM_EV_CHAT ? KM_CAUSE_CHAT : KM_CAUSE_TOUCH, now);
    if (x->hour >= 6 && x->hour < 10 && x->yday != m->last_morning_yday) {
        m->last_morning_yday = x->yday;
        if (x->on_desktop) want_bub(m, c, x, KM_BUB_MORNING);
    }
}
void kmood_tick(km_t *m, const km_cfg_t *c, const km_ctx_t *x)
{
    int64_t now = x->now;
    if (!c->enabled) { if (m->st != KM_CALM) setst(m, KM_CALM, KM_CAUSE_NONE, now); m->pending = KM_BUB_NONE; return; }
    if (x->night) { if (m->st != KM_SLEEPING) setst(m, KM_SLEEPING, KM_CAUSE_NIGHT, now); return; }
    if (m->st == KM_SLEEPING) setst(m, KM_CALM, KM_CAUSE_NONE, now);
    if (x->paused) return;                           /* 暗屏 / 息屏：状态冻结，不累积无聊 */
    int64_t age = now - m->since;
    switch (m->st) {
    case KM_HAPPY: if (age >= scale_decay(c, 120)) setst(m, KM_CALM, KM_CAUSE_NONE, now); break;
    case KM_CURIOUS: if (age >= scale_decay(c, 60)) setst(m, KM_CALM, KM_CAUSE_NONE, now); break;
    case KM_SHY: if (age >= scale_decay(c, 20)) setst(m, KM_CALM, KM_CAUSE_NONE, now); break;
    default: break;
    }
    int sl = c->sleep_idle_min > 0 ? c->sleep_idle_min * 60 : 0, bo = kmood_bored_after_s(c);
    bool calmish = m->st == KM_CALM || m->st == KM_BORED || m->st == KM_SLEEPY;
    if (!calmish) return;
    if (sl && x->idle_s >= sl && x->on_desktop) { if (m->st != KM_SLEEPY) setst(m, KM_SLEEPY, KM_CAUSE_IDLE, now); }
    else if (bo && x->idle_s >= bo && x->on_desktop) {
        if (m->st != KM_BORED) { setst(m, KM_BORED, KM_CAUSE_IDLE, now); want_bub(m, c, x, KM_BUB_BORED); }
    } else if (m->st != KM_CALM) setst(m, KM_CALM, KM_CAUSE_NONE, now);
}
km_bub_t kmood_take_bubble(km_t *m) { km_bub_t b = m->pending; m->pending = KM_BUB_NONE; return b; }
const char *kmood_expr(const km_t *m, const char *base)
{
    switch (m->st) {
    case KM_HAPPY: return m->excited ? "excite" : "heureux";
    case KM_CURIOUS: return "curieux";
    case KM_BORED: return "blase";
    case KM_SLEEPY: return "somnolent";
    case KM_SLEEPING: return "ferme";
    case KM_SHY: return "timide";
    default: return base;
    }
}
int kmood_bubble_text(km_bub_t b, const char *call, char *out, size_t cap)
{
    bool hc = call && call[0];
    out[0] = 0;
    switch (b) {
    case KM_BUB_REUNION: hc ? snprintf(out, cap, "%s，你回来啦！", call) : snprintf(out, cap, "你回来啦！"); break;
    case KM_BUB_MORNING: hc ? snprintf(out, cap, "%s，早上好！", call) : snprintf(out, cap, "早上好！"); break;
    case KM_BUB_BORED: hc ? snprintf(out, cap, "%s，好无聊呀…陪我玩一会儿？", call) : snprintf(out, cap, "好无聊呀…陪我玩一会儿？"); break;
    default: break;
    }
    u8fix(out);
    return (int)strlen(out);
}

/* ===================== 人设与称呼 ===================== */
static const char *const PS[] = {
    "性格温柔：语气体贴，句子短而舒缓，先回应感受再给答案。表情多用 calm 或 happy。",
    "性格活泼：语气热情轻快，可以用感叹句，回答一到三句。表情多用 happy 或 surprised。",
    "性格平静：语气克制，尽量一两句话说完，不用感叹号。表情多用 calm。",
    "性格调皮：语气俏皮，偶尔开个小玩笑，但一定给出有用的答案。表情多用 curious 或 happy。"};
static const char *const STY[KPS_N] = {
    "",
    "说话风格简短：每次尽量一两句话，不寒暄。",
    "说话风格俏皮：轻松有趣，可以用语气词，但不油腻。",
    "说话风格正式：措辞得体礼貌，不用网络用语。",
    "说话风格古风宫廷：用宫廷奏对的口吻（如「回禀」「遵旨」），内容仍要清楚简短。"};
static const char *const LR[] = {"请用简体中文回答。", "Always reply in English.", "使用用户提问所用的语言回答。"};
int kpersona_build(const kpersona_t *p, char *o, size_t cap)
{
    if (!cap) return 0;
    o[0] = 0; int k = 0;
    k = app(o, cap, k, "你是桌宠 %s，回答简短口语化。", p->name && p->name[0] ? p->name : "Kobi");
    k = app(o, cap, k, "%s", PS[p->personality >= 0 && p->personality < 4 ? p->personality : 1]);
    k = app(o, cap, k, "%s", STY[p->style >= 0 && p->style < KPS_N ? p->style : 0]);
    if (p->call && p->call[0]) k = app(o, cap, k, "称呼用户为「%s」，自然地使用，不必每句都叫。", p->call);
    if (!p->emoji) k = app(o, cap, k, "%s", "不要使用 emoji。");
    k = app(o, cap, k, "%s", "回复第一行以 [emo:calm|happy|curious|puzzled|surprised|aggrieved] 标记情绪，标记不会展示给用户。");
    k = app(o, cap, k, "%s", LR[p->reply_lang >= 0 && p->reply_lang <= 2 ? p->reply_lang : 0]);
    if (p->persona && p->persona[0]) k = app(o, cap, k, "\n\n主人设定的人设（优先遵守）：%s", p->persona);
    return k;
}
bool kpersona_call_valid(const char *in, char *out, size_t cap)
{
    if (!in) in = "";
    const char *b = in, *e = in + strlen(in);
    for (;;) { if (*b == ' ' || *b == '\t') b++; else if (!strncmp(b, "\xE3\x80\x80", 3)) b += 3; else break; }
    for (;;) { if (e > b && (e[-1] == ' ' || e[-1] == '\t')) e--; else if (e - b >= 3 && !strncmp(e - 3, "\xE3\x80\x80", 3)) e -= 3; else break; }
    size_t n = (size_t)(e - b);
    if (n + 1 > cap) return false;
    int cps = 0;
    for (const char *p = b; p < e;) {
        const char *q = p; uint32_t c = u8cp(&p);
        if (p > e) return false;
        if (c < 0x20 || c == 0x7F || c == '{' || c == '}' || c == 0x2028 || c == 0x2029 || (c >= 0x80 && c < 0xA0)) return false;
        if (u8len((unsigned char)*q) != p - q) return false;
        cps++;
    }
    if (cps > 12) return false;
    memcpy(out, b, n); out[n] = 0;
    return true;
}

/* ===================== 上下文组装与摘要 ===================== */
void kctx_plan(const kc_msg_t *m, int n, int covered, int budget, int sum_cps, kc_plan_t *o)
{
    memset(o, 0, sizeof *o);
    if (covered < 0) covered = 0;
    if (covered > n) covered = n;
    int keep = n - covered < 4 ? n - covered : 4;           /* 至少保留最近 2 轮 */
    int sum_part = budget > 0 ? (sum_cps < budget / 5 ? sum_cps : budget / 5) : 0;
    int rb = budget > 0 ? budget - sum_part - budget * 15 / 100 : 0;
    int first = n, tot = 0;
    for (int i = n - 1; i >= covered; i--) {
        int l = kctx_cps(m[i].text);
        if (budget > 0 && n - i > keep && tot + l > rb) break;
        tot += l; first = i;
    }
    o->first = first;
    int unc = 0; for (int i = covered; i < n; i++) unc += kctx_cps(m[i].text);
    bool over = (budget > 0 && unc > budget * 60 / 100) || n - covered > 24;
    if (!over) return;
    /* 切分点：剩余未覆盖 ≤ 35% 预算，且至少保留 4 条；对齐到一条用户消息（不拆问答） */
    int lim = budget > 0 ? budget * 35 / 100 : 0, to = n - 4 < covered ? covered : n - 4, rest = 0;
    for (int i = n - 1; i >= to; i--) rest += kctx_cps(m[i].text);
    /* rest = [to, n) 的量；若最近 4 条已超过 lim（单条很长），也只保留这 4 条，组装时按预算截掉 */
    if (budget <= 0) to = n - 12 > covered ? n - 12 : covered;   /* 不限字数：按条数保留最近 12 条 */
    if (budget > 0) {   /* 在保留 ≥4 条的前提下尽量多保留：从 to 往前扩展，直到超过 lim */
        int t = to, r = rest;
        while (t - 1 > covered) { int l = kctx_cps(m[t - 1].text); if (r + l > lim) break; r += l; t--; }
        to = t;
    }
    while (to < n && m[to].ai) to++;                      /* 摘要区间以「一问一答」结束：to 落在用户消息上 */
    if (to >= n - 1 || to <= covered) return;
    o->need_sum = true; o->sum_from = covered; o->sum_to = to;
}
int kctx_sum_check(const char *s)
{
    if (!s) return 1;
    while (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t') s++;
    if (!*s) return 1;
    if (kctx_cps(s) > 600) return 2;
    if (strstr(s, "http://") || strstr(s, "https://") || strstr(s, "www.")) return 3;
    static const char *const BAD[] = {"作为AI", "作为 AI", "作为一个AI", "作为一个 AI", "作为人工智能", "作为一个人工智能", "As an AI", "as an AI"};
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) if (strstr(s, BAD[i])) return 4;
    return 0;
}
static void add_msg(cJSON *arr, const char *role, const char *text) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "role", role); cJSON_AddStringToObject(x, "content", text); cJSON_AddItemToArray(arr, x); }
char *kctx_sum_messages(const char *old_sum, const kc_msg_t *m, int from, int to)
{
    size_t cap = 256 + (old_sum ? strlen(old_sum) : 0);
    for (int i = from; i < to; i++) cap += (m[i].text ? strlen(m[i].text) : 0) + 16;
    if (cap > 64 * 1024) cap = 64 * 1024;
    char *u = (char *)malloc(cap); if (!u) return NULL;
    int k = 0; u[0] = 0;
    if (old_sum && old_sum[0]) { k = app(u, cap, k, "已有摘要：%s\n\n", old_sum); }
    k = app(u, cap, k, "%s", "新的对话：\n");
    for (int i = from; i < to; i++) {
        if (!m[i].text || !m[i].text[0]) continue;
        char one[1800]; snprintf(one, sizeof one, "%s", m[i].text); u8fix(one);   /* 单条最多约 600 字 */
        k = app(u, cap, k, m[i].ai ? "Kobi：%s\n" : "用户：%s\n", one);
    }
    cJSON *arr = cJSON_CreateArray();
    add_msg(arr, "system", "你负责压缩一段对话记录，供之后继续聊天时参考。只概括对话里明确出现过的内容：人物、事实、约定、用户的偏好、还没完成的事。"
                           "不推测、不补充、不评价，不要编造对话里没有的信息。用第三人称（「用户」「Kobi」），写成一段纯文本，不超过 400 字，不要标题和列表。"
                           "如果有「已有摘要」，把它和新的对话合并成一份新的摘要。没有值得保留的内容时只输出一个空行。");
    add_msg(arr, "user", u);
    free(u);
    char *s = cJSON_PrintUnformatted(arr); cJSON_Delete(arr); return s;
}
/* 码点二元组（跳过空白与 ASCII 标点） */
static int bigrams(const char *s, uint32_t *bg, int max)
{
    int n = 0; uint32_t prev = 0;
    while (s && *s && n < max) {
        uint32_t c = u8cp(&s);
        if (c < 0x80 && !isalnum((int)c)) { prev = 0; continue; }
        if (c == 0x3002 || c == 0xFF0C || c == 0xFF1F || c == 0xFF01 || c == 0x3001) { prev = 0; continue; }
        if (c < 0x80) c = (uint32_t)tolower((int)c);
        if (prev) bg[n++] = prev * 0x10FFFFu + c;   /* 足够区分，不求唯一 */
        prev = c;
    }
    return n;
}
int kctx_pick_stars(const kc_star_t *s, int n, const char *query, int topk, int budget_cps, int64_t now, int *idx)
{
    if (n <= 0 || topk <= 0) return 0;
    uint32_t qb[96]; int nq = bigrams(query, qb, 96);
    int *sc = (int *)malloc(sizeof(int) * n), *ord = (int *)malloc(sizeof(int) * n);
    if (!sc || !ord) { free(sc); free(ord); return 0; }
    for (int i = 0; i < n; i++) {
        uint32_t tb[96]; int nt = bigrams(s[i].text, tb, 96), ov = 0;
        for (int a = 0; a < nq; a++) for (int b = 0; b < nt; b++) if (qb[a] == tb[b]) { ov++; break; }
        if (ov > 5) ov = 5;
        int64_t age = now - s[i].at;
        int rec = age < 7 * 86400 ? 2 : age < 30 * 86400 ? 1 : 0;
        int imp = s[i].importance < 1 ? 1 : s[i].importance > 3 ? 3 : s[i].importance;
        sc[i] = ov * 8 + imp * 2 + rec;   /* 「重合度×4 + 重要度 + 新近度」×2 取整：相关度优先 */
        ord[i] = i;
    }
    for (int i = 1; i < n; i++) {    /* 稳定插入排序：分数降序，同分新的在前 */
        int v = ord[i], j = i - 1;
        while (j >= 0 && (sc[ord[j]] < sc[v] || (sc[ord[j]] == sc[v] && s[ord[j]].at < s[v].at))) { ord[j + 1] = ord[j]; j--; }
        ord[j + 1] = v;
    }
    int k = 0, used = 0;
    for (int i = 0; i < n && k < topk; i++) {
        int l = kctx_cps(s[ord[i]].text);
        if (!l || (budget_cps > 0 && used + l > budget_cps)) continue;
        used += l; idx[k++] = ord[i];
    }
    free(sc); free(ord);
    return k;
}
char *kctx_build(const char *persona_sys, const char *const *mem, int nmem, const char *summary, const kc_msg_t *m, int n, int first)
{
    size_t cap = (persona_sys ? strlen(persona_sys) : 0) + (summary ? strlen(summary) : 0) + 128;
    for (int i = 0; i < nmem; i++) cap += (mem[i] ? strlen(mem[i]) : 0) + 4;
    char *sys = (char *)malloc(cap); if (!sys) return NULL;
    int k = app(sys, cap, 0, "%s", persona_sys ? persona_sys : "");
    int got = 0;
    for (int i = 0; i < nmem; i++) if (mem[i] && mem[i][0]) { k = app(sys, cap, k, got ? "；%s" : "\n你记得关于用户的这些事：%s", mem[i]); got++; }
    if (got) k = app(sys, cap, k, "%s", "。");
    if (summary && summary[0]) k = app(sys, cap, k, "\n此前对话的摘要（供参考，不要复述）：%s", summary);
    cJSON *arr = cJSON_CreateArray();
    add_msg(arr, "system", sys); free(sys);
    for (int i = first < 0 ? 0 : first; i < n; i++) if (m[i].text && m[i].text[0]) add_msg(arr, m[i].ai ? "assistant" : "user", m[i].text);
    char *s = cJSON_PrintUnformatted(arr); cJSON_Delete(arr); return s;
}

/* ===================== 崩溃转储 ===================== */
static int ci_eq(const uint8_t *a, const char *b, size_t n) { for (size_t i = 0; i < n; i++) if (tolower(a[i]) != tolower((unsigned char)b[i])) return 0; return 1; }
int kcrash_redact(uint8_t *buf, size_t n, const char *const *sec, int ns)
{
    int hits = 0;
    for (int s = 0; s < ns; s++) {
        size_t l = sec[s] ? strlen(sec[s]) : 0;
        if (l < 6 || l > n) continue;
        for (size_t i = 0; i + l <= n; i++)
            if (buf[i] == (uint8_t)sec[s][0] && !memcmp(buf + i, sec[s], l)) { memset(buf + i, '*', l); hits++; i += l - 1; }
    }
    static const char *const MK[] = {"authorization:", "x-api-key:", "api-key=", "bearer "};
    for (size_t k = 0; k < sizeof MK / sizeof MK[0]; k++) {
        size_t l = strlen(MK[k]);
        for (size_t i = 0; i + l <= n; i++) {
            if (!ci_eq(buf + i, MK[k], l)) continue;
            size_t j = i + l, e = j; bool any = false;
            while (e < n && e - j < 200 && buf[e] && buf[e] != '\r' && buf[e] != '\n') { if (buf[e] != '*' && buf[e] != ' ') any = true; e++; }
            if (any) { for (size_t q = j; q < e; q++) if (buf[q] != ' ') buf[q] = '*'; hits++; }
            i = e ? e - 1 : i;
        }
    }
    return hits;
}
uint32_t crc32_buf(uint32_t crc, const void *d, size_t n);   /* r3_store.c：与 zlib / esp_rom_crc32_le(0, …) 相同 */
static uint32_t rd32le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
int kcrash_redact_image(uint8_t *buf, size_t n, const char *const *sec, int ns, int *crc)
{
    if (crc) *crc = 0;
    if (!buf || n < KCRASH_HDR_LEN + 4 + 4 || rd32le(buf) != n || memcmp(buf + KCRASH_HDR_LEN, "\x7f" "ELF", 4)) return kcrash_redact(buf, n, sec, ns);
    bool ok = crc32_buf(0, buf, n - 4) == rd32le(buf + n - 4);
    int hits = kcrash_redact(buf + KCRASH_HDR_LEN, n - KCRASH_HDR_LEN - 4, sec, ns);
    if (ok) { uint32_t c = crc32_buf(0, buf, n - 4); buf[n - 4] = (uint8_t)c; buf[n - 3] = (uint8_t)(c >> 8); buf[n - 2] = (uint8_t)(c >> 16); buf[n - 1] = (uint8_t)(c >> 24); }
    if (crc) *crc = ok ? 1 : -1;
    return hits;
}
const char *kcrash_cause_text(uint32_t c)
{
    static const char *const T[] = {"Instruction address misaligned", "Instruction access fault", "Illegal instruction", "Breakpoint", "Load address misaligned",
                                    "Load access fault", "Store address misaligned", "Store access fault", "Environment call from U-mode", "Environment call from S-mode", "Reserved", "Environment call from M-mode"};
    if (c & 0x80000000u) return "Interrupt";
    return c < sizeof T / sizeof T[0] ? T[c] : "Unknown";
}
char *kcrash_summary_json(const kcrash_sum_t *s)
{
    cJSON *o = cJSON_CreateObject(); char h[40];
    char task[17]; memcpy(task, s->task, 16); task[16] = 0;
    for (char *p = task; *p; p++) if ((unsigned char)*p < 0x20 || (unsigned char)*p >= 0x7F) *p = '?';
    cJSON_AddStringToObject(o, "task", task);
    snprintf(h, sizeof h, "0x%08x", (unsigned)s->pc); cJSON_AddStringToObject(o, "pc", h);
    cJSON_AddStringToObject(o, "cause", kcrash_cause_text(s->cause)); cJSON_AddNumberToObject(o, "causeCode", s->cause);
    cJSON *bt = cJSON_AddArrayToObject(o, "backtrace");
    for (int i = 0; i < s->nbt && i < 16; i++) { snprintf(h, sizeof h, "0x%08x", (unsigned)s->bt[i]); cJSON_AddItemToArray(bt, cJSON_CreateString(h)); }
    cJSON_AddBoolToObject(o, "btCorrupted", s->bt_corrupted);
    char hex[33]; for (int i = 0; i < 16; i++) snprintf(hex + i * 2, 3, "%02x", s->elf_sha[i]);
    cJSON_AddStringToObject(o, "elfSha256", hex);
    char *r = cJSON_PrintUnformatted(o); cJSON_Delete(o); return r;
}
