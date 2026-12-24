/* r3：日程、通知策略、朗读队列、计时持久化、记忆规则、AI 请求与错误、启动记录、自检报告、降雨窗口、IMU、电池、语音备忘 */
#include "kobi_r3.h"
#include "kobi_core.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

/* ================= 日程 ================= */
int sch_dim(int y, int m) { static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}; if (m < 1 || m > 12) return 0; return m == 2 && (y % 4 == 0 && (y % 100 || y % 400 == 0)) ? 29 : d[m - 1]; }
int sch_wday(int y, int m, int d) { static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4}; if (m < 3) y--; return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7; }
int64_t sch_days(int y, int m, int d)
{
    y -= m <= 2; int64_t era = (y >= 0 ? y : y - 399) / 400; int yoe = (int)(y - era * 400);
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
int64_t sch_min(int y, int m, int d, int hh, int mm) { return sch_days(y, m, d) * 1440 + hh * 60 + mm; }
void sch_from_min(int64_t t, int *Y, int *M, int *D, int *hh, int *mm)
{
    int64_t z = (t >= 0 ? t : t - 1439) / 1440; int64_t r = t - z * 1440;
    if (hh) *hh = (int)(r / 60); if (mm) *mm = (int)(r % 60);
    z += 719468; int64_t era = (z >= 0 ? z : z - 146096) / 146097; int doe = (int)(z - era * 146097);
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; int y = (int)(yoe + era * 400); int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153; int d = doy - (153 * mp + 2) / 5 + 1; int m = mp + (mp < 10 ? 3 : -9);
    if (Y) *Y = y + (m <= 2); if (M) *M = m; if (D) *D = d;
}
bool sch_valid(const sch_ev_t *e)
{
    return e->id > 0 && e->y >= 1970 && e->y <= 2200 && e->m >= 1 && e->m <= 12 && e->d >= 1 && e->d <= sch_dim(e->y, e->m) &&
           e->hh >= 0 && e->hh < 24 && e->mm >= 0 && e->mm < 60 && e->repeat >= 0 && e->repeat <= 3;
}
int sch_parse(const char *json, sch_ev_t *out, int max, char **bad, int *nbad)
{
    if (bad) *bad = NULL; if (nbad) *nbad = 0;
    cJSON *a = cJSON_Parse(json), *o;
    if (!cJSON_IsArray(a)) { cJSON_Delete(a); return -1; }
    cJSON *ba = cJSON_CreateArray(); int n = 0, nb = 0;
    cJSON_ArrayForEach(o, a) {
        sch_ev_t e; memset(&e, 0, sizeof e); e.remind = -1;
        cJSON *id = cJSON_GetObjectItem(o, "id"), *ti = cJSON_GetObjectItem(o, "title"), *da = cJSON_GetObjectItem(o, "date"), *tm = cJSON_GetObjectItem(o, "time");
        /* r4.0：兼容 r4.0-wip 的 kapi 写过的 {y,m,d,hh,mm} 数字格式（那一版 App 新建的日程会被隔离，这里读回来） */
        static const char *const LK[] = {"y", "m", "d", "hh", "mm"}; int lv[5]; bool legacy = true;
        for (int i = 0; i < 5; i++) { cJSON *x = cJSON_GetObjectItem(o, LK[i]); if (cJSON_IsNumber(x) && x->valuedouble == (int)x->valuedouble) lv[i] = x->valueint; else legacy = false; }
        bool strs = cJSON_IsString(da) && cJSON_IsString(tm);
        bool ok = cJSON_IsNumber(id) && (strs || legacy);
        if (ok) {
            e.id = id->valueint;
            snprintf(e.title, sizeof e.title, "%s", cJSON_IsString(ti) ? ti->valuestring : "");
            if (strs) ok = sscanf(da->valuestring, "%d-%d-%d", &e.y, &e.m, &e.d) == 3 && sscanf(tm->valuestring, "%d:%d", &e.hh, &e.mm) == 2;
            else { e.y = lv[0]; e.m = lv[1]; e.d = lv[2]; e.hh = lv[3]; e.mm = lv[4]; }
            cJSON *r = cJSON_GetObjectItem(o, "remind"), *rp = cJSON_GetObjectItem(o, "repeat"), *f = cJSON_GetObjectItem(o, "fired");
            e.remind = cJSON_IsNumber(r) ? r->valueint : -1;
            if (e.remind != -1 && e.remind != 0 && e.remind != 5 && e.remind != 10 && e.remind != 15 && e.remind != 30 && e.remind != 60) e.remind = -1;   /* r4.0：与协议一致，加 10 / 30 */
            e.repeat = cJSON_IsNumber(rp) ? rp->valueint : 0;
            if (cJSON_IsString(rp)) {   /* 协议写法（如从 App / mock 备份恢复）：none / daily / weekly / monthly */
                static const char *const RP[] = {"none", "daily", "weekly", "monthly"}; e.repeat = -1;
                for (int i = 0; i < 4; i++) if (!strcmp(rp->valuestring, RP[i])) e.repeat = i;
            }
            if (cJSON_IsNumber(f)) e.fired = (int64_t)f->valuedouble;
            else if (cJSON_IsString(f) && strlen(f->valuestring) == 8) {   /* r2 旧格式：按日 YYYYMMDD */
                int y, m, d; if (sscanf(f->valuestring, "%4d%2d%2d", &y, &m, &d) == 3 && ok) e.fired = sch_min(y, m, d, e.hh, e.mm);
            }
            { cJSON *fk = cJSON_GetObjectItem(o, "fk"); e.fk = cJSON_IsNumber(fk) && fk->valueint >= 0 && fk->valueint <= 3 ? fk->valueint : 0; }   /* r4.1 */
        }
        for (int i = 0; ok && i < n; i++) if (out[i].id == e.id) ok = false;   /* 重复 id 也隔离 */
        if (ok && sch_valid(&e) && n < max) out[n++] = e;
        else { cJSON_AddItemToArray(ba, cJSON_Duplicate(o, 1)); nb++; }
    }
    cJSON_Delete(a);
    if (bad && nb) *bad = cJSON_PrintUnformatted(ba);
    cJSON_Delete(ba);
    if (nbad) *nbad = nb;
    return n;
}
char *sch_to_json(const sch_ev_t *E, int n, const char *bad_json)
{
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < n; i++) {
        const sch_ev_t *e = &E[i]; cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", e->id); cJSON_AddStringToObject(o, "title", e->title);
        char ds[16]; snprintf(ds, sizeof ds, "%04d-%02d-%02d", e->y, e->m, e->d); cJSON_AddStringToObject(o, "date", ds);
        char ts[8]; snprintf(ts, sizeof ts, "%02d:%02d", e->hh, e->mm); cJSON_AddStringToObject(o, "time", ts);
        cJSON_AddNumberToObject(o, "remind", e->remind); cJSON_AddNumberToObject(o, "repeat", e->repeat);
        cJSON_AddNumberToObject(o, "fired", (double)e->fired);
        if (e->fk) cJSON_AddNumberToObject(o, "fk", e->fk);
        cJSON_AddItemToArray(a, o);
    }
    if (bad_json) { cJSON *b = cJSON_Parse(bad_json), *x; if (b) { while ((x = cJSON_DetachItemFromArray(b, 0))) { cJSON_AddBoolToObject(x, "_bad", 1); cJSON_AddItemToArray(a, x); } cJSON_Delete(b); } }
    char *s = cJSON_PrintUnformatted(a); cJSON_Delete(a); return s;
}
bool sch_on_day(const sch_ev_t *e, int y, int m, int d)
{
    int64_t a = sch_days(e->y, e->m, e->d), b = sch_days(y, m, d);
    if (b < a) return false;
    switch (e->repeat) {
    case 0: return a == b;
    case 1: return true;
    case 2: return (b - a) % 7 == 0;
    default: return d == e->d;
    }
}
int64_t sch_next_occ(const sch_ev_t *e, int64_t now, int64_t *fire_at)
{
    int64_t day = (now >= 0 ? now : now - 1439) / 1440;
    for (int64_t k = day - 1; k < day + 400; k++) {
        int y, m, d; sch_from_min(k * 1440, &y, &m, &d, NULL, NULL);
        if (!sch_on_day(e, y, m, d)) continue;
        int64_t o = sch_min(y, m, d, e->hh, e->mm);
        if (o + 5 < now) continue;
        if (fire_at) *fire_at = o - (e->remind > 0 ? e->remind : 0);
        return o;
    }
    return -1;
}
int64_t sch_due(const sch_ev_t *e, int64_t now)
{
    if (e->remind < 0) return -1;
    int64_t day = (now >= 0 ? now : now - 1439) / 1440;
    for (int64_t k = day - 1; k <= day + 1; k++) {
        int y, m, d; sch_from_min(k * 1440, &y, &m, &d, NULL, NULL);
        if (!sch_on_day(e, y, m, d)) continue;
        int64_t o = sch_min(y, m, d, e->hh, e->mm);
        if (o - e->remind <= now && now <= o + 5 && o > e->fired) return o;
    }
    return -1;
}
int64_t sch_check(const sch_ev_t *e, int64_t now, int *kind)
{
    *kind = SCH_FK_NONE;
    if (e->remind < 0) return -1;
    int64_t o = sch_due(e, now); if (o >= 0) { *kind = SCH_FK_ON_TIME; return o; }
    int64_t day = (now >= 0 ? now : now - 1439) / 1440, best = -1;
    for (int64_t k = day - 1; k <= day; k++) {   /* 回看 24 小时：最多跨一次午夜 */
        int y, m, d; sch_from_min(k * 1440, &y, &m, &d, NULL, NULL);
        if (!sch_on_day(e, y, m, d)) continue;
        int64_t x = sch_min(y, m, d, e->hh, e->mm);
        if (x + 5 < now && x >= now - SCH_MISS_LOOKBACK && x > e->fired && x > best) best = x;
    }
    if (best < 0) return -1;
    *kind = now <= best + SCH_LATE_WIN ? SCH_FK_LATE : SCH_FK_MISSED;
    return best;
}
void sch_edit_apply(sch_ev_t *old_ev, const sch_ev_t *n)
{
    bool when = old_ev->y != n->y || old_ev->m != n->m || old_ev->d != n->d || old_ev->hh != n->hh || old_ev->mm != n->mm || old_ev->repeat != n->repeat || old_ev->remind != n->remind;
    int64_t fired = old_ev->fired;
    *old_ev = *n;
    old_ev->fired = when ? 0 : fired;
    if (when) old_ev->fk = 0;
}
void sch_year_range(int cur, int *lo, int *hi) { *lo = cur - 1; *hi = cur + 8; }

