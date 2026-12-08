/* Kobi 设备管理协议 v1 —— 设备端实现（见 kapi.h 与 /workspace/kobi-protocol/API.md）。 */
#include "kapi.h"
#include "kobi_r3.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

static const kapi_host_t *H;
static double gnum(const cJSON *o, const char *k) { const cJSON *x = o ? cJSON_GetObjectItem(o, k) : NULL; return cJSON_IsNumber(x) ? x->valuedouble : 0; }
#define NOW() (H && H->now ? H->now() : (int64_t)time(NULL))
void kapi_rand(uint8_t *b, size_t n) { if (H && H->random) H->random(b, n); else for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rand(); }

/* ====================================================================== 新增设置 */
const char *const KAPI_TZ_ID[] = {"Asia/Shanghai", "Asia/Tokyo", "Asia/Seoul", "Asia/Bangkok", "Asia/Kolkata", "Europe/London", "Europe/Paris", "America/New_York", "America/Los_Angeles", "UTC"};
const char *const KAPI_TZ_POSIX[] = {"CST-8", "JST-9", "KST-9", "<+07>-7", "IST-5:30", "GMT0BST,M3.5.0/1,M10.5.0", "CET-1CEST,M3.5.0,M10.5.0/3", "EST5EDT,M3.2.0,M11.1.0", "PST8PDT,M3.2.0,M11.1.0", "UTC0"};
const int KAPI_TZ_MIN[] = {480, 540, 540, 420, 330, 0, 60, -300, -480, 0};
const int KAPI_TZ_N = 10;
const char *const KAPI_FWD_APPS[KAPI_FWD_N] = {"wechat", "qq", "sms", "phone", "dingtalk", "cal", "mail"};
const char *const KAPI_EXPR5[5] = {"calm", "happy", "curious", "sleepy", "shy"};

static void cpy(char *d, size_t cap, const char *s) { if (cap) snprintf(d, cap, "%s", s ? s : ""); }
void kapi_ext_defaults(kapi_ext_t *x)
{
    memset(x, 0, sizeof *x);
    x->bt_auto = true; x->wallpaper = 0; x->wall_lift = 30; x->font_size = 1;
    x->expression = 0; x->anim_speed = 100; x->idle_life = true;
    x->sleep_idle_min = 10; x->night_sleep = false; cpy(x->night_from, 6, "23:00"); cpy(x->night_to, 6, "07:00");
    x->face = 0; x->hour12 = 0; x->show_sec = false; x->show_date = true; x->show_week = true; x->ntp = true; x->aod = false; x->tz_idx = 0;
    x->v_mode = 0; cpy(x->v_stt, 40, "paraformer-realtime-v2"); cpy(x->v_tts, 40, "cosyvoice-v3-flash"); cpy(x->v_voice, 40, "longxiaochun_v3");
    cpy(x->v_rtm, 48, "qwen3.5-omni-flash-realtime"); cpy(x->v_rtv, 24, "Tina"); x->tts_speed = 50; x->v_wake = false; x->wake_word = 0; x->v_cont = true;
    x->mem_auto = true; x->mem_freq = 0; x->dd_freq = 1;
    x->fwd = true; static const bool FA[KAPI_FWD_N] = {1, 0, 1, 1, 0, 1, 0}; memcpy(x->fwd_apps, FA, sizeof FA);
    x->dnd_sched = false; cpy(x->dnd_from, 6, "22:30"); cpy(x->dnd_to, 6, "07:30");
    x->remind_lead = 10; x->remind_way = 0; x->phone_cal = false; x->wx_src = 0; x->unit = 0;
}
#define XI(k, f) x->f = kv->get_i32(k, x->f)
/* 布尔键只认 0/1，其余（NVS 损坏、旧版异常值）回默认 */
#define XB(k, f) do { int32_t v_ = kv->get_i32(k, x->f ? 1 : 0); if (v_ == 0 || v_ == 1) x->f = v_ != 0; } while (0)
#define XS(k, f) do { char t_[sizeof x->f]; if (kv->get_str(k, t_, sizeof t_)) cpy(x->f, sizeof x->f, t_); } while (0)
void kapi_ext_load(kapi_ext_t *x, const kv_backend_t *kv)
{
    kapi_ext_defaults(x);
    if (!kv) return;
    XB("x_btauto", bt_auto); XI("x_wall", wallpaper); XI("x_wlift", wall_lift); XI("x_font", font_size);
    XI("x_expr", expression); XI("x_anim", anim_speed); XB("x_idle", idle_life);
    XI("x_slpidle", sleep_idle_min); XB("x_night", night_sleep); XS("x_nfrom", night_from); XS("x_nto", night_to);
    XI("x_face", face); XI("x_h12", hour12); XB("x_csec", show_sec); XB("x_cdate", show_date); XB("x_cweek", show_week); XB("x_ntp", ntp); XB("x_aod", aod); XI("x_tz", tz_idx);
    XS("x_persona", persona);
    XI("v_mode", v_mode); XS("v_stt", v_stt); XS("v_tts", v_tts); XS("v_voice", v_voice); XS("v_rtm", v_rtm); XS("v_rtv", v_rtv);
    XI("x_tspeed", tts_speed); XB("v_wake", v_wake); XB("v_cont", v_cont);
    XB("x_memauto", mem_auto); XI("x_memfreq", mem_freq); XI("x_ddfreq", dd_freq);
    XB("x_fwd", fwd); int32_t fa = kv->get_i32("x_fwdapps", -1);
    if (fa >= 0) for (int i = 0; i < KAPI_FWD_N; i++) x->fwd_apps[i] = (fa >> i) & 1;
    XB("x_dnds", dnd_sched); XS("x_dfrom", dnd_from); XS("x_dto", dnd_to);
    XI("x_rlead", remind_lead); XI("x_rway", remind_way); XB("x_pcal", phone_cal); XI("x_wxsrc", wx_src); XI("x_unit", unit);
    /* 越界值回默认（升级、NVS 损坏） */
    kapi_ext_t d; kapi_ext_defaults(&d); int m;
    if (x->wallpaper < 0 || x->wallpaper > 2) x->wallpaper = d.wallpaper;
    if (x->wall_lift < 0 || x->wall_lift > 100) x->wall_lift = d.wall_lift;
    if (x->font_size < 0 || x->font_size > 3) x->font_size = d.font_size;
    if (x->expression < 0 || x->expression > 4) x->expression = 0;
    if (x->anim_speed != 75 && x->anim_speed != 100 && x->anim_speed != 125) x->anim_speed = 100;
    if (x->sleep_idle_min != 5 && x->sleep_idle_min != 10 && x->sleep_idle_min != 30 && x->sleep_idle_min != 0) x->sleep_idle_min = 10;
    if (!kapi_hhmm(x->night_from, &m)) cpy(x->night_from, 6, d.night_from);
    if (!kapi_hhmm(x->night_to, &m)) cpy(x->night_to, 6, d.night_to);
    if (!kapi_hhmm(x->dnd_from, &m)) cpy(x->dnd_from, 6, d.dnd_from);
    if (!kapi_hhmm(x->dnd_to, &m)) cpy(x->dnd_to, 6, d.dnd_to);
    if (x->face != 0) x->face = 0;
    if (x->hour12 != 0 && x->hour12 != 1) x->hour12 = d.hour12;
    if (x->tz_idx < 0 || x->tz_idx >= KAPI_TZ_N) x->tz_idx = 0;
    if (x->v_mode < 0 || x->v_mode > 1) x->v_mode = 0;
    if (x->tts_speed < 0 || x->tts_speed > 100) x->tts_speed = 50;
    if (x->mem_freq < 0 || x->mem_freq > 2) x->mem_freq = 0;
    if (x->dd_freq < 0 || x->dd_freq > 2) x->dd_freq = 1;
    if (x->remind_lead != 0 && x->remind_lead != 5 && x->remind_lead != 10 && x->remind_lead != 15 && x->remind_lead != 30 && x->remind_lead != 60) x->remind_lead = 10;
    if (x->remind_way < 0 || x->remind_way > 2) x->remind_way = 0;
    if (x->unit != 0 && x->unit != 1) x->unit = d.unit;
    x->wx_src = 0; x->wake_word = 0;
}
void kapi_ext_save(const kapi_ext_t *x, const kv_backend_t *kv)
{
    if (!kv) return;
#define WI(k, v) kv->set_i32(k, (int32_t)(v))
#define WS(k, v) kv->set_str(k, v)
    WI("x_btauto", x->bt_auto); WI("x_wall", x->wallpaper); WI("x_wlift", x->wall_lift); WI("x_font", x->font_size);
    WI("x_expr", x->expression); WI("x_anim", x->anim_speed); WI("x_idle", x->idle_life);
    WI("x_slpidle", x->sleep_idle_min); WI("x_night", x->night_sleep); WS("x_nfrom", x->night_from); WS("x_nto", x->night_to);
    WI("x_face", x->face); WI("x_h12", x->hour12); WI("x_csec", x->show_sec); WI("x_cdate", x->show_date); WI("x_cweek", x->show_week); WI("x_ntp", x->ntp); WI("x_aod", x->aod); WI("x_tz", x->tz_idx);
    WS("x_persona", x->persona);
    WI("v_mode", x->v_mode); WS("v_stt", x->v_stt); WS("v_tts", x->v_tts); WS("v_voice", x->v_voice); WS("v_rtm", x->v_rtm); WS("v_rtv", x->v_rtv);
    WI("x_tspeed", x->tts_speed); WI("v_wake", x->v_wake); WI("v_cont", x->v_cont);
    WI("x_memauto", x->mem_auto); WI("x_memfreq", x->mem_freq); WI("x_ddfreq", x->dd_freq);
    int fa = 0; for (int i = 0; i < KAPI_FWD_N; i++) if (x->fwd_apps[i]) fa |= 1 << i;
    WI("x_fwd", x->fwd); WI("x_fwdapps", fa); WI("x_dnds", x->dnd_sched); WS("x_dfrom", x->dnd_from); WS("x_dto", x->dnd_to);
    WI("x_rlead", x->remind_lead); WI("x_rway", x->remind_way); WI("x_pcal", x->phone_cal); WI("x_wxsrc", x->wx_src); WI("x_unit", x->unit);
    WI("x_schema", KAPI_SCHEMA);
    if (kv->commit) kv->commit();
}
/* 升级迁移（r2 / r3 / r3.1 / r3.2 → r4.0）。旧版没有 x_schema 键（读出 0）。
 * 旧设置保持原样（kobi_settings_load 已读入并做过越界回默认）；只补 r4.0 新键里能从旧值推出来的部分，
 * 并把旧版允许、但协议 v1 枚举里没有的取值对齐到最近的合法档位。迁移完写 x_schema=KAPI_SCHEMA。 */
static int snap(int v, const int *opt, int n, int dflt)
{
    for (int i = 0; i < n; i++) if (opt[i] == v) return v;
    if (v <= 0) return dflt;
    int best = -1; /* 等距取较大一档（opt 升序） */ for (int i = 0; i < n; i++) if (opt[i] > 0 && (best < 0 || abs(opt[i] - v) <= abs(best - v))) best = opt[i];
    return best < 0 ? dflt : best;
}
int kapi_tz_idx_for_offset(int minutes)
{
    for (int i = 0; i < KAPI_TZ_N; i++) if (KAPI_TZ_MIN[i] == minutes) return i;
    return -1;
}
int kapi_migrate(kobi_settings_t *s, kapi_ext_t *x, const kv_backend_t *kv)
{
    if (!kv || !s || !x) return KAPI_SCHEMA;
    int from = kv->get_i32("x_schema", 0);
    if (from >= KAPI_SCHEMA) return from;          /* 已是新版（或更新的版本降级回来）：不动 */
    /* 时区：旧版只有固定偏移 g_set.tz（分钟），r4.0 以 x_tz 为准、开机会用它覆盖 g_set.tz —— 必须先换算，否则时区被重置成北京 */
    kobi_settings_t before = *s;
    int ti = kapi_tz_idx_for_offset(s->tz);
    if (ti >= 0) x->tz_idx = ti;
    /* 协议 v1 的取值档位（旧版 UI 只给过这些值；NVS 里若是别的就取最近一档，0 / 负数按各自含义处理） */
    static const int OFF[] = {30, 60, 120, 300}, CB[] = {2000, 6000, 12000, 24000}, MT[] = {256, 512, 1024};
    if (s->idle_off_s) s->idle_off_s = snap(s->idle_off_s, OFF, 4, 120);
    s->ctx_budget = snap(s->ctx_budget, CB, 4, 6000);
    if (s->max_tokens) s->max_tokens = snap(s->max_tokens, MT, 3, 0);
    kobi_settings_save_diff(&before, s, kv);       /* 只写变了的键，其余旧键原样不动 */
    kapi_ext_save(x, kv);                          /* 末尾写 x_schema；中途掉电下次会重新迁移（幂等） */
    return from;
}
bool kapi_hhmm(const char *s, int *minutes)
{
    if (!s || strlen(s) != 5 || s[2] != ':' || !isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1]) || !isdigit((unsigned char)s[3]) || !isdigit((unsigned char)s[4])) return false;
    int h = (s[0] - '0') * 10 + s[1] - '0', m = (s[3] - '0') * 10 + s[4] - '0';
    if (h > 23 || m > 59) return false;
    if (minutes) *minutes = h * 60 + m;
    return true;
}
bool kapi_in_window(const char *from, const char *to, int now_min)
{
    int a, b; if (!kapi_hhmm(from, &a) || !kapi_hhmm(to, &b) || a == b) return false;
    return a < b ? (now_min >= a && now_min < b) : (now_min >= a || now_min < b);
}
static int now_min(void) { struct tm t; if (H && H->localtime) H->localtime(&t); else { time_t n = time(NULL); localtime_r(&n, &t); } return t.tm_hour * 60 + t.tm_min; }
bool kapi_dnd_now(void) { return H && H->set && (H->set->dnd || (H->ext->dnd_sched && kapi_in_window(H->ext->dnd_from, H->ext->dnd_to, now_min()))); }
bool kapi_night_now(void) { return H && H->ext && H->ext->night_sleep && kapi_in_window(H->ext->night_from, H->ext->night_to, now_min()); }

/* ---------------- r4.0 设置生效：纯逻辑 ---------------- */
int kapi_font_px(int font_size, int role)
{
    static const int BODY[4] = {12, 13, 15, 16}, BUBBLE[4] = {11, 12, 13, 15};
    if (font_size < 0 || font_size > 3) font_size = 1;
    return role == KAPI_FONT_BUBBLE ? BUBBLE[font_size] : BODY[font_size];
}
bool kapi_remind_face(int way) { return way != 2; }                               /* 越界按默认 both */
bool kapi_remind_sound(int way) { return way != 1; }
float kapi_temp_conv(float c, int unit) { return unit == 1 ? c * 9.f / 5.f + 32.f : c; }
int kapi_temp_round(float c, int unit)
{
    float v = kapi_temp_conv(c, unit);
    int r = (int)(v >= 0 ? v + .5f : v - .5f);      /* 四舍五入（远离 0）；-0.4 → 0，不出现「-0」 */
    return r;
}

