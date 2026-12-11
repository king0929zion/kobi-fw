/* Kobi OS r4.2：室内温湿度（纯逻辑） */
#include "kenv.h"
#include "kobi_r3.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static kenv_host_t H;
typedef struct { int32_t slot; int16_t t10; uint8_t rh; uint8_t n; } pt_t;   /* slot = ts / 600 */
static pt_t *R;            /* 环形 KENV_SLOTS（malloc，不占 .bss） */
static int s_head, s_cnt;
static struct { int32_t slot; double ts, hs; int n; } A;   /* 当前 10 分钟段的累计 */
static kenv_state_t s_st;
static int s_fail;
static float s_t, s_h, s_rt, s_rh, s_off_eff;
static float s_base = -1.5f;
static bool s_alerts = true, s_dirty;
static int64_t s_last_save, s_out_since[4], s_last_alert[4];
static uint32_t s_saves;

static int64_t now_s(void) { return H.now ? H.now() : 0; }
void kenv_set_offset(float c) { if (c < -5.f) c = -5.f; if (c > 2.f) c = 2.f; s_base = roundf(c * 10) / 10; }
float kenv_offset(void) { return s_base; }
void kenv_set_alerts(bool on) { s_alerts = on; }
void kenv_reset(void) { if (R) memset(R, 0, sizeof(pt_t) * KENV_SLOTS); s_head = s_cnt = 0; memset(&A, 0, sizeof A); s_st = KENV_UNKNOWN; s_fail = 0; s_dirty = false; s_last_save = 0; memset(s_out_since, 0, sizeof s_out_since); memset(s_last_alert, 0, sizeof s_last_alert); s_saves = 0; }
uint32_t kenv_save_count(void) { return s_saves; }

/* ---------- 补偿（未标定：基础偏移 + 背光项 0.01 °C/%，开机按 6 分钟时间常数逼近） ---------- */
float kenv_comp_temp(float raw, float base, int bl, uint32_t up)
{
    if (bl < 0) bl = 0; if (bl > 100) bl = 100;
    float full = base - 0.01f * (float)bl;
    float f = 1.f - expf(-(float)up / 360.f);
    return raw + full * f;
}
static float psat(float t) { return 6.112f * expf(17.62f * t / (243.12f + t)); }   /* Magnus（hPa） */
float kenv_comp_rh(float rh, float rt, float t)
{
    float v = rh * psat(rt) / psat(t);
    return v < 0 ? 0 : v > 100 ? 100 : v;
}
/* 舒适度（参照 GB/T 18883-2022 室内温湿度，简化） */
kenv_tlevel_t kenv_tlevel(float t) { return t < 16 ? KC_COLD : t < 20 ? KC_COOL : t <= 26 ? KC_OK : t <= 28 ? KC_WARM : KC_HOT; }
kenv_hlevel_t kenv_hlevel(float h) { return h < 30 ? KH_DRY : h > 70 ? KH_HUMID : KH_OK; }
static const char *const TT[] = {"冷", "偏凉", "舒适", "偏暖", "热"}, *const HT[] = {"干燥", "适中", "潮湿"};
static const char *const TID[] = {"cold", "cool", "comfortable", "warm", "hot"}, *const HID[] = {"dry", "normal", "humid"};
const char *kenv_comfort_text(float t, float h, char *o, size_t cap)
{
    kenv_tlevel_t a = kenv_tlevel(t); kenv_hlevel_t b = kenv_hlevel(h);
    if (a == KC_OK && b == KH_OK) snprintf(o, cap, "舒适");
    else if (a == KC_OK) snprintf(o, cap, "%s", HT[b]);
    else if (b == KH_OK) snprintf(o, cap, "%s", TT[a]);
    else snprintf(o, cap, "%s · %s", TT[a], HT[b]);
    return o;
}
const char *kenv_level_id(float t, float h)
{
    kenv_tlevel_t a = kenv_tlevel(t); kenv_hlevel_t b = kenv_hlevel(h);
    int sa = a == KC_OK ? 0 : (a == KC_COLD || a == KC_HOT) ? 2 : 1, sb = b == KH_OK ? 0 : 1;
    if (!sa && !sb) return "comfortable";
    return sa >= sb ? TID[a] : HID[b];
}