/* ================= 通知 ================= */
np_t notif_policy(bool dnd, bool allow, nk_kind_t k, bool off)
{
    np_t p = {true, true, true, true};
    bool alarm = k == NK_TIMER || k == NK_POMO || k == NK_CAL;
    if (dnd) {
        if (alarm && allow) { p.banner = true; p.wake = true; p.sound = true; }
        else { p.banner = false; p.wake = false; p.sound = false; }
    }
    if (off && !p.wake) p.banner = false;
    return p;
}
bool nq_push(nq_t *q, const nq_item_t *it)
{
    bool drop = false;
    if (q->n == NQ_MAX) { memmove(&q->q[0], &q->q[1], sizeof(nq_item_t) * (NQ_MAX - 1)); q->n--; drop = true; }
    q->q[q->n++] = *it;
    return !drop;
}
bool nq_pop(nq_t *q, nq_item_t *out)
{
    if (!q->n) return false;
    *out = q->q[0]; memmove(&q->q[0], &q->q[1], sizeof(nq_item_t) * (q->n - 1)); q->n--;
    return true;
}
void snd_request(snd_retry_t *s, uint32_t now, uint32_t win) { s->pending = true; s->deadline = now + win; s->tries = 0; }
bool snd_tick(snd_retry_t *s, uint32_t now)
{
    if (!s->pending) return false;
    if ((int32_t)(now - s->deadline) > 0) { s->pending = false; return false; }
    return true;
}
void snd_result(snd_retry_t *s, bool played) { s->tries++; if (played) s->pending = false; }