/* ====================================================================== 字段表 */
typedef enum { FT_BOOL, FT_INT, FT_ENUM, FT_ENUMS, FT_STR, FT_TIME, FT_CITY, FT_FWD, FT_PROVIDER } ft_t;
enum { W_SET, W_EXT };
typedef struct {
    const char *g, *k; ft_t t; int w; size_t off, cap;
    int lo, hi; const int *iv; int niv; const char *const *ev; int nev;
    const char *const *unsup;
} kf_t;
#define OS(f) W_SET, offsetof(kobi_settings_t, f), sizeof(((kobi_settings_t *)0)->f)
#define OX(f) W_EXT, offsetof(kapi_ext_t, f), sizeof(((kapi_ext_t *)0)->f)
#define IV(...) (const int[]){__VA_ARGS__}, sizeof((const int[]){__VA_ARGS__}) / sizeof(int)
#define EV(...) (const char *const[]){__VA_ARGS__}, sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *)
static const char *const UNS_THEME[] = {"auto", NULL}, *const UNS_FACE[] = {"analog", NULL}, *const UNS_WX[] = {"qweather", NULL}, *const UNS_WAKE[] = {"hi", "hey", "kk", NULL};
static const char *const STT_M[] = {"paraformer-realtime-v2"}, *const TTS_M[] = {"cosyvoice-v3-flash"};
static const char *const TTS_V[] = {"longxiaochun_v3", "longanhuan_v3", "longhuhu_v3", "longanyun_v3", "longwan_v3", "longanlang_v3"};
static const char *const RT_M[] = {"qwen3.5-omni-flash-realtime", "qwen3.5-omni-plus-realtime"};
static const char *const RT_V[] = {"Tina", "Serena", "Momo", "Maia", "Raymond", "Evan"};
static const char *const PRESETS[] = {"qwen", "deepseek", "custom", "openai", "moonshot", ""};
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers" /* 字段表按需省略尾部成员，缺省为 0/NULL */
static const kf_t F[] = {
    {"device", "name", FT_STR, OS(kobi_name), 1, 12},
    {"device", "uiLang", FT_ENUM, OS(ui_lang), 0, 0, NULL, 0, EV("zh", "en")},
    {"device", "replyLang", FT_ENUM, OS(lang), 0, 0, NULL, 0, EV("zh", "en", "auto")},
    {"device", "bt", FT_BOOL, OS(bt_on)},
    {"device", "btAutoReconnect", FT_BOOL, OX(bt_auto)},
    {"display", "brightness", FT_INT, OS(brightness), 8, 100},
    {"display", "volume", FT_INT, OS(volume), 0, 100},
    {"display", "theme", FT_ENUM, OS(theme), 0, 0, NULL, 0, EV("light", "dark"), UNS_THEME},
    {"display", "screenOffSec", FT_INT, OS(idle_off_s), 0, 0, IV(30, 60, 120, 300, 0)},
    {"display", "wallpaper", FT_ENUM, OX(wallpaper), 0, 0, NULL, 0, EV("solid", "grad", "art")},
    {"display", "wallLift", FT_INT, OX(wall_lift), 0, 100},
    {"display", "fontSize", FT_ENUM, OX(font_size), 0, 0, NULL, 0, EV("s", "m", "l", "xl")},
    {"display", "keepOnTimer", FT_BOOL, OS(keep_on_timer)},
    {"kobi", "personality", FT_ENUM, OS(personality), 0, 0, NULL, 0, EV("gentle", "lively", "quiet", "cheeky")},
    {"kobi", "expression", FT_ENUM, OX(expression), 0, 0, NULL, 0, EV("calm", "happy", "curious", "sleepy", "shy")},
    {"kobi", "animSpeed", FT_INT, OX(anim_speed), 0, 0, IV(75, 100, 125)},
    {"kobi", "idleLife", FT_BOOL, OX(idle_life)},
    {"kobi", "deco", FT_INT, OS(deco), 0, 9},
    {"kobi", "shape", FT_INT, OS(shape), 0, 5},
    {"kobi", "sleepIdleMin", FT_INT, OX(sleep_idle_min), 0, 0, IV(5, 10, 30, 0)},
    {"kobi", "nightSleep", FT_BOOL, OX(night_sleep)},
    {"kobi", "nightFrom", FT_TIME, OX(night_from)},
    {"kobi", "nightTo", FT_TIME, OX(night_to)},
    {"clock", "face", FT_ENUM, OX(face), 0, 0, NULL, 0, EV("digital"), UNS_FACE},
    {"clock", "hourFormat", FT_ENUM, OX(hour12), 0, 0, NULL, 0, EV("24", "12")},
    {"clock", "showSeconds", FT_BOOL, OX(show_sec)},
    {"clock", "showDate", FT_BOOL, OX(show_date)},
    {"clock", "showWeekday", FT_BOOL, OX(show_week)},
    {"clock", "ntp", FT_BOOL, OX(ntp)},
    {"clock", "tz", FT_ENUM, OX(tz_idx), 0, 0, NULL, 0, KAPI_TZ_ID, 10},
    {"clock", "aod", FT_BOOL, OX(aod)},
    {"ai", "provider", FT_PROVIDER, W_EXT, 0, 0, 0, 0, NULL, 0, PRESETS, 6},
    {"ai", "persona", FT_STR, OX(persona), 0, 800},
    {"ai", "ctxBudget", FT_INT, OS(ctx_budget), 0, 0, IV(2000, 6000, 12000, 24000)},
    {"ai", "maxTokens", FT_INT, OS(max_tokens), 0, 0, IV(0, 256, 512, 1024)},
    {"ai", "useMemory", FT_BOOL, OS(ltm_on)},
    {"voice", "mode", FT_ENUM, OX(v_mode), 0, 0, NULL, 0, EV("pipeline", "realtime")},
    {"voice", "sttModel", FT_ENUMS, OX(v_stt), 0, 0, NULL, 0, STT_M, 1},
    {"voice", "ttsModel", FT_ENUMS, OX(v_tts), 0, 0, NULL, 0, TTS_M, 1},
    {"voice", "ttsVoice", FT_ENUMS, OX(v_voice), 0, 0, NULL, 0, TTS_V, 6},
    {"voice", "ttsSpeed", FT_INT, OX(tts_speed), 0, 100},
    {"voice", "rtModel", FT_ENUMS, OX(v_rtm), 0, 0, NULL, 0, RT_M, 2},
    {"voice", "rtVoice", FT_ENUMS, OX(v_rtv), 0, 0, NULL, 0, RT_V, 6},
    {"voice", "wake", FT_BOOL, OX(v_wake)},
    {"voice", "wakeWord", FT_ENUM, OX(wake_word), 0, 0, NULL, 0, EV("xiaozhi"), UNS_WAKE},
    {"voice", "continuous", FT_BOOL, OX(v_cont)},
    {"memory", "autoExtract", FT_BOOL, OX(mem_auto)},
    {"memory", "extractFreq", FT_ENUM, OX(mem_freq), 0, 0, NULL, 0, EV("after_chat", "daily", "weekly")},
    {"memory", "daydreamFreq", FT_ENUM, OX(dd_freq), 0, 0, NULL, 0, EV("off", "some", "often")},
    {"notify", "forward", FT_BOOL, OX(fwd)},
    {"notify", "forwardApps", FT_FWD, OX(fwd_apps)},
    {"notify", "dnd", FT_BOOL, OS(dnd)},
    {"notify", "dndScheduled", FT_BOOL, OX(dnd_sched)},
    {"notify", "dndFrom", FT_TIME, OX(dnd_from)},
    {"notify", "dndTo", FT_TIME, OX(dnd_to)},
    {"notify", "dndAllowAlarm", FT_BOOL, OS(dnd_alarm)},
    {"sched", "remindLead", FT_INT, OX(remind_lead), 0, 0, IV(0, 5, 10, 15, 30, 60)},
    {"sched", "remindWay", FT_ENUM, OX(remind_way), 0, 0, NULL, 0, EV("both", "face", "sound")},
    {"sched", "phoneCal", FT_BOOL, OX(phone_cal)},
    {"weather", "source", FT_ENUM, OX(wx_src), 0, 0, NULL, 0, EV("openmeteo"), UNS_WX},
    {"weather", "city", FT_CITY, W_SET, 0, 0},
    {"weather", "unit", FT_ENUM, OX(unit), 0, 0, NULL, 0, EV("c", "f")},
};
#pragma GCC diagnostic pop
#define NF ((int)(sizeof F / sizeof F[0]))
static const char *const GROUPS[] = {"device", "display", "kobi", "clock", "ai", "voice", "memory", "notify", "sched", "weather"};
#define NG 10
static bool group_ok(const char *g) { for (int i = 0; i < NG; i++) if (!strcmp(GROUPS[i], g)) return true; return false; }
static void *fptr(const kf_t *f) { return (char *)(f->w == W_SET ? (void *)H->set : (void *)H->ext) + f->off; }
static const kf_t *ffind(const char *g, const char *k) { for (int i = 0; i < NF; i++) if (!strcmp(F[i].g, g) && !strcmp(F[i].k, k)) return &F[i]; return NULL; }

/* ====================================================================== AI 配置（/data/ai.json） */
static char *dpath(char *o, size_t cap, const char *name) { snprintf(o, cap, "%s/%s", H && H->data_dir ? H->data_dir() : ".", name); return o; }
static void ai_load(ai_cfg_t *c)
{
    char p[256]; ai_cfg_defaults(c);
    char *s = kfs_read(dpath(p, sizeof p, "ai.json"), 256 * 1024, NULL, NULL);
    if (s) { ai_cfg_from_json(c, s); free(s); }
}
static bool ai_store(const ai_cfg_t *c)
{
    char p[256]; char *s = ai_cfg_to_json(c); if (!s) return false;
    bool ok = kfs_write_str(dpath(p, sizeof p, "ai.json"), s) == KFS_OK;
    memset(s, 0, strlen(s)); free(s);
    return ok;
}
static int ai_find_preset(const ai_cfg_t *c, const char *preset) { for (int i = 0; i < c->n; i++) if (!strcmp(c->p[i].preset, preset)) return i; return -1; }
static const char *ai_def_preset(void)
{
    static char out[12]; ai_cfg_t *c = malloc(sizeof *c); out[0] = 0;
    if (!c) return out;
    ai_load(c);
    const ai_prov_t *d = NULL; for (int i = 0; i < c->n; i++) if (!strcmp(c->p[i].id, c->def_id)) d = &c->p[i];
    if (d) { cpy(out, sizeof out, d->preset); bool known = false; for (int i = 0; i < 5; i++) if (!strcmp(out, PRESETS[i])) known = true; if (!known) cpy(out, sizeof out, "custom"); }
    free(c); return out;
}

/* ====================================================================== 设置读写 */
static cJSON *fget(const kf_t *f)
{
    if (f->t == FT_PROVIDER) return cJSON_CreateString(ai_def_preset());
    if (f->t == FT_CITY) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "name", H->set->city); cJSON_AddNumberToObject(o, "lat", (double)(int)(H->set->city_lat * 10000 + (H->set->city_lat >= 0 ? .5f : -.5f)) / 10000.0); cJSON_AddNumberToObject(o, "lon", (double)(int)(H->set->city_lon * 10000 + (H->set->city_lon >= 0 ? .5f : -.5f)) / 10000.0); return o; }
    void *p = fptr(f);
    switch (f->t) {
    case FT_BOOL: return cJSON_CreateBool(*(bool *)p);
    case FT_INT: return cJSON_CreateNumber(*(int *)p);
    case FT_ENUM: { int i = *(int *)p; return cJSON_CreateString(i >= 0 && i < f->nev ? f->ev[i] : f->ev[0]); }
    case FT_ENUMS: case FT_STR: case FT_TIME: return cJSON_CreateString((char *)p);
    case FT_FWD: { cJSON *o = cJSON_CreateObject(); for (int i = 0; i < KAPI_FWD_N; i++) cJSON_AddBoolToObject(o, KAPI_FWD_APPS[i], ((bool *)p)[i]); return o; }
    default: return cJSON_CreateNull();
    }
}
static size_t u8len(const char *s) { size_t n = 0; for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++; return n; }
static bool u8valid(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int n = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : -1;
        if (n < 0) return false;
        p++; while (n--) { if ((*p & 0xC0) != 0x80) return false; p++; }
    }
    return true;
}
/* 校验：返回 NULL 或错误（code + message） */
typedef struct { int status; const char *code; char msg[96]; char field[48]; } kerr_t;
static bool ferr(kerr_t *e, int st, const char *code, const char *field, const char *msg)
{
    e->status = st; e->code = code; cpy(e->msg, sizeof e->msg, msg); cpy(e->field, sizeof e->field, field ? field : ""); return false;
}
typedef struct { const kf_t *f; cJSON *v; } staged_t;
static bool fcheck(const kf_t *f, const cJSON *v, kerr_t *e)
{
    char fld[48]; snprintf(fld, sizeof fld, "%s.%s", f->g, f->k);
    if (f->unsup && cJSON_IsString(v)) for (int i = 0; f->unsup[i]; i++) if (!strcmp(f->unsup[i], v->valuestring)) return ferr(e, 400, "unsupported", fld, "设备不支持这个取值");
    switch (f->t) {
    case FT_BOOL: return cJSON_IsBool(v) || ferr(e, 400, "bad_value", fld, "需要 true/false");
    case FT_INT: {
        if (!cJSON_IsNumber(v) || v->valuedouble != (double)(int)v->valuedouble) return ferr(e, 400, "bad_value", fld, "需要整数");
        int x = (int)v->valuedouble;
        if (f->iv) { for (int i = 0; i < f->niv; i++) if (f->iv[i] == x) return true; return ferr(e, 400, "bad_value", fld, "不在可选值里"); }
        if (x < f->lo || x > f->hi) { char m[48]; snprintf(m, sizeof m, "范围 %d..%d", f->lo, f->hi); return ferr(e, 400, "bad_value", fld, m); }
        return true;
    }
    case FT_ENUM: case FT_ENUMS: case FT_PROVIDER:
        if (cJSON_IsString(v)) for (int i = 0; i < f->nev; i++) if (!strcmp(f->ev[i], v->valuestring)) {
            if (f->t == FT_PROVIDER && v->valuestring[0]) { ai_cfg_t *c = malloc(sizeof *c); ai_load(c); bool ok = ai_find_preset(c, v->valuestring) >= 0; free(c); if (!ok) return ferr(e, 400, "bad_value", fld, "这个服务商还没保存"); }
            return true;
        }
        return ferr(e, 400, "bad_value", fld, "不在可选值里");
    case FT_STR: {
        if (!cJSON_IsString(v) || !u8valid(v->valuestring)) return ferr(e, 400, "bad_value", fld, "需要字符串");
        const char *s = v->valuestring; while (*s == ' ') s++;
        size_t n = u8len(s); size_t bytes = strlen(v->valuestring);
        if ((int)n < f->lo || (int)n > f->hi || bytes >= f->cap) { char m[48]; snprintf(m, sizeof m, "长度 %d..%d", f->lo, f->hi); return ferr(e, 400, "bad_value", fld, m); }
        if (!strcmp(f->k, "name") && strpbrk(v->valuestring, "\n\r\t")) return ferr(e, 400, "bad_value", fld, "不能有换行");
        return true;
    }
    case FT_TIME: return (cJSON_IsString(v) && kapi_hhmm(v->valuestring, NULL)) || ferr(e, 400, "bad_value", fld, "格式 HH:MM");
    case FT_CITY: {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(v, "name"), *la = cJSON_GetObjectItemCaseSensitive(v, "lat"), *lo = cJSON_GetObjectItemCaseSensitive(v, "lon");
        if (!cJSON_IsObject(v) || cJSON_GetArraySize(v) != 3 || !cJSON_IsString(n) || !cJSON_IsNumber(la) || !cJSON_IsNumber(lo)) return ferr(e, 400, "bad_value", fld, "需要 {name,lat,lon}");
        size_t nl = u8len(n->valuestring);
        if (nl < 1 || nl > 24 || strlen(n->valuestring) >= sizeof H->set->city || la->valuedouble < -90 || la->valuedouble > 90 || lo->valuedouble < -180 || lo->valuedouble > 180) return ferr(e, 400, "bad_value", fld, "name 1..24 字，lat/lon 范围");
        return true;
    }
    case FT_FWD: {
        if (!cJSON_IsObject(v)) return ferr(e, 400, "bad_value", fld, "需要对象");
        const cJSON *it; cJSON_ArrayForEach(it, v) {
            bool ok = cJSON_IsBool(it) && it->string; int idx = -1;
            for (int i = 0; ok && i < KAPI_FWD_N; i++) if (!strcmp(KAPI_FWD_APPS[i], it->string)) idx = i;
            if (!ok || idx < 0) return ferr(e, 400, "bad_value", fld, "键只能是应用 id，值为 true/false");
        }
        return true;
    }
    }
    return false;
}
static void fset(const kf_t *f, const cJSON *v)
{
    void *p = fptr(f);
    switch (f->t) {
    case FT_BOOL: *(bool *)p = cJSON_IsTrue(v); break;
    case FT_INT: *(int *)p = (int)v->valuedouble; break;
    case FT_ENUM: for (int i = 0; i < f->nev; i++) if (!strcmp(f->ev[i], v->valuestring)) *(int *)p = i; break;
    case FT_ENUMS: case FT_TIME: cpy((char *)p, f->cap, v->valuestring); break;
    case FT_STR: { const char *s = v->valuestring; while (*s == ' ') s++; cpy((char *)p, f->cap, s); size_t n = strlen((char *)p); while (n && ((char *)p)[n - 1] == ' ') ((char *)p)[--n] = 0; break; }
    case FT_CITY: cpy(H->set->city, sizeof H->set->city, cJSON_GetObjectItem(v, "name")->valuestring); H->set->city_lat = (float)cJSON_GetObjectItem(v, "lat")->valuedouble; H->set->city_lon = (float)cJSON_GetObjectItem(v, "lon")->valuedouble; break;
    case FT_FWD: { const cJSON *it; cJSON_ArrayForEach(it, v) for (int i = 0; i < KAPI_FWD_N; i++) if (!strcmp(KAPI_FWD_APPS[i], it->string)) ((bool *)p)[i] = cJSON_IsTrue(it); break; }
    case FT_PROVIDER: {
        ai_cfg_t *c = malloc(sizeof *c); ai_load(c);
        if (!v->valuestring[0]) c->def_id[0] = 0;
        else { int i = ai_find_preset(c, v->valuestring); if (i >= 0) cpy(c->def_id, sizeof c->def_id, c->p[i].id); }
        ai_store(c); memset(c, 0, sizeof *c); free(c);
        if (H->changed) H->changed("ai");
        break;
    }
    }
}
static cJSON *group_json(const char *g)
{
    cJSON *o = cJSON_CreateObject();
    for (int i = 0; i < NF; i++) if (!strcmp(F[i].g, g)) cJSON_AddItemToObject(o, F[i].k, fget(&F[i]));
    return o;
}
static cJSON *settings_json(void)
{
    cJSON *s = cJSON_CreateObject();
    for (int i = 0; i < NG; i++) cJSON_AddItemToObject(s, GROUPS[i], group_json(GROUPS[i]));
    return s;
}

/* ---- 版本与快照 ---- */
static int s_rev = 1;
static cJSON *s_snap;          /* 上次推送时的完整设置 */
static void persist_rev(void) { if (H->kv) H->kv->set_i32("x_rev", s_rev); }
/* 与快照比较，生成 changes；有变化时 rev+1、推事件、更新快照。返回 changes 数（不含 provider 也可） */
static int diff_emit(const char *source)
{
    cJSON *now = settings_json(), *changes = cJSON_CreateObject(); int n = 0;
    for (int gi = 0; gi < NG; gi++) {
        cJSON *a = cJSON_GetObjectItem(s_snap, GROUPS[gi]), *b = cJSON_GetObjectItem(now, GROUPS[gi]), *it, *cg = NULL;
        cJSON_ArrayForEach(it, b) {
            cJSON *old = a ? cJSON_GetObjectItem(a, it->string) : NULL;
            if (!old || !cJSON_Compare(old, it, true)) { if (!cg) cg = cJSON_AddObjectToObject(changes, GROUPS[gi]); cJSON_AddItemToObject(cg, it->string, cJSON_Duplicate(it, true)); n++; }
        }
    }
    if (n) {
        s_rev++; persist_rev();
        cJSON *d = cJSON_CreateObject(); cJSON_AddNumberToObject(d, "rev", s_rev); cJSON_AddStringToObject(d, "source", source); cJSON_AddItemToObject(d, "changes", changes);
        kapi_emit("settings.changed", d);
    } else cJSON_Delete(changes);
    cJSON_Delete(s_snap); s_snap = now;
    return n;
}
void kapi_sync(const char *source)
{
    if (!H || !s_snap) return;
    /* 语音设置页直接写 NVS（v_*）：重新读一遍语音字段 */
    if (H->kv) {
        kapi_ext_t t; kapi_ext_load(&t, H->kv);
        H->ext->v_mode = t.v_mode; memcpy(H->ext->v_stt, t.v_stt, sizeof t.v_stt); memcpy(H->ext->v_tts, t.v_tts, sizeof t.v_tts); memcpy(H->ext->v_voice, t.v_voice, sizeof t.v_voice);
        memcpy(H->ext->v_rtm, t.v_rtm, sizeof t.v_rtm); memcpy(H->ext->v_rtv, t.v_rtv, sizeof t.v_rtv); H->ext->v_wake = t.v_wake; H->ext->v_cont = t.v_cont;
    }
    diff_emit(source ? source : "device");
}

/* ====================================================================== 事件环 */
#define EVN 64
static char *s_ev[EVN]; static uint32_t s_ev_seq[EVN]; static uint32_t s_seq;
uint32_t kapi_seq(void) { return s_seq; }
void kapi_emit(const char *type, cJSON *data)
{
    cJSON *e = cJSON_CreateObject();
    cJSON_AddNumberToObject(e, "seq", ++s_seq); cJSON_AddNumberToObject(e, "ts", (double)NOW()); cJSON_AddStringToObject(e, "type", type);
    cJSON_AddItemToObject(e, "data", data ? data : cJSON_CreateObject());
    int i = s_seq % EVN; free(s_ev[i]); s_ev[i] = cJSON_PrintUnformatted(e); s_ev_seq[i] = s_seq;
    cJSON_Delete(e);
}
const char *kapi_event_at(uint32_t seq) { int i = seq % EVN; return seq && s_ev_seq[i] == seq ? s_ev[i] : NULL; }
char *kapi_events_json(uint32_t since)
{
    size_t cap = 256; for (uint32_t q = since + 1; q <= s_seq; q++) { const char *e = kapi_event_at(q); if (e) cap += strlen(e) + 1; }
    char *o = malloc(cap); size_t n = 0;
    bool dropped = since < s_seq && !kapi_event_at(since + 1);
    n += snprintf(o + n, cap - n, "{\"seq\":%u,\"dropped\":%s,\"events\":[", (unsigned)s_seq, dropped ? "true" : "false");
    bool first = true;
    for (uint32_t q = since + 1; q <= s_seq; q++) { const char *e = kapi_event_at(q); if (!e) continue; n += snprintf(o + n, cap - n, "%s%s", first ? "" : ",", e); first = false; }
    snprintf(o + n, cap - n, "]}");
    return o;
}