/* ---------- 环形 ---------- */
static pt_t *at(int i) { return &R[(s_head - s_cnt + i + KENV_SLOTS * 2) % KENV_SLOTS]; }   /* 0 = 最旧 */
static void push(int32_t slot, float t, float h, int n)
{
    if (!R) return;
    if (s_cnt && at(s_cnt - 1)->slot >= slot) return;   /* 时间倒退（校时）：丢弃 */
    pt_t *p = &R[s_head]; p->slot = slot; p->t10 = (int16_t)lroundf(t * 10); p->rh = (uint8_t)lroundf(h); p->n = (uint8_t)(n > 255 ? 255 : n);
    s_head = (s_head + 1) % KENV_SLOTS; if (s_cnt < KENV_SLOTS) s_cnt++;
    s_dirty = true;
}
static void flush_acc(void) { if (A.n) push(A.slot, (float)(A.ts / A.n), (float)(A.hs / A.n), A.n); memset(&A, 0, sizeof A); }

static void check_alert(int k, bool out, const char *txt)
{
    int64_t n = now_s();
    if (!out) { s_out_since[k] = 0; return; }
    if (!s_out_since[k]) s_out_since[k] = n;
    if (n - s_out_since[k] >= 1800 && (!s_last_alert[k] || n - s_last_alert[k] >= 6 * 3600)) {
        s_last_alert[k] = n;
        if (s_alerts && H.alert) H.alert(txt);
    }
}

bool kenv_sample(void)
{
    float t = 0, h = 0;
    bool ok = H.read && H.read(&t, &h) && t > -40 && t < 85 && h >= 0 && h <= 100 && !isnan(t) && !isnan(h);
    kenv_state_t old = s_st;
    if (!ok) {
        if (++s_fail >= KENV_MISS_N) s_st = KENV_MISSING;
        if (s_st != old && H.changed) H.changed();
        return false;
    }
    s_fail = 0;
    uint32_t up = H.uptime ? H.uptime() : 100000;
    s_rt = t; s_rh = h;
    s_t = kenv_comp_temp(t, s_base, H.brightness ? H.brightness() : 50, up);
    s_off_eff = s_t - t;
    s_h = kenv_comp_rh(h, t, s_t);
    s_st = up < KENV_WARM_SEC ? KENV_WARMING : KENV_OK;
    int32_t slot = (int32_t)(now_s() / KENV_SLOT_SEC);
    if (A.n && A.slot != slot) flush_acc();
    A.slot = slot; A.ts += s_t; A.hs += s_h; A.n++;
    check_alert(0, s_h < 30, "空气有点干，记得喝水，可以开加湿器");
    check_alert(1, s_h > 75, "屋里有点潮，开窗通通风吧");
    check_alert(2, s_t > 30, "屋里有点热，注意降温");
    check_alert(3, s_t < 14, "屋里有点冷，多穿一件");
    if (H.changed) H.changed();
    return true;
}

kenv_state_t kenv_state(void) { return s_st; }
bool kenv_present(void) { return s_st == KENV_OK || s_st == KENV_WARMING; }
bool kenv_now(float *t, float *h) { if (!kenv_present()) return false; if (t) *t = s_t; if (h) *h = s_h; return true; }
bool kenv_raw(float *t, float *h) { if (!kenv_present()) return false; if (t) *t = s_rt; if (h) *h = s_rh; return true; }
float kenv_offset_eff(void) { return s_off_eff; }