/* ================= 朗读队列 ================= */
void tq_init(tq_t *q) { memset(q, 0, sizeof *q); }
bool tq_push(tq_t *q, const char *t, int a, int b)
{
    if (b <= a) return true;
    if (q->n >= TQ_MAX) return false;
    char *s = (char *)malloc(b - a + 1); if (!s) return false;
    memcpy(s, t + a, b - a); s[b - a] = 0; q->s[q->n++] = s;
    return true;
}
char *tq_pop(tq_t *q) { if (!q->n) return NULL; char *s = q->s[0]; memmove(q->s, q->s + 1, sizeof(char *) * (--q->n)); return s; }
void tq_stop(tq_t *q) { for (int i = 0; i < q->n; i++) free(q->s[i]); q->n = 0; q->gen++; q->speaking = false; }
bool tq_done_valid(const tq_t *q, uint32_t gen) { return gen == q->gen; }
int tq_feed(tq_t *q, const char *text, int from, bool final)
{
    int end;
    while ((end = ai_next_sentence_end(text, from)) > 0) { if (!tq_push(q, text, from, end)) return from; from = end; }
    int len = (int)strlen(text);
    if (final && from < len && tq_push(q, text, from, len)) from = len;
    return from;
}

/* ================= 计时持久化 ================= */
bool rtc_restore_utc(int format, int64_t raw_epoch, bool (*format_write)(int, void *),
                     bool (*rtc_write)(int64_t, void *), void *ctx, int64_t *utc)
{
    const int64_t lower = KOBI_TRUST_EPOCH;
    const int64_t upper = INT64_C(3155760000);   /* 2070-01-01, hardware stores 1970–2069 */
    if (!utc || raw_epoch < lower || raw_epoch >= upper) return false;
    if (format == RTC_FMT_UTC) { *utc = raw_epoch; return true; }
    if (format != RTC_FMT_LEGACY_LOCAL || !format_write || !rtc_write) return false;
    int64_t corrected = raw_epoch - 8 * 3600;   /* original fixed Asia/Shanghai convention */
    if (corrected < lower) return false;
    /* Persist pending before touching the chip. If either later write fails,
       do not guess the basis after reboot (could otherwise subtract twice). */
    if (!format_write(RTC_FMT_PENDING, ctx) || !rtc_write(corrected, ctx) ||
        !format_write(RTC_FMT_UTC, ctx)) return false;
    *utc = corrected;
    return true;
}
void tp_to_str(const tp_state_t *t, char *o, size_t c) { snprintf(o, c, "%d %d %lld %d %d %d", t->st, t->dur_s, (long long)t->end_epoch, t->remain_s, t->phase, t->done); }
bool tp_from_str(tp_state_t *t, const char *s)
{
    long long e; memset(t, 0, sizeof *t);
    if (!s || sscanf(s, "%d %d %lld %d %d %d", &t->st, &t->dur_s, &e, &t->remain_s, &t->phase, &t->done) != 6) return false;
    t->end_epoch = e;
    if (t->st < 0 || t->st > 2 || t->dur_s < 1 || t->dur_s > TP_MAX_SEC ||
        t->remain_s < 0 || t->remain_s > t->dur_s || t->done < 0 || t->done > 1000000) {
        memset(t, 0, sizeof *t); return false;
    }
    return true;
}
int tp_restore(tp_state_t *t, int64_t now, bool *due)
{
    *due = false;
    if (t->st == 1) {
        /* A legacy snapshot written from default Unix time also has an
           untrustworthy deadline, even after the current boot has synced. */
        if (now < KOBI_TRUST_EPOCH || t->end_epoch < KOBI_TRUST_EPOCH) { t->st = 2; return t->remain_s; }
        /* Bound before subtraction; a backward jump must not extend timers. */
        if (t->end_epoch > now && t->end_epoch - now > t->remain_s) {
            t->st = 2; return t->remain_s;
        }
        int64_t left = t->end_epoch - now;
        if (left <= 0) { *due = true; t->st = 0; t->remain_s = t->dur_s; return 0; }
        return (int)left;
    }
    return t->remain_s;
}