/* ====================================================================== 配对与令牌 */
#define NCLI 4
typedef struct { char id[68]; char name[36]; uint8_t th[32]; uint8_t seal[32]; int64_t paired, seen; bool used; } client_t;
static client_t s_cli[NCLI];
static struct { bool on; char cid[68], name[36], code[8]; uint8_t nonce[16]; int64_t exp; int fails; } s_pair;
static int64_t s_last_start = -100;
static int s_cur = -1;   /* 当前请求的客户端 */
int kapi_client_count(void) { int n = 0; for (int i = 0; i < NCLI; i++) n += s_cli[i].used; return n; }
static int s_last_ncli = -1;
static void cli_notify(void) { int n = kapi_client_count(); if (n != s_last_ncli) { s_last_ncli = n; if (H && H->clients_changed) H->clients_changed(n); } }
static void cli_save(void)
{
    cli_notify();
    if (!H->kv) return;
    for (int i = 0; i < NCLI; i++) {
        char k[8]; snprintf(k, sizeof k, "x_cl%d", i);
        if (!s_cli[i].used) { H->kv->set_str(k, ""); continue; }
        cJSON *o = cJSON_CreateObject(); char th[48], sk[48];
        kc_b64enc(s_cli[i].th, 32, th, sizeof th, false); kc_b64enc(s_cli[i].seal, 32, sk, sizeof sk, false);
        cJSON_AddStringToObject(o, "i", s_cli[i].id); cJSON_AddStringToObject(o, "n", s_cli[i].name); cJSON_AddStringToObject(o, "h", th); cJSON_AddStringToObject(o, "s", sk);
        cJSON_AddNumberToObject(o, "p", (double)s_cli[i].paired); cJSON_AddNumberToObject(o, "l", (double)s_cli[i].seen);
        char *t = cJSON_PrintUnformatted(o); H->kv->set_str(k, t); memset(t, 0, strlen(t)); free(t); cJSON_Delete(o);
    }
    if (H->kv->commit) H->kv->commit();
}
static void cli_load(void)
{
    memset(s_cli, 0, sizeof s_cli);
    if (!H->kv) return;
    for (int i = 0; i < NCLI; i++) {
        char k[8], buf[400]; snprintf(k, sizeof k, "x_cl%d", i);
        if (!H->kv->get_str(k, buf, sizeof buf) || !buf[0]) continue;
        cJSON *o = cJSON_Parse(buf); if (!o) continue;
        cJSON *a = cJSON_GetObjectItem(o, "i"), *n = cJSON_GetObjectItem(o, "n"), *h = cJSON_GetObjectItem(o, "h"), *s = cJSON_GetObjectItem(o, "s");
        if (cJSON_IsString(a) && cJSON_IsString(h) && cJSON_IsString(s) && kc_b64dec(h->valuestring, s_cli[i].th, 32) == 32 && kc_b64dec(s->valuestring, s_cli[i].seal, 32) == 32) {
            cpy(s_cli[i].id, sizeof s_cli[i].id, a->valuestring); cpy(s_cli[i].name, sizeof s_cli[i].name, cJSON_IsString(n) ? n->valuestring : "");
            s_cli[i].paired = (int64_t)gnum(o, "p"); s_cli[i].seen = (int64_t)gnum(o, "l"); s_cli[i].used = true;
        }
        memset(buf, 0, sizeof buf); cJSON_Delete(o);
    }
}
static int tok_find(const char *tok)
{
    if (!tok || !*tok) return -1;
    uint8_t h[32]; kc_sha256(tok, strlen(tok), h);
    for (int i = 0; i < NCLI; i++) if (s_cli[i].used) { uint8_t d = 0; for (int j = 0; j < 32; j++) d |= h[j] ^ s_cli[i].th[j]; if (!d) return i; }
    return -1;
}
bool kapi_token_ok(const char *a)
{
    if (!a) return false;
    if (!strncmp(a, "Bearer ", 7)) a += 7;
    return tok_find(a) >= 0;
}

/* ====================================================================== 响应工具 */
static void rs_json(kapi_resp_t *rs, int st, cJSON *o) { rs->status = st; rs->body = o ? cJSON_PrintUnformatted(o) : strdup("{}"); rs->len = strlen(rs->body); rs->ctype = "application/json; charset=utf-8"; cJSON_Delete(o); }
static void rs_err(kapi_resp_t *rs, const kerr_t *e, cJSON *extra)
{
    cJSON *o = cJSON_CreateObject(), *er = cJSON_AddObjectToObject(o, "error");
    cJSON_AddStringToObject(er, "code", e->code); cJSON_AddStringToObject(er, "message", e->msg);
    if (e->field[0]) cJSON_AddStringToObject(er, "field", e->field);
    if (extra) cJSON_AddItemToObject(o, "current", extra);
    rs_json(rs, e->status, o);
}
static void err(kapi_resp_t *rs, int st, const char *code, const char *msg, const char *field) { kerr_t e; ferr(&e, st, code, field, msg); rs_err(rs, &e, NULL); }
static cJSON *ok_obj(void) { cJSON *o = cJSON_CreateObject(); cJSON_AddBoolToObject(o, "ok", true); return o; }
static bool qget(const char *q, const char *k, char *out, size_t cap)
{
    if (!q) return false; size_t kl = strlen(k);
    for (const char *p = q; p && *p; ) {
        const char *e = strchr(p, '&'); size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l > kl && !strncmp(p, k, kl) && p[kl] == '=') { size_t vl = l - kl - 1; if (vl >= cap) vl = cap - 1; memcpy(out, p + kl + 1, vl); out[vl] = 0; url_decode(out); return true; }
        p = e ? e + 1 : NULL;
    }
    return false;
}
static bool parse_int(const char *s, long *v) { if (!s || !*s) return false; char *e; long x = strtol(s, &e, 10); if (*e) return false; *v = x; return true; }

/* ====================================================================== 集合（版本、墓碑） */
typedef struct { const char *name, *file; bool int_id; int max; } coll_def_t;
static const coll_def_t CD[] = {{"alarms", "alarms.json", false, 16}, {"notes", "notes.json", true, 64}, {"calendar", "events.json", true, 64}, {"stars", "stars.json", false, 200}, {"dreams", "dreams.json", false, 60}};
#define NC 5
typedef struct { int rev; cJSON *meta; } coll_st_t;   /* meta: {"rev":n,"v":{id:[ver,hash,rev]},"d":[[rev,id]…]} */
static coll_st_t s_cs[NC];
static int cidx(const char *n) { for (int i = 0; i < NC; i++) if (!strcmp(CD[i].name, n)) return i; return -1; }
static void cal_norm(cJSON *it);
static cJSON *file_arr(int ci)
{
    char p[256]; char *s = kfs_read_valid(dpath(p, sizeof p, CD[ci].file), 2 * 1024 * 1024, kfs_json_valid, NULL, NULL, NULL);
    cJSON *a = s ? cJSON_Parse(s) : NULL; free(s);
    if (!cJSON_IsArray(a)) { cJSON_Delete(a); a = cJSON_CreateArray(); }
    if (ci == 2) { cJSON *it; cJSON_ArrayForEach(it, a) cal_norm(it); }   /* r4.0：日程统一成设备格式（date / time 字符串） */
    return a;
}
static bool file_save(int ci, cJSON *a)
{
    char p[256]; char *s = cJSON_PrintUnformatted(a);
    bool ok = s && kfs_write_str(dpath(p, sizeof p, CD[ci].file), s) == KFS_OK; free(s); return ok;
}
static void meta_save(int ci) { char p[256], n[48]; snprintf(n, sizeof n, "kapi_%s.meta", CD[ci].name); char *s = cJSON_PrintUnformatted(s_cs[ci].meta); kfs_write_str(dpath(p, sizeof p, n), s); free(s); }
static void meta_load(int ci)
{
    char p[256], n[48]; snprintf(n, sizeof n, "kapi_%s.meta", CD[ci].name);
    char *s = kfs_read(dpath(p, sizeof p, n), 256 * 1024, NULL, NULL); cJSON *m = s ? cJSON_Parse(s) : NULL; free(s);
    if (!cJSON_IsObject(m)) { cJSON_Delete(m); m = cJSON_CreateObject(); }
    if (!cJSON_IsObject(cJSON_GetObjectItem(m, "v"))) { cJSON_DeleteItemFromObject(m, "v"); cJSON_AddObjectToObject(m, "v"); }
    if (!cJSON_IsArray(cJSON_GetObjectItem(m, "d"))) { cJSON_DeleteItemFromObject(m, "d"); cJSON_AddArrayToObject(m, "d"); }
    s_cs[ci].rev = (int)gnum(m, "rev"); if (s_cs[ci].rev < 1) s_cs[ci].rev = 1;
    s_cs[ci].meta = m;
}
static void idstr(const cJSON *o, char *out, size_t cap)
{
    const cJSON *id = cJSON_GetObjectItem(o, "id");
    if (cJSON_IsNumber(id)) snprintf(out, cap, "%d", id->valueint); else if (cJSON_IsString(id)) cpy(out, cap, id->valuestring); else out[0] = 0;
}
/* 对象键按字典序重排（递归）：内容 hash 与键顺序无关 —— 设备（sch_to_json 等）与 kapi 写同一条目的键顺序不同，
 * 不排序的话设备每次整档保存都会让所有条目 ver+1（r4.0） */
static void sort_keys(cJSON *o)
{
    if (!o) return;
    cJSON *x; cJSON_ArrayForEach(x, o) sort_keys(x);
    if (!cJSON_IsObject(o) || !o->child) return;
    cJSON *sorted = NULL;
    while (o->child) {   /* 插入排序：逐个摘下来插进有序链 */
        cJSON *it = o->child; o->child = it->next; it->next = it->prev = NULL;
        if (!sorted || strcmp(it->string, sorted->string) < 0) { it->next = sorted; sorted = it; continue; }
        cJSON *p = sorted; while (p->next && strcmp(p->next->string, it->string) <= 0) p = p->next;
        it->next = p->next; p->next = it;
    }
    cJSON *prev = NULL; for (cJSON *p = sorted; p; p = p->next) { p->prev = prev; prev = p; }
    if (sorted) sorted->prev = prev;   /* cJSON 约定：child->prev 指向末尾 */
    o->child = sorted;
}
static double item_hash(const cJSON *o)
{
    cJSON *c = cJSON_Duplicate(o, true); sort_keys(c);
    cJSON_DeleteItemFromObject(c, "ver"); cJSON_DeleteItemFromObject(c, "fired"); cJSON_DeleteItemFromObject(c, "ts");
    char *s = cJSON_PrintUnformatted(c); uint32_t h = crc32_buf(0, s, strlen(s)); free(s); cJSON_Delete(c); return (double)h;
}
/* 扫描文件：内容 hash 变了的对象 ver+1（设备侧编辑也会被发现），删掉的记墓碑。返回是否有变化；changed/deleted 收集 id */
static bool coll_scan(int ci, cJSON *arr, cJSON *chg, cJSON *del)
{
    cJSON *V = cJSON_GetObjectItem(s_cs[ci].meta, "v"), *it; bool any = false;
    cJSON *seen = cJSON_CreateObject();
    cJSON_ArrayForEach(it, arr) {
        char id[24]; idstr(it, id, sizeof id); if (!id[0]) continue;
        cJSON_AddTrueToObject(seen, id);
        double h = item_hash(it); cJSON *m = cJSON_GetObjectItem(V, id);
        if (!cJSON_IsArray(m)) {
            cJSON_DeleteItemFromObject(V, id); m = cJSON_AddArrayToObject(V, id);
            cJSON_AddItemToArray(m, cJSON_CreateNumber(1)); cJSON_AddItemToArray(m, cJSON_CreateNumber(h)); cJSON_AddItemToArray(m, cJSON_CreateNumber(s_cs[ci].rev + 1));
            if (chg) cJSON_AddItemToArray(chg, cJSON_CreateString(id)); any = true;
        } else if (cJSON_GetArrayItem(m, 1)->valuedouble != h) {
            cJSON_SetNumberValue(cJSON_GetArrayItem(m, 0), cJSON_GetArrayItem(m, 0)->valuedouble + 1);
            cJSON_SetNumberValue(cJSON_GetArrayItem(m, 1), h); cJSON_SetNumberValue(cJSON_GetArrayItem(m, 2), s_cs[ci].rev + 1);
            if (chg) cJSON_AddItemToArray(chg, cJSON_CreateString(id)); any = true;
        }
    }
    cJSON *x = V->child;
    while (x) {
        cJSON *nx = x->next;
        if (!cJSON_GetObjectItem(seen, x->string)) {
            cJSON *d = cJSON_CreateArray(); cJSON_AddItemToArray(d, cJSON_CreateNumber(s_cs[ci].rev + 1)); cJSON_AddItemToArray(d, cJSON_CreateString(x->string));
            cJSON *D = cJSON_GetObjectItem(s_cs[ci].meta, "d"); cJSON_AddItemToArray(D, d);
            while (cJSON_GetArraySize(D) > 64) cJSON_DeleteItemFromArray(D, 0);
            if (del) cJSON_AddItemToArray(del, cJSON_CreateString(x->string));
            cJSON_DeleteItemFromObject(V, x->string); any = true;
        }
        x = nx;
    }
    cJSON_Delete(seen);
    if (any) { s_cs[ci].rev++; cJSON *rv = cJSON_GetObjectItem(s_cs[ci].meta, "rev"); if (!rv) rv = cJSON_AddNumberToObject(s_cs[ci].meta, "rev", 0); cJSON_SetNumberValue(rv, s_cs[ci].rev); meta_save(ci); }
    return any;
}
static int item_ver(int ci, const char *id) { cJSON *m = cJSON_GetObjectItem(cJSON_GetObjectItem(s_cs[ci].meta, "v"), id); return cJSON_IsArray(m) ? (int)cJSON_GetArrayItem(m, 0)->valuedouble : 1; }
static int item_rev(int ci, const char *id) { cJSON *m = cJSON_GetObjectItem(cJSON_GetObjectItem(s_cs[ci].meta, "v"), id); return cJSON_IsArray(m) ? (int)cJSON_GetArrayItem(m, 2)->valuedouble : 0; }
static void touch_emit(int ci, cJSON *chg, cJSON *del)
{
    char t[32]; snprintf(t, sizeof t, "%s.changed", CD[ci].name);
    cJSON *d = cJSON_CreateObject(); cJSON_AddNumberToObject(d, "rev", s_cs[ci].rev); cJSON_AddItemToObject(d, "ids", chg); cJSON_AddItemToObject(d, "deleted", del);
    kapi_emit(t, d);
}
/* 写入数组并扫描、推事件 */
static bool coll_commit(int ci, cJSON *arr, bool notify_host)
{
    if (!file_save(ci, arr)) return false;
    cJSON *chg = cJSON_CreateArray(), *del = cJSON_CreateArray();
    if (coll_scan(ci, arr, chg, del)) touch_emit(ci, chg, del); else { cJSON_Delete(chg); cJSON_Delete(del); }
    if (notify_host && H->changed) H->changed(CD[ci].name);
    return true;
}
void kapi_touch(const char *coll)
{
    int ci = cidx(coll); if (ci < 0 || !H) return;
    cJSON *a = file_arr(ci), *chg = cJSON_CreateArray(), *del = cJSON_CreateArray();
    if (coll_scan(ci, a, chg, del)) touch_emit(ci, chg, del); else { cJSON_Delete(chg); cJSON_Delete(del); }
    cJSON_Delete(a);
}