int kenv_points(kenv_pt_t *o, int max, int hours)
{
    int64_t from = now_s() - (int64_t)hours * 3600; int k = 0;
    for (int i = 0; i < s_cnt && k < max; i++) { pt_t *p = at(i); int64_t ts = (int64_t)p->slot * KENV_SLOT_SEC; if (ts < from) continue; o[k].ts = ts; o[k].t = p->t10 / 10.f; o[k].rh = p->rh; k++; }
    if (A.n && k < max && (int64_t)A.slot * KENV_SLOT_SEC >= from) { o[k].ts = (int64_t)A.slot * KENV_SLOT_SEC; o[k].t = (float)(A.ts / A.n); o[k].rh = (float)(A.hs / A.n); k++; }
    return k;
}
bool kenv_day(float *tmin, float *tmax, float *hmin, float *hmax)
{
    kenv_pt_t *p = (kenv_pt_t *)malloc(sizeof *p * (KENV_SLOTS + 1)); if (!p) return false;
    int n = kenv_points(p, KENV_SLOTS + 1, 24);
    if (!n) { free(p); return false; }
    *tmin = *tmax = p[0].t; *hmin = *hmax = p[0].rh;
    for (int i = 1; i < n; i++) { if (p[i].t < *tmin) *tmin = p[i].t; if (p[i].t > *tmax) *tmax = p[i].t; if (p[i].rh < *hmin) *hmin = p[i].rh; if (p[i].rh > *hmax) *hmax = p[i].rh; }
    free(p); return true;
}
int kenv_trend(void)
{
    kenv_pt_t p[13]; int n = kenv_points(p, 13, 2);   /* 最近 2 小时 */
    if (n < 4) return 0;
    int h = n / 2; double a = 0, b = 0; for (int i = 0; i < h; i++) a += p[i].t; for (int i = h; i < n; i++) b += p[i].t;
    double d = b / (n - h) - a / h;
    return d > .3 ? 1 : d < -.3 ? -1 : 0;
}

static cJSON *num1(float v) { return cJSON_CreateNumber(roundf(v * 10) / 10); }
cJSON *kenv_json(void)
{
    cJSON *o = cJSON_CreateObject();
    bool pr = kenv_present();
    cJSON_AddBoolToObject(o, "present", pr);
    cJSON_AddStringToObject(o, "state", s_st == KENV_MISSING ? "missing" : s_st == KENV_WARMING ? "warming" : s_st == KENV_OK ? "ok" : "unknown");
    if (!pr) {
        static const char *const K[] = {"tempC", "rh", "rawTempC", "rawRh", "comfort", "at", "day"};
        for (int i = 0; i < 7; i++) cJSON_AddNullToObject(o, K[i]);
        cJSON_AddItemToObject(o, "offsetC", num1(s_base));
        return o;
    }
    cJSON_AddItemToObject(o, "tempC", num1(s_t)); cJSON_AddNumberToObject(o, "rh", lroundf(s_h));
    cJSON_AddItemToObject(o, "rawTempC", num1(s_rt)); cJSON_AddNumberToObject(o, "rawRh", lroundf(s_rh));
    cJSON_AddItemToObject(o, "offsetC", num1(s_off_eff));
    cJSON *c = cJSON_AddObjectToObject(o, "comfort"); char tx[32];
    cJSON_AddStringToObject(c, "level", kenv_level_id(s_t, s_h)); cJSON_AddStringToObject(c, "text", kenv_comfort_text(s_t, s_h, tx, sizeof tx));
    cJSON_AddStringToObject(c, "temp", TID[kenv_tlevel(s_t)]); cJSON_AddStringToObject(c, "humidity", HID[kenv_hlevel(s_h)]);
    cJSON_AddNumberToObject(o, "at", (double)now_s());
    float a, b, x, y;
    if (kenv_day(&a, &b, &x, &y)) { cJSON *d = cJSON_AddObjectToObject(o, "day"); cJSON_AddItemToObject(d, "minC", num1(a)); cJSON_AddItemToObject(d, "maxC", num1(b));
        cJSON_AddNumberToObject(d, "minRh", lroundf(x)); cJSON_AddNumberToObject(d, "maxRh", lroundf(y));
        int tr = kenv_trend(); cJSON_AddStringToObject(d, "trend", tr > 0 ? "rising" : tr < 0 ? "falling" : "steady"); }
    else cJSON_AddNullToObject(o, "day");
    return o;
}
cJSON *kenv_history_json(int hours)
{
    if (hours < 1) hours = 1; if (hours > 24) hours = 24;
    cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "interval", KENV_SLOT_SEC);
    cJSON *it = cJSON_AddArrayToObject(o, "items");
    if (!kenv_present() && s_st == KENV_MISSING) return o;
    kenv_pt_t *p = (kenv_pt_t *)malloc(sizeof *p * (KENV_SLOTS + 1)); if (!p) return o;
    int n = kenv_points(p, KENV_SLOTS + 1, hours);
    for (int i = 0; i < n; i++) { cJSON *x = cJSON_CreateArray(); cJSON_AddItemToArray(x, cJSON_CreateNumber((double)p[i].ts)); cJSON_AddItemToArray(x, num1(p[i].t)); cJSON_AddItemToArray(x, cJSON_CreateNumber(lroundf(p[i].rh))); cJSON_AddItemToArray(it, x); }
    free(p); return o;
}