/* ================= 长期记忆规则 ================= */
static int u8len(unsigned char c) { return c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4; }
static void take_until(const char *s, const char *stops, char *o, size_t cap, int maxch)
{
    size_t n = 0; int ch = 0;
    while (*s && ch < maxch && n + 5 < cap) {
        int l = u8len((unsigned char)*s);
        bool stop = false;
        for (const char *q = stops; *q; q += u8len((unsigned char)*q)) if (!strncmp(s, q, u8len((unsigned char)*q)) && u8len((unsigned char)*q) == l) { stop = true; break; }
        if (stop) break;
        if (strnlen(s,(size_t)l)<(size_t)l) break;
        memcpy(o + n, s, l); n += l; s += l; ch++;
    }
    o[n] = 0;
}
static bool starts_any(const char *p, const char *const *w) { for (int i = 0; w[i]; i++) if (!strncmp(p, w[i], strlen(w[i]))) return true; return false; }
int ltm_rules(const char *q, char (*out)[64], int max)
{
    int n = 0; if (!q || !max) return 0;
    /* 疑问 / 假设 / 转述的句子不当作事实 */
    static const char *const Q[] = {"吗", "？", "?", "如果", "假如", "要是", "是不是", "谁", "什么", NULL};
    for (int i = 0; Q[i]; i++) if (strstr(q, Q[i])) return 0;
    static const char *const quote[]={"他说","她说","听说","告诉我","说我","问我","“","转述","比如","例如","曾经住在","以前我住在",NULL};
    for (int i=0;quote[i];i++) if (strstr(q,quote[i])) return 0;
    const char *P = "，。！？,.!?；;、 ";
    const char *p; char v[64];
    if ((p = strstr(q, "我叫")) || (p = strstr(q, "我的名字是"))) {
        bool jiao = !strncmp(p, "我叫", 6);
        const char *s = p + (jiao ? 6 : 15);
        static const char *const NOT_NAME[] = {"你", "他", "她", "它", "们", "人", "车", "醒", "过", "外卖", "了", "不", "大家", NULL};
        bool neg = p > q + 2 && !strncmp(p - 3, "不", 3);
        if (!neg && !(jiao && starts_any(s, NOT_NAME))) {
            take_until(s, P, v, sizeof v, 6);
            if (v[0] && n < max) snprintf(out[n++], 64, "用户叫%s", v);
        }
    }
    static const char *const LIKE[] = {"我最喜欢", "我很喜欢", "我喜欢", "我爱", NULL};
    for (int i = 0; LIKE[i]; i++) if ((p = strstr(q, LIKE[i]))) {
        if (strstr(q, "不喜欢") || strstr(q, "不爱") || strstr(q, "没那么喜欢")) break;
        take_until(p + strlen(LIKE[i]), P, v, sizeof v, 12);
        static const char *const NO[] = {"你", "吗", "吧", NULL};
        if (v[0] && !starts_any(v, NO) && n < max) snprintf(out[n++], 64, "喜欢%s", v);
        break;
    }
    if ((p = strstr(q, "我住在")) && !strstr(q, "不住在")) {
        take_until(p+9,P,v,sizeof v,12);
        static const char *const stop[]={"工作","上学","生活","读书","上班","出差","但是","准备",NULL};
        for (int i=0;stop[i];i++) {char *at=strstr(v,stop[i]); if (at) *at=0;}
        if (v[0] && n < max) snprintf(out[n++], 64, "常在%s", v);
    }
    return n;
}