/* ---- 各集合：文件格式 ⇄ 协议格式 ---- */
static const char *const REP_A[] = {"once", "daily", "wd", "we", "custom"};
static const char *const REP_C[] = {"none", "daily", "weekly", "monthly"};
static int sidx(const char *const *a, int n, const char *s) { if (s) for (int i = 0; i < n; i++) if (!strcmp(a[i], s)) return i; return -1; }
static const char *gstr(const cJSON *o, const char *k) { const cJSON *x = cJSON_GetObjectItemCaseSensitive(o, k); return cJSON_IsString(x) ? x->valuestring : NULL; }
static bool has(const cJSON *o, const char *k) { return cJSON_GetObjectItemCaseSensitive(o, k) != NULL; }
static int64_t alarm_next(const cJSON *a);
static cJSON *to_proto(int ci, const cJSON *it)
{
    char id[24]; idstr(it, id, sizeof id);
    cJSON *o;
    if (ci == 1) {   /* notes：{id,title,pinned,ts,blocks:[{t,v,c}]} */
        o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "id", cJSON_GetObjectItem(it, "id")->valueint);
        const char *ti = gstr(it, "title"); cJSON_AddStringToObject(o, "title", ti ? ti : "");
        cJSON *bl = cJSON_GetObjectItem(it, "blocks"); cJSON *nb = cJSON_AddArrayToObject(o, "blocks");
        size_t tl = strlen(ti ? ti : "") + 2; cJSON *b;
        cJSON_ArrayForEach(b, bl) { const char *v = gstr(b, "v"); tl += strlen(v ? v : "") + 1; }
        char *txt = malloc(tl + 1); snprintf(txt, tl + 1, "%s", ti ? ti : "");
        cJSON_ArrayForEach(b, bl) {
            const char *t = gstr(b, "t"), *v = gstr(b, "v"); bool chk = t && !strcmp(t, "check");
            cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "t", chk ? "check" : "text"); cJSON_AddStringToObject(x, "v", v ? v : "");
            if (chk) cJSON_AddBoolToObject(x, "c", cJSON_IsTrue(cJSON_GetObjectItem(b, "c")));
            cJSON_AddItemToArray(nb, x);
            if (v && *v) { strcat(txt, *txt ? "\n" : ""); strcat(txt, v); }
        }
        cJSON_AddStringToObject(o, "text", txt); free(txt);
        cJSON_AddBoolToObject(o, "pinned", cJSON_IsTrue(cJSON_GetObjectItem(it, "pinned")));
        cJSON_AddNumberToObject(o, "ts", gnum(it, "ts"));
    } else if (ci == 2) {   /* calendar：设备文件格式与 sch_to_json 相同 {id,title,date,time,remind,repeat(0..3),fired}（file_arr 已把旧格式换成这个） */
        o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "id", cJSON_GetObjectItem(it, "id")->valueint);
        const char *ti = gstr(it, "title"), *d = gstr(it, "date"), *t = gstr(it, "time"); cJSON_AddStringToObject(o, "title", ti ? ti : "");
        cJSON_AddStringToObject(o, "date", d ? d : ""); cJSON_AddStringToObject(o, "time", t ? t : "");
        cJSON *r = cJSON_GetObjectItem(it, "remind"); cJSON_AddNumberToObject(o, "remind", cJSON_IsNumber(r) ? r->valueint : -1);
        int rp = (int)gnum(it, "repeat"); cJSON_AddStringToObject(o, "repeat", REP_C[rp >= 0 && rp < 4 ? rp : 0]);
    } else {
        o = cJSON_Duplicate(it, true);
        cJSON_DeleteItemFromObject(o, "ver");
    }
    cJSON_AddNumberToObject(o, "ver", item_ver(ci, id));
    if (ci == 0) { int64_t n = alarm_next(it); cJSON_AddItemToObject(o, "nextAt", n > 0 ? cJSON_CreateNumber((double)n) : cJSON_CreateNull()); }
    return o;
}
/* 校验并合成文件格式对象（cur 为空 = 新建；partial = PATCH） */
static bool chk(bool c, kerr_t *e, const char *field, const char *msg) { return c || ferr(e, 400, "bad_value", field, msg); }
static bool str_ok(const cJSON *v, int lo, int hi, size_t maxbytes) { if (!cJSON_IsString(v) || !u8valid(v->valuestring)) return false; size_t n = u8len(v->valuestring); return (int)n >= lo && (int)n <= hi && strlen(v->valuestring) < maxbytes; }
static void setstr(cJSON *o, const char *k, const char *v) { cJSON_DeleteItemFromObject(o, k); cJSON_AddStringToObject(o, k, v); }
static void setnum(cJSON *o, const char *k, double v) { cJSON_DeleteItemFromObject(o, k); cJSON_AddNumberToObject(o, k, v); }
static void setbool(cJSON *o, const char *k, bool v) { cJSON_DeleteItemFromObject(o, k); cJSON_AddBoolToObject(o, k, v); }
static const int WDAYS[4][7] = {{0}, {0, 1, 2, 3, 4, 5, 6}, {1, 2, 3, 4, 5}, {0, 6}};
static const int WDN[4] = {0, 7, 5, 2};
static cJSON *mk_alarm(const cJSON *b, const cJSON *cur, bool partial, kerr_t *e)
{
    cJSON *o = cur ? cJSON_Duplicate(cur, true) : cJSON_CreateObject();
    if (!cur) { cJSON_AddStringToObject(o, "label", ""); cJSON_AddStringToObject(o, "repeat", "once"); cJSON_AddArrayToObject(o, "days"); cJSON_AddTrueToObject(o, "enabled"); }
    if (!partial || has(b, "time")) { const char *t = gstr(b, "time"); if (!chk(t && kapi_hhmm(t, NULL), e, "time", "格式 HH:MM")) goto bad; setstr(o, "time", t); }
    if (has(b, "label")) { if (!chk(str_ok(cJSON_GetObjectItem(b, "label"), 0, 20, 64), e, "label", "0..20 字")) goto bad; setstr(o, "label", gstr(b, "label")); }
    if (has(b, "repeat")) { if (!chk(sidx(REP_A, 5, gstr(b, "repeat")) >= 0, e, "repeat", "once|daily|wd|we|custom")) goto bad; setstr(o, "repeat", gstr(b, "repeat")); }
    if (has(b, "enabled")) { if (!chk(cJSON_IsBool(cJSON_GetObjectItem(b, "enabled")), e, "enabled", "true/false")) goto bad; setbool(o, "enabled", cJSON_IsTrue(cJSON_GetObjectItem(b, "enabled"))); }
    int r = sidx(REP_A, 5, gstr(o, "repeat")); cJSON *days = cJSON_CreateArray();
    if (r == 4) {
        const cJSON *src = has(b, "days") ? cJSON_GetObjectItem(b, "days") : cJSON_GetObjectItem(cur, "days"); bool m[7] = {0}; int cnt = 0; const cJSON *x;
        bool ok = cJSON_IsArray(src) && cJSON_GetArraySize(src) > 0;
        cJSON_ArrayForEach(x, src) { if (!cJSON_IsNumber(x) || x->valuedouble != (int)x->valuedouble || x->valueint < 0 || x->valueint > 6) ok = false; else if (!m[x->valueint]) { m[x->valueint] = true; cnt++; } }
        if (!chk(ok && cnt, e, "days", "custom 需要 0..6 的非空数组")) { cJSON_Delete(days); goto bad; }
        for (int i = 0; i < 7; i++) if (m[i]) cJSON_AddItemToArray(days, cJSON_CreateNumber(i));
    } else for (int i = 0; i < WDN[r]; i++) cJSON_AddItemToArray(days, cJSON_CreateNumber(WDAYS[r][i]));
    cJSON_DeleteItemFromObject(o, "days"); cJSON_AddItemToObject(o, "days", days);
    cJSON_DeleteItemFromObject(o, "nextAt"); cJSON_DeleteItemFromObject(o, "ver");
    return o;
bad: cJSON_Delete(o); return NULL;
}
static cJSON *mk_note(const cJSON *b, const cJSON *cur, bool partial, kerr_t *e)
{
    (void)partial;
    cJSON *o = cur ? cJSON_Duplicate(cur, true) : cJSON_CreateObject();
    if (!cur) { cJSON_AddStringToObject(o, "title", ""); cJSON_AddFalseToObject(o, "pinned"); cJSON_AddArrayToObject(o, "blocks"); }
    if (has(b, "text") && !has(b, "title") && !has(b, "blocks")) {
        if (!chk(str_ok(cJSON_GetObjectItem(b, "text"), 0, 2000, 8000), e, "text", "0..2000 字")) goto bad;
        const char *t = gstr(b, "text"); const char *nl = strchr(t, '\n');
        char title[128]; size_t tl = nl ? (size_t)(nl - t) : strlen(t); if (tl > 120) tl = 120; memcpy(title, t, tl); title[tl] = 0;
        while (tl && !(((unsigned char)title[tl - 1] & 0xC0) != 0x80 || 1)) tl--;   /* 不截断多字节：120 字节内按字截 */
        while (u8len(title) > 40 || !u8valid(title)) title[strlen(title) - 1] = 0;
        setstr(o, "title", title);
        cJSON *bl = cJSON_CreateArray();
        if (nl) { const char *rest = nl + 1; while (*rest == '\n' || *rest == ' ') rest++;
            if (*rest) { char *r = strdup(rest); size_t n = strlen(r); while (n && (r[n - 1] == '\n' || r[n - 1] == ' ')) r[--n] = 0;
                while (u8len(r) > 500 || !u8valid(r)) r[strlen(r) - 1] = 0;
                cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "t", "text"); cJSON_AddStringToObject(x, "v", r); cJSON_AddItemToArray(bl, x); free(r); } }
        cJSON_DeleteItemFromObject(o, "blocks"); cJSON_AddItemToObject(o, "blocks", bl);
    }
    if (has(b, "title")) { if (!chk(str_ok(cJSON_GetObjectItem(b, "title"), 0, 40, 124), e, "title", "0..40 字")) goto bad; setstr(o, "title", gstr(b, "title")); }
    if (has(b, "blocks")) {
        const cJSON *bl = cJSON_GetObjectItem(b, "blocks"), *x;
        if (!chk(cJSON_IsArray(bl) && cJSON_GetArraySize(bl) <= 24, e, "blocks", "≤ 24 块")) goto bad;
        cJSON *nb = cJSON_CreateArray();
        cJSON_ArrayForEach(x, bl) {
            const char *t = gstr(x, "t"); const cJSON *v = cJSON_GetObjectItem(x, "v");
            if (!chk(t && (!strcmp(t, "text") || !strcmp(t, "check")) && (!v || str_ok(v, 0, 500, 2000)), e, "blocks", "块格式 {t,v,c}")) { cJSON_Delete(nb); goto bad; }
            cJSON *y = cJSON_CreateObject(); cJSON_AddStringToObject(y, "t", t); cJSON_AddStringToObject(y, "v", v ? v->valuestring : "");
            if (!strcmp(t, "check")) cJSON_AddBoolToObject(y, "c", cJSON_IsTrue(cJSON_GetObjectItem(x, "c")));
            cJSON_AddItemToArray(nb, y);
        }
        cJSON_DeleteItemFromObject(o, "blocks"); cJSON_AddItemToObject(o, "blocks", nb);
    }
    if (has(b, "pinned")) { if (!chk(cJSON_IsBool(cJSON_GetObjectItem(b, "pinned")), e, "pinned", "true/false")) goto bad; setbool(o, "pinned", cJSON_IsTrue(cJSON_GetObjectItem(b, "pinned"))); }
    { const char *ti = gstr(o, "title"); if (!chk((ti && *ti) || cJSON_GetArraySize(cJSON_GetObjectItem(o, "blocks")) > 0, e, "text", "便签不能为空")) goto bad; }
    setnum(o, "ts", (double)NOW());
    cJSON_DeleteItemFromObject(o, "text"); cJSON_DeleteItemFromObject(o, "ver");
    return o;
bad: cJSON_Delete(o); return NULL;
}
/* 日程条目统一成设备格式（就地）：
 *   · r4.0-wip 的 kapi 曾写 {y,m,d,hh,mm} 数字 → 换成 date "YYYY-MM-DD" / time "HH:MM"；
 *   · repeat 若是协议字符串（none / daily / weekly / monthly，如从 mock 备份恢复）→ 0..3；
 *   · 换完能通过 sch_valid 的，去掉设备读档时加的 _bad 隔离标记（被这个 bug 隔离的日程恢复）。
 * 设备 sch_parse 也认这两种旧写法（见 r3_life.c），哪边先读都一样。 */
static void cal_norm(cJSON *it)
{
    if (!cJSON_IsObject(it)) return;
    bool legacy = !cJSON_IsString(cJSON_GetObjectItem(it, "date")) || !cJSON_IsString(cJSON_GetObjectItem(it, "time"));
    static const char *const K[] = {"y", "m", "d", "hh", "mm"}; int v[5]; bool num = true;
    for (int i = 0; i < 5; i++) { const cJSON *x = cJSON_GetObjectItem(it, K[i]); if (!cJSON_IsNumber(x)) num = false; else v[i] = x->valueint; }
    bool fixed = false;
    if (legacy && num) {
        char ds[24], ts[16]; snprintf(ds, sizeof ds, "%04d-%02d-%02d", v[0], v[1], v[2]); snprintf(ts, sizeof ts, "%02d:%02d", v[3], v[4]);
        setstr(it, "date", ds); setstr(it, "time", ts); fixed = true;
    }
    if (num || fixed) for (int i = 0; i < 5; i++) cJSON_DeleteItemFromObject(it, K[i]);
    const cJSON *rp = cJSON_GetObjectItem(it, "repeat");
    if (cJSON_IsString(rp)) { int r = sidx(REP_C, 4, rp->valuestring); setnum(it, "repeat", r < 0 ? 0 : r); fixed = true; }
    if (fixed && cJSON_GetObjectItem(it, "_bad")) {
        char *s = cJSON_PrintUnformatted(it); char wrap[640]; sch_ev_t e; int nb = 0;
        if (s && strlen(s) < sizeof wrap - 3) { snprintf(wrap, sizeof wrap, "[%s]", s); if (sch_parse(wrap, &e, 1, NULL, &nb) == 1) cJSON_DeleteItemFromObject(it, "_bad"); }
        free(s);
    }
}
static bool cal_hidden(int ci, const cJSON *it) { return ci == 2 && cJSON_IsTrue(cJSON_GetObjectItem(it, "_bad")); }   /* 设备隔离的坏日程：不给 App 看，也不能改 */
static bool date_ok(const char *s, int *y, int *m, int *d)
{
    if (!s || strlen(s) != 10 || s[4] != '-' || s[7] != '-') return false;
    for (int i = 0; i < 10; i++) if (i != 4 && i != 7 && !isdigit((unsigned char)s[i])) return false;
    *y = atoi(s); *m = atoi(s + 5); *d = atoi(s + 8);
    struct tm t; if (H && H->localtime) H->localtime(&t); else { time_t n = time(NULL); localtime_r(&n, &t); }
    int lo, hi; sch_year_range(t.tm_year + 1900, &lo, &hi);
    return *y >= lo && *y <= hi && *m >= 1 && *m <= 12 && *d >= 1 && *d <= sch_dim(*y, *m);
}
static cJSON *mk_cal(const cJSON *b, const cJSON *cur, bool partial, kerr_t *e)
{
    cJSON *o = cur ? cJSON_Duplicate(cur, true) : cJSON_CreateObject();
    if (!cur) { cJSON_AddNumberToObject(o, "remind", -1); cJSON_AddNumberToObject(o, "repeat", 0); }
    if (!partial || has(b, "title")) {
        const cJSON *t = cJSON_GetObjectItem(b, "title"); char tmp[128] = "";
        if (cJSON_IsString(t)) { const char *s = t->valuestring; while (*s == ' ') s++; cpy(tmp, sizeof tmp, s); size_t n = strlen(tmp); while (n && tmp[n - 1] == ' ') tmp[--n] = 0; }
        if (!chk(cJSON_IsString(t) && strlen(t->valuestring) < 124 && u8valid(tmp) && u8len(tmp) >= 1 && u8len(tmp) <= 40, e, "title", "1..40 字")) goto bad;
        setstr(o, "title", tmp);
    }
    /* r4.0 修正：文件里存 date / time 字符串（设备 sch_parse 的格式）。之前存 {y,m,d,hh,mm}，设备读档时整条被隔离、到点不提醒 */
    if (!partial || has(b, "date")) { int y, m, d; if (!chk(date_ok(gstr(b, "date"), &y, &m, &d), e, "date", "YYYY-MM-DD，当前年 -1..+8")) goto bad;
        char ds[16]; snprintf(ds, sizeof ds, "%04d-%02d-%02d", y, m, d); setstr(o, "date", ds); }
    if (!partial || has(b, "time")) { int mm; if (!chk(kapi_hhmm(gstr(b, "time"), &mm), e, "time", "HH:MM")) goto bad;
        char ts[8]; snprintf(ts, sizeof ts, "%02d:%02d", mm / 60, mm % 60); setstr(o, "time", ts); }
    if (has(b, "remind")) { const cJSON *r = cJSON_GetObjectItem(b, "remind"); int v = cJSON_IsNumber(r) ? r->valueint : -99;
        if (!chk(cJSON_IsNumber(r) && r->valuedouble == v && (v == -1 || v == 0 || v == 5 || v == 10 || v == 15 || v == 30 || v == 60), e, "remind", "-1|0|5|10|15|30|60")) goto bad; setnum(o, "remind", v); }
    if (has(b, "repeat")) { int r = sidx(REP_C, 4, gstr(b, "repeat")); if (!chk(r >= 0, e, "repeat", "none|daily|weekly|monthly")) goto bad; setnum(o, "repeat", r); }
    if (cur) {   /* 与 sch_edit_apply 一致：时间相关改了就清掉已提醒标记 */
        const char *KS[] = {"date", "time"}, *KN[] = {"remind", "repeat"}; bool ch = false;
        for (int i = 0; i < 2; i++) { const char *x = gstr(o, KS[i]), *y = gstr(cur, KS[i]); if (!x || !y || strcmp(x, y)) ch = true; }
        for (int i = 0; i < 2; i++) if (cJSON_GetNumberValue(cJSON_GetObjectItem(o, KN[i])) != cJSON_GetNumberValue(cJSON_GetObjectItem(cur, KN[i]))) ch = true;
        if (ch) setnum(o, "fired", -1);
    } else setnum(o, "fired", -1);
    static const char *const OLD[] = {"y", "m", "d", "hh", "mm", "ver", "_bad"};
    for (int i = 0; i < 7; i++) cJSON_DeleteItemFromObject(o, OLD[i]);
    return o;
bad: cJSON_Delete(o); return NULL;
}
static cJSON *mk_star(const cJSON *b, const cJSON *cur, bool partial, kerr_t *e)
{
    (void)partial;
    cJSON *o = cJSON_Duplicate(cur, true);
    if (has(b, "summary")) { const cJSON *s = cJSON_GetObjectItem(b, "summary"); char t[256] = ""; if (cJSON_IsString(s)) { const char *p = s->valuestring; while (*p == ' ') p++; cpy(t, sizeof t, p); size_t n = strlen(t); while (n && t[n - 1] == ' ') t[--n] = 0; }
        if (!chk(cJSON_IsString(s) && strlen(s->valuestring) < 250 && u8valid(t) && u8len(t) >= 1 && u8len(t) <= 80, e, "summary", "1..80 字")) goto bad; setstr(o, "summary", t); setbool(o, "userEdited", true); }
    if (has(b, "importance")) { const cJSON *i = cJSON_GetObjectItem(b, "importance"); if (!chk(cJSON_IsNumber(i) && i->valuedouble == i->valueint && i->valueint >= 1 && i->valueint <= 3, e, "importance", "1..3")) goto bad; setnum(o, "importance", i->valueint); }
    if (has(b, "status")) { const char *s = gstr(b, "status"); if (!chk(s && !strcmp(s, "kept"), e, "status", "只能改成 kept")) goto bad; setstr(o, "status", "kept"); }
    return o;
bad: cJSON_Delete(o); return NULL;
}
static cJSON *mk_dream(const cJSON *b, const cJSON *cur, bool partial, kerr_t *e)
{
    (void)partial;
    cJSON *o = cJSON_Duplicate(cur, true);
    if (has(b, "favorite")) { if (!chk(cJSON_IsBool(cJSON_GetObjectItem(b, "favorite")), e, "favorite", "true/false")) { cJSON_Delete(o); return NULL; } setbool(o, "favorite", cJSON_IsTrue(cJSON_GetObjectItem(b, "favorite"))); }
    return o;
}
typedef cJSON *(*mk_fn)(const cJSON *, const cJSON *, bool, kerr_t *);
static const mk_fn MK[NC] = {mk_alarm, mk_note, mk_cal, mk_star, mk_dream};