/* ---------- 落盘：KENV v1 + 点（slot int32、t10 int16、rh、n）每点 8 字节，CRC 由 kfs 的原子写保证完整 ---------- */
size_t kenv_serialize(uint8_t *b, size_t cap)
{
    size_t need = 8 + (size_t)s_cnt * 8; if (cap < need) return 0;
    memcpy(b, "KENV", 4); b[4] = 1; b[5] = 0; b[6] = (uint8_t)(s_cnt & 0xff); b[7] = (uint8_t)(s_cnt >> 8);
    for (int i = 0; i < s_cnt; i++) { pt_t *p = at(i); uint8_t *q = b + 8 + i * 8; memcpy(q, &p->slot, 4); memcpy(q + 4, &p->t10, 2); q[6] = p->rh; q[7] = p->n; }
    return need;
}
int kenv_deserialize(const uint8_t *b, size_t len, int64_t now)
{
    if (len < 8 || memcmp(b, "KENV", 4) || b[4] != 1) return -1;
    int n = b[6] | b[7] << 8; if (n > KENV_SLOTS || len < 8 + (size_t)n * 8) return -1;
    int32_t min_slot = (int32_t)((now - 24 * 3600) / KENV_SLOT_SEC), max_slot = (int32_t)(now / KENV_SLOT_SEC); int k = 0;
    for (int i = 0; i < n; i++) {
        const uint8_t *q = b + 8 + i * 8; int32_t slot; int16_t t10; memcpy(&slot, q, 4); memcpy(&t10, q + 4, 2);
        if (slot < min_slot || slot > max_slot || q[6] > 100 || t10 < -400 || t10 > 850) continue;
        push(slot, t10 / 10.f, q[6], q[7]); k++;
    }
    s_dirty = false;
    return k;
}
static void path(char *o, size_t cap) { snprintf(o, cap, "%s/env24.bin", H.data_dir ? H.data_dir() : "."); }
bool kenv_should_save(void) { if (A.n && A.slot != (int32_t)(now_s() / KENV_SLOT_SEC)) flush_acc(); return s_dirty && now_s() - s_last_save >= KENV_SAVE_SEC; }
bool kenv_save(void)
{
    uint8_t *b = (uint8_t *)malloc(8 + KENV_SLOTS * 8); if (!b) return false;
    size_t n = kenv_serialize(b, 8 + KENV_SLOTS * 8); char p[160]; path(p, sizeof p);
    bool ok = n && kfs_write(p, b, n) == KFS_OK;
    free(b);
    s_last_save = now_s();   /* 失败也等一小时再试：不让坏分区被反复擦写 */
    if (ok) { s_dirty = false; s_saves++; }
    return ok;
}
void kenv_init(const kenv_host_t *h)
{
    if (h) H = *h; else memset(&H, 0, sizeof H);
    if (!R) R = (pt_t *)calloc(KENV_SLOTS, sizeof(pt_t));
    kenv_reset();
    char p[160]; path(p, sizeof p); size_t n = 0; kfs_err_t e;
    char *b = H.data_dir ? kfs_read(p, 8 + KENV_SLOTS * 8 + 16, &n, &e) : NULL;
    if (b) { kenv_deserialize((const uint8_t *)b, n, now_s()); free(b); }
    s_last_save = now_s();
}