/* ================= AI 请求 / 语音 JSON / 错误 ================= */
char *ai_build_tts_body(const char *model, const char *voice, const char *text, float speed)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "model", model ? model : ""); cJSON_AddStringToObject(o, "voice", voice ? voice : "nova");
    cJSON_AddStringToObject(o, "input", text ? text : ""); cJSON_AddStringToObject(o, "response_format", "pcm");
    if (speed >= .5f && speed <= 2.f && (speed < .995f || speed > 1.005f)) cJSON_AddNumberToObject(o, "speed", floor(speed * 100. + .5) / 100.);
    char *s = cJSON_PrintUnformatted(o); cJSON_Delete(o); return s;
}
char *ai_parse_stt_text(const char *json)
{
    cJSON *o = cJSON_Parse(json); if (!o) return NULL;
    cJSON *t = cJSON_GetObjectItem(o, "text");
    char *r = cJSON_IsString(t) ? strdup(t->valuestring) : NULL;
    cJSON_Delete(o); return r;
}
ai_err_t ai_classify(int st, bool timeout, bool no_conn)
{
    if (no_conn) return AE_NET;
    if (timeout) return AE_TIMEOUT;
    if (st == 401 || st == 403) return AE_AUTH;
    if (st == 429 || st == 402) return AE_RATE;
    if (st == 404) return AE_MODEL;
    if (st >= 500) return AE_SERVER;
    if (st == 200) return AE_NONE;
    return st < 0 ? AE_NET : AE_OTHER;
}
const char *ai_err_text(ai_err_t e)
{
    static const char *const T[] = {"", "API Key 无效", "请求太频繁或额度不足", "服务响应超时", "网络不可用", "AI 服务暂时故障", "模型不存在", "回复中断", "回复数据过长", "请求失败"};
    return T[e];
}
const char *ai_err_hint(ai_err_t e)
{
    static const char *const H[] = {"", "到设置 › AI 服务核对 Key", "稍等片刻再试，或检查账户余额", "稍后重试", "检查 Wi-Fi 是否已连接", "稍后重试，或换一个服务商", "到默认模型里重新选择", "可以点重试", "换个问法，或减少上下文", "稍后重试"};
    return H[e];
}
char *ai_build_messages3(const char *name, int persona, int rl, const char *const *mem, int nmem, const char *const *texts, const int *roles, int n, size_t budget)
{
    cJSON *arr = cJSON_CreateArray();
    char sys[1600];
    static const char *const PS[] = {
        "性格温柔：语气体贴，句子短而舒缓，先回应感受再给答案。表情多用 calm 或 happy。",
        "性格活泼：语气热情轻快，可以用感叹句，回答一到三句。表情多用 happy 或 surprised。",
        "性格平静：语气克制，尽量一两句话说完，不用感叹号。表情多用 calm。",
        "性格调皮：语气俏皮，偶尔开个小玩笑，但一定给出有用的答案。表情多用 curious 或 happy。"};
    static const char *const LR[] = {"请用简体中文回答。", "Always reply in English.", "使用用户提问所用的语言回答。"};
    int k = snprintf(sys, sizeof sys, "你是桌宠 %s，回答简短口语化。%s回复第一行以 [emo:calm|happy|curious|puzzled|surprised|aggrieved] 标记情绪，标记不会展示给用户。%s",
                     name && name[0] ? name : "Kobi", PS[persona >= 0 && persona < 4 ? persona : 1], LR[rl >= 0 && rl <= 2 ? rl : 0]);
    if (mem && nmem > 0 && k < (int)sizeof sys) {
        k += snprintf(sys + k, sizeof sys - k, "你记得关于用户的这些事：");
        for (int i = 0; i < nmem && k < (int)sizeof sys - 8; i++) if (mem[i] && mem[i][0]) k += snprintf(sys + k, sizeof sys - k, "%s%s", i ? "；" : "", mem[i]);
        if (k < (int)sizeof sys) snprintf(sys + k, sizeof sys - k, "。");
    }
    cJSON *m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "role", "system"); cJSON_AddStringToObject(m, "content", sys); cJSON_AddItemToArray(arr, m);
    /* 上下文预算：从最新往前累计，超出预算的旧消息不带（最新一条总是带上） */
    int first = n; size_t tot = 0;
    for (int i = n - 1; i >= 0; i--) { size_t l = texts[i] ? strlen(texts[i]) : 0; if (budget && tot + l > budget && i < n - 1) break; tot += l; first = i; }
    for (int i = first; i < n; i++) {
        if (!texts[i] || !texts[i][0]) continue;
        m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "role", roles[i] ? "assistant" : "user"); cJSON_AddStringToObject(m, "content", texts[i]); cJSON_AddItemToArray(arr, m);
    }
    char *s = cJSON_PrintUnformatted(arr); cJSON_Delete(arr); return s;
}
char *ai_build_chat_body2(const char *model, const char *msgs, int max_tokens)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "model", model); cJSON_AddBoolToObject(o, "stream", true);
    if (max_tokens > 0) cJSON_AddNumberToObject(o, "max_tokens", max_tokens);
    cJSON *a = cJSON_Parse(msgs); if (!a) a = cJSON_CreateArray();
    cJSON_AddItemToObject(o, "messages", a);
    char *s = cJSON_PrintUnformatted(o); cJSON_Delete(o); return s;
}
const char *text_alt_for(uint32_t cp)
{
    switch (cp) {
    case 0x1F44D: return "[赞]";
    case 0x2764: case 0x1F496: case 0x1F49B: case 0x1F499: case 0x1F49A: case 0x1F49C: return "[心]";
    case 0x1F602: case 0x1F923: return "[笑哭]";
    case 0x1F60A: case 0x1F642: case 0x263A: return "[微笑]";
    case 0x1F622: case 0x1F62D: return "[哭]";
    case 0x2713: case 0x2714: case 0x2705: return "√";
    case 0x274C: case 0x2716: return "×";
    case 0x2600: case 0x1F31E: return "[晴]";
    case 0x2601: return "[云]";
    case 0x1F327: case 0x2614: return "[雨]";
    case 0x2248: return "≈";
    case 0x2212: return "-";
    case 0x00B2: return "^2";
    case 0x00B3: return "^3";
    case 0x00BD: return "1/2";
    case 0x2026: return "…";
    }
    if ((cp >= 0x1F300 && cp <= 0x1FAFF) || (cp >= 0x2600 && cp <= 0x27BF)) return "[表情]";
    if (cp == 0xFE0F || cp == 0x200D) return "";
    return NULL;
}