static cJSON *arr_find(cJSON *a, const char *id, int *idx)
{
    cJSON *it; int i = 0;
    cJSON_ArrayForEach(it, a) { char s[24]; idstr(it, s, sizeof s); if (!strcmp(s, id)) { if (idx) *idx = i; return it; } i++; }
    return NULL;
}
static int cmp_items(int ci, const cJSON *a, const cJSON *b)
{
    if (ci == 0) return strcmp(gstr(a, "time") ? gstr(a, "time") : "", gstr(b, "time") ? gstr(b, "time") : "");
    if (ci == 1) { int pa = cJSON_IsTrue(cJSON_GetObjectItem(a, "pinned")), pb = cJSON_IsTrue(cJSON_GetObjectItem(b, "pinned")); if (pa != pb) return pb - pa; double ta = gnum(a, "ts"), tb = gnum(b, "ts"); return ta < tb ? 1 : ta > tb ? -1 : 0; }
    if (ci == 2) { int r = strcmp(gstr(a, "date"), gstr(b, "date")); return r ? r : strcmp(gstr(a, "time"), gstr(b, "time")); }
    double ta = gnum(a, "createdAt"), tb = gnum(b, "createdAt"); return ta < tb ? 1 : ta > tb ? -1 : 0;
}
static void coll_list(int ci, const char *q, kapi_resp_t *rs)
{
    cJSON *a = file_arr(ci); coll_scan(ci, a, NULL, NULL);
    char sv[16], st[16]; long since = -1;
    if (qget(q, "since", sv, sizeof sv) && !parse_int(sv, &since)) { cJSON_Delete(a); err(rs, 400, "bad_value", "since 需要整数", "since"); return; }
    bool fst = qget(q, "status", st, sizeof st) && ci == 3 && (!strcmp(st, "kept") || !strcmp(st, "pending"));
    cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "rev", s_cs[ci].rev);
    cJSON *D = cJSON_GetObjectItem(s_cs[ci].meta, "d");
    bool full = false;
    if (since >= 0 && cJSON_GetArraySize(D) >= 64 && since < cJSON_GetArrayItem(cJSON_GetArrayItem(D, 0), 0)->valueint) full = true;
    if (since >= 0 && !full) { cJSON *dl = cJSON_AddArrayToObject(o, "deleted"), *x; cJSON_ArrayForEach(x, D) if (cJSON_GetArrayItem(x, 0)->valueint > since) cJSON_AddItemToArray(dl, cJSON_Duplicate(cJSON_GetArrayItem(x, 1), false)); }
    if (full) cJSON_AddTrueToObject(o, "full");
    int n = cJSON_GetArraySize(a); cJSON **v = calloc(n ? n : 1, sizeof *v); int k = 0; cJSON *it;
    cJSON_ArrayForEach(it, a) {
        char id[24]; idstr(it, id, sizeof id); if (!id[0]) continue;
        if (since >= 0 && !full && item_rev(ci, id) <= since) continue;
        if (fst && (!gstr(it, "status") || strcmp(gstr(it, "status"), st))) continue;
        if (cal_hidden(ci, it)) continue;
        v[k++] = to_proto(ci, it);
    }
    for (int i = 1; i < k; i++) for (int j = i; j > 0 && cmp_items(ci, v[j - 1], v[j]) > 0; j--) { cJSON *t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
    cJSON *items = cJSON_AddArrayToObject(o, "items"); for (int i = 0; i < k; i++) cJSON_AddItemToArray(items, v[i]);
    free(v); cJSON_Delete(a); rs_json(rs, 200, o);
}
static bool ver_check(int ci, const char *id, const cJSON *b, const char *q, cJSON *cur_item, kapi_resp_t *rs)
{
    char f[8], vs[16]; long v = -1;
    if (qget(q, "force", f, sizeof f) && !strcmp(f, "1")) return true;
    const cJSON *bv = b ? cJSON_GetObjectItem(b, "ver") : NULL;
    if (bv) { if (!cJSON_IsNumber(bv)) { err(rs, 400, "bad_value", "ver 需要整数", "ver"); return false; } v = bv->valueint; }
    else if (qget(q, "ver", vs, sizeof vs)) { if (!parse_int(vs, &v)) { err(rs, 400, "bad_value", "ver 需要整数", "ver"); return false; } }
    if (v < 0 || v == item_ver(ci, id)) return true;
    kerr_t e; ferr(&e, 409, "conflict", "ver", "设备上的版本更新"); rs_err(rs, &e, to_proto(ci, cur_item)); return false;
}
static cJSON *parse_body(const kapi_req_t *rq, kapi_resp_t *rs, bool required)
{
    if (!rq->body || !rq->body_len) { if (required) err(rs, 400, "bad_json", "需要 JSON 请求体", NULL); return required ? NULL : cJSON_CreateObject(); }
    cJSON *b = cJSON_ParseWithLength(rq->body, rq->body_len);
    if (!cJSON_IsObject(b)) { cJSON_Delete(b); err(rs, 400, "bad_json", "不是合法 JSON 对象", NULL); return NULL; }
    return b;
}
static int next_int_id(cJSON *a) { int m = 0; cJSON *it; cJSON_ArrayForEach(it, a) { cJSON *id = cJSON_GetObjectItem(it, "id"); if (cJSON_IsNumber(id) && id->valueint > m) m = id->valueint; } return m + 1; }
static void rand_id(char p, char *out) { uint8_t r[4]; kapi_rand(r, 4); snprintf(out, 12, "%c%02x%02x%02x%02x", p, r[0], r[1], r[2], r[3]); }
static void coll_route(int ci, const char *method, const char *id, const kapi_req_t *rq, kapi_resp_t *rs)
{
    if (!id) {
        if (!strcmp(method, "GET")) { coll_list(ci, rq->query, rs); return; }
        if (!strcmp(method, "POST") && ci <= 2) {
            cJSON *b = parse_body(rq, rs, true); if (!b) return;
            cJSON *a = file_arr(ci);
            if (cJSON_GetArraySize(a) >= CD[ci].max) { cJSON_Delete(a); cJSON_Delete(b); err(rs, 409, "full", "已满", NULL); return; }
            kerr_t e; cJSON *o = MK[ci](b, NULL, false, &e); cJSON_Delete(b);
            if (!o) { cJSON_Delete(a); rs_err(rs, &e, NULL); return; }
            char sid[24];
            if (CD[ci].int_id) { int n = next_int_id(a); cJSON_AddNumberToObject(o, "id", n); snprintf(sid, sizeof sid, "%d", n); }
            else { rand_id(CD[ci].name[0], sid); cJSON_AddStringToObject(o, "id", sid); }
            cJSON_AddItemToArray(a, o);
            if (!coll_commit(ci, a, true)) { cJSON_Delete(a); err(rs, 507, "storage_readonly", "写入失败", NULL); return; }
            rs_json(rs, 201, to_proto(ci, arr_find(a, sid, NULL))); cJSON_Delete(a); return;
        }
        err(rs, 405, "method_not_allowed", "方法不对", NULL); return;
    }
    cJSON *a = file_arr(ci); coll_scan(ci, a, NULL, NULL); int idx = -1;
    cJSON *cur = arr_find(a, id, &idx);
    if (!cur || cal_hidden(ci, cur)) { cJSON_Delete(a); err(rs, 404, "not_found", "没有这一项", NULL); return; }
    if (!strcmp(method, "GET")) { rs_json(rs, 200, to_proto(ci, cur)); cJSON_Delete(a); return; }
    if (!strcmp(method, "DELETE")) {
        if (!ver_check(ci, id, NULL, rq->query, cur, rs)) { cJSON_Delete(a); return; }
        if (ci == 4) { /* 删白日梦不影响已存成的星星 */ }
        cJSON_DeleteItemFromArray(a, idx);
        if (!coll_commit(ci, a, true)) { cJSON_Delete(a); err(rs, 507, "storage_readonly", "写入失败", NULL); return; }
        cJSON_Delete(a); rs_json(rs, 200, ok_obj()); return;
    }
    bool put = !strcmp(method, "PUT"), patch = !strcmp(method, "PATCH");
    if ((!put && !patch) || (put && ci >= 3)) { cJSON_Delete(a); err(rs, 405, "method_not_allowed", "方法不对", NULL); return; }
    cJSON *b = parse_body(rq, rs, true); if (!b) { cJSON_Delete(a); return; }
    if (!ver_check(ci, id, b, rq->query, cur, rs)) { cJSON_Delete(a); cJSON_Delete(b); return; }
    kerr_t e; cJSON *o = MK[ci](b, put ? NULL : cur, patch, &e); cJSON_Delete(b);
    if (!o) { cJSON_Delete(a); rs_err(rs, &e, NULL); return; }
    cJSON_DeleteItemFromObject(o, "id");
    if (CD[ci].int_id) cJSON_AddNumberToObject(o, "id", atoi(id)); else cJSON_AddStringToObject(o, "id", id);
    if (put && ci == 1) { /* 便签整体替换保持 id */ }
    cJSON_ReplaceItemInArray(a, idx, o);
    if (!coll_commit(ci, a, true)) { cJSON_Delete(a); err(rs, 507, "storage_readonly", "写入失败", NULL); return; }
    rs_json(rs, 200, to_proto(ci, arr_find(a, id, NULL))); cJSON_Delete(a);
}

/* ---- 闹钟到点 ---- */
static int64_t alarm_next(const cJSON *a)
{
    if (!cJSON_IsTrue(cJSON_GetObjectItem(a, "enabled"))) return 0;
    int mm; if (!kapi_hhmm(gstr(a, "time"), &mm)) return 0;
    const char *rep = gstr(a, "repeat"); bool once = !rep || !strcmp(rep, "once"); bool dm[7] = {0}; const cJSON *x;
    cJSON_ArrayForEach(x, cJSON_GetObjectItem(a, "days")) if (cJSON_IsNumber(x) && x->valueint >= 0 && x->valueint < 7) dm[x->valueint] = true;
    struct tm t; if (H && H->localtime) H->localtime(&t); else { time_t n = time(NULL); localtime_r(&n, &t); }
    int64_t now = NOW(); int cur = t.tm_hour * 60 + t.tm_min;
    int64_t midnight = now - cur * 60 - t.tm_sec;
    for (int d = 0; d < 8; d++) {
        int64_t at = midnight + (int64_t)d * 86400 + mm * 60;
        if (at <= now) continue;
        int wd = (t.tm_wday + d) % 7;
        if (once || dm[wd]) return at;
    }
    return 0;
}
static int s_last_tick_min = -1;
void kapi_tick(void)
{
    if (!H) return;
    struct tm t; if (H->localtime) H->localtime(&t); else { time_t n = time(NULL); localtime_r(&n, &t); }
    int cur = t.tm_hour * 60 + t.tm_min; int key = t.tm_yday * 1440 + cur;
    if (key == s_last_tick_min) return;
    s_last_tick_min = key;
    cJSON *a = file_arr(0), *it; bool dirty = false;
    cJSON_ArrayForEach(it, a) {
        int mm; if (!cJSON_IsTrue(cJSON_GetObjectItem(it, "enabled")) || !kapi_hhmm(gstr(it, "time"), &mm) || mm != cur) continue;
        const char *rep = gstr(it, "repeat"); bool once = !rep || !strcmp(rep, "once"), hit = once; const cJSON *x;
        cJSON_ArrayForEach(x, cJSON_GetObjectItem(it, "days")) if (cJSON_IsNumber(x) && x->valueint == t.tm_wday) hit = true;
        if (!hit) continue;
        char id[24]; idstr(it, id, sizeof id); const char *lb = gstr(it, "label");
        if (H->alarm_ring) H->alarm_ring(id, lb ? lb : "", gstr(it, "time"));
        cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "id", id); cJSON_AddStringToObject(d, "label", lb ? lb : ""); cJSON_AddStringToObject(d, "time", gstr(it, "time"));
        kapi_emit("alarm.ring", d);
        if (once) { setbool(it, "enabled", false); dirty = true; }
    }
    if (dirty) coll_commit(0, a, true);
    cJSON_Delete(a);
}
int kapi_alarm_count(void) { cJSON *a = file_arr(0); int n = cJSON_GetArraySize(a); cJSON_Delete(a); return n; }
cJSON *kapi_alarms_list(void)
{
    cJSON *a = file_arr(0), *o = cJSON_CreateArray(), *it; coll_scan(0, a, NULL, NULL);
    int n = cJSON_GetArraySize(a); cJSON **v = calloc(n ? n : 1, sizeof *v); int k = 0;
    cJSON_ArrayForEach(it, a) v[k++] = to_proto(0, it);
    for (int i = 1; i < k; i++) for (int j = i; j > 0 && cmp_items(0, v[j - 1], v[j]) > 0; j--) { cJSON *t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
    for (int i = 0; i < k; i++) cJSON_AddItemToArray(o, v[i]);
    free(v); cJSON_Delete(a); return o;
}
bool kapi_alarm_set_enabled(const char *id, bool on) { cJSON *a = file_arr(0), *it = arr_find(a, id, NULL); bool ok = it != NULL; if (it) { setbool(it, "enabled", on); ok = coll_commit(0, a, false); } cJSON_Delete(a); return ok; }
bool kapi_alarm_delete(const char *id) { cJSON *a = file_arr(0); int i; bool ok = arr_find(a, id, &i) != NULL; if (ok) { cJSON_DeleteItemFromArray(a, i); ok = coll_commit(0, a, false); } cJSON_Delete(a); return ok; }
bool kapi_alarm_add(const char *hhmm, const char *label, const char *repeat)
{
    cJSON *a = file_arr(0); if (cJSON_GetArraySize(a) >= 16) { cJSON_Delete(a); return false; }
    cJSON *b = cJSON_CreateObject(); cJSON_AddStringToObject(b, "time", hhmm); cJSON_AddStringToObject(b, "label", label ? label : ""); cJSON_AddStringToObject(b, "repeat", repeat ? repeat : "once");
    kerr_t e; cJSON *o = mk_alarm(b, NULL, false, &e); cJSON_Delete(b);
    if (!o) { cJSON_Delete(a); return false; }
    char sid[12]; rand_id('a', sid); cJSON_AddStringToObject(o, "id", sid); cJSON_AddItemToArray(a, o);
    bool ok = coll_commit(0, a, false); cJSON_Delete(a); return ok;
}

/* ---- 星星 / 白日梦（设备生成） ---- */
static void clip_add(cJSON *o, const char *k, const char *s, int maxch)
{
    char *t = strdup(s ? s : ""); while (u8len(t) > (size_t)maxch || !u8valid(t)) t[strlen(t) - 1] = 0;
    cJSON_AddStringToObject(o, k, t); free(t);
}
bool kapi_star_add(const char *what, const char *summary, const char *fun, int importance, const char *src_title, const char *src_chat, const char *status)
{
    if (!summary || !*summary) return false;
    cJSON *a = file_arr(3); if (cJSON_GetArraySize(a) >= 200) { cJSON_Delete(a); return false; }
    cJSON *o = cJSON_CreateObject(); char id[12]; rand_id('s', id);
    cJSON_AddStringToObject(o, "id", id); cJSON_AddNumberToObject(o, "createdAt", (double)NOW()); cJSON_AddNumberToObject(o, "happenedAt", (double)NOW());
    clip_add(o, "what", what ? what : summary, 40); clip_add(o, "summary", summary, 80);
    if (fun && *fun) clip_add(o, "funBit", fun, 200); else cJSON_AddNullToObject(o, "funBit");
    cJSON_AddNumberToObject(o, "importance", importance < 1 ? 1 : importance > 3 ? 3 : importance);
    clip_add(o, "sourceTitle", src_title ? src_title : "", 24);
    if (src_chat) cJSON_AddStringToObject(o, "sourceChatId", src_chat); else cJSON_AddNullToObject(o, "sourceChatId");
    cJSON_AddNullToObject(o, "fromDreamId"); cJSON_AddStringToObject(o, "status", status && !strcmp(status, "kept") ? "kept" : "pending"); cJSON_AddFalseToObject(o, "userEdited");
    cJSON_AddItemToArray(a, o); bool ok = coll_commit(3, a, true); cJSON_Delete(a); return ok;
}
bool kapi_dream_add(const char *title, const char *body, const char *inspired, const char *mood, const char *src_chat)
{
    if (!title || !*title || !body || !*body) return false;
    cJSON *a = file_arr(4);
    while (cJSON_GetArraySize(a) >= 60) {   /* 满了删最旧的（非收藏优先） */
        int oi = -1; double ot = 1e18; cJSON *it; int i = 0;
        cJSON_ArrayForEach(it, a) { double t = gnum(it, "createdAt"); if (!cJSON_IsTrue(cJSON_GetObjectItem(it, "favorite")) && t < ot) { ot = t; oi = i; } i++; }
        cJSON_DeleteItemFromArray(a, oi < 0 ? 0 : oi);
    }
    cJSON *o = cJSON_CreateObject(); char id[12]; rand_id('d', id);
    cJSON_AddStringToObject(o, "id", id); cJSON_AddNumberToObject(o, "createdAt", (double)NOW());
    clip_add(o, "title", title, 16); clip_add(o, "body", body, 400); clip_add(o, "inspiredBy", inspired ? inspired : "", 16);
    cJSON *sc = cJSON_AddArrayToObject(o, "sourceChatIds"); if (src_chat) cJSON_AddItemToArray(sc, cJSON_CreateString(src_chat));
    cJSON_AddFalseToObject(o, "favorite"); cJSON_AddNullToObject(o, "starId");
    cJSON_AddStringToObject(o, "mood", sidx(KAPI_EXPR5, 5, mood) >= 0 ? mood : "happy");
    cJSON_AddItemToArray(a, o); bool ok = coll_commit(4, a, true);
    if (ok) { cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "id", id); cJSON_AddStringToObject(d, "title", gstr(o, "title")); kapi_emit("dream.new", d); }
    cJSON_Delete(a); return ok;
}
cJSON *kapi_stars_kept(void)
{
    cJSON *a = file_arr(3), *o = cJSON_CreateArray(), *it;
    cJSON_ArrayForEach(it, a) if (gstr(it, "status") && !strcmp(gstr(it, "status"), "kept")) cJSON_AddItemToArray(o, cJSON_Duplicate(it, true));
    cJSON_Delete(a); return o;
}
int64_t kapi_last_dream_ts(void) { cJSON *a = file_arr(4), *it; double m = 0; cJSON_ArrayForEach(it, a) { double t = gnum(it, "createdAt"); if (t > m) m = t; } cJSON_Delete(a); return (int64_t)m; }

/* ====================================================================== 备份 / 恢复 / OTA 会话 */
static const char *const BKF[] = {"notes.json", "events.json", "arts.json", "ltm.json", "stars.json", "dreams.json", "alarms.json", "chats/index.json"};
#define NBKF 8
static bool bk_name_ok(const char *n)
{
    if (!n || strstr(n, "..") || n[0] == '/') return false;
    for (int i = 0; i < NBKF; i++) if (!strcmp(BKF[i], n)) return true;
    if (!strcmp(n, "settings.json")) return true;
    if (!strncmp(n, "chats/s", 7)) { const char *p = n + 7; if (!isdigit((unsigned char)*p)) return false; while (isdigit((unsigned char)*p)) p++; return !strcmp(p, ".json"); }
    return false;
}
static char *settings_export(size_t *len)
{
    cJSON *s = settings_json(); cJSON_DeleteItemFromObject(cJSON_GetObjectItem(s, "ai"), "provider");
    char *t = cJSON_PrintUnformatted(s); cJSON_Delete(s); *len = strlen(t); return t;
}
static char *bk_read(const char *name, size_t *len)
{
    if (!strcmp(name, "settings.json")) return settings_export(len);
    char p[256]; size_t l = 0; char *s = kfs_read(dpath(p, sizeof p, name), 4 * 1024 * 1024, &l, NULL);
    if (len) *len = l; return s;
}
static cJSON *bk_manifest(void)
{
    cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "ver", KOBI_FW_VERSION); cJSON_AddNumberToObject(o, "ts", (double)NOW());
    cJSON *fs = cJSON_AddArrayToObject(o, "files");
    char names[80][24]; int nn = 0;
    for (int i = 0; i < NBKF; i++) cpy(names[nn++], 24, BKF[i]);
    cJSON *idx = NULL; { size_t l; char *s = bk_read("chats/index.json", &l); idx = s ? cJSON_Parse(s) : NULL; free(s); }
    cJSON *sess = idx ? (cJSON_IsArray(idx) ? idx : cJSON_GetObjectItem(idx, "sessions")) : NULL, *it;
    cJSON_ArrayForEach(it, sess) { const cJSON *id = cJSON_GetObjectItem(it, "id"); if (cJSON_IsNumber(id) && nn < 79) snprintf(names[nn++], 24, "chats/s%d.json", id->valueint); }
    cJSON_Delete(idx);
    cpy(names[nn++], 24, "settings.json");
    for (int i = 0; i < nn; i++) {
        size_t l = 0; char *s = bk_read(names[i], &l); if (!s) continue;
        cJSON *f = cJSON_CreateObject(); cJSON_AddStringToObject(f, "name", names[i]); cJSON_AddNumberToObject(f, "size", (double)l);
        cJSON_AddNumberToObject(f, "crc32", (double)crc32_buf(0, s, l)); cJSON_AddNumberToObject(f, "count", strcmp(names[i], "settings.json") ? bk_count_items(names[i], s) : 1);
        cJSON_AddItemToArray(fs, f); free(s);
    }
    return o;
}
#define RS_MAXF 80
static struct { bool on; int n; char name[RS_MAXF][24]; uint32_t size[RS_MAXF], crc[RS_MAXF], got[RS_MAXF]; uint8_t *buf[RS_MAXF]; int64_t t; char sid[16]; } s_rs;
static void rs_free(void) { for (int i = 0; i < s_rs.n; i++) free(s_rs.buf[i]); memset(&s_rs, 0, sizeof s_rs); }
static struct { bool on; uint32_t size, got; char ver[16]; } s_ota;
static char s_ota_msg[64];
static void ota_status(cJSON *o, const char *state)
{
    cJSON_AddStringToObject(o, "state", state); cJSON_AddNumberToObject(o, "received", s_ota.got); cJSON_AddNumberToObject(o, "size", s_ota.size);
    if (s_ota.on) cJSON_AddStringToObject(o, "version", s_ota.ver); else cJSON_AddNullToObject(o, "version");
    cJSON_AddStringToObject(o, "msg", s_ota_msg);
}