/* ================= 启动记录 ================= */
const char *boot_stage_name(int s)
{
    static const char *const N[] = {"未开始", "启动", "I²C 总线", "IO 扩展器", "NVS", "SD 卡", "显示", "音频", "传感器", "Wi-Fi 驱动", "平台层", "界面", "运行中"};
    return s >= 0 && s <= BS_RUNNING ? N[s] : "未知";
}
void boot_rec_update(boot_rec_t *b, int prev, bool abnormal)
{
    b->last_stage = prev;
    if (prev == 0) { b->crash_streak = 0; }
    else if (prev != BS_RUNNING || abnormal) b->crash_streak++;
    else b->crash_streak = 0;
    b->safe_mode = b->crash_streak >= 3;
}

/* ================= 自检报告 ================= */
char *selftest_report(const st_item_t *it, int n, const char *ver, const char *board, const char *when)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "firmware", ver); cJSON_AddStringToObject(o, "board", board); cJSON_AddStringToObject(o, "time", when ? when : "");
    static const char *const R[] = {"pending", "pass", "fail", "skip"};
    int np = 0, nf = 0;
    cJSON *a = cJSON_AddArrayToObject(o, "items");
    for (int i = 0; i < n; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddStringToObject(x, "id", it[i].id); cJSON_AddStringToObject(x, "name", it[i].name);
        cJSON_AddStringToObject(x, "result", R[it[i].r]); cJSON_AddStringToObject(x, "detail", it[i].detail);
        cJSON_AddItemToArray(a, x);
        np += it[i].r == ST_PASS; nf += it[i].r == ST_FAIL;
    }
    cJSON_AddNumberToObject(o, "pass", np); cJSON_AddNumberToObject(o, "fail", nf);
    char *s = cJSON_Print(o); cJSON_Delete(o); return s;
}

/* ================= 降雨窗口 ================= */
bool wx_rain_window(const int *prob, const int *hour, int n, int th, int *h0, int *h1, int *pmax)
{
    for (int i = 0; i < n; i++) if (prob[i] >= th) {
        int j = i, mx = 0;
        while (j < n && prob[j] >= th) { if (prob[j] > mx) mx = prob[j]; j++; }
        *h0 = hour[i]; *h1 = (hour[j - 1] + 1) % 24; *pmax = mx;
        return true;
    }
    return false;
}

/* ================= IMU 姿态 ================= */
void imu_det_init(imu_det_t *d) { memset(d, 0, sizeof *d); d->pose = IMU_FLAT; d->mag_lp = 1; }
int imu_det_feed(imu_det_t *d, float ax, float ay, float az, int dt)
{
    float mag = sqrtf(ax * ax + ay * ay + az * az);
    d->mag_lp += (mag - d->mag_lp) * .3f;
    bool flat = az > .9f && fabsf(mag - 1) < .08f;
    bool inv = az < -.7f;
    if (inv) { d->inv_ms += dt; if (d->inv_ms >= 3000 && !d->suggest_flip) { d->suggest_flip = true; d->pose = IMU_INVERTED; return 3; } return 0; }
    d->inv_ms = 0; d->suggest_flip = false;
    if (d->pose != IMU_LIFTED) {
        if (fabsf(mag - 1) > .25f || az < .75f) { d->lift_ms += dt; if (d->lift_ms >= 120) { d->pose = IMU_LIFTED; d->still_ms = 0; d->lift_ms = 0; return 1; } }
        else { d->lift_ms = 0; d->pose = IMU_FLAT; }
    } else {
        if (flat) { d->still_ms += dt; if (d->still_ms >= 600) { d->pose = IMU_FLAT; d->still_ms = 0; return 2; } }
        else d->still_ms = 0;
    }
    return 0;
}