/* ====================================================================== 能力 */
static cJSON *caps(void)
{
    cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "proto", KAPI_PROTO);
    cJSON *en = cJSON_AddObjectToObject(o, "enums");
    for (int i = 0; i < NF; i++) {
        const kf_t *f = &F[i]; char k[48]; snprintf(k, sizeof k, "%s.%s", f->g, f->k);
        if (f->t == FT_INT && f->iv) cJSON_AddItemToObject(en, k, cJSON_CreateIntArray(f->iv, f->niv));
        else if (f->t == FT_ENUM || f->t == FT_ENUMS || f->t == FT_PROVIDER) cJSON_AddItemToObject(en, k, cJSON_CreateStringArray(f->ev, f->nev));
    }
    cJSON *lb = cJSON_AddObjectToObject(o, "labels"), *x;
    static const char *const TVN[] = {"龙小淳", "龙安欢", "龙呼呼", "龙安昀", "龙婉", "龙安朗"}, *const RVN[] = {"甜甜", "苏瑶", "茉兔", "四月", "林川野", "江晨"};
    x = cJSON_AddObjectToObject(lb, "voice.ttsVoice"); for (int i = 0; i < 6; i++) cJSON_AddStringToObject(x, TTS_V[i], TVN[i]);
    x = cJSON_AddObjectToObject(lb, "voice.rtVoice"); for (int i = 0; i < 6; i++) cJSON_AddStringToObject(x, RT_V[i], RVN[i]);
    x = cJSON_AddObjectToObject(lb, "voice.wakeWord"); cJSON_AddStringToObject(x, "xiaozhi", "你好小智");
    x = cJSON_AddObjectToObject(lb, "clock.tz");
    for (int i = 0; i < KAPI_TZ_N; i++) { int m = KAPI_TZ_MIN[i]; char s[16]; if (m % 60) snprintf(s, sizeof s, "UTC%s%d:%02d", m >= 0 ? "+" : "−", abs(m) / 60, abs(m) % 60); else snprintf(s, sizeof s, "UTC%s%d", m >= 0 ? "+" : "−", abs(m) / 60); cJSON_AddStringToObject(x, KAPI_TZ_ID[i], s); }
    static const char *const DECO[] = {"无", "消防帽", "辣椒", "竹蜻蜓", "牛仔帽", "小黄鸭", "水花", "铅笔", "小白猫", "围巾"};
    cJSON_AddItemToObject(lb, "kobi.deco", cJSON_CreateStringArray(DECO, 10));
    x = cJSON_AddObjectToObject(lb, "ai.presets");
    static const char *const PN[] = {"通义千问", "DeepSeek", "自定义", "OpenAI", "Moonshot"};
    for (int i = 0; i < 5; i++) {
        cJSON *p = cJSON_AddObjectToObject(x, PRESETS[i]); const char *base = "", *model = "";
        for (int j = 0; j < AI_PRESET_N; j++) if (!strcmp(AI_PRESETS[j].id, PRESETS[i])) { base = AI_PRESETS[j].base; model = AI_PRESETS[j].model; }
        cJSON_AddStringToObject(p, "name", PN[i]); cJSON_AddStringToObject(p, "baseUrl", base); cJSON_AddStringToObject(p, "model", model);
    }
    x = cJSON_AddObjectToObject(lb, "ai.models");
    static const char *const QM[] = {"qwen-plus", "qwen-max", "qwen-turbo", "qwen3-235b-a22b"}, *const DM[] = {"deepseek-chat", "deepseek-reasoner"};
    cJSON_AddItemToObject(x, "qwen", cJSON_CreateStringArray(QM, 4)); cJSON_AddItemToObject(x, "deepseek", cJSON_CreateStringArray(DM, 2));
    cJSON *ft = cJSON_AddObjectToObject(o, "features");
    cJSON_AddBoolToObject(ft, "wake", true); cJSON_AddBoolToObject(ft, "realtime", true); cJSON_AddBoolToObject(ft, "ota", H->ota_begin != NULL);
    cJSON_AddBoolToObject(ft, "sd", true); cJSON_AddBoolToObject(ft, "bt", true); cJSON_AddBoolToObject(ft, "battery", false); cJSON_AddBoolToObject(ft, "mdns", true);
    cJSON *lm = cJSON_AddObjectToObject(o, "limits");
    for (int i = 0; i < NC; i++) cJSON_AddNumberToObject(lm, CD[i].name, CD[i].max);
    cJSON_AddNumberToObject(lm, "bodyMax", KAPI_BODY_MAX); cJSON_AddNumberToObject(lm, "chunkMax", KAPI_CHUNK_MAX);
    return o;
}

/* ====================================================================== AI 视图 */
static cJSON *ai_view(void)
{
    ai_cfg_t *c = malloc(sizeof *c); ai_load(c);
    cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "provider", ai_def_preset());
    cJSON *ps = cJSON_AddArrayToObject(o, "providers"); bool vr = false;
    static const char *const PN[] = {"通义千问", "DeepSeek", "自定义", "OpenAI", "Moonshot"};
    for (int k = 0; k < 5; k++) {
        int i = ai_find_preset(c, PRESETS[k]); if (i < 0) continue;
        cJSON *p = cJSON_CreateObject(); cJSON_AddStringToObject(p, "preset", PRESETS[k]); cJSON_AddStringToObject(p, "name", PN[k]);
        cJSON_AddStringToObject(p, "baseUrl", c->p[i].base); cJSON_AddStringToObject(p, "model", c->p[i].model);
        cJSON_AddBoolToObject(p, "hasKey", c->p[i].key[0] != 0); cJSON_AddBoolToObject(p, "ready", ai_prov_ready(&c->p[i]));
        cJSON_AddItemToArray(ps, p);
        if (k == 0 && c->p[i].key[0]) vr = true;
    }
    cJSON_AddBoolToObject(o, "voiceReady", vr);
    if (vr) cJSON_AddNullToObject(o, "voiceMissing"); else cJSON_AddStringToObject(o, "voiceMissing", "DashScope Key");
    memset(c, 0, sizeof *c); free(c); return o;
}

/* ====================================================================== 路由 */
static bool seg(const char *path, const char *prefix, const char **rest)
{
    size_t n = strlen(prefix);
    if (strncmp(path, prefix, n)) return false;
    if (path[n] == 0) { *rest = NULL; return true; }
    if (path[n] == '/') { *rest = path + n + 1; if (!**rest) *rest = NULL; return true; }
    return false;
}
static bool M(const kapi_req_t *rq, const char *m) { return !strcmp(rq->method, m); }
#define NEED(m) do { if (!M(rq, m)) { err(rs, 405, "method_not_allowed", "方法不对", NULL); return; } } while (0)
static void apply_groups(cJSON *changes)
{
    cJSON *g; cJSON_ArrayForEach(g, changes) if (H->apply) H->apply(g->string);
}
/* 解析并应用设置补丁：{"group":{k:v}}。全有或全无 */
static bool settings_patch(cJSON *patch, kapi_resp_t *rs)
{
    kerr_t e; cJSON *g, *it;
    cJSON_ArrayForEach(g, patch) {
        if (!group_ok(g->string)) { ferr(&e, 400, "unknown_field", g->string, "没有这个设置组"); rs_err(rs, &e, NULL); return false; }
        if (!cJSON_IsObject(g)) { ferr(&e, 400, "bad_json", g->string, "需要对象"); rs_err(rs, &e, NULL); return false; }
        cJSON_ArrayForEach(it, g) {
            const kf_t *f = ffind(g->string, it->string); char fld[64]; snprintf(fld, sizeof fld, "%s.%s", g->string, it->string);
            if (!f) { ferr(&e, 400, "unknown_field", fld, "没有这个设置"); rs_err(rs, &e, NULL); return false; }
            if (!fcheck(f, it, &e)) { rs_err(rs, &e, NULL); return false; }
        }
    }
    cJSON_ArrayForEach(g, patch) cJSON_ArrayForEach(it, g) fset(ffind(g->string, it->string), it);
    /* 存盘 */
    if (H->kv) { kobi_settings_save(H->set, H->kv); kapi_ext_save(H->ext, H->kv); }
    { kapi_ext_t *x = H->ext; H->set->tz = KAPI_TZ_MIN[x->tz_idx]; }
    cJSON *before = cJSON_Duplicate(s_snap, true);
    diff_emit("app");
    /* 算出真正变化的组，交给宿主生效 */
    cJSON *ch = cJSON_CreateObject();
    for (int i = 0; i < NG; i++) { cJSON *a = cJSON_GetObjectItem(before, GROUPS[i]), *b = cJSON_GetObjectItem(s_snap, GROUPS[i]); if (!cJSON_Compare(a, b, true)) cJSON_AddTrueToObject(ch, GROUPS[i]); }
    apply_groups(ch); cJSON_Delete(ch); cJSON_Delete(before);
    return true;
}
static cJSON *settings_resp(void) { cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "rev", s_rev); cJSON_AddItemToObject(o, "settings", cJSON_Duplicate(s_snap, true)); return o; }
static cJSON *group_resp(const char *g) { cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "rev", s_rev); cJSON_AddStringToObject(o, "group", g); cJSON_AddItemToObject(o, "values", cJSON_Duplicate(cJSON_GetObjectItem(s_snap, g), true)); return o; }

static const char *s_expr8[] = {"calm", "happy", "curious", "confused", "aggrieved", "surprised", "sleepy", "shy"};

static void h_pair_start(const kapi_req_t *rq, kapi_resp_t *rs)
{
    NEED("POST");
    cJSON *b = parse_body(rq, rs, true); if (!b) return;
    const char *cid = gstr(b, "clientId"), *nm = gstr(b, "clientName"); bool ok = cid && strlen(cid) >= 8 && strlen(cid) <= 64;
    for (const char *p = cid; ok && *p; p++) if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') ok = false;
    if (!ok) { cJSON_Delete(b); err(rs, 400, "bad_value", "8..64 位 [A-Za-z0-9_-]", "clientId"); return; }
    int64_t now = NOW();
    if (now - s_last_start < 10) { cJSON_Delete(b); err(rs, 429, "rate_limited", "请稍后再试", NULL); return; }
    s_last_start = now;
    memset(&s_pair, 0, sizeof s_pair); s_pair.on = true; cpy(s_pair.cid, sizeof s_pair.cid, cid);
    cpy(s_pair.name, sizeof s_pair.name, nm ? nm : ""); while (!u8valid(s_pair.name)) s_pair.name[strlen(s_pair.name) - 1] = 0;
    uint8_t r[4]; kapi_rand(r, 4); uint32_t v = ((uint32_t)r[0] << 24 | r[1] << 16 | r[2] << 8 | r[3]) % 1000000u;
    snprintf(s_pair.code, sizeof s_pair.code, "%06u", (unsigned)v);
    kapi_rand(s_pair.nonce, 16); s_pair.exp = now + 120;
    if (H->show_pair_code) H->show_pair_code(s_pair.code);
    cJSON_Delete(b);
    char nb[32]; kc_b64enc(s_pair.nonce, 16, nb, sizeof nb, false);
    cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "nonce", nb); cJSON_AddNumberToObject(o, "expiresIn", 120); rs_json(rs, 200, o);
}
static void h_pair_finish(const kapi_req_t *rq, kapi_resp_t *rs)
{
    NEED("POST");
    cJSON *b = parse_body(rq, rs, true); if (!b) return;
    if (!s_pair.on || s_pair.exp < NOW()) { cJSON_Delete(b); s_pair.on = false; err(rs, 404, "not_found", "没有进行中的配对", NULL); return; }
    if (s_pair.fails >= 5) { cJSON_Delete(b); err(rs, 423, "locked", "错误次数过多，请重新开始", NULL); return; }
    const char *cid = gstr(b, "clientId"), *pf = gstr(b, "proof");
    if (!cid || strcmp(cid, s_pair.cid)) { cJSON_Delete(b); err(rs, 400, "bad_value", "clientId 与 start 不一致", "clientId"); return; }
    uint8_t K[32], want[32], got[40]; kc_pbkdf2(s_pair.code, s_pair.nonce, 16, 4096, K);
    char msg[96]; snprintf(msg, sizeof msg, "kobi-pair|%s", cid); kc_hmac(K, 32, msg, strlen(msg), want);
    int gl = pf ? kc_b64dec(pf, got, sizeof got) : -1; uint8_t d = gl == 32 ? 0 : 1; for (int i = 0; gl == 32 && i < 32; i++) d |= got[i] ^ want[i];
    cJSON_Delete(b);
    if (d) { s_pair.fails++; if (s_pair.fails >= 5) { if (H->show_pair_code) H->show_pair_code(NULL); err(rs, 423, "locked", "错误次数过多，请重新开始", NULL); } else err(rs, 401, "bad_code", "配对码不正确", NULL); return; }
    /* 发令牌 */
    uint8_t tok[32]; kapi_rand(tok, 32); char ts[48]; kc_b64enc(tok, 32, ts, sizeof ts, true);
    int slot = -1; for (int i = 0; i < NCLI; i++) if (s_cli[i].used && !strcmp(s_cli[i].id, s_pair.cid)) slot = i;
    if (slot < 0) for (int i = 0; i < NCLI; i++) if (!s_cli[i].used) { slot = i; break; }
    if (slot < 0) { slot = 0; for (int i = 1; i < NCLI; i++) if (s_cli[i].seen < s_cli[slot].seen) slot = i; }
    client_t *c = &s_cli[slot]; memset(c, 0, sizeof *c); c->used = true;
    cpy(c->id, sizeof c->id, s_pair.cid); cpy(c->name, sizeof c->name, s_pair.name);
    kc_sha256(ts, strlen(ts), c->th); kapi_rand(c->seal, 32); c->paired = c->seen = NOW();
    cli_save();
    char sk[48]; kc_b64enc(c->seal, 32, sk, sizeof sk, false);
    cJSON *in = cJSON_CreateObject(); cJSON_AddStringToObject(in, "token", ts); cJSON_AddStringToObject(in, "sealKey", sk);
    cJSON *info = cJSON_CreateObject(); if (H->info) H->info(info); cJSON_AddStringToObject(in, "deviceId", gstr(info, "sn") ? gstr(info, "sn") : ""); cJSON_Delete(info);
    char *it = cJSON_PrintUnformatted(in); cJSON_Delete(in);
    cJSON *o = cJSON_CreateObject(); cJSON_AddItemToObject(o, "sealed", kc_seal(K, it)); memset(it, 0, strlen(it)); free(it);
    memset(K, 0, sizeof K); memset(tok, 0, sizeof tok);
    s_pair.on = false; if (H->show_pair_code) H->show_pair_code(NULL);
    if (H->paired) H->paired(c->name);
    cJSON *ev = cJSON_CreateObject(); cJSON_AddStringToObject(ev, "clientId", c->id); cJSON_AddStringToObject(ev, "clientName", c->name); cJSON_AddStringToObject(ev, "action", "paired"); kapi_emit("pair", ev);
    rs_json(rs, 200, o);
}
static void cli_remove(int i)
{
    cJSON *ev = cJSON_CreateObject(); cJSON_AddStringToObject(ev, "clientId", s_cli[i].id); cJSON_AddStringToObject(ev, "clientName", s_cli[i].name); cJSON_AddStringToObject(ev, "action", "removed");
    memset(&s_cli[i], 0, sizeof s_cli[i]); cli_save(); kapi_emit("pair", ev);
}

#if defined(KOBI_SIM) || defined(KAPI_TEST)
const char *kapi_debug_pair_code(void) { return s_pair.on ? s_pair.code : NULL; }
#endif
bool kapi_path_offthread(const char *path) { return path && !strcmp(path, "/api/v1/weather/search"); }