/* ================= 电池 ================= */
int battery_percent(float v)
{
    static const float V[] = {3.30f, 3.50f, 3.60f, 3.70f, 3.75f, 3.80f, 3.90f, 4.00f, 4.10f, 4.20f};
    static const int P[] = {0, 8, 15, 30, 40, 50, 65, 80, 90, 100};
    if (!(v > V[0])) return 0;
    if (v >= V[9]) return 100;
    for (int i = 1; i < 10; i++) if (v < V[i]) return P[i - 1] + (int)((v - V[i - 1]) / (V[i] - V[i - 1]) * (P[i] - P[i - 1]) + .5f);
    return 100;
}

/* ================= 语音备忘索引 ================= */
char *vm_to_json(const vm_item_t *v, int n)
{
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < n; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", v[i].id); cJSON_AddNumberToObject(o, "ts", (double)v[i].ts); cJSON_AddNumberToObject(o, "ms", v[i].ms);
        cJSON_AddStringToObject(o, "text", v[i].text); cJSON_AddNumberToObject(o, "st", v[i].state);
        cJSON_AddItemToArray(a, o);
    }
    char *s = cJSON_PrintUnformatted(a); cJSON_Delete(a); return s;
}
int vm_from_json(const char *json, vm_item_t *v, int max)
{
    cJSON *a = cJSON_Parse(json), *o; int n = 0;
    cJSON_ArrayForEach(o, a) {
        if (n >= max) break;
        cJSON *id = cJSON_GetObjectItem(o, "id"); if (!cJSON_IsNumber(id)) continue;
        vm_item_t *x = &v[n++]; memset(x, 0, sizeof *x);
        x->id = (uint32_t)id->valuedouble;
        cJSON *t = cJSON_GetObjectItem(o, "ts"), *ms = cJSON_GetObjectItem(o, "ms"), *tx = cJSON_GetObjectItem(o, "text"), *st = cJSON_GetObjectItem(o, "st");
        x->ts = cJSON_IsNumber(t) ? (int64_t)t->valuedouble : 0; x->ms = cJSON_IsNumber(ms) ? ms->valueint : 0;
        snprintf(x->text, sizeof x->text, "%s", cJSON_IsString(tx) ? tx->valuestring : ""); x->state = cJSON_IsNumber(st) ? st->valueint : 0;
    }
    cJSON_Delete(a); return n;
}