static void route(const kapi_req_t *rq, kapi_resp_t *rs)
{
    const char *p = rq->path, *r;
    if (strncmp(p, "/api/v1/", 8)) { err(rs, 404, "not_found", "没有这个接口", NULL); return; }
    /* ---- 开放接口 ---- */
    if (!strcmp(p, "/api/v1/hello")) {
        NEED("GET");
        cJSON *info = cJSON_CreateObject(); if (H->info) H->info(info);
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "proto", KAPI_PROTO); cJSON_AddStringToObject(o, "fw", KOBI_FW_VERSION); cJSON_AddStringToObject(o, "board", KOBI_BOARD_ID);
        cJSON_AddStringToObject(o, "model", "Kobi One"); cJSON_AddStringToObject(o, "sn", gstr(info, "sn") ? gstr(info, "sn") : ""); cJSON_AddStringToObject(o, "name", H->set->kobi_name);
        bool any = false; for (int i = 0; i < NCLI; i++) any |= s_cli[i].used;
        cJSON_AddBoolToObject(o, "paired", any); cJSON_AddBoolToObject(o, "pairing", s_pair.on && s_pair.exp >= NOW());
        cJSON_Delete(info); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/pair/start")) { h_pair_start(rq, rs); return; }
    if (!strcmp(p, "/api/v1/pair/finish")) { h_pair_finish(rq, rs); return; }
    /* ---- 鉴权 ---- */
    const char *a = rq->auth; if (a && !strncmp(a, "Bearer ", 7)) a += 7; else a = NULL;
    char qt[64]; if (!a && qget(rq->query, "token", qt, sizeof qt)) a = qt;
    s_cur = tok_find(a);
    if (s_cur < 0) { err(rs, 401, "unauthorized", "需要配对令牌", NULL); return; }
    s_cli[s_cur].seen = NOW();
    const uint8_t *SK = s_cli[s_cur].seal;

    if (!strcmp(p, "/api/v1/pair")) { NEED("DELETE"); cli_remove(s_cur); rs_json(rs, 200, ok_obj()); return; }
    if (seg(p, "/api/v1/clients", &r)) {
        if (!r) { NEED("GET"); cJSON *o = cJSON_CreateObject(), *it = cJSON_AddArrayToObject(o, "items");
            for (int i = 0; i < NCLI; i++) if (s_cli[i].used) { cJSON *c = cJSON_CreateObject(); cJSON_AddStringToObject(c, "clientId", s_cli[i].id); cJSON_AddStringToObject(c, "clientName", s_cli[i].name); cJSON_AddNumberToObject(c, "pairedAt", (double)s_cli[i].paired); cJSON_AddNumberToObject(c, "lastSeen", (double)s_cli[i].seen); cJSON_AddBoolToObject(c, "current", i == s_cur); cJSON_AddItemToArray(it, c); }
            rs_json(rs, 200, o); return; }
        NEED("DELETE"); char id[68]; cpy(id, sizeof id, r); url_decode(id);
        for (int i = 0; i < NCLI; i++) if (s_cli[i].used && !strcmp(s_cli[i].id, id)) { cli_remove(i); rs_json(rs, 200, ok_obj()); return; }
        err(rs, 404, "not_found", "没有这台手机", NULL); return;
    }
    if (!strcmp(p, "/api/v1/info")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); if (H->info) H->info(o); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/status")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); if (H->status) H->status(o); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/capabilities")) { NEED("GET"); rs_json(rs, 200, caps()); return; }
    /* ---- 设置 ---- */
    if (!strcmp(p, "/api/v1/settings/reset")) {
        NEED("POST"); cJSON *b = parse_body(rq, rs, true); if (!b) return;
        cJSON *gs = cJSON_GetObjectItem(b, "groups"), *g; bool ok = cJSON_IsArray(gs);
        cJSON_ArrayForEach(g, gs) if (!cJSON_IsString(g) || !group_ok(g->valuestring)) ok = false;
        if (!ok) { cJSON_Delete(b); err(rs, 400, "bad_value", "设置组名数组", "groups"); return; }
        kobi_settings_t ds; kobi_settings_defaults(&ds); kapi_ext_t dx; kapi_ext_defaults(&dx);
        kobi_settings_t *rs_ = H->set; kapi_ext_t *rx = H->ext;
        /* 用默认结构算出默认 JSON，再走正常补丁路径 */
        kobi_settings_t keep_s = *rs_; kapi_ext_t keep_x = *rx;
        ((kapi_host_t *)H)->set = &ds; ((kapi_host_t *)H)->ext = &dx; cJSON *def = settings_json(); ((kapi_host_t *)H)->set = rs_; ((kapi_host_t *)H)->ext = rx;
        (void)keep_s; (void)keep_x;
        cJSON *patch = cJSON_CreateObject();
        cJSON_ArrayForEach(g, gs) {
            cJSON *src = cJSON_Duplicate(cJSON_GetObjectItem(def, g->valuestring), true);
            if (!strcmp(g->valuestring, "device")) cJSON_DeleteItemFromObject(src, "name");
            if (!strcmp(g->valuestring, "ai")) cJSON_DeleteItemFromObject(src, "provider");
            cJSON_DeleteItemFromObject(patch, g->valuestring); cJSON_AddItemToObject(patch, g->valuestring, src);
        }
        cJSON_Delete(def); cJSON_Delete(b);
        if (settings_patch(patch, rs)) rs_json(rs, 200, settings_resp());
        cJSON_Delete(patch); return;
    }
    if (seg(p, "/api/v1/settings", &r)) {
        if (!r) {
            if (M(rq, "GET")) { rs_json(rs, 200, settings_resp()); return; }
            if (M(rq, "PATCH")) { cJSON *b = parse_body(rq, rs, true); if (!b) return; if (settings_patch(b, rs)) rs_json(rs, 200, settings_resp()); cJSON_Delete(b); return; }
            err(rs, 405, "method_not_allowed", "方法不对", NULL); return;
        }
        if (!group_ok(r)) { err(rs, 404, "not_found", "没有这个设置组", NULL); return; }
        if (M(rq, "GET")) { rs_json(rs, 200, group_resp(r)); return; }
        if (M(rq, "PATCH")) { cJSON *b = parse_body(rq, rs, true); if (!b) return; cJSON *pt = cJSON_CreateObject(); cJSON_AddItemToObject(pt, r, b); if (settings_patch(pt, rs)) rs_json(rs, 200, group_resp(r)); cJSON_Delete(pt); return; }
        err(rs, 405, "method_not_allowed", "方法不对", NULL); return;
    }
    /* ---- Wi-Fi / 蓝牙 ---- */
    if (!strcmp(p, "/api/v1/wifi")) {
        if (M(rq, "GET")) { cJSON *o = cJSON_CreateObject(); if (H->wifi_get) H->wifi_get(o); rs_json(rs, 200, o); return; }
        NEED("PATCH"); cJSON *b = parse_body(rq, rs, true); if (!b) return;
        cJSON *on = cJSON_GetObjectItem(b, "on");
        if (!cJSON_IsBool(on) || cJSON_GetArraySize(b) != 1) { cJSON_Delete(b); err(rs, 400, "bad_value", "true/false", "on"); return; }
        if (H->wifi_set_on) H->wifi_set_on(cJSON_IsTrue(on));
        cJSON_Delete(b); cJSON *o = cJSON_CreateObject(); if (H->wifi_get) H->wifi_get(o); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/wifi/scan")) {
        if (M(rq, "POST")) { if (H->wifi_scan_start) H->wifi_scan_start(); cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "scanning"); rs_json(rs, 202, o); return; }
        NEED("GET"); cJSON *o = cJSON_CreateObject(); if (H->wifi_scan_get) H->wifi_scan_get(o); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/wifi/connect")) {
        NEED("POST"); cJSON *b = parse_body(rq, rs, true); if (!b) return;
        const char *ssid = gstr(b, "ssid"); cJSON *ps = cJSON_GetObjectItem(b, "pass"); char *pw = NULL;
        if (!ssid || !*ssid || strlen(ssid) > 32) { cJSON_Delete(b); err(rs, 400, "bad_value", "1..32 字节", "ssid"); return; }
        if (ps && !cJSON_IsNull(ps)) {
            pw = kc_unseal(SK, ps);
            if (!pw) { cJSON_Delete(b); err(rs, 400, "bad_value", "解密失败（ks1）", "pass"); return; }
            if (strlen(pw) < 8 || strlen(pw) > 64) { memset(pw, 0, strlen(pw)); free(pw); cJSON_Delete(b); err(rs, 400, "bad_value", "8..64 字节", "pass"); return; }
        }
        if (H->wifi_connect) H->wifi_connect(ssid, pw ? pw : "");
        if (pw) { memset(pw, 0, strlen(pw)); free(pw); }
        cJSON_Delete(b); cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "connecting"); rs_json(rs, 202, o); return;
    }
    if (seg(p, "/api/v1/wifi/saved", &r) && r) {
        NEED("DELETE"); char s[100]; cpy(s, sizeof s, r); url_decode(s);
        if (H->wifi_forget && H->wifi_forget(s)) rs_json(rs, 200, ok_obj()); else err(rs, 404, "not_found", "没有这个网络", NULL); return;
    }
    if (!strcmp(p, "/api/v1/bt")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); if (H->bt_get) H->bt_get(o); rs_json(rs, 200, o); return; }
    if (seg(p, "/api/v1/bt/bonded", &r) && r) {
        NEED("DELETE"); char s[40]; cpy(s, sizeof s, r); url_decode(s);
        if (H->bt_unbond && H->bt_unbond(s)) rs_json(rs, 200, ok_obj()); else err(rs, 404, "not_found", "没有这个绑定", NULL); return;
    }
    /* ---- Kobi ---- */
    if (!strcmp(p, "/api/v1/kobi/emote")) {
        NEED("POST"); cJSON *b = parse_body(rq, rs, true); if (!b) return;
        const char *x = gstr(b, "expr"); cJSON *ms = cJSON_GetObjectItem(b, "ms"); int m = 1600;
        if (sidx(s_expr8, 8, x) < 0) { cJSON_Delete(b); err(rs, 400, "bad_value", "表情 id", "expr"); return; }
        if (ms) { if (!cJSON_IsNumber(ms) || ms->valuedouble != ms->valueint || ms->valueint < 300 || ms->valueint > 10000) { cJSON_Delete(b); err(rs, 400, "bad_value", "300..10000", "ms"); return; } m = ms->valueint; }
        if (H->emote) H->emote(x, m);
        cJSON_Delete(b); rs_json(rs, 200, ok_obj()); return;
    }
    if (!strcmp(p, "/api/v1/kobi/preview")) {
        NEED("POST"); cJSON *b = parse_body(rq, rs, true); if (!b) return;
        cJSON *d = cJSON_GetObjectItem(b, "deco");
        if (!cJSON_IsNumber(d) || d->valuedouble != d->valueint || d->valueint < 0 || d->valueint > 9) { cJSON_Delete(b); err(rs, 400, "bad_value", "0..9", "deco"); return; }
        if (H->preview_deco) H->preview_deco(d->valueint);
        cJSON_Delete(b); rs_json(rs, 200, ok_obj()); return;
    }
    /* ---- 集合 ---- */
    if (!strcmp(p, "/api/v1/alarms/stop")) { NEED("POST"); bool st = H->alarm_stop && H->alarm_stop(); if (st) kapi_emit("alarm.stop", cJSON_CreateObject()); cJSON *o = cJSON_CreateObject(); cJSON_AddBoolToObject(o, "stopped", st); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/stars") && M(rq, "DELETE")) {
        if (!rq->confirm || strcmp(rq->confirm, "clear-all")) { err(rs, 400, "bad_value", "需要 X-Kobi-Confirm: clear-all", "X-Kobi-Confirm"); return; }
        cJSON *a = file_arr(3); int n = cJSON_GetArraySize(a); cJSON_Delete(a);
        a = cJSON_CreateArray(); coll_commit(3, a, true); cJSON_Delete(a);
        cJSON *d = file_arr(4), *it; bool ch = false;
        cJSON_ArrayForEach(it, d) if (!cJSON_IsNull(cJSON_GetObjectItem(it, "starId"))) { cJSON_DeleteItemFromObject(it, "starId"); cJSON_AddNullToObject(it, "starId"); ch = true; }
        if (ch) coll_commit(4, d, true);
        cJSON_Delete(d);
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "deleted", n); rs_json(rs, 200, o); return;
    }
    if (seg(p, "/api/v1/stars", &r) && r && strstr(r, "/keep") && !strcmp(strstr(r, "/keep"), "/keep")) {
        NEED("POST"); char id[24]; size_t l = (size_t)(strstr(r, "/keep") - r); if (l >= sizeof id) l = sizeof id - 1; memcpy(id, r, l); id[l] = 0;
        kapi_req_t q2 = *rq; q2.method = "PATCH"; q2.body = "{\"status\":\"kept\"}"; q2.body_len = strlen(q2.body); q2.query = NULL;
        coll_route(3, "PATCH", id, &q2, rs); return;
    }
    if (seg(p, "/api/v1/dreams", &r) && r && !strcmp(r, "generate")) {
        NEED("POST"); int st = H->dream_generate ? H->dream_generate() : 409;
        if (st == 409) { err(rs, 409, "not_configured", "未配置", NULL); return; }
        if (st == 410) { err(rs, 409, "busy", "最近没有聊天", NULL); return; }
        if (st) { err(rs, 409, "busy", "设备忙", NULL); return; }
        cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "started"); rs_json(rs, 202, o); return;
    }
    if (seg(p, "/api/v1/dreams", &r) && r && strstr(r, "/star") && !strcmp(strstr(r, "/star"), "/star")) {
        NEED("POST"); char id[24]; size_t l = (size_t)(strstr(r, "/star") - r); if (l >= sizeof id) l = sizeof id - 1; memcpy(id, r, l); id[l] = 0;
        cJSON *d = file_arr(4); int di; cJSON *dr = arr_find(d, id, &di);
        if (!dr) { cJSON_Delete(d); err(rs, 404, "not_found", "没有这一项", NULL); return; }
        cJSON *sa = file_arr(3); const char *sid = gstr(dr, "starId"); cJSON *ex = sid ? arr_find(sa, sid, NULL) : NULL;
        if (ex) { kerr_t e; ferr(&e, 409, "conflict", NULL, "已经存成星星了"); rs_err(rs, &e, to_proto(3, ex)); cJSON_Delete(d); cJSON_Delete(sa); return; }
        if (cJSON_GetArraySize(sa) >= 200) { cJSON_Delete(d); cJSON_Delete(sa); err(rs, 409, "full", "星星已满", NULL); return; }
        cJSON *s = cJSON_CreateObject(); char nid[12]; rand_id('s', nid);
        cJSON_AddStringToObject(s, "id", nid); cJSON_AddNumberToObject(s, "createdAt", (double)NOW()); cJSON_AddNumberToObject(s, "happenedAt", gnum(dr, "createdAt"));
        clip_add(s, "what", gstr(dr, "title"), 40); clip_add(s, "summary", gstr(dr, "title"), 80); clip_add(s, "funBit", gstr(dr, "body"), 200);
        cJSON_AddNumberToObject(s, "importance", 1); cJSON_AddStringToObject(s, "sourceTitle", "来自白日梦"); cJSON_AddNullToObject(s, "sourceChatId");
        cJSON_AddStringToObject(s, "fromDreamId", id); cJSON_AddStringToObject(s, "status", "kept"); cJSON_AddFalseToObject(s, "userEdited");
        cJSON_AddItemToArray(sa, s); coll_commit(3, sa, true);
        setstr(dr, "starId", nid); coll_commit(4, d, true);
        rs_json(rs, 201, to_proto(3, arr_find(sa, nid, NULL))); cJSON_Delete(d); cJSON_Delete(sa); return;
    }
    if (!strcmp(p, "/api/v1/memory/extract")) {
        NEED("POST"); int st = H->memory_extract ? H->memory_extract() : 409;
        if (st == 409) { err(rs, 409, "not_configured", "未配置", NULL); return; }
        if (st) { err(rs, 409, "busy", "设备忙", NULL); return; }
        cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "started"); rs_json(rs, 202, o); return;
    }
    for (int ci = 0; ci < NC; ci++) {
        char pre[32]; snprintf(pre, sizeof pre, "/api/v1/%s", CD[ci].name);
        if (seg(p, pre, &r)) { if (r && strchr(r, '/')) break; char id[24] = ""; if (r) { cpy(id, sizeof id, r); url_decode(id); } coll_route(ci, rq->method, r ? id : NULL, rq, rs); return; }
    }
    /* ---- AI ---- */
    if (!strcmp(p, "/api/v1/ai")) { NEED("GET"); rs_json(rs, 200, ai_view()); return; }
    if (seg(p, "/api/v1/ai/providers", &r) && r) {
        int k = sidx(PRESETS, 5, r); if (k < 0) { err(rs, 404, "not_found", "没有这个服务商预设", NULL); return; }
        ai_cfg_t *c = malloc(sizeof *c); ai_load(c); int i = ai_find_preset(c, r);
        if (M(rq, "DELETE")) {
            if (i < 0) { free(c); err(rs, 404, "not_found", "没有保存这个服务商", NULL); return; }
            bool was_def = !strcmp(c->p[i].id, c->def_id);
            ai_cfg_remove(c, c->p[i].id);
            if (was_def) { c->def_id[0] = 0; for (int q = 0; q < 5 && !c->def_id[0]; q++) { int j = ai_find_preset(c, PRESETS[q]); if (j >= 0) cpy(c->def_id, sizeof c->def_id, c->p[j].id); } }
            ai_store(c); memset(c, 0, sizeof *c); free(c);
            if (H->changed) H->changed("ai"); diff_emit("app"); rs_json(rs, 200, ai_view()); return;
        }
        if (!M(rq, "PUT")) { free(c); err(rs, 405, "method_not_allowed", "方法不对", NULL); return; }
        cJSON *b = parse_body(rq, rs, true); if (!b) { free(c); return; }
        ai_prov_t pv; memset(&pv, 0, sizeof pv);
        if (i >= 0) pv = c->p[i];
        else { cpy(pv.preset, sizeof pv.preset, r); for (int j = 0; j < AI_PRESET_N; j++) if (!strcmp(AI_PRESETS[j].id, r)) { cpy(pv.name, sizeof pv.name, AI_PRESETS[j].name); cpy(pv.base, sizeof pv.base, AI_PRESETS[j].base); cpy(pv.model, sizeof pv.model, AI_PRESETS[j].model); } }
        const cJSON *bu = cJSON_GetObjectItem(b, "baseUrl"), *mo = cJSON_GetObjectItem(b, "model"), *ky = cJSON_GetObjectItem(b, "key");
        kerr_t e; bool ok = true;
        if (bu) { ok = cJSON_IsString(bu) && (!strncmp(bu->valuestring, "http://", 7) || !strncmp(bu->valuestring, "https://", 8)) && strlen(bu->valuestring) <= 159 && !strpbrk(bu->valuestring, " \t\r\n");
            if (!ok) ferr(&e, 400, "bad_value", "baseUrl", "http(s):// 开头，≤ 159"); else { cpy(pv.base, sizeof pv.base, bu->valuestring); size_t n = strlen(pv.base); while (n && pv.base[n - 1] == '/') pv.base[--n] = 0; } }
        if (ok && mo) { ok = cJSON_IsString(mo) && strlen(mo->valuestring) >= 1 && strlen(mo->valuestring) <= 63; if (!ok) ferr(&e, 400, "bad_value", "model", "1..63"); else cpy(pv.model, sizeof pv.model, mo->valuestring); }
        if (ok && ky) {
            if (cJSON_IsNull(ky)) pv.key[0] = 0;
            else { char *k2 = kc_unseal(SK, ky); ok = k2 && strlen(k2) >= 1 && strlen(k2) <= 199 && !strpbrk(k2, " \t\r\n");
                if (!ok) ferr(&e, 400, "bad_value", "key", k2 ? "1..199 字符，无空白" : "解密失败（ks1）"); else cpy(pv.key, sizeof pv.key, k2);
                if (k2) { memset(k2, 0, strlen(k2)); free(k2); } }
        }
        if (ok && !strcmp(r, "custom") && !pv.base[0]) { ok = false; ferr(&e, 400, "bad_value", "baseUrl", "自定义服务商必须填 baseUrl"); }
        cJSON_Delete(b);
        if (!ok) { memset(&pv, 0, sizeof pv); memset(c, 0, sizeof *c); free(c); rs_err(rs, &e, NULL); return; }
        if (!pv.name[0]) cpy(pv.name, sizeof pv.name, r);
        uint8_t sd[4]; kapi_rand(sd, 4);
        int ni = ai_cfg_upsert(c, &pv, (uint32_t)sd[0] << 24 | sd[1] << 16 | sd[2] << 8 | sd[3]);
        if (ni < 0) { memset(c, 0, sizeof *c); free(c); err(rs, 409, "full", "服务商已满", NULL); return; }
        if (!c->def_id[0]) cpy(c->def_id, sizeof c->def_id, c->p[ni].id);
        bool sv = ai_store(c); memset(&pv, 0, sizeof pv); memset(c, 0, sizeof *c); free(c);
        if (!sv) { err(rs, 507, "storage_readonly", "写入失败", NULL); return; }
        if (H->changed) H->changed("ai");
        diff_emit("app"); rs_json(rs, 200, ai_view()); return;
    }
    if (!strcmp(p, "/api/v1/ai/test")) {
        if (M(rq, "GET")) { cJSON *o = cJSON_CreateObject(); if (H->ai_test_get) H->ai_test_get(o); rs_json(rs, 200, o); return; }
        NEED("POST"); cJSON *b = parse_body(rq, rs, false); if (!b) return;
        const char *tg = has(b, "target") ? gstr(b, "target") : "chat";
        if (!tg || (strcmp(tg, "chat") && strcmp(tg, "voice"))) { cJSON_Delete(b); err(rs, 400, "bad_value", "chat|voice", "target"); return; }
        cJSON *v = ai_view(); bool ready = false; cJSON *pp;
        const char *defp = gstr(v, "provider");
        cJSON_ArrayForEach(pp, cJSON_GetObjectItem(v, "providers")) if (!strcmp(gstr(pp, "preset"), defp) && cJSON_IsTrue(cJSON_GetObjectItem(pp, "ready"))) ready = true;
        if (!strcmp(tg, "voice")) ready = cJSON_IsTrue(cJSON_GetObjectItem(v, "voiceReady"));
        cJSON_Delete(v);
        if (!ready) { cJSON_Delete(b); err(rs, 409, "not_configured", "未配置", NULL); return; }
        int st = H->ai_test_start ? H->ai_test_start(tg) : 409; cJSON_Delete(b);
        if (st) { err(rs, 409, "busy", "正在测试", NULL); return; }
        cJSON *o = cJSON_CreateObject(); if (H->ai_test_get) H->ai_test_get(o); rs_json(rs, 202, o); return;
    }
    /* ---- 通知 / 天气 ---- */
    if (!strcmp(p, "/api/v1/notify")) {
        NEED("POST"); cJSON *b = parse_body(rq, rs, true); if (!b) return;
        const char *app = gstr(b, "app"); int ai = sidx(KAPI_FWD_APPS, KAPI_FWD_N, app);
        if (ai < 0 && !(app && !strcmp(app, "other"))) { cJSON_Delete(b); err(rs, 400, "bad_value", "应用 id", "app"); return; }
        if (!str_ok(cJSON_GetObjectItem(b, "title"), 1, 40, 160)) { cJSON_Delete(b); err(rs, 400, "bad_value", "1..40 字", "title"); return; }
        if (has(b, "text") && !str_ok(cJSON_GetObjectItem(b, "text"), 0, 120, 480)) { cJSON_Delete(b); err(rs, 400, "bad_value", "≤ 120 字", "text"); return; }
        const char *why = NULL;
        if (!H->ext->fwd) why = "forward_off"; else if (ai >= 0 && !H->ext->fwd_apps[ai]) why = "app_off"; else if (kapi_dnd_now()) why = "dnd";
        if (!why || !strcmp(why, "dnd")) { if (H->notify) H->notify(app, gstr(b, "title"), gstr(b, "text") ? gstr(b, "text") : "", why == NULL); }
        cJSON *o = cJSON_CreateObject(); cJSON_AddBoolToObject(o, "shown", why == NULL);
        if (why) cJSON_AddStringToObject(o, "reason", why); else cJSON_AddNullToObject(o, "reason");
        cJSON_Delete(b); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/weather")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); cJSON_AddItemToObject(o, "city", fget(ffind("weather", "city"))); if (H->weather_get) H->weather_get(o); if (!has(o, "fetchedAt")) cJSON_AddNullToObject(o, "fetchedAt"); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/weather/refresh")) { NEED("POST"); if (H->weather_refresh) H->weather_refresh(); cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "refreshing"); rs_json(rs, 202, o); return; }
    if (!strcmp(p, "/api/v1/weather/search")) {
        NEED("GET"); char q[100]; if (!qget(rq->query, "q", q, sizeof q) || u8len(q) < 1 || u8len(q) > 24) { err(rs, 400, "bad_value", "1..24 字", "q"); return; }
        cJSON *o = cJSON_CreateObject(), *it = cJSON_AddArrayToObject(o, "items"); if (H->weather_search) H->weather_search(q, it); rs_json(rs, 200, o); return;
    }
    /* ---- 事件 ---- */
    if (!strcmp(p, "/api/v1/events")) {
        NEED("GET"); char sv[16]; long since = 0;
        if (qget(rq->query, "since", sv, sizeof sv) && (!parse_int(sv, &since) || since < 0)) { err(rs, 400, "bad_value", "since 需要整数", "since"); return; }
        rs->status = 200; rs->body = kapi_events_json((uint32_t)since); rs->len = strlen(rs->body); rs->ctype = "application/json; charset=utf-8"; return;
    }
    /* ---- 备份 / 恢复 ---- */
    if (!strcmp(p, "/api/v1/backup")) { NEED("GET"); rs_json(rs, 200, bk_manifest()); return; }
    if (seg(p, "/api/v1/backup/files", &r) && r) {
        NEED("GET"); char n[48]; cpy(n, sizeof n, r); url_decode(n);
        if (!bk_name_ok(n)) { err(rs, 404, "not_found", "没有这个文件", NULL); return; }
        size_t l = 0; char *s = bk_read(n, &l); if (!s) { err(rs, 404, "not_found", "没有这个文件", NULL); return; }
        char v[16]; long off = 0, len = KAPI_CHUNK_MAX;
        if ((qget(rq->query, "offset", v, sizeof v) && !parse_int(v, &off)) || (qget(rq->query, "len", v, sizeof v) && !parse_int(v, &len)) || off < 0 || (size_t)off > l || len < 1 || len > KAPI_CHUNK_MAX) { free(s); err(rs, 400, "bad_value", "offset 合法、len 1..65536", "len"); return; }
        size_t n2 = l - (size_t)off < (size_t)len ? l - (size_t)off : (size_t)len;
        rs->status = 200; rs->body = malloc(n2 + 1); memcpy(rs->body, s + off, n2); rs->body[n2] = 0; rs->len = n2; rs->ctype = "application/octet-stream";
        snprintf(rs->xsize, sizeof rs->xsize, "%u", (unsigned)l); free(s); return;
    }
    if (!strcmp(p, "/api/v1/restore/begin")) {
        NEED("POST"); if (s_rs.on || s_ota.on) { err(rs, 409, "busy", "设备忙", NULL); return; }
        cJSON *b = parse_body(rq, rs, true); if (!b) return;
        cJSON *fs = cJSON_GetObjectItem(cJSON_GetObjectItem(b, "manifest"), "files"), *f; bool ok = cJSON_IsArray(fs) && cJSON_GetArraySize(fs) <= RS_MAXF; uint64_t tot = 0;
        cJSON_ArrayForEach(f, fs) { const char *n = gstr(f, "name"); cJSON *sz = cJSON_GetObjectItem(f, "size"), *cr = cJSON_GetObjectItem(f, "crc32");
            if (!n || !bk_name_ok(n) || !cJSON_IsNumber(sz) || sz->valuedouble < 0 || sz->valuedouble > 4 * 1024 * 1024 || !cJSON_IsNumber(cr)) ok = false; else tot += (uint64_t)sz->valuedouble; }
        if (!ok || tot > 8 * 1024 * 1024) { cJSON_Delete(b); err(rs, 400, "bad_value", "需要清单 {files:[{name,size,crc32}]}", "manifest"); return; }
        rs_free(); s_rs.on = true; s_rs.t = NOW(); uint8_t rr[6]; kapi_rand(rr, 6); for (int i = 0; i < 6; i++) snprintf(s_rs.sid + 2 * i, 3, "%02x", rr[i]);
        cJSON_ArrayForEach(f, fs) { int i = s_rs.n++; cpy(s_rs.name[i], 24, gstr(f, "name")); s_rs.size[i] = (uint32_t)cJSON_GetObjectItem(f, "size")->valuedouble; s_rs.crc[i] = (uint32_t)cJSON_GetObjectItem(f, "crc32")->valuedouble; s_rs.buf[i] = malloc(s_rs.size[i] + 1); }
        cJSON_Delete(b);
        cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "session", s_rs.sid); cJSON_AddNumberToObject(o, "chunkMax", KAPI_CHUNK_MAX); rs_json(rs, 200, o); return;
    }
    if (seg(p, "/api/v1/restore/files", &r) && r) {
        NEED("PUT"); if (!s_rs.on || NOW() - s_rs.t > 300) { rs_free(); err(rs, 404, "not_found", "没有进行中的恢复", NULL); return; }
        char n[48]; cpy(n, sizeof n, r); url_decode(n); int i = -1; for (int k = 0; k < s_rs.n; k++) if (!strcmp(s_rs.name[k], n)) i = k;
        if (i < 0) { err(rs, 404, "not_found", "清单里没有这个文件", NULL); return; }
        if (rq->body_len > KAPI_CHUNK_MAX) { err(rs, 413, "too_large", "每块 ≤ 64 KiB", NULL); return; }
        char v[16]; long off = -1; if (qget(rq->query, "offset", v, sizeof v)) (void)parse_int(v, &off);
        if (off != (long)s_rs.got[i]) { char m[64]; snprintf(m, sizeof m, "需要按顺序上传，下一个 offset=%u", (unsigned)s_rs.got[i]); err(rs, 400, "bad_value", m, "offset"); return; }
        if (s_rs.got[i] + rq->body_len > s_rs.size[i]) { err(rs, 400, "bad_value", "超出清单大小", "offset"); return; }
        memcpy(s_rs.buf[i] + s_rs.got[i], rq->body, rq->body_len); s_rs.got[i] += (uint32_t)rq->body_len; s_rs.t = NOW();
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "received", s_rs.got[i]); cJSON_AddNumberToObject(o, "size", s_rs.size[i]); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/restore/commit")) {
        NEED("POST"); if (!s_rs.on) { err(rs, 404, "not_found", "没有进行中的恢复", NULL); return; }
        for (int i = 0; i < s_rs.n; i++) {
            s_rs.buf[i][s_rs.got[i]] = 0;
            bool okf = s_rs.got[i] == s_rs.size[i] && crc32_buf(0, s_rs.buf[i], s_rs.size[i]) == s_rs.crc[i] && kfs_json_valid((char *)s_rs.buf[i], s_rs.size[i]);
            if (!okf) { char m[80]; snprintf(m, sizeof m, "%s 大小、crc32 或 JSON 不符", s_rs.name[i]); cJSON *ev = cJSON_CreateObject(); cJSON_AddStringToObject(ev, "state", "failed"); cJSON_AddStringToObject(ev, "msg", m); kapi_emit("restore", ev); char fn[24]; cpy(fn, sizeof fn, s_rs.name[i]); rs_free(); err(rs, 400, "bad_value", m, fn); return; }
        }
        int nf = 0;
        for (int i = 0; i < s_rs.n; i++) {
            if (!strcmp(s_rs.name[i], "settings.json")) {
                cJSON *sj = cJSON_Parse((char *)s_rs.buf[i]), *g, *it, *patch = cJSON_CreateObject();
                cJSON_ArrayForEach(g, sj) if (group_ok(g->string) && cJSON_IsObject(g)) { cJSON *pg = cJSON_AddObjectToObject(patch, g->string);
                    cJSON_ArrayForEach(it, g) { const kf_t *f = ffind(g->string, it->string); kerr_t e; if (f && f->t != FT_PROVIDER && fcheck(f, it, &e)) cJSON_AddItemToObject(pg, it->string, cJSON_Duplicate(it, true)); } }
                kapi_resp_t tmp = {0}; settings_patch(patch, &tmp); free(tmp.body); cJSON_Delete(patch); cJSON_Delete(sj); nf++; continue;
            }
            char pth[256]; if (kfs_write(dpath(pth, sizeof pth, s_rs.name[i]), s_rs.buf[i], s_rs.size[i]) == KFS_OK) nf++;
        }
        rs_free();
        for (int ci = 0; ci < NC; ci++) kapi_touch(CD[ci].name);
        if (H->changed) H->changed("*");
        cJSON *ev = cJSON_CreateObject(); char m[48]; snprintf(m, sizeof m, "已恢复 %d 个文件", nf); cJSON_AddStringToObject(ev, "state", "done"); cJSON_AddStringToObject(ev, "msg", m); kapi_emit("restore", ev);
        cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "state", "done"); cJSON_AddNumberToObject(o, "files", nf); rs_json(rs, 202, o); return;
    }
    if (!strcmp(p, "/api/v1/restore/abort")) { NEED("POST"); rs_free(); rs_json(rs, 200, ok_obj()); return; }
    /* ---- 存储 / 自检 / 维护 ---- */
    if (!strcmp(p, "/api/v1/storage")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); if (H->storage) H->storage(o); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/storage/clean")) {
        NEED("POST"); char pth[256]; long fr = 0; const char *C[] = {"wx_cache.json", "rec.wav", "memo_tmp.wav"};
        for (int i = 0; i < 3; i++) { long s = kfs_size(dpath(pth, sizeof pth, C[i])); if (s > 0 && remove(pth) == 0) fr += s; }
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "freed", fr); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/selftest")) {
        if (M(rq, "GET")) { cJSON *o = cJSON_CreateObject(); if (H->selftest_get) H->selftest_get(o); rs_json(rs, 200, o); return; }
        NEED("POST"); int st = H->selftest_start ? H->selftest_start() : 409; if (st) { err(rs, 409, "busy", "正在自检", NULL); return; }
        cJSON *o = cJSON_CreateObject(); if (H->selftest_get) H->selftest_get(o); rs_json(rs, 202, o); return;
    }
    if (!strcmp(p, "/api/v1/coredump")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); if (H->coredump) H->coredump(o); else cJSON_AddFalseToObject(o, "present"); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/reboot")) {
        NEED("POST"); cJSON *b = parse_body(rq, rs, false); if (!b) return; cJSON *d = cJSON_GetObjectItem(b, "delayMs"); int ms = 500;
        if (d) { if (!cJSON_IsNumber(d) || d->valuedouble != d->valueint || d->valueint < 500 || d->valueint > 5000) { cJSON_Delete(b); err(rs, 400, "bad_value", "500..5000", "delayMs"); return; } ms = d->valueint; }
        cJSON_Delete(b); if (H->reboot) H->reboot(ms); cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "rebooting"); rs_json(rs, 202, o); return;
    }
    if (!strcmp(p, "/api/v1/factory-reset")) {
        NEED("POST"); cJSON *b = parse_body(rq, rs, true); if (!b) return; const char *c = gstr(b, "confirm");
        if (!c || strcmp(c, "factory-reset")) { cJSON_Delete(b); err(rs, 400, "bad_value", "需要 confirm=factory-reset", "confirm"); return; }
        cJSON_Delete(b); if (H->factory_reset) H->factory_reset(); cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "resetting"); rs_json(rs, 202, o); return;
    }
    /* ---- OTA ---- */
    if (!strcmp(p, "/api/v1/ota")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); ota_status(o, s_ota.on ? "receiving" : "idle"); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/ota/begin")) {
        NEED("POST"); if (s_rs.on || s_ota.on) { err(rs, 409, "busy", "设备忙", NULL); return; }
        cJSON *b = parse_body(rq, rs, true); if (!b) return;
        const char *bd = gstr(b, "board"), *vv = gstr(b, "version"), *sh = gstr(b, "sha256"), *sg = gstr(b, "sig"); cJSON *sz = cJSON_GetObjectItem(b, "size");
        const char *why = NULL, *fld = NULL;
        if (!bd || strcmp(bd, KOBI_BOARD_ID)) { why = "板型不符"; fld = "board"; }
        else if (!vv || strlen(vv) >= 16 || ota_ver_cmp(vv, KOBI_FW_VERSION) <= 0) { why = "不是更新的版本"; fld = "version"; }
        else if (!cJSON_IsNumber(sz) || sz->valuedouble <= 0 || sz->valuedouble > 10485760) { why = "大小不合理"; fld = "size"; }
        else if (!sh || strlen(sh) != 64 || strspn(sh, "0123456789abcdef") != 64) { why = "64 位十六进制"; fld = "sha256"; }
        else if (!sg || strlen(sg) < 16) { why = "签名格式不完整"; fld = "sig"; }
        if (!why) { if (!H->ota_begin) why = "设备不支持"; else why = H->ota_begin(bd, vv, (uint32_t)sz->valuedouble, sh, sg); fld = "sig"; }
        if (why) { cJSON_Delete(b); err(rs, 400, "bad_value", why, fld); return; }
        s_ota.on = true; s_ota.size = (uint32_t)sz->valuedouble; s_ota.got = 0; cpy(s_ota.ver, sizeof s_ota.ver, vv); s_ota_msg[0] = 0;
        cJSON_Delete(b); cJSON *ev = cJSON_CreateObject(); ota_status(ev, "receiving"); kapi_emit("ota", ev);
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "chunkMax", KAPI_CHUNK_MAX); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/ota/chunk")) {
        NEED("PUT"); if (!s_ota.on) { err(rs, 404, "not_found", "没有进行中的 OTA", NULL); return; }
        if (rq->body_len > KAPI_CHUNK_MAX) { err(rs, 413, "too_large", "每块 ≤ 64 KiB", NULL); return; }
        char v[16]; long off = -1; if (qget(rq->query, "offset", v, sizeof v)) (void)parse_int(v, &off);
        if (off != (long)s_ota.got) { char m[64]; snprintf(m, sizeof m, "需要按顺序，下一个 offset=%u", (unsigned)s_ota.got); err(rs, 400, "bad_value", m, "offset"); return; }
        if (s_ota.got + rq->body_len > s_ota.size) { err(rs, 400, "bad_value", "超出大小", "offset"); return; }
        const char *w = H->ota_write ? H->ota_write(rq->body, rq->body_len) : "设备不支持";
        if (w) { s_ota.on = false; cpy(s_ota_msg, sizeof s_ota_msg, w); if (H->ota_abort) H->ota_abort(); cJSON *ev = cJSON_CreateObject(); ota_status(ev, "failed"); kapi_emit("ota", ev); err(rs, 500, "internal", w, NULL); return; }
        s_ota.got += (uint32_t)rq->body_len;
        if (s_ota.got == s_ota.size || (s_ota.got / 262144) != ((s_ota.got - rq->body_len) / 262144)) { cJSON *ev = cJSON_CreateObject(); ota_status(ev, "receiving"); kapi_emit("ota", ev); }
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "received", s_ota.got); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/ota/commit")) {
        NEED("POST"); if (!s_ota.on) { err(rs, 404, "not_found", "没有进行中的 OTA", NULL); return; }
        const char *w = s_ota.got != s_ota.size ? "大小不符" : H->ota_commit ? H->ota_commit() : "设备不支持";
        if (w) { s_ota.on = false; cpy(s_ota_msg, sizeof s_ota_msg, w); if (H->ota_abort) H->ota_abort(); cJSON *ev = cJSON_CreateObject(); ota_status(ev, "failed"); kapi_emit("ota", ev); err(rs, 400, "bad_value", w, "sha256"); return; }
        cJSON *o = cJSON_CreateObject(); ota_status(o, "rebooting"); kapi_emit("ota", cJSON_Duplicate(o, true)); rs_json(rs, 202, o); return;
    }
    if (!strcmp(p, "/api/v1/ota/abort")) { NEED("POST"); if (s_ota.on && H->ota_abort) H->ota_abort(); s_ota.on = false; cpy(s_ota_msg, sizeof s_ota_msg, "已取消"); rs_json(rs, 200, ok_obj()); return; }
    err(rs, 404, "not_found", "没有这个接口", NULL);
}

void kapi_handle(const kapi_req_t *rq, kapi_resp_t *rs)
{
    memset(rs, 0, sizeof *rs);
    if (!H) { err(rs, 500, "internal", "未初始化", NULL); return; }
    if (rq->body_len > KAPI_BODY_MAX) { err(rs, 413, "too_large", "请求体超过 512 KiB", NULL); return; }
    route(rq, rs);
    if (!rs->body) { rs->body = strdup(""); rs->len = 0; }
}

void kapi_init(const kapi_host_t *h)
{
    H = h;
    cli_load(); s_last_ncli = -1; cli_notify();
    s_rev = h->kv ? h->kv->get_i32("x_rev", 1) : 1; if (s_rev < 1) s_rev = 1;
    for (int i = 0; i < NC; i++) { cJSON_Delete(s_cs[i].meta); meta_load(i); }
    h->set->tz = KAPI_TZ_MIN[h->ext->tz_idx];
    cJSON_Delete(s_snap); s_snap = settings_json();
    for (int i = 0; i < NC; i++) kapi_touch(CD[i].name);
}
