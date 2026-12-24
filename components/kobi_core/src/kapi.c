/* Kobi 设备管理协议 v1 —— 设备端实现（见 kapi.h 与 /workspace/kobi-protocol/API.md）。 */
#include "kapi.h"
#include "kobi_deco_catalog.h"
#include "kwardrobe.h"
#include "kprov.h"
#include "kr43.h"
#include "kenv.h"
#include "kobi_r3.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <limits.h>
#include <sys/stat.h>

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

/* r4.1（评审 §4「收紧字符串拷贝边界」）：截断时退回到完整的 UTF-8 字符边界，不留半个汉字（否则响应 JSON 不是合法 UTF-8） */
static void cpy(char *d, size_t cap, const char *s)
{
    if (!cap) return;
    if (!s) s = "";
    size_t n = strlen(s);
    if (n < cap) { memcpy(d, s, n + 1); return; }
    n = cap - 1; while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;   /* s[n] 是被截掉的第一个字节：退到它所在字符的开头 */
    memcpy(d, s, n); d[n] = 0;
}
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
    x->bub_on = true; x->bub_quiet = true; for (int i = 0; i < 5; i++) x->bub_src[i] = true; x->bub_freq = 1;
    x->env_off10 = -15; x->env_alerts = true; x->ai_tools = true; x->perf = false; x->asr_prov = KP_DEEPSEEK; x->tts_prov = KP_DEEPSEEK;
    x->dim_after_min = 0; x->night_mode = false; x->night_level = 3; x->night_wake_s = 30;
    x->call_user[0] = 0; x->speech_style = 0; x->emoji = false; x->mood = true; x->mood_level = 1; x->bub_src_mood = true;
    x->auto_sum = true; x->mem_topk = 6; x->save_chats = true;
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
    XB("x_bub", bub_on); XB("x_bquiet", bub_quiet); XI("x_bfreq", bub_freq); { int32_t bs = kv->get_i32("x_bsrc", -1); if (bs >= 0 && bs < 32) for (int i = 0; i < 5; i++) x->bub_src[i] = (bs >> i) & 1; }
    XI("x_eoff", env_off10); XB("x_ealert", env_alerts); XB("x_aitools", ai_tools); XB("x_perf", perf); XI("x_asr", asr_prov); XI("x_tts", tts_prov);
    XI("x_dim", dim_after_min); XB("x_nmode", night_mode); XI("x_nlvl", night_level); XI("x_nwake", night_wake_s);
    XS("x_call", call_user); XI("x_style", speech_style); XB("x_emoji", emoji); XB("x_mood", mood); XI("x_moodlv", mood_level); XB("x_bmood", bub_src_mood);
    XB("x_asum", auto_sum); XI("x_topk", mem_topk); XB("x_savech", save_chats);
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
    if (x->bub_freq < 0 || x->bub_freq > 2) x->bub_freq = 1;
    if (x->env_off10 < -50 || x->env_off10 > 20) x->env_off10 = -15;
    if (x->asr_prov < 0 || x->asr_prov >= KP_SPEECH_COUNT) x->asr_prov = KP_DEEPSEEK;
    if (x->tts_prov < 0 || x->tts_prov >= KP_SPEECH_COUNT) x->tts_prov = KP_DEEPSEEK;
    if (x->dim_after_min != 0 && x->dim_after_min != 1 && x->dim_after_min != 2 && x->dim_after_min != 5 && x->dim_after_min != 10) x->dim_after_min = 0;
    if (x->night_level < 1 || x->night_level > 10) x->night_level = 3;
    if (x->night_wake_s != 15 && x->night_wake_s != 30 && x->night_wake_s != 60) x->night_wake_s = 30;
    { char cu[40]; if (!kpersona_call_valid(x->call_user, cu, sizeof cu)) x->call_user[0] = 0; }
    if (x->speech_style < 0 || x->speech_style >= KPS_N) x->speech_style = 0;
    if (x->mood_level < 0 || x->mood_level > 2) x->mood_level = 1;
    if (x->mem_topk < 0 || x->mem_topk > 12) x->mem_topk = 6;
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
    { int bs = 0; for (int i = 0; i < 5; i++) if (x->bub_src[i]) bs |= 1 << i;
      WI("x_bub", x->bub_on); WI("x_bquiet", x->bub_quiet); WI("x_bfreq", x->bub_freq); WI("x_bsrc", bs);
      WI("x_eoff", x->env_off10); WI("x_ealert", x->env_alerts); WI("x_aitools", x->ai_tools); WI("x_perf", x->perf); WI("x_asr", x->asr_prov); WI("x_tts", x->tts_prov); }
    WI("x_dim", x->dim_after_min); WI("x_nmode", x->night_mode); WI("x_nlvl", x->night_level); WI("x_nwake", x->night_wake_s);
    WS("x_call", x->call_user); WI("x_style", x->speech_style); WI("x_emoji", x->emoji); WI("x_mood", x->mood); WI("x_moodlv", x->mood_level); WI("x_bmood", x->bub_src_mood);
    WI("x_asum", x->auto_sum); WI("x_topk", x->mem_topk); WI("x_savech", x->save_chats);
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
bool kapi_night_window(void) { return H && H->ext && kapi_in_window(H->ext->night_from, H->ext->night_to, now_min()); }
bool kapi_night_now(void) { return H && H->ext && (H->ext->night_sleep || H->ext->night_mode) && kapi_night_window(); }   /* r4.3：nightMode 也算（气泡夜间静默与之一致） */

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
typedef enum { FT_BOOL, FT_INT, FT_ENUM, FT_ENUMS, FT_STR, FT_TIME, FT_CITY, FT_FWD, FT_PROVIDER, FT_DEC1 } ft_t;   /* r4.2：FT_DEC1 = 存 0.1 单位整数，对外一位小数 */
enum { W_SET, W_EXT };
typedef struct {
    const char *g, *k; ft_t t; int w; size_t off, cap;
    int lo, hi; const int *iv; int niv; const char *const *ev; int nev;
    const char *const *unsup;
    bool v12;                       /* r4.2：只对协议 1.2 客户端可见（旧 App 看不到也改不了） */
    bool v13;                       /* r4.3：只对协议 1.3 客户端可见 */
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
static const char *const PRESETS[] = {"qwen", "deepseek", "custom", "openai", "moonshot", "", "zhipu", "doubao", "siliconflow", "openrouter", "anthropic", "gemini"};   /* r4.2：前 6 个是 v1/v1.1 枚举（"" = 未选），后 6 个只对 1.2 客户端 */
#define NPRE_OLD 6
#define NPRE 12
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
    {"kobi", "deco", FT_INT, OS(deco), 0, KOBI_DECO_N},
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
    {"ai", "provider", FT_PROVIDER, W_EXT, 0, 0, 0, 0, NULL, 0, PRESETS, NPRE},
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
    /* ---- r4.2（协议 1.2；旧客户端不可见） ---- */
    {"ai", "tools", FT_BOOL, OX(ai_tools), 0, 0, NULL, 0, NULL, 0, NULL, true},
    {"voice", "asrProvider", FT_ENUM, OX(asr_prov), 0, 0, NULL, 0, EV("dashscope", "openai", "volc", "deepseek"), NULL, true},
    {"voice", "ttsProvider", FT_ENUM, OX(tts_prov), 0, 0, NULL, 0, EV("dashscope", "openai", "volc", "deepseek"), NULL, true},
    {"device", "perfStats", FT_BOOL, OX(perf), 0, 0, NULL, 0, NULL, 0, NULL, true},
    {"bubble", "enabled", FT_BOOL, OX(bub_on), 0, 0, NULL, 0, NULL, 0, NULL, true},
    {"bubble", "freq", FT_ENUM, OX(bub_freq), 0, 0, NULL, 0, EV("low", "normal", "high"), NULL, true},
    {"bubble", "quietNight", FT_BOOL, OX(bub_quiet), 0, 0, NULL, 0, NULL, 0, NULL, true},
    {"bubble", "srcSched", FT_BOOL, OX(bub_src[0]), 0, 0, NULL, 0, NULL, 0, NULL, true},
    {"bubble", "srcEnv", FT_BOOL, OX(bub_src[1]), 0, 0, NULL, 0, NULL, 0, NULL, true},
    {"bubble", "srcWeather", FT_BOOL, OX(bub_src[2]), 0, 0, NULL, 0, NULL, 0, NULL, true},
    {"bubble", "srcThought", FT_BOOL, OX(bub_src[3]), 0, 0, NULL, 0, NULL, 0, NULL, true},
    {"bubble", "srcApp", FT_BOOL, OX(bub_src[4]), 0, 0, NULL, 0, NULL, 0, NULL, true},
    {"env", "offset", FT_DEC1, OX(env_off10), -50, 20, NULL, 0, NULL, 0, NULL, true},
    {"env", "alerts", FT_BOOL, OX(env_alerts), 0, 0, NULL, 0, NULL, 0, NULL, true},
    /* ---- r4.3（协议 1.3；1.2 及更早客户端不可见） ---- */
    {"power", "dimAfterMin", FT_INT, OX(dim_after_min), 0, 0, IV(0, 1, 2, 5, 10), NULL, 0, NULL, false, true},
    {"power", "nightMode", FT_BOOL, OX(night_mode), 0, 0, NULL, 0, NULL, 0, NULL, false, true},
    {"power", "nightLevel", FT_INT, OX(night_level), 1, 10, NULL, 0, NULL, 0, NULL, false, true},
    {"power", "nightWakeSec", FT_INT, OX(night_wake_s), 0, 0, IV(15, 30, 60), NULL, 0, NULL, false, true},
    {"kobi", "callUser", FT_STR, OX(call_user), 0, 12, NULL, 0, NULL, 0, NULL, false, true},
    {"kobi", "speechStyle", FT_ENUM, OX(speech_style), 0, 0, NULL, 0, EV("natural", "brief", "playful", "formal", "classical"), NULL, false, true},
    {"kobi", "emoji", FT_BOOL, OX(emoji), 0, 0, NULL, 0, NULL, 0, NULL, false, true},
    {"kobi", "mood", FT_BOOL, OX(mood), 0, 0, NULL, 0, NULL, 0, NULL, false, true},
    {"kobi", "moodLevel", FT_ENUM, OX(mood_level), 0, 0, NULL, 0, EV("low", "normal", "high"), NULL, false, true},
    {"bubble", "srcMood", FT_BOOL, OX(bub_src_mood), 0, 0, NULL, 0, NULL, 0, NULL, true, true},
    {"ai", "autoSummary", FT_BOOL, OX(auto_sum), 0, 0, NULL, 0, NULL, 0, NULL, false, true},
    {"ai", "memoryTopK", FT_INT, OX(mem_topk), 0, 12, NULL, 0, NULL, 0, NULL, false, true},
    {"memory", "saveChats", FT_BOOL, OX(save_chats), 0, 0, NULL, 0, NULL, 0, NULL, false, true},
};
#pragma GCC diagnostic pop
#define NF ((int)(sizeof F / sizeof F[0]))
static const char *const GROUPS[] = {"device", "display", "kobi", "clock", "ai", "voice", "memory", "notify", "sched", "weather", "bubble", "env", "power"};   /* r4.2：bubble/env 只对 1.2 客户端；r4.3：power 只对 1.3 */
#define NG_OLD 10
#define NG_V12 12
#define NG ((int)(sizeof GROUPS / sizeof GROUPS[0]))
static bool s_v12 = true;   /* 当前请求是 1.2 客户端（设备内部、快照计算时为 true） */
static bool s_internal;
static bool s_v13 = true;   /* r4.3：当前请求是 1.3 客户端 */
#define NGV (s_v13 ? NG : s_v12 ? NG_V12 : NG_OLD)
#define FVIS(f) ((s_v12 || !(f)->v12) && (s_v13 || !(f)->v13))
static bool group_ok(const char *g) { for (int i = 0; i < NGV; i++) if (!strcmp(GROUPS[i], g)) return true; return false; }
static void *fptr(const kf_t *f) { return (char *)(f->w == W_SET ? (void *)H->set : (void *)H->ext) + f->off; }
static const kf_t *ffind(const char *g, const char *k) { for (int i = 0; i < NF; i++) if (!strcmp(F[i].g, g) && !strcmp(F[i].k, k) && FVIS(&F[i])) return &F[i]; return NULL; }

/* ====================================================================== AI 配置（/data/ai.json） */
static char *dpath(char *o, size_t cap, const char *name) { snprintf(o, cap, "%s/%s", H && H->data_dir ? H->data_dir() : ".", name); return o; }
static void ai_load(ai_cfg_t *c)
{
    char p[256]; ai_cfg_defaults(c);
    char *s = kfs_read(dpath(p, sizeof p, "ai.json"), 256 * 1024, NULL, NULL);
    if (s) { ai_cfg_from_json(c, s); free(s); }
    if (c->had_plain_keys) { char *j = ai_cfg_to_json(c); if (j) { kfs_write_str(p, j); memset(j, 0, strlen(j)); free(j); } c->had_plain_keys = false; }   /* r4.2：旧档里的明文 Key 搬进 NVS 并重写 ai.json */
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
    if (d) { cpy(out, sizeof out, d->preset); bool known = false; for (int i = 0; i < NPRE; i++) if (PRESETS[i][0] && !strcmp(out, PRESETS[i])) known = true; if (!known) cpy(out, sizeof out, "custom"); }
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
    case FT_DEC1: return cJSON_CreateNumber(*(int *)p / 10.0);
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
typedef struct { int status; const char *code; char msg[192]; char field[48]; } kerr_t;
static bool ferr(kerr_t *e, int st, const char *code, const char *field, const char *msg)
{
    e->status = st; e->code = code; cpy(e->msg, sizeof e->msg, msg); cpy(e->field, sizeof e->field, field ? field : ""); return false;
}
typedef struct { const kf_t *f; cJSON *v; } staged_t;
static bool fcheck(const kf_t *f, const cJSON *v, kerr_t *e)
{
    char fld[48]; snprintf(fld, sizeof fld, "%s.%s", f->g, f->k);
    if (H->deepseek_speech_only && !strncmp(fld,"voice.",6) && cJSON_IsString(v)) {
        if ((!strcmp(fld,"voice.mode") && strcmp(v->valuestring,"pipeline")) ||
            ((!strcmp(fld,"voice.asrProvider") || !strcmp(fld,"voice.ttsProvider")) && strcmp(v->valuestring,"deepseek")))
            return ferr(e,400,"unsupported",fld,"仅支持 DeepSeek 语音管线");
    }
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
        if (cJSON_IsString(v)) for (int i = 0; i < (f->t == FT_PROVIDER && !s_v12 ? NPRE_OLD : f->nev); i++) if (!strcmp(f->ev[i], v->valuestring)) {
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
        if (!strcmp(f->k, "callUser")) { char cu[40]; if (!kpersona_call_valid(v->valuestring, cu, sizeof cu)) return ferr(e, 400, "bad_value", fld, "称呼 0..12 字，不能有换行、控制字符或花括号"); }
        return true;
    }
    case FT_TIME: return (cJSON_IsString(v) && kapi_hhmm(v->valuestring, NULL)) || ferr(e, 400, "bad_value", fld, "格式 HH:MM");
    case FT_DEC1: { double d = cJSON_IsNumber(v) ? v->valuedouble * 10 : 1e9; long r = (long)(d < 0 ? d - .5 : d + .5);
        if (!cJSON_IsNumber(v) || d < f->lo - 1e-6 || d > f->hi + 1e-6 || (d - r) > 1e-6 || (r - d) > 1e-6) { char m[48]; snprintf(m, sizeof m, "范围 %.1f..%.1f，步 0.1", f->lo / 10.0, f->hi / 10.0); return ferr(e, 400, "bad_value", fld, m); }
        return true; }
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
    case FT_DEC1: { double d = v->valuedouble * 10; *(int *)p = (int)(d < 0 ? d - .5 : d + .5); break; }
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
    for (int i = 0; i < NF; i++) if (!strcmp(F[i].g, g) && FVIS(&F[i])) cJSON_AddItemToObject(o, F[i].k, fget(&F[i]));
    return o;
}
static cJSON *settings_json(void)
{
    cJSON *s = cJSON_CreateObject();
    for (int i = 0; i < NGV; i++) cJSON_AddItemToObject(s, GROUPS[i], group_json(GROUPS[i]));
    return s;
}

/* ---- 版本与快照 ---- */
static int s_rev = 1;
static cJSON *s_snap;          /* 上次推送时的完整设置 */
static void persist_rev(void) { if (H->kv) H->kv->set_i32("x_rev", s_rev); }
/* 与快照比较，生成 changes；有变化时 rev+1、推事件、更新快照。返回 changes 数（不含 provider 也可） */
static void v12_filter(cJSON *settings);
static void r42_apply(void);
static void sp_mirror_active(void);
static int diff_emit(const char *source)
{
    bool v = s_v12, v3 = s_v13; s_v12 = s_v13 = true;   /* 快照总是完整的（1.3 视图）；给旧客户端的响应再过滤 */
    cJSON *now = settings_json(), *changes = cJSON_CreateObject(); int n = 0;
    s_v12 = v; s_v13 = v3;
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
        bool vgrp = cJSON_GetObjectItem(changes, "voice") != NULL, vch = vgrp || cJSON_GetObjectItem(changes, "ai");   /* 事件发出后 changes 随 d 释放：先取标志 */
        kapi_emit("settings.changed", d);
        if (vgrp) sp_mirror_active();    /* r4.3.2：voice.asrProvider / ttsProvider 改了 → 镜像到 speech.json */
        if (vch) kapi_voice_recheck();   /* r4.3.2 */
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
static char s_boot[12];
const char *kapi_boot_id(void) { return s_boot; }
char *kapi_events_json(uint32_t since)
{
    /* r4.1：since 比当前序号还大 = 设备重启过（序号从 0 重来）→ reset:true，App 全量对账 */
    bool reset = since > s_seq; if (reset) since = s_seq;
    size_t cap = 256; for (uint32_t q = since + 1; q <= s_seq; q++) { const char *e = kapi_event_at(q); if (e) cap += strlen(e) + 1; }
    char *o = malloc(cap); size_t n = 0;
    if (!o) return NULL;
    bool dropped = reset || (since < s_seq && !kapi_event_at(since + 1));
    n += snprintf(o + n, cap - n, "{\"seq\":%u,\"boot\":\"%s\",\"reset\":%s,\"dropped\":%s,\"events\":[", (unsigned)s_seq, s_boot, reset ? "true" : "false", dropped ? "true" : "false");
    bool first = true;
    for (uint32_t q = since + 1; q <= s_seq; q++) { const char *e = kapi_event_at(q); if (!e) continue; n += snprintf(o + n, cap - n, "%s%s", first ? "" : ",", e); first = false; }
    snprintf(o + n, cap - n, "]}");
    return o;
}

/* ====================================================================== 统一任务回执（r4.1，CHANGES-r4.1 §2） */
enum { TK_ACCEPTED, TK_AWAIT, TK_RUNNING, TK_OK, TK_FAIL, TK_CANCEL, TK_EXPIRED };
static const char *const TK_ST[] = {"accepted", "awaiting_confirm", "running", "succeeded", "failed", "cancelled", "expired"};
#define NTASK 8
#define TK_CONFIRM_SEC 60
typedef struct { char id[12], kind[16]; int st, prog; int64_t c, u, deadline; cJSON *result, *failed; char code[24], msg[96]; } task_t;
static task_t s_tk[NTASK]; static unsigned s_tkn;
static void rand_id(char p, char *out);
static bool tk_terminal(const task_t *t) { return t->st >= TK_OK; }
static task_t *tk_new(const char *kind)
{
    task_t *t = &s_tk[s_tkn++ % NTASK];
    cJSON_Delete(t->result); cJSON_Delete(t->failed); memset(t, 0, sizeof *t);
    rand_id('t', t->id); cpy(t->kind, sizeof t->kind, kind); t->c = t->u = NOW(); t->prog = -1; t->st = TK_ACCEPTED;
    return t;
}
static task_t *tk_find(const char *id) { for (int i = 0; i < NTASK; i++) if (s_tk[i].id[0] && id && !strcmp(s_tk[i].id, id)) return &s_tk[i]; return NULL; }
static task_t *tk_active(const char *kind)
{
    task_t *best = NULL;
    for (int i = 0; i < NTASK; i++) if (s_tk[i].id[0] && !strcmp(s_tk[i].kind, kind) && !tk_terminal(&s_tk[i]) && (!best || s_tk[i].c >= best->c)) best = &s_tk[i];
    return best;
}
static cJSON *tk_json(const task_t *t)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", t->id); cJSON_AddStringToObject(o, "kind", t->kind); cJSON_AddStringToObject(o, "state", TK_ST[t->st]);
    if (t->prog >= 0) cJSON_AddNumberToObject(o, "progress", t->prog); else cJSON_AddNullToObject(o, "progress");
    cJSON_AddNumberToObject(o, "createdAt", (double)t->c); cJSON_AddNumberToObject(o, "updatedAt", (double)t->u);
    cJSON_AddItemToObject(o, "result", t->result ? cJSON_Duplicate(t->result, true) : cJSON_CreateNull());
    if (t->code[0]) { cJSON *e = cJSON_AddObjectToObject(o, "error"); cJSON_AddStringToObject(e, "code", t->code); cJSON_AddStringToObject(e, "message", t->msg); }
    else cJSON_AddNullToObject(o, "error");
    cJSON_AddItemToObject(o, "failed", t->failed ? cJSON_Duplicate(t->failed, true) : cJSON_CreateArray());
    return o;
}
static void tk_emit(const task_t *t) { kapi_emit("task", tk_json(t)); }
static void tk_set(task_t *t, int st, const char *code, const char *msg)
{
    if (!t) return;
    t->st = st; t->u = NOW();
    if (code) { cpy(t->code, sizeof t->code, code); cpy(t->msg, sizeof t->msg, msg ? msg : ""); }
    if (st == TK_OK && t->prog >= 0) t->prog = 100;
    tk_emit(t);
}
static void tk_fail_item(task_t *t, const char *item, const char *code, const char *msg)
{
    if (!t) return;
    if (!t->failed) t->failed = cJSON_CreateArray();
    cJSON *f = cJSON_CreateObject(); cJSON_AddStringToObject(f, "item", item); cJSON_AddStringToObject(f, "code", code); cJSON_AddStringToObject(f, "message", msg ? msg : "");
    cJSON_AddItemToArray(t->failed, f);
}
static void tk_attach(cJSON *o, const task_t *t) { if (o && t) cJSON_AddItemToObject(o, "task", tk_json(t)); }
void kapi_task_done(const char *kind, bool ok, const char *code, const char *msg, cJSON *result)
{
    task_t *t = kind ? tk_active(kind) : NULL;
    if (!t) { cJSON_Delete(result); return; }
    cJSON_Delete(t->result); t->result = result;
    tk_set(t, ok ? TK_OK : TK_FAIL, ok ? NULL : (code ? code : "internal"), msg);
}

/* ====================================================================== 配对与令牌 */
#define NCLI 4
typedef struct { char id[68]; char name[36]; uint8_t th[32]; uint8_t seal[32]; int64_t paired, seen; bool used; } client_t;
static client_t s_cli[NCLI];
static int64_t s_cli_rt[NCLI];   /* r4.3：本次开机内各槽最近一次带令牌请求（不落盘；判断「App 刚连上」） */
static struct { bool on; char cid[68], name[36], code[8]; uint8_t nonce[16]; int64_t exp; int fails; } s_pair;
static int64_t s_last_start = -100;
static int s_cur = -1;   /* 当前请求的客户端 */
int kapi_client_count(void) { int n = 0; for (int i = 0; i < NCLI; i++) n += s_cli[i].used; return n; }
/* r4.1：配对窗口（机身主动开启、限时）与全局失败锁定（CHANGES-r4.1 §4） */
static int64_t s_pwin_exp;                 /* 0 = 关；有已配对手机时 pair/start 只在窗口内可用 */
static int64_t s_gfail[10]; static int s_gfail_n; static int64_t s_lock_until;
#define PAIR_WIN_SEC 180
#define GFAIL_N 10
#define GFAIL_WIN 600
#define GLOCK_SEC 900
bool kapi_pair_window_is_open(void) { return kapi_client_count() == 0 || (s_pwin_exp && NOW() < s_pwin_exp); }
int kapi_pair_window_left(void) { if (kapi_client_count() == 0) return -1; int64_t l = s_pwin_exp ? s_pwin_exp - NOW() : 0; return l > 0 ? (int)l : 0; }
static void pwin_notify(void) { if (H && H->pair_window_changed) H->pair_window_changed(kapi_pair_window_is_open()); }
void kapi_pair_window_open(int sec) { if (!H) return; s_pwin_exp = NOW() + (sec > 0 ? sec : PAIR_WIN_SEC); pwin_notify(); }
void kapi_pair_window_close(void)
{
    if (!H) return;
    s_pwin_exp = 0;
    if (s_pair.on && kapi_client_count() > 0) { s_pair.on = false; if (H->show_pair_code) H->show_pair_code(NULL); }
    pwin_notify();
}
const char *kapi_pair_client_name(void) { return s_pair.on ? s_pair.name : NULL; }
static void gfail_add(void)
{
    int64_t now = NOW(); s_gfail[s_gfail_n++ % GFAIL_N] = now;
    int n = 0; for (int i = 0; i < GFAIL_N; i++) if (s_gfail[i] && now - s_gfail[i] < GFAIL_WIN) n++;
    if (n >= GFAIL_N) { s_lock_until = now + GLOCK_SEC; memset(s_gfail, 0, sizeof s_gfail); }
}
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
    memset(s_cli, 0, sizeof s_cli); memset(s_cli_rt, 0, sizeof s_cli_rt);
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
/* r4.1：分配失败（cJSON 打印 / 建对象返回 NULL）不再解引用空指针，回 500 internal（静态正文，宿主不 free 也安全：见 kapi_handle） */
static const char OOM_BODY[] = "{\"error\":{\"code\":\"internal\",\"message\":\"内存不足\"}}";
static void rs_json(kapi_resp_t *rs, int st, cJSON *o)
{
    rs->status = st; rs->body = o ? cJSON_PrintUnformatted(o) : strdup("{}"); rs->ctype = "application/json; charset=utf-8"; cJSON_Delete(o);
    if (!rs->body) { rs->status = 500; rs->body = malloc(sizeof OOM_BODY); if (rs->body) memcpy(rs->body, OOM_BODY, sizeof OOM_BODY); }
    rs->len = rs->body ? strlen(rs->body) : 0;
}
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
typedef struct { int rev; cJSON *meta; int load; } coll_st_t;   /* meta: {"rev":n,"v":{id:[ver,hash,rev]},"d":[[rev,id]…]}；load = 最近一次读档状态 KAPI_CL_* */
static coll_st_t s_cs[NC];
static int cidx(const char *n) { for (int i = 0; i < NC; i++) if (!strcmp(CD[i].name, n)) return i; return -1; }
static void cal_norm(cJSON *it);
/* r4.1：读档区分「首次创建 / 正常 / 主档坏但备份好 / 损坏 / I/O 失败」（评审 1.2）。
 * 只有「首次创建」才从空数组开始；损坏与 I/O 失败返回 NULL，调用方禁止回写，原文件（主档与 .bak）保持原样。 */
static cJSON *read_arr(const char *path, kfs_err_t *e)
{
    size_t l = 0; char *s = kfs_read(path, 2 * 1024 * 1024, &l, e);
    if (!s) return NULL;
    cJSON *a = l ? cJSON_ParseWithLength(s, l) : NULL; free(s);
    if (!cJSON_IsArray(a)) { cJSON_Delete(a); *e = KFS_INVALID; return NULL; }
    return a;
}
static cJSON *file_arr2(int ci, int *state)
{
    char p[256], b[272]; dpath(p, sizeof p, CD[ci].file); snprintf(b, sizeof b, "%s.bak", p);
    kfs_err_t em = KFS_OK, eb = KFS_OK; int st;
    cJSON *a = read_arr(p, &em);
    if (a) st = KAPI_CL_OK;
    else if ((a = read_arr(b, &eb))) st = KAPI_CL_BAK;
    else if (em == KFS_NOTFOUND && eb == KFS_NOTFOUND) { st = KAPI_CL_NEW; a = cJSON_CreateArray(); }
    else st = (em == KFS_IOERR || eb == KFS_IOERR) && em != KFS_INVALID && eb != KFS_INVALID ? KAPI_CL_IO : KAPI_CL_CORRUPT;
    s_cs[ci].load = st; if (state) *state = st;
    if (a && ci == 2) { cJSON *it; cJSON_ArrayForEach(it, a) cal_norm(it); }   /* r4.0：日程统一成设备格式（date / time 字符串） */
    return a;
}
static cJSON *file_arr(int ci) { return file_arr2(ci, NULL); }
int kapi_coll_state(const char *coll) { int ci = cidx(coll); if (ci < 0 || !H) return -1; cJSON *a = file_arr2(ci, NULL); cJSON_Delete(a); return s_cs[ci].load; }
static bool file_save(int ci, cJSON *a)
{
    char p[256]; char *s = cJSON_PrintUnformatted(a);
    dpath(p, sizeof p, CD[ci].file);
    /* 刚从 .bak 读出（主档损坏）：先移走坏主档，否则原子写会把坏主档轮换成 .bak、覆盖掉健康的备份 */
    if (s && s_cs[ci].load == KAPI_CL_BAK && kfs_exists(p)) { char bad[280]; snprintf(bad, sizeof bad, "%s.corrupt", p); remove(bad); if (kfs_rename(p, bad) != 0) remove(p); }
    bool ok = s && kfs_write_str(p, s) == KFS_OK; free(s);
    if (ok) s_cs[ci].load = KAPI_CL_OK;
    return ok;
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
    cJSON_DeleteItemFromObject(c, "ver"); cJSON_DeleteItemFromObject(c, "fired"); cJSON_DeleteItemFromObject(c, "fk"); cJSON_DeleteItemFromObject(c, "ts"); cJSON_DeleteItemFromObject(c, "lastRing");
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
    cJSON *a = file_arr(ci); if (!a) return;   /* r4.1：读不出来（损坏 / I/O）时不扫描 —— 否则会把全部条目记成「已删除」推给 App */
    cJSON *chg = cJSON_CreateArray(), *del = cJSON_CreateArray();
    if (coll_scan(ci, a, chg, del)) touch_emit(ci, chg, del); else { cJSON_Delete(chg); cJSON_Delete(del); }
    cJSON_Delete(a);
}
/* r4.1：集合读不出来时的统一错误（评审 1.2）：500 data_corrupt / io_error，field = 集合名；调用方不得回写 */
static void err(kapi_resp_t *rs, int st, const char *code, const char *msg, const char *field);
/* 写盘失败：只读 → 507 storage_readonly；其他 → 500 io_error（r4.1 起不再一律 507） */
static void store_err(kapi_resp_t *rs, const char *field)
{
    if (kfs_readonly) err(rs, 507, "storage_readonly", "数据分区异常，已停写", field);
    else err(rs, 500, "io_error", "写入失败，未保存", field);
}
static void coll_load_err(int ci, kapi_resp_t *rs)
{
    if (s_cs[ci].load == KAPI_CL_IO) err(rs, 500, "io_error", "数据读取失败，原文件已保留", CD[ci].name);
    else err(rs, 500, "data_corrupt", "数据文件损坏（主档与备份都无法读取），已停止写入以保护原文件", CD[ci].name);
}

/* ---- 各集合：文件格式 ⇄ 协议格式 ---- */
static const char *const REP_A[] = {"once", "daily", "wd", "we", "custom"};
static const char *const REP_C[] = {"none", "daily", "weekly", "monthly"};
static int sidx(const char *const *a, int n, const char *s) { if (s) for (int i = 0; i < n; i++) if (!strcmp(a[i], s)) return i; return -1; }
static const char *gstr(const cJSON *o, const char *k) { const cJSON *x = cJSON_GetObjectItemCaseSensitive(o, k); return cJSON_IsString(x) ? x->valuestring : NULL; }
static bool has(const cJSON *o, const char *k) { return cJSON_GetObjectItemCaseSensitive(o, k) != NULL; }
static int64_t alarm_next(const cJSON *a);
static cJSON *s_dream_star;   /* {dreamId: starId}（列白日梦时由星星的 fromDreamId 建立） */
static cJSON *dream_star_map(void)
{
    cJSON *m = cJSON_CreateObject(), *sa = file_arr(3), *it;
    cJSON_ArrayForEach(it, sa) { const char *d = gstr(it, "fromDreamId"), *i = gstr(it, "id"); if (d && i && !cJSON_GetObjectItemCaseSensitive(m, d)) cJSON_AddStringToObject(m, d, i); }
    cJSON_Delete(sa); return m;
}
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
        size_t tn = strlen(txt);
        cJSON_ArrayForEach(b, bl) {
            const char *t = gstr(b, "t"), *v = gstr(b, "v"); bool chk = t && !strcmp(t, "check"), cont = !chk && cJSON_IsTrue(cJSON_GetObjectItem(b, "cont"));
            cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "t", chk ? "check" : "text"); cJSON_AddStringToObject(x, "v", v ? v : "");
            if (chk) cJSON_AddBoolToObject(x, "c", cJSON_IsTrue(cJSON_GetObjectItem(b, "c")));
            if (cont) cJSON_AddTrueToObject(x, "cont");   /* r4.1：与前文直接相连（读回 text 时不加换行） */
            cJSON_AddItemToArray(nb, x);
            /* 拼 text：标题后每块前加换行；cont 块不加；空块跳过（与 r4.0 相同）。用长度游标，不用 strcat 反复扫描 */
            if (v && *v) { size_t vl = strlen(v); if (!cont && tn) txt[tn++] = '\n'; memcpy(txt + tn, v, vl); tn += vl; txt[tn] = 0; }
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
        /* r4.1：最近一次提醒的结果（设备写入，只读）：fired 是那次发生的本地分钟，fk 1 准时 / 2 补报 / 3 错过 */
        { int fk = (int)gnum(it, "fk"); double fm = gnum(it, "fired");
          if (fk >= 1 && fk <= 3 && fm > 0) { int y, m, d, hh, mi; sch_from_min((int64_t)fm, &y, &m, &d, &hh, &mi);
              struct tm tt = {0}; tt.tm_year = y - 1900; tt.tm_mon = m - 1; tt.tm_mday = d; tt.tm_hour = hh; tt.tm_min = mi; tt.tm_isdst = -1;
              static const char *const R[] = {"", "fired", "late", "missed"};
              cJSON *lr = cJSON_AddObjectToObject(o, "lastRemind"); cJSON_AddNumberToObject(lr, "at", (double)mktime(&tt)); cJSON_AddStringToObject(lr, "result", R[fk]); }
          else cJSON_AddNullToObject(o, "lastRemind"); }
    } else {
        o = cJSON_Duplicate(it, true);
        cJSON_DeleteItemFromObject(o, "ver");
        if (ci == 4 && s_dream_star) {   /* r4.1：白日梦的 starId 按星星的 fromDreamId 推导（稳定关联，双向一致） */
            const cJSON *sid = cJSON_GetObjectItemCaseSensitive(s_dream_star, id);
            cJSON_DeleteItemFromObject(o, "starId"); cJSON_AddItemToObject(o, "starId", cJSON_IsString(sid) ? cJSON_CreateString(sid->valuestring) : cJSON_CreateNull());
        }
        if (ci == 0 && !has(o, "lastRing")) cJSON_AddNullToObject(o, "lastRing");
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
/* ---- r4.1 便签纯文本入口（评审 1.3）：一个字、一个换行都不丢；放不下整条拒绝（400 too_long），不截断 ----
 * 第一行 ≤ 40 字作标题；第一行更长时前 40 字作标题，余下接在正文第一块并标 cont:true（与前文直接相连）。
 * 正文按 ≤ 500 字分块：窗口后半段有换行就在换行处分（换行本身作块间分隔），否则硬切并标 cont:true。 */
#define NOTE_TITLE_MAX 40
#define NOTE_BLOCK_MAX 500
#define NOTE_BLOCKS_MAX 24
static size_t u8_prefix(const char *s, size_t nch)   /* 前 nch 个字占多少字节 */
{
    const unsigned char *p = (const unsigned char *)s; size_t ch = 0;
    while (*p) { if ((*p & 0xC0) != 0x80) { if (ch == nch) break; ch++; } p++; }
    return (size_t)((const char *)p - s);
}
static void blk_add(cJSON *bl, const char *t, const char *v, size_t n, bool cont, int c)
{
    char *x = malloc(n + 1); if (!x) return; memcpy(x, v, n); x[n] = 0;
    cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "t", t); cJSON_AddStringToObject(o, "v", x);
    if (c >= 0) cJSON_AddBoolToObject(o, "c", c != 0);
    if (cont) cJSON_AddTrueToObject(o, "cont");
    cJSON_AddItemToArray(bl, o); free(x);
}
static void split_text(cJSON *bl, const char *p, size_t len, bool cont)
{
    char *buf = malloc(len + 1); if (!buf) return; memcpy(buf, p, len); buf[len] = 0; p = buf;
    while (*p) {
        if (u8len(p) <= NOTE_BLOCK_MAX) { blk_add(bl, "text", p, strlen(p), cont, -1); break; }
        size_t lim = u8_prefix(p, NOTE_BLOCK_MAX), half = u8_prefix(p, NOTE_BLOCK_MAX / 2);
        const char *nl = NULL; for (const char *q = p + lim - 1; q > p + half; q--) if (*q == '\n') { nl = q; break; }
        if (nl) { blk_add(bl, "text", p, (size_t)(nl - p), cont, -1); p = nl + 1; cont = false; }
        else { blk_add(bl, "text", p, lim, cont, -1); p += lim; cont = true; }
    }
    free(buf);
}
/* text → title + blocks。cur_checks 非空时（旧 App 改便签只发 text）：与原勾选框文字相同的整行保留为勾选框及其勾选值 */
static bool note_from_text(const char *t, char *title, size_t tcap, cJSON **out, const cJSON *cur_blocks, kerr_t *e)
{
    const char *nl = strchr(t, '\n'); size_t l1 = nl ? (size_t)(nl - t) : strlen(t);
    const char *rest; bool cont0;
    char *line = malloc(l1 + 1); if (!line) return ferr(e, 500, "internal", "text", "内存不足");
    memcpy(line, t, l1); line[l1] = 0;
    if (u8len(line) <= NOTE_TITLE_MAX) { cpy(title, tcap, line); rest = nl ? nl + 1 : t + l1; cont0 = false; }
    else { size_t tb = u8_prefix(line, NOTE_TITLE_MAX); memcpy(title, line, tb < tcap ? tb : tcap - 1); title[tb < tcap ? tb : tcap - 1] = 0; rest = t + tb; cont0 = true; }
    free(line);
    cJSON *bl = cJSON_CreateArray();
    bool has_chk = false; const cJSON *cb; cJSON_ArrayForEach(cb, cur_blocks) { const char *bt = gstr(cb, "t"); if (bt && !strcmp(bt, "check")) has_chk = true; }
    if (!has_chk) split_text(bl, rest, strlen(rest), cont0);
    else {
        /* 逐行：命中原勾选框（按顺序、每个只用一次）→ 勾选块；其余行攒成文本块 */
        int nb = cJSON_GetArraySize(cur_blocks); bool *used = calloc(nb ? nb : 1, 1);
        const char *seg = rest, *p = rest; bool cont = cont0, first = true;
        while (used) {
            const char *eol = strchr(p, '\n'); size_t ll = eol ? (size_t)(eol - p) : strlen(p);
            int hit = -1;
            if (!(first && cont0)) for (int i = 0; i < nb && hit < 0; i++) {
                const cJSON *x = cJSON_GetArrayItem(cur_blocks, i); const char *bt = gstr(x, "t"), *bv = gstr(x, "v");
                if (!used[i] && bt && !strcmp(bt, "check") && bv && strlen(bv) == ll && !strncmp(bv, p, ll) && ll) hit = i;
            }
            if (hit >= 0) {
                if (p > seg) { split_text(bl, seg, (size_t)(p - seg) - 1, cont); cont = false; }
                const cJSON *x = cJSON_GetArrayItem(cur_blocks, hit); used[hit] = true;
                blk_add(bl, "check", p, ll, false, cJSON_IsTrue(cJSON_GetObjectItem(x, "c")) ? 1 : 0);
                seg = eol ? eol + 1 : p + ll; cont = false;
            }
            first = false;
            if (!eol) break;
            p = eol + 1;
        }
        if (*seg) split_text(bl, seg, strlen(seg), cont);
        free(used);
    }
    if (cJSON_GetArraySize(bl) > NOTE_BLOCKS_MAX) { cJSON_Delete(bl); return ferr(e, 400, "too_long", "text", "内容太长，设备放不下（最多 24 块），未保存"); }
    *out = bl; return true;
}
static cJSON *mk_note(const cJSON *b, const cJSON *cur, bool partial, kerr_t *e)
{
    (void)partial;
    cJSON *o = cur ? cJSON_Duplicate(cur, true) : cJSON_CreateObject();
    if (!cur) { cJSON_AddStringToObject(o, "title", ""); cJSON_AddFalseToObject(o, "pinned"); cJSON_AddArrayToObject(o, "blocks"); }
    if (has(b, "text") && !has(b, "title") && !has(b, "blocks")) {
        { const cJSON *tv = cJSON_GetObjectItem(b, "text");
          if (!chk(cJSON_IsString(tv) && u8valid(tv->valuestring), e, "text", "字符串")) goto bad;
          if (u8len(tv->valuestring) > 2000 || strlen(tv->valuestring) >= 8000) { ferr(e, 400, "too_long", "text", "内容超过 2000 字，设备放不下，未保存"); goto bad; } }   /* r4.1：整条拒绝，不截断 */
        const char *t = gstr(b, "text");
        bool same = false;
        if (cur) { cJSON *pv = to_proto(1, cur); const char *ct = gstr(pv, "text"); same = ct && !strcmp(ct, t); cJSON_Delete(pv); }
        if (!same) {   /* 旧 App（1.0.1）置顶时会带上原样的 text：与设备上一致就忽略，结构化块（勾选框）原样保留 */
            char title[NOTE_TITLE_MAX * 4 + 4]; cJSON *bl = NULL;
            if (!note_from_text(t, title, sizeof title, &bl, cur ? cJSON_GetObjectItem(cur, "blocks") : NULL, e)) goto bad;
            setstr(o, "title", title);
            cJSON_DeleteItemFromObject(o, "blocks"); cJSON_AddItemToObject(o, "blocks", bl);
        }
    }
    if (has(b, "title")) { if (!chk(str_ok(cJSON_GetObjectItem(b, "title"), 0, 40, 124), e, "title", "0..40 字")) goto bad; setstr(o, "title", gstr(b, "title")); }
    if (has(b, "blocks")) {
        const cJSON *bl = cJSON_GetObjectItem(b, "blocks"), *x;
        if (!chk(cJSON_IsArray(bl) && cJSON_GetArraySize(bl) <= 24, e, "blocks", "≤ 24 块")) goto bad;
        cJSON *nb = cJSON_CreateArray();
        cJSON_ArrayForEach(x, bl) {
            const char *t = gstr(x, "t"); const cJSON *v = cJSON_GetObjectItem(x, "v"), *ct = cJSON_GetObjectItem(x, "cont");
            if (!chk(cJSON_IsObject(x) && t && (!strcmp(t, "text") || !strcmp(t, "check")) && (!v || str_ok(v, 0, 500, 2000)) && (!ct || cJSON_IsBool(ct)), e, "blocks", "块格式 {t,v,c,cont}")) { cJSON_Delete(nb); goto bad; }
            cJSON *y = cJSON_CreateObject(); cJSON_AddStringToObject(y, "t", t); cJSON_AddStringToObject(y, "v", v ? v->valuestring : "");
            if (!strcmp(t, "check")) cJSON_AddBoolToObject(y, "c", cJSON_IsTrue(cJSON_GetObjectItem(x, "c")));
            else if (cJSON_IsTrue(ct)) cJSON_AddTrueToObject(y, "cont");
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
static int64_t now_local_min(void) { time_t t = (time_t)NOW(); struct tm x; localtime_r(&t, &x); return sch_min(x.tm_year + 1900, x.tm_mon + 1, x.tm_mday, x.tm_hour, x.tm_min); }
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
    if (!partial || has(b, "date")) { int y=0, m=0, d=0; if (!chk(date_ok(gstr(b, "date"), &y, &m, &d), e, "date", "YYYY-MM-DD，当前年 -1..+8")) goto bad;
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
        if (ch) { setnum(o, "fired", (double)now_local_min()); cJSON_DeleteItemFromObject(o, "fk"); }
    } else setnum(o, "fired", (double)now_local_min());   /* r4.1：= 当时的本地分钟：新建 / 改时间之前的发生不算「错过」（sch_check） */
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
static const char *const CL_SRC[] = {"new", "file", "backup"};
static void coll_list(int ci, const char *q, kapi_resp_t *rs)
{
    cJSON *a = file_arr(ci); if (!a) { coll_load_err(ci, rs); return; }
    int load = s_cs[ci].load;
    coll_scan(ci, a, NULL, NULL);
    char sv[16], st[16]; long since = -1;
    if (qget(q, "since", sv, sizeof sv) && !parse_int(sv, &since)) { cJSON_Delete(a); err(rs, 400, "bad_value", "since 需要整数", "since"); return; }
    bool fst = qget(q, "status", st, sizeof st) && ci == 3 && (!strcmp(st, "kept") || !strcmp(st, "pending"));
    cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "rev", s_cs[ci].rev);
    cJSON_AddStringToObject(o, "source", CL_SRC[load <= KAPI_CL_BAK ? load : 0]);   /* r4.1：new 首次创建 / file 正常 / backup 主档坏、从备份读出 */
    if (ci == 4) { char ev[16]; cJSON_AddItemToObject(o, "autoPaused", kapi_dreams_full_favorites(ev, sizeof ev) ? cJSON_CreateString("full_favorites") : cJSON_CreateNull()); }
    if (ci == 4) { cJSON_Delete(s_dream_star); s_dream_star = dream_star_map(); }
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
    free(v); cJSON_Delete(a); cJSON_Delete(s_dream_star); s_dream_star = NULL; rs_json(rs, 200, o);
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
            if (!a) { cJSON_Delete(b); coll_load_err(ci, rs); return; }
            if (cJSON_GetArraySize(a) >= CD[ci].max) { cJSON_Delete(a); cJSON_Delete(b); err(rs, 409, "full", "已满", NULL); return; }
            kerr_t e; cJSON *o = MK[ci](b, NULL, false, &e); cJSON_Delete(b);
            if (!o) { cJSON_Delete(a); rs_err(rs, &e, NULL); return; }
            char sid[24];
            if (CD[ci].int_id) { int n = next_int_id(a); cJSON_AddNumberToObject(o, "id", n); snprintf(sid, sizeof sid, "%d", n); }
            else { rand_id(CD[ci].name[0], sid); cJSON_AddStringToObject(o, "id", sid); }
            cJSON_AddItemToArray(a, o);
            if (!coll_commit(ci, a, true)) { cJSON_Delete(a); store_err(rs, CD[ci].name); return; }
            rs_json(rs, 201, to_proto(ci, arr_find(a, sid, NULL))); cJSON_Delete(a); return;
        }
        err(rs, 405, "method_not_allowed", "方法不对", NULL); return;
    }
    cJSON *a = file_arr(ci); if (!a) { coll_load_err(ci, rs); return; }
    coll_scan(ci, a, NULL, NULL); int idx = -1;
    cJSON *cur = arr_find(a, id, &idx);
    if (!cur || cal_hidden(ci, cur)) { cJSON_Delete(a); err(rs, 404, "not_found", "没有这一项", NULL); return; }
    if (!strcmp(method, "GET")) { if (ci == 4) s_dream_star = dream_star_map(); rs_json(rs, 200, to_proto(ci, cur)); cJSON_Delete(s_dream_star); s_dream_star = NULL; cJSON_Delete(a); return; }
    if (!strcmp(method, "DELETE")) {
        if (!ver_check(ci, id, NULL, rq->query, cur, rs)) { cJSON_Delete(a); return; }
        if (ci == 4) { /* 删白日梦不影响已存成的星星 */ }
        cJSON_DeleteItemFromArray(a, idx);
        if (!coll_commit(ci, a, true)) { cJSON_Delete(a); store_err(rs, CD[ci].name); return; }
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
    if (!coll_commit(ci, a, true)) { cJSON_Delete(a); store_err(rs, CD[ci].name); return; }
    if (ci == 4) s_dream_star = dream_star_map();
    rs_json(rs, 200, to_proto(ci, arr_find(a, id, NULL))); cJSON_Delete(a); cJSON_Delete(s_dream_star); s_dream_star = NULL;
}

/* ---- 闹钟到点 ----
 * r4.1（评审 2·闹钟）：预告与实际触发用同一套计算 —— 按设备时区的本地日历逐日构造候选时刻（mktime，tm_isdst=-1），
 * 不再用「午夜 + d×86400」外推（夏令时切换日会差 1 小时）。春季跳过的时刻按 libc 规则顺延（02:30 → 03:30），
 * 秋季重复的时刻同一本地日期只响一次（lastRing 记账）。 */
static void lt_at(int64_t ts, struct tm *out) { time_t t = (time_t)ts; localtime_r(&t, out); }
static bool same_day(int64_t a, int64_t b) { struct tm x, y; lt_at(a, &x); lt_at(b, &y); return x.tm_year == y.tm_year && x.tm_yday == y.tm_yday; }
int64_t kapi_alarm_next_after(const cJSON *a, int64_t from)
{
    if (!cJSON_IsTrue(cJSON_GetObjectItem(a, "enabled"))) return 0;
    int mm; if (!kapi_hhmm(gstr(a, "time"), &mm)) return 0;
    const char *rep = gstr(a, "repeat"); bool once = !rep || !strcmp(rep, "once"); bool dm[7] = {0}; const cJSON *x;
    cJSON_ArrayForEach(x, cJSON_GetObjectItem(a, "days")) if (cJSON_IsNumber(x) && x->valueint >= 0 && x->valueint < 7) dm[x->valueint] = true;
    const cJSON *lr = cJSON_GetObjectItem(cJSON_GetObjectItem(a, "lastRing"), "at"); int64_t last = cJSON_IsNumber(lr) ? (int64_t)lr->valuedouble : 0;
    struct tm t0; lt_at(from, &t0);
    for (int d = 0; d < 9; d++) {
        struct tm c = t0; c.tm_mday += d; c.tm_hour = mm / 60; c.tm_min = mm % 60; c.tm_sec = 0; c.tm_isdst = -1;
        time_t at = mktime(&c);
        if (at == (time_t)-1 || (int64_t)at <= from) continue;
        if (last && (int64_t)at > last && (int64_t)at - last <= 3660 && same_day(at, last)) continue;   /* 秋季重复的那一小时：同一本地日期刚响过，不再响 */
        if (once || dm[c.tm_wday]) return (int64_t)at;
    }
    return 0;
}
static int64_t alarm_next(const cJSON *a) { return kapi_alarm_next_after(a, NOW()); }
static int64_t s_last_tick_ts;
static void tick_r41(int64_t now);
void kapi_tick(void)
{
    if (!H) return;
    int64_t now = NOW();
    tick_r41(now);
    if (now / 60 == s_last_tick_ts / 60 && s_last_tick_ts) return;
    /* 窗口 (last, now]：开机第一次、或时钟跳变（NTP 从 1970 校到现在、往回拨）时只看当前这一分钟，避免补响一堆 */
    int64_t from = s_last_tick_ts;
    if (!from || now < from || now - from > 6 * 3600) from = now - now % 60 - 1;
    s_last_tick_ts = now;
    cJSON *a = file_arr(0), *it; bool dirty = false;
    if (!a) return;   /* 闹钟档读不出来：不响也不回写（原档保留） */
    bool muted = kapi_dnd_now() && !H->set->dnd_alarm;
    cJSON_ArrayForEach(it, a) {
        int64_t at = kapi_alarm_next_after(it, from);
        if (!at || at > now) continue;
        const char *rep = gstr(it, "repeat"); bool once = !rep || !strcmp(rep, "once");
        char id[24]; idstr(it, id, sizeof id); const char *lb = gstr(it, "label"); const char *tm = gstr(it, "time");
        cJSON *d = cJSON_CreateObject(); cJSON_AddStringToObject(d, "id", id); cJSON_AddStringToObject(d, "label", lb ? lb : ""); cJSON_AddStringToObject(d, "time", tm);
        cJSON_AddStringToObject(d, "result", muted ? "muted" : "ringing");
        /* 勿扰且不放行闹钟：到点但已静音 —— 不再发 alarm.ring（手机不会误报「正在响」）；一次性闹钟算作已消耗 */
        if (muted) { cJSON_AddBoolToObject(d, "consumed", once); kapi_emit("alarm.muted", d); }
        else { if (H->alarm_ring) H->alarm_ring(id, lb ? lb : "", tm); kapi_emit("alarm.ring", d); }
        cJSON *lrng = cJSON_CreateObject(); cJSON_AddNumberToObject(lrng, "at", (double)at); cJSON_AddStringToObject(lrng, "result", muted ? "muted" : "ringing");
        cJSON_DeleteItemFromObject(it, "lastRing"); cJSON_AddItemToObject(it, "lastRing", lrng); dirty = true;
        if (once) setbool(it, "enabled", false);
    }
    if (dirty) coll_commit(0, a, true);
    cJSON_Delete(a);
}
int kapi_alarm_count(void) { cJSON *a = file_arr(0); int n = a ? cJSON_GetArraySize(a) : 0; cJSON_Delete(a); return n; }
cJSON *kapi_alarms_list(void)
{
    cJSON *a = file_arr(0), *o = cJSON_CreateArray(), *it; if (!a) return o;
    coll_scan(0, a, NULL, NULL);
    int n = cJSON_GetArraySize(a); cJSON **v = calloc(n ? n : 1, sizeof *v); int k = 0;
    if (!v) { cJSON_Delete(a); return o; }
    cJSON_ArrayForEach(it, a) v[k++] = to_proto(0, it);
    for (int i = 1; i < k; i++) for (int j = i; j > 0 && cmp_items(0, v[j - 1], v[j]) > 0; j--) { cJSON *t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
    for (int i = 0; i < k; i++) cJSON_AddItemToArray(o, v[i]);
    free(v); cJSON_Delete(a); return o;
}
bool kapi_alarm_set_enabled(const char *id, bool on) { cJSON *a = file_arr(0); if (!a) return false; cJSON *it = arr_find(a, id, NULL); bool ok = it != NULL; if (it) { setbool(it, "enabled", on); ok = coll_commit(0, a, false); } cJSON_Delete(a); return ok; }
bool kapi_alarm_delete(const char *id) { cJSON *a = file_arr(0); if (!a) return false; int i; bool ok = arr_find(a, id, &i) != NULL; if (ok) { cJSON_DeleteItemFromArray(a, i); ok = coll_commit(0, a, false); } cJSON_Delete(a); return ok; }
bool kapi_alarm_add(const char *hhmm, const char *label, const char *repeat)
{
    cJSON *a = file_arr(0); if (!a) return false;
    if (cJSON_GetArraySize(a) >= 16) { cJSON_Delete(a); return false; }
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
    cJSON *a = file_arr(3); if (!a) return false;
    if (cJSON_GetArraySize(a) >= 200) { cJSON_Delete(a); return false; }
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
/* r4.1（评审 2·白日梦收藏）：满 60 时只删最旧的非收藏；全是收藏 → 不删（自动生成暂停），
 * 只有 App 手动生成并明确确认移除某一项（s_dream_evict）时才删那一项 */
static char s_dream_evict[16];
static int dream_oldest(cJSON *a, bool fav)
{
    int oi = -1, i = 0; double ot = 1e18; cJSON *it;
    cJSON_ArrayForEach(it, a) { double t = gnum(it, "createdAt"); if (cJSON_IsTrue(cJSON_GetObjectItem(it, "favorite")) == fav && t < ot) { ot = t; oi = i; } i++; }
    return oi;
}
bool kapi_dreams_full_favorites(char *oldest_id, size_t cap)
{
    if (oldest_id && cap) oldest_id[0] = 0;
    cJSON *a = H ? file_arr(4) : NULL; if (!a) return false;
    bool full = cJSON_GetArraySize(a) >= 60 && dream_oldest(a, false) < 0;
    if (full && oldest_id) { int oi = dream_oldest(a, true); if (oi >= 0) idstr(cJSON_GetArrayItem(a, oi), oldest_id, cap); }
    cJSON_Delete(a); return full;
}
bool kapi_dream_add(const char *title, const char *body, const char *inspired, const char *mood, const char *src_chat)
{
    if (!title || !*title || !body || !*body) return false;
    cJSON *a = file_arr(4); if (!a) return false;
    while (cJSON_GetArraySize(a) >= 60) {   /* 满了删最旧的非收藏；全是收藏时只删明确确认过的那一项 */
        int oi = dream_oldest(a, false);
        if (oi < 0 && s_dream_evict[0]) { if (!arr_find(a, s_dream_evict, &oi)) oi = -1; s_dream_evict[0] = 0; }
        if (oi < 0) { cJSON_Delete(a); return false; }
        cJSON_DeleteItemFromArray(a, oi);
    }
    s_dream_evict[0] = 0;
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
    cJSON *a = file_arr(3), *o = cJSON_CreateArray(), *it; if (!a) return o;
    cJSON_ArrayForEach(it, a) if (gstr(it, "status") && !strcmp(gstr(it, "status"), "kept")) cJSON_AddItemToArray(o, cJSON_Duplicate(it, true));
    cJSON_Delete(a); return o;
}
int64_t kapi_last_dream_ts(void) { cJSON *a = file_arr(4), *it; double m = 0; if (!a) return 0; cJSON_ArrayForEach(it, a) { double t = gnum(it, "createdAt"); if (t > m) m = t; } cJSON_Delete(a); return (int64_t)m; }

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
/* r4.1 恢复会话（评审 1.1 / 2·配套数据恢复）：分块直接写临时文件（.rsN.part，增量 CRC），不再按整份备份分配内存；
 * commit 先全部校验，再按日志（.rs.jnl）逐个改名替换，任一项失败把已替换的全部改回；中途掉电开机按日志回滚。 */
#define RS_MAXF 80
#define RS_IDLE_SEC 300
static struct { bool on; int n; char name[RS_MAXF][24]; uint32_t size[RS_MAXF], crc[RS_MAXF], got[RS_MAXF], crun[RS_MAXF]; uint8_t ok[RS_MAXF]; int64_t t; char sid[16]; char tk[12]; uint64_t tot, done; } s_rs;
static char s_rs_last_tk[12];
static char *rs_part(char *o, size_t cap, int i) { char n[24]; snprintf(n, sizeof n, ".rs%d.part", i); return dpath(o, cap, n); }
static char *rs_old(char *o, size_t cap, int i) { char n[24]; snprintf(n, sizeof n, ".rs%d.old", i); return dpath(o, cap, n); }
static void rs_free(void)
{
    char p[256]; for (int i = 0; i < s_rs.n; i++) remove(rs_part(p, sizeof p, i));
    memset(&s_rs, 0, sizeof s_rs);
}
static void rs_event(const char *state, const char *msg) { cJSON *ev = cJSON_CreateObject(); cJSON_AddStringToObject(ev, "state", state); cJSON_AddStringToObject(ev, "msg", msg); kapi_emit("restore", ev); }
static struct { bool on, confirmed; uint32_t size, got; char ver[16]; int64_t t; char tk[12]; } s_ota;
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
        if (!FVIS(f)) continue;   /* r4.2 收尾：旧客户端看不到新版本字段（与 GET /settings 一致） */
        if (H->deepseek_speech_only && (!strcmp(k,"voice.mode") || !strcmp(k,"voice.asrProvider") || !strcmp(k,"voice.ttsProvider"))) {
            cJSON_AddItemToArray(cJSON_AddArrayToObject(en,k), cJSON_CreateString(!strcmp(k,"voice.mode") ? "pipeline" : "deepseek"));
            continue;
        }
        if (f->t == FT_PROVIDER && !s_v12) { cJSON_AddItemToObject(en, k, cJSON_CreateStringArray(f->ev, 6)); continue; }   /* 旧客户端只见 v1/v1.1 的 6 个值（CHANGES-r4.2 §4.6） */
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
#define DECO_LABEL(id, zh, en) zh,
    static const char *const DECO[] = { KOBI_DECO_CATALOG(DECO_LABEL) };
#undef DECO_LABEL
    _Static_assert(sizeof DECO / sizeof DECO[0] == 1 + KOBI_DECO_N, "decoration catalog count");
    cJSON_AddItemToObject(lb, "kobi.deco", cJSON_CreateStringArray(DECO, 1 + KOBI_DECO_N));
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
    cJSON_AddBoolToObject(ft, "wardrobe", true);
    cJSON_AddBoolToObject(ft, "wardrobeRev", true);
    cJSON_AddBoolToObject(ft, "wake", true); cJSON_AddBoolToObject(ft, "realtime", !H->deepseek_speech_only); cJSON_AddBoolToObject(ft, "ota", H->ota_begin != NULL);
    cJSON_AddBoolToObject(ft, "sd", true); cJSON_AddBoolToObject(ft, "bt", true); cJSON_AddBoolToObject(ft, "battery", false); cJSON_AddBoolToObject(ft, "mdns", true);
    if (s_v12) { cJSON_AddBoolToObject(ft, "tools", true); cJSON_AddBoolToObject(ft, "env", kenv_state() != KENV_MISSING); cJSON_AddBoolToObject(ft, "bubbles", true); cJSON_AddBoolToObject(ft, "providers", true);
                 cJSON_AddBoolToObject(ft, "otaPull", H->ota_pull_check != NULL); cJSON_AddBoolToObject(ft, "diag", true); }
    if (s_v13) { cJSON_AddBoolToObject(ft, "power", true); cJSON_AddBoolToObject(ft, "persona", true); cJSON_AddBoolToObject(ft, "chats", H->chatlog != NULL);
                 cJSON_AddBoolToObject(ft, "chatSummary", true); cJSON_AddBoolToObject(ft, "mood", true); cJSON_AddBoolToObject(ft, "coredumpUpload", H->coredump_raw != NULL); }
    cJSON_AddBoolToObject(ft, "settingsRev", true);
    cJSON *lm = cJSON_AddObjectToObject(o, "limits");
    for (int i = 0; i < NC; i++) cJSON_AddNumberToObject(lm, CD[i].name, CD[i].max);
    cJSON_AddNumberToObject(lm, "bodyMax", KAPI_BODY_MAX); cJSON_AddNumberToObject(lm, "chunkMax", KAPI_CHUNK_MAX);
    if (s_v13) { cJSON_AddNumberToObject(lm, "chatSessions", CL_MAX_SESS); cJSON_AddNumberToObject(lm, "chatMessagesPerSession", CL_MAX_MSG); cJSON_AddNumberToObject(lm, "chatBytes", CL_MAX_BYTES);
                 cJSON_AddNumberToObject(lm, "chatSearchMax", 50); cJSON_AddNumberToObject(lm, "summaryMaxChars", 400); }
    return o;
}

const char *kapi_voice_missing(void);
/* ====================================================================== AI 视图 */
static cJSON *ai_view(void)
{
    ai_cfg_t *c = malloc(sizeof *c); ai_load(c);
    cJSON *o = cJSON_CreateObject(); const char *dp = ai_def_preset(); bool oldp = false;
    for (int k = 0; k < NPRE_OLD; k++) if (!strcmp(PRESETS[k], dp)) oldp = true;
    cJSON_AddStringToObject(o, "provider", oldp ? dp : "custom");
    if (!oldp) cJSON_AddStringToObject(o, "providerV12", dp);   /* r4.2：当前是新预设（旧客户端视图里报 custom） */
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
    (void)vr;
    { const char *vm = kapi_voice_missing();   /* r4.3.2：与设备语音入口同一判定（以前只看 qwen Key） */
      cJSON_AddBoolToObject(o, "voiceReady", vm == NULL);
      if (!vm) cJSON_AddNullToObject(o, "voiceMissing"); else cJSON_AddStringToObject(o, "voiceMissing", vm); }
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
/* Revision precondition for paired clients that opt in. Serialized by the same
 * API dispatch as settings_patch. No conditional parameter means legacy behavior. */
static bool settings_rev_guard(const kapi_req_t *rq, kapi_resp_t *rs)
{
    const char *q = rq->query;
    int expected = 0; bool seen = false;
    for (const char *p = q; p && *p;) {
        const char *end = strchr(p, '&');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n >= 5 && !memcmp(p, "ifRev", 5) && (n == 5 || p[5] == '=')) {
            if (seen || n < 7 || p[6] < '1' || p[6] > '9') goto malformed;
            for (size_t i = 6; i < n; ++i) {
                if (p[i] < '0' || p[i] > '9' || expected > (INT_MAX - (p[i] - '0')) / 10) goto malformed;
                expected = expected * 10 + (p[i] - '0');
            }
            seen = true;
        }
        p = end ? end + 1 : NULL;
    }
    if (!seen) return true;

    /* Catch device-side edits made immediately before this network request. */
    diff_emit("device");
    if (s_rev == expected) return true;
    cJSON *o = cJSON_CreateObject(), *e = cJSON_AddObjectToObject(o, "error");
    cJSON_AddStringToObject(e, "code", "settings_conflict");
    cJSON_AddStringToObject(e, "message", "设备设置已变化，已保留设备上的设置");
    cJSON_AddNumberToObject(e, "currentRev", s_rev);
    rs_json(rs, 409, o);
    return false;

malformed:
    err(rs, 400, "bad_value", "ifRev 必须是一个正整数", "ifRev");
    return false;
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
    struct backup {kobi_settings_t settings; kapi_ext_t ext;} *old=NULL;
    uint32_t failures=kv_failures(H->kv);
    if (H->kv && H->kv->failures) {
        old=malloc(sizeof *old);
        if (!old) { err(rs,503,"busy","内存不足",NULL); return false; }
        old->settings=*H->set; old->ext=*H->ext;
    }
    cJSON_ArrayForEach(g, patch) cJSON_ArrayForEach(it, g) fset(ffind(g->string, it->string), it);
    /* 存盘 */
    H->set->tz = KAPI_TZ_MIN[H->ext->tz_idx];
    if (H->kv) {
        kobi_settings_save(H->set, H->kv);
        kapi_ext_save(H->ext, H->kv);
        if (old && kv_failures(H->kv)!=failures) {
            *H->set=old->settings; *H->ext=old->ext;
            kobi_settings_save(H->set,H->kv); kapi_ext_save(H->ext,H->kv);
            free(old); err(rs,507,"storage_error","设置写入失败，请检查存储",NULL); return false;
        }
        free(old);
        if (H->settings_committed) H->settings_committed();
    }
    cJSON *before = cJSON_Duplicate(s_snap, true);
    diff_emit(s_internal ? "device" : "app");
    /* 算出真正变化的组，交给宿主生效 */
    cJSON *ch = cJSON_CreateObject();
    for (int i = 0; i < NG; i++) { cJSON *a = cJSON_GetObjectItem(before, GROUPS[i]), *b = cJSON_GetObjectItem(s_snap, GROUPS[i]); if (!cJSON_Compare(a, b, true)) cJSON_AddTrueToObject(ch, GROUPS[i]); }
    apply_groups(ch); cJSON_Delete(ch); cJSON_Delete(before);
    r42_apply();
    return true;
}
static cJSON *settings_resp(void) { cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "rev", s_rev); cJSON *st = cJSON_Duplicate(s_snap, true); v12_filter(st); cJSON_AddItemToObject(o, "settings", st); return o; }
static cJSON *group_resp(const char *g) { cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "rev", s_rev); cJSON_AddStringToObject(o, "group", g); cJSON *w = cJSON_CreateObject(); cJSON_AddItemToObject(w, g, cJSON_Duplicate(cJSON_GetObjectItem(s_snap, g), true)); v12_filter(w); cJSON_AddItemToObject(o, "values", cJSON_DetachItemFromObject(w, g)); cJSON_Delete(w); return o; }

static const char *s_expr8[] = {"calm", "happy", "curious", "confused", "aggrieved", "surprised", "sleepy", "shy"};

static void h_pair_start(const kapi_req_t *rq, kapi_resp_t *rs)
{
    NEED("POST");
    cJSON *b = parse_body(rq, rs, true); if (!b) return;
    const char *cid = gstr(b, "clientId"), *nm = gstr(b, "clientName"); bool ok = cid && strlen(cid) >= 8 && strlen(cid) <= 64;
    for (const char *p = cid; ok && *p; p++) if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') ok = false;
    if (!ok) { cJSON_Delete(b); err(rs, 400, "bad_value", "8..64 位 [A-Za-z0-9_-]", "clientId"); return; }
    int64_t now = NOW();
    /* r4.1：没有可靠随机源就不开配对（不用伪随机数发配对码和令牌） */
    if (!H->random || !H->rng_ok || !H->rng_ok()) { cJSON_Delete(b); err(rs, 503, "no_entropy", "设备随机源不可用，暂时不能配对", NULL); return; }
    if (s_lock_until > now) { cJSON_Delete(b); kerr_t e; ferr(&e, 423, "locked", NULL, "配对失败次数过多，请稍后再试"); cJSON *o = cJSON_CreateObject(), *er = cJSON_AddObjectToObject(o, "error");
        cJSON_AddStringToObject(er, "code", e.code); cJSON_AddStringToObject(er, "message", e.msg); cJSON_AddNumberToObject(o, "retryAfter", (double)(s_lock_until - now)); rs_json(rs, 423, o); return; }
    /* r4.1：已有手机配对时，必须在机身「设置 › 手机 App › 配对新手机」打开限时窗口（即机身确认） */
    if (!kapi_pair_window_is_open()) { cJSON_Delete(b); err(rs, 403, "pairing_closed", "请先在 Kobi 上打开「设置 › 手机 App › 配对新手机」", NULL); return; }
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
    if (s_pair.fails >= 5 || s_lock_until > NOW()) { cJSON_Delete(b); err(rs, 423, "locked", "错误次数过多，请重新开始", NULL); return; }
    const char *cid = gstr(b, "clientId"), *pf = gstr(b, "proof");
    if (!cid || strcmp(cid, s_pair.cid)) { cJSON_Delete(b); err(rs, 400, "bad_value", "clientId 与 start 不一致", "clientId"); return; }
    uint8_t K[32], want[32], got[40]; kc_pbkdf2(s_pair.code, s_pair.nonce, 16, 4096, K);
    char msg[96]; snprintf(msg, sizeof msg, "kobi-pair|%s", cid); kc_hmac(K, 32, msg, strlen(msg), want);
    int gl = pf ? kc_b64dec(pf, got, sizeof got) : -1; uint8_t d = gl == 32 ? 0 : 1; for (int i = 0; gl == 32 && i < 32; i++) d |= got[i] ^ want[i];
    cJSON_Delete(b);
    if (d) { s_pair.fails++; gfail_add(); if (s_pair.fails >= 5 || s_lock_until > NOW()) { s_pair.on = false; if (H->show_pair_code) H->show_pair_code(NULL); err(rs, 423, "locked", "错误次数过多，请重新开始", NULL); } else err(rs, 401, "bad_code", "配对码不正确", NULL); return; }
    /* 发令牌 */
    uint8_t tok[32]; kapi_rand(tok, 32); char ts[48]; kc_b64enc(tok, 32, ts, sizeof ts, true);
    int slot = -1; for (int i = 0; i < NCLI; i++) if (s_cli[i].used && !strcmp(s_cli[i].id, s_pair.cid)) slot = i;
    if (slot < 0) for (int i = 0; i < NCLI; i++) if (!s_cli[i].used) { slot = i; break; }
    if (slot < 0) { slot = 0; for (int i = 1; i < NCLI; i++) if (s_cli[i].seen < s_cli[slot].seen) slot = i; }
    client_t *c = &s_cli[slot]; memset(c, 0, sizeof *c); s_cli_rt[slot] = 0; c->used = true;
    cpy(c->id, sizeof c->id, s_pair.cid); cpy(c->name, sizeof c->name, s_pair.name);
    kc_sha256(ts, strlen(ts), c->th); kapi_rand(c->seal, 32); c->paired = c->seen = NOW();
    cli_save();
    if (H->kv) { H->kv->set_i32("x_freset", 0); if (H->kv->commit) H->kv->commit(); }   /* r4.1：重置记录（hello.lastReset）在下一次配对成功后清除 */
    char sk[48]; kc_b64enc(c->seal, 32, sk, sizeof sk, false);
    cJSON *in = cJSON_CreateObject(); cJSON_AddStringToObject(in, "token", ts); cJSON_AddStringToObject(in, "sealKey", sk);
    cJSON *info = cJSON_CreateObject(); if (H->info) H->info(info); cJSON_AddStringToObject(in, "deviceId", gstr(info, "sn") ? gstr(info, "sn") : ""); cJSON_Delete(info);
    char *it = cJSON_PrintUnformatted(in); cJSON_Delete(in);
    cJSON *o = cJSON_CreateObject(); cJSON_AddItemToObject(o, "sealed", kc_seal(K, it)); memset(it, 0, strlen(it)); free(it);
    memset(K, 0, sizeof K); memset(tok, 0, sizeof tok);
    s_pair.on = false; if (H->show_pair_code) H->show_pair_code(NULL);
    s_pwin_exp = 0; pwin_notify();   /* 配对成功：窗口关闭 */
    if (H->paired) H->paired(c->name);
    cJSON *ev = cJSON_CreateObject(); cJSON_AddStringToObject(ev, "clientId", c->id); cJSON_AddStringToObject(ev, "clientName", c->name); cJSON_AddStringToObject(ev, "action", "paired"); kapi_emit("pair", ev);
    rs_json(rs, 200, o);
}
static void cli_remove(int i)
{
    cJSON *ev = cJSON_CreateObject(); cJSON_AddStringToObject(ev, "clientId", s_cli[i].id); cJSON_AddStringToObject(ev, "clientName", s_cli[i].name); cJSON_AddStringToObject(ev, "action", "removed");
    memset(&s_cli[i], 0, sizeof s_cli[i]); s_cli_rt[i] = 0; cli_save(); kapi_emit("pair", ev);
}

#if defined(KOBI_SIM) || defined(KAPI_TEST)
const char *kapi_debug_pair_code(void) { return s_pair.on ? s_pair.code : NULL; }
const char *kapi_debug_pending_confirm(void) { for (int i = 0; i < NTASK; i++) if (s_tk[i].id[0] && s_tk[i].st == TK_AWAIT) return s_tk[i].id; return NULL; }
#endif
bool kapi_path_offthread(const char *path) { return path && !strcmp(path, "/api/v1/weather/search"); }

#include "kapi_r42.inc"
#include "kapi_r43.inc"
#include "kapi_r432.inc"
#include "kapi_wardrobe.inc"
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
        /* r4.1 版本协商与对账（CHANGES-r4.1 §0） */
        cJSON_AddNumberToObject(o, "protoMinor", KAPI_PROTO_MINOR); cJSON_AddStringToObject(o, "boot", s_boot);
        cJSON_AddStringToObject(o, "deviceId", gstr(info, "sn") ? gstr(info, "sn") : "");
        cJSON *pw = cJSON_AddObjectToObject(o, "pairWindow"); cJSON_AddBoolToObject(pw, "open", kapi_pair_window_is_open());
        { int l = kapi_pair_window_left(); if (l < 0) cJSON_AddNullToObject(pw, "expiresIn"); else cJSON_AddNumberToObject(pw, "expiresIn", l); }
        int fr = H->kv ? H->kv->get_i32("x_freset", 0) : 0;
        if (fr == 1 || fr == 2) { cJSON *lr = cJSON_AddObjectToObject(o, "lastReset"); cJSON_AddStringToObject(lr, "state", fr == 1 ? "done" : "failed"); cJSON_AddNumberToObject(lr, "ts", H->kv->get_i32("x_frts", 0)); cJSON_AddArrayToObject(lr, "failed"); }
        else cJSON_AddNullToObject(o, "lastReset");
        cJSON_Delete(info); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/pair/start")) { h_pair_start(rq, rs); return; }
    if (!strcmp(p, "/api/v1/pair/finish")) { h_pair_finish(rq, rs); return; }
    /* ---- 鉴权 ---- */
    /* r4.1：令牌只认 Authorization 头；URL 里的 ?token= 只在 WebSocket 握手（宿主处理）上接受，这里忽略（评审 5） */
    const char *a = rq->auth; if (a && !strncmp(a, "Bearer ", 7)) a += 7; else a = NULL;
    static const uint8_t ZK[32];
    const uint8_t *SK = ZK;
    if (s_internal) s_cur = -1;   /* r4.2：设备内部请求（AI 工具执行器）不需要令牌；不会走到需要会话密钥的接口 */
    else {
        s_cur = tok_find(a);
        if (s_cur < 0) { err(rs, 401, "unauthorized", "需要配对令牌", NULL); return; }
        s_cli[s_cur].seen = NOW();
        { int64_t pv = s_cli_rt[s_cur]; s_cli_rt[s_cur] = s_cli[s_cur].seen;
          if ((pv == 0 || s_cli_rt[s_cur] - pv >= KAPI_APP_RECONNECT_S) && H->app_connected) H->app_connected(); }
        SK = s_cli[s_cur].seal;
    }
    if (route_wardrobe(rq, rs, p)) return;
    if (route_r432(rq, rs, p)) return;
    if (route_r43(rq, rs, p)) return;
    if (route_r42(rq, rs, p, SK)) return;

    bool v11 = rq->proto && strcmp(rq->proto, "1.1") >= 0;   /* r4.1：X-Kobi-Proto: 1.1 的新客户端 */
    if (!strcmp(p, "/api/v1/pair")) { NEED("DELETE"); if (s_cur < 0) { err(rs, 403, "forbidden", "内部请求不能解除配对", NULL); return; } cli_remove(s_cur); cJSON *o = ok_obj(); cJSON_AddTrueToObject(o, "revoked"); rs_json(rs, 200, o); return; }
    if (seg(p, "/api/v1/clients", &r)) {
        if (!r) { NEED("GET"); cJSON *o = cJSON_CreateObject(), *it = cJSON_AddArrayToObject(o, "items");
            for (int i = 0; i < NCLI; i++) if (s_cli[i].used) { cJSON *c = cJSON_CreateObject(); cJSON_AddStringToObject(c, "clientId", s_cli[i].id); cJSON_AddStringToObject(c, "clientName", s_cli[i].name); cJSON_AddNumberToObject(c, "pairedAt", (double)s_cli[i].paired); cJSON_AddNumberToObject(c, "lastSeen", (double)s_cli[i].seen); cJSON_AddBoolToObject(c, "current", i == s_cur); cJSON_AddItemToArray(it, c); }
            rs_json(rs, 200, o); return; }
        NEED("DELETE"); char id[68]; cpy(id, sizeof id, r); url_decode(id);
        for (int i = 0; i < NCLI; i++) if (s_cli[i].used && !strcmp(s_cli[i].id, id)) { cli_remove(i); cJSON *o = ok_obj(); cJSON_AddTrueToObject(o, "revoked"); rs_json(rs, 200, o); return; }
        err(rs, 404, "not_found", "没有这台手机", NULL); return;
    }
    if (seg(p, "/api/v1/tasks", &r)) {   /* r4.1 统一任务回执 */
        NEED("GET");
        if (!r) { cJSON *o = cJSON_CreateObject(), *it = cJSON_AddArrayToObject(o, "items");
            for (unsigned k = 0; k < NTASK; k++) { task_t *t = &s_tk[(s_tkn - 1 - k) % NTASK]; if (t->id[0]) cJSON_AddItemToArray(it, tk_json(t)); }
            rs_json(rs, 200, o); return; }
        task_t *t = tk_find(r); if (!t) { err(rs, 404, "not_found", "没有这个任务", NULL); return; }
        cJSON *o = cJSON_CreateObject(); tk_attach(o, t); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/info")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); if (H->info) H->info(o);
        if (s_v12) { if (H->ext->perf && H->perf_get) { cJSON *pf = cJSON_AddObjectToObject(o, "perf"); H->perf_get(pf); } else cJSON_AddNullToObject(o, "perf"); }
        rs_json(rs, 200, o); return; }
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
            if (M(rq, "PATCH")) { if (!settings_rev_guard(rq, rs)) return; cJSON *b = parse_body(rq, rs, true); if (!b) return; if (settings_patch(b, rs)) rs_json(rs, 200, settings_resp()); cJSON_Delete(b); return; }
            err(rs, 405, "method_not_allowed", "方法不对", NULL); return;
        }
        if (!group_ok(r)) { err(rs, 404, "not_found", "没有这个设置组", NULL); return; }
        if (M(rq, "GET")) { rs_json(rs, 200, group_resp(r)); return; }
        if (M(rq, "PATCH")) { if (!settings_rev_guard(rq, rs)) return; cJSON *b = parse_body(rq, rs, true); if (!b) return; cJSON *pt = cJSON_CreateObject(); cJSON_AddItemToObject(pt, r, b); if (settings_patch(pt, rs)) rs_json(rs, 200, group_resp(r)); cJSON_Delete(pt); return; }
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
            if (strlen(pw) < 8 || strlen(pw) > 64) { memset(pw, 0, strlen(pw)); free(pw); cJSON_Delete(b); err(rs, 400, "bad_value", "Wi-Fi 密码须为 8–64 字节（开放网络不传 pass）", "pass"); return; }
        }
        task_t *wt = tk_new("wifi_connect"); tk_set(wt, TK_RUNNING, NULL, NULL);
        if (H->wifi_connect) H->wifi_connect(ssid, pw ? pw : "");
        if (pw) { memset(pw, 0, strlen(pw)); free(pw); }
        cJSON_Delete(b); cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "connecting"); tk_attach(o, wt); rs_json(rs, 202, o); return;
    }
    if (!strcmp(p, "/api/v1/wifi/prov/done")) {   /* r4.3.1：配网收尾——App 已拿到结果（含新 IP），可以关热点了 */
        NEED("POST"); bool open = H->wifi_prov_done ? H->wifi_prov_done() : false;
        cJSON *o = ok_obj(); cJSON_AddBoolToObject(o, "apOpen", open); rs_json(rs, 200, o); return;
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
        if (!cJSON_IsNumber(d) || d->valuedouble != d->valueint || d->valueint < 0 || d->valueint > KOBI_DECO_N) { cJSON_Delete(b); err(rs, 400, "bad_value", KOBI_DECO_MAX_TEXT, "deco"); return; }
        if (H->preview_deco) H->preview_deco(d->valueint);
        cJSON_Delete(b); rs_json(rs, 200, ok_obj()); return;
    }
    /* ---- 集合 ---- */
    if (!strcmp(p, "/api/v1/alarms/stop")) { NEED("POST"); bool st = H->alarm_stop && H->alarm_stop(); if (st) kapi_emit("alarm.stop", cJSON_CreateObject()); cJSON *o = cJSON_CreateObject(); cJSON_AddBoolToObject(o, "stopped", st); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/stars") && M(rq, "DELETE")) {
        if (!rq->confirm || strcmp(rq->confirm, "clear-all")) { err(rs, 400, "bad_value", "需要 X-Kobi-Confirm: clear-all", "X-Kobi-Confirm"); return; }
        /* r4.1：清空记忆需要机身确认（评审 5）；旧客户端明确拒绝 */
        if (!v11) { err(rs, 428, "confirm_required", "清空记忆需要在 Kobi 上确认，请升级 App 或在设备上操作", NULL); return; }
        if (tk_active("clear_memory")) { err(rs, 409, "busy", "已有一个清空请求在等确认", NULL); return; }
        task_t *t = tk_new("clear_memory"); t->deadline = NOW() + TK_CONFIRM_SEC; tk_set(t, TK_AWAIT, NULL, NULL);
        if (H->confirm_request) H->confirm_request(t->id, t->kind, "App 请求清空全部星星（共同记忆）");
        cJSON *o = cJSON_CreateObject(); cJSON_AddNullToObject(o, "deleted"); tk_attach(o, t); rs_json(rs, 202, o); return;
    }
    if (seg(p, "/api/v1/stars", &r) && r && strstr(r, "/keep") && !strcmp(strstr(r, "/keep"), "/keep")) {
        NEED("POST"); char id[24]; size_t l = (size_t)(strstr(r, "/keep") - r); if (l >= sizeof id) l = sizeof id - 1; memcpy(id, r, l); id[l] = 0;
        kapi_req_t q2 = *rq; q2.method = "PATCH"; q2.body = "{\"status\":\"kept\"}"; q2.body_len = strlen(q2.body); q2.query = NULL;
        coll_route(3, "PATCH", id, &q2, rs); return;
    }
    if (seg(p, "/api/v1/dreams", &r) && r && !strcmp(r, "generate")) {
        NEED("POST");
        cJSON *b = parse_body(rq, rs, false); if (!b) return;
        char oldest[16]; bool fullfav = kapi_dreams_full_favorites(oldest, sizeof oldest);
        if (fullfav) {   /* r4.1：60 个全是收藏 —— 不自动删；告诉 App 会移除哪一项，确认后带 evict 重发 */
            const char *ev = gstr(b, "evict");
            if (!ev || strcmp(ev, oldest)) {
                cJSON *d = file_arr(4); cJSON *it = d ? arr_find(d, oldest, NULL) : NULL;
                cJSON *o = cJSON_CreateObject(), *er = cJSON_AddObjectToObject(o, "error"); cJSON_AddStringToObject(er, "code", "full"); cJSON_AddStringToObject(er, "message", "60 个白日梦都已收藏，生成新的需要先移除一个");
                if (it) { cJSON *x = cJSON_AddObjectToObject(o, "evict"); cJSON_AddStringToObject(x, "id", oldest); cJSON_AddStringToObject(x, "title", gstr(it, "title") ? gstr(it, "title") : ""); cJSON_AddNumberToObject(x, "createdAt", gnum(it, "createdAt")); }
                else cJSON_AddNullToObject(o, "evict");
                cJSON_Delete(d); cJSON_Delete(b); rs_json(rs, 409, o); return;
            }
        }
        cJSON_Delete(b);
        int st = H->dream_generate ? H->dream_generate() : 409;
        if (st == 409) { err(rs, 409, "not_configured", "未配置", NULL); return; }
        if (st == 410) { err(rs, 409, "busy", "最近没有聊天", NULL); return; }
        if (st) { err(rs, 409, "busy", "设备忙", NULL); return; }
        if (fullfav) cpy(s_dream_evict, sizeof s_dream_evict, oldest);
        task_t *t = tk_new("dream_generate"); tk_set(t, TK_RUNNING, NULL, NULL);
        cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "started"); tk_attach(o, t); rs_json(rs, 202, o); return;
    }
    if (seg(p, "/api/v1/dreams", &r) && r && strstr(r, "/star") && !strcmp(strstr(r, "/star"), "/star")) {
        NEED("POST"); char id[24]; size_t l = (size_t)(strstr(r, "/star") - r); if (l >= sizeof id) l = sizeof id - 1; memcpy(id, r, l); id[l] = 0;
        /* r4.1（评审 1.4）：以星星的 fromDreamId 为稳定关联；先查已有星；两份记录都写盘并能读回才报成功；
         * 第二步（白日梦）写失败 → 删掉刚建的星（回滚），重试仍只会得到一颗星 */
        cJSON *d = file_arr(4); if (!d) { coll_load_err(4, rs); return; }
        int di; cJSON *dr = arr_find(d, id, &di);
        if (!dr) { cJSON_Delete(d); err(rs, 404, "not_found", "没有这一项", NULL); return; }
        cJSON *sa = file_arr(3); if (!sa) { cJSON_Delete(d); coll_load_err(3, rs); return; }
        cJSON *ex = NULL, *it; cJSON_ArrayForEach(it, sa) { const char *f = gstr(it, "fromDreamId"); if (f && !strcmp(f, id)) { ex = it; break; } }
        if (ex) {   /* 已存过：若梦里的 starId 缺失或指错（上次第二步失败），顺手修好 */
            const char *sid = gstr(ex, "id"), *cur = gstr(dr, "starId");
            if (!cur || strcmp(cur, sid)) { setstr(dr, "starId", sid); coll_commit(4, d, true); }
            kerr_t e; ferr(&e, 409, "conflict", NULL, "已经存成星星了"); rs_err(rs, &e, to_proto(3, ex)); cJSON_Delete(d); cJSON_Delete(sa); return;
        }
        if (cJSON_GetArraySize(sa) >= 200) { cJSON_Delete(d); cJSON_Delete(sa); err(rs, 409, "full", "星星已满", NULL); return; }
        cJSON *s = cJSON_CreateObject(); char nid[12]; rand_id('s', nid);
        cJSON_AddStringToObject(s, "id", nid); cJSON_AddNumberToObject(s, "createdAt", (double)NOW()); cJSON_AddNumberToObject(s, "happenedAt", gnum(dr, "createdAt"));
        clip_add(s, "what", gstr(dr, "title"), 40); clip_add(s, "summary", gstr(dr, "title"), 80); clip_add(s, "funBit", gstr(dr, "body"), 200);
        cJSON_AddNumberToObject(s, "importance", 1); cJSON_AddStringToObject(s, "sourceTitle", "来自白日梦"); cJSON_AddNullToObject(s, "sourceChatId");
        cJSON_AddStringToObject(s, "fromDreamId", id); cJSON_AddStringToObject(s, "status", "kept"); cJSON_AddFalseToObject(s, "userEdited");
        cJSON_AddItemToArray(sa, s);
        if (!coll_commit(3, sa, true)) { cJSON_Delete(d); cJSON_Delete(sa); store_err(rs, "stars"); return; }
        setstr(dr, "starId", nid);
        if (!coll_commit(4, d, true)) {
            int si = -1; if (arr_find(sa, nid, &si)) { cJSON_DeleteItemFromArray(sa, si); coll_commit(3, sa, true); }   /* 回滚：删掉刚建的星（失败也没关系：重试按 fromDreamId 去重） */
            cJSON_Delete(d); cJSON_Delete(sa); store_err(rs, "dreams"); return;
        }
        /* 两份都重新读回核对 */
        cJSON *s2 = file_arr(3), *d2 = file_arr(4); cJSON *rs_ = s2 ? arr_find(s2, nid, NULL) : NULL, *rd = d2 ? arr_find(d2, id, NULL) : NULL;
        bool okb = rs_ && rd && gstr(rd, "starId") && !strcmp(gstr(rd, "starId"), nid) && gstr(rs_, "fromDreamId") && !strcmp(gstr(rs_, "fromDreamId"), id);
        if (!okb) { cJSON_Delete(s2); cJSON_Delete(d2); cJSON_Delete(d); cJSON_Delete(sa); err(rs, 500, "io_error", "写入后读回不一致", "dreams"); return; }
        rs_json(rs, 201, to_proto(3, rs_)); cJSON_Delete(s2); cJSON_Delete(d2); cJSON_Delete(d); cJSON_Delete(sa); return;
    }
    if (!strcmp(p, "/api/v1/memory/extract")) {
        if (M(rq, "GET")) {   /* r4.1：提炼进度（成功处理到哪条消息、最近错误） */
            cJSON *o = cJSON_CreateObject();
            if (H->memory_status) H->memory_status(o);
            if (!has(o, "running")) cJSON_AddFalseToObject(o, "running");
            if (!has(o, "lastOkAt")) cJSON_AddNullToObject(o, "lastOkAt");
            if (!has(o, "lastError")) cJSON_AddNullToObject(o, "lastError");
            if (!has(o, "sessions")) cJSON_AddArrayToObject(o, "sessions");
            rs_json(rs, 200, o); return;
        }
        NEED("POST"); int st = H->memory_extract ? H->memory_extract() : 409;
        if (st == 409) { err(rs, 409, "not_configured", "未配置", NULL); return; }
        if (st) { err(rs, 409, "busy", "设备忙", NULL); return; }
        task_t *t = tk_new("memory_extract"); tk_set(t, TK_RUNNING, NULL, NULL);
        cJSON *o = cJSON_CreateObject(); cJSON_AddTrueToObject(o, "started"); tk_attach(o, t); rs_json(rs, 202, o); return;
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
        if (!ready) { if (H->ai_test_fail) H->ai_test_fail(tg, !strcmp(tg, "voice") ? "缺少 DashScope Key" : "缺少 Key 或模型"); cJSON_Delete(b); err(rs, 409, "not_configured", "未配置", NULL); return; }
        int st = H->ai_test_start ? H->ai_test_start(tg) : 409; cJSON_Delete(b);
        if (st) { err(rs, 409, "busy", "正在测试", NULL); return; }
        task_t *t = tk_new("ai_test"); tk_set(t, TK_RUNNING, NULL, NULL);
        cJSON *o = cJSON_CreateObject(); if (H->ai_test_get) H->ai_test_get(o);
        if (cJSON_IsFalse(cJSON_GetObjectItem(o, "running"))) { cJSON *ok = cJSON_GetObjectItem(o, "ok"); tk_set(t, cJSON_IsTrue(ok) ? TK_OK : TK_FAIL, cJSON_IsTrue(ok) ? NULL : "test_failed", NULL); }   /* 宿主同步就出了终态 */
        tk_attach(o, t); rs_json(rs, 202, o); return;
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
        cJSON *o = cJSON_CreateObject(), *it = cJSON_AddArrayToObject(o, "items"); int ws = H->weather_search ? H->weather_search(q, it) : 0;
        if (ws == -2) { cJSON_Delete(o); err(rs, 400, "bad_value", "至少 2 个字", "q"); return; }   /* r4.3.2 */
        if (ws == -1) { cJSON_Delete(o); err(rs, 502, "upstream", "地理编码服务不可用（网络 / 证书 / 限流），稍后再试", NULL); return; }
        rs_json(rs, 200, o); return;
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
    if (!strcmp(p, "/api/v1/restore")) {   /* r4.1：恢复会话状态（App 断线重连后可从 received 处继续） */
        NEED("GET"); cJSON *o = cJSON_CreateObject();
        if (s_rs.on) { cJSON_AddStringToObject(o, "session", s_rs.sid); cJSON *fs = cJSON_AddArrayToObject(o, "files");
            for (int i = 0; i < s_rs.n; i++) { cJSON *f = cJSON_CreateObject(); cJSON_AddStringToObject(f, "name", s_rs.name[i]); cJSON_AddNumberToObject(f, "received", s_rs.got[i]); cJSON_AddNumberToObject(f, "size", s_rs.size[i]); cJSON_AddItemToArray(fs, f); } }
        else { cJSON_AddNullToObject(o, "session"); cJSON_AddArrayToObject(o, "files"); }
        task_t *t = tk_find(s_rs.on ? s_rs.tk : s_rs_last_tk);
        if (t) tk_attach(o, t); else cJSON_AddNullToObject(o, "task");
        rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/restore/begin")) {
        NEED("POST"); tick_r41(NOW());   /* 先回收过期会话（手机开始后直接离开的） */
        if (s_rs.on || s_ota.on) { err(rs, 409, "busy", "设备忙", NULL); return; }
        cJSON *b = parse_body(rq, rs, true); if (!b) return;
        cJSON *fs = cJSON_GetObjectItem(cJSON_GetObjectItem(b, "manifest"), "files"), *f, *ap = cJSON_GetObjectItem(b, "apply"); bool ok = cJSON_IsArray(fs) && cJSON_GetArraySize(fs) <= RS_MAXF; uint64_t tot = 0;
        cJSON_ArrayForEach(f, fs) { const char *n = gstr(f, "name"); cJSON *sz = cJSON_GetObjectItem(f, "size"), *cr = cJSON_GetObjectItem(f, "crc32");
            if (!n || !bk_name_ok(n) || !cJSON_IsNumber(sz) || sz->valuedouble < 0 || sz->valuedouble > 4 * 1024 * 1024 || !cJSON_IsNumber(cr)) ok = false; else tot += (uint64_t)sz->valuedouble; }
        if (!ok || tot > 8 * 1024 * 1024) { cJSON_Delete(b); err(rs, 400, "bad_value", "需要清单 {files:[{name,size,crc32}]}", "manifest"); return; }
        /* apply：只恢复这些（清单外 / apply 外的文件一律不动）；不给 = 清单里全部（v1） */
        if (ap) { bool aok = cJSON_IsArray(ap); cJSON *x; cJSON_ArrayForEach(x, ap) { bool in = false; cJSON_ArrayForEach(f, fs) if (cJSON_IsString(x) && gstr(f, "name") && !strcmp(gstr(f, "name"), x->valuestring)) in = true; if (!in) aok = false; }
            if (!aok) { cJSON_Delete(b); err(rs, 400, "bad_value", "apply 必须是清单里的文件名", "apply"); return; } }
        rs_free(); s_rs.on = true; s_rs.t = NOW(); uint8_t rr[6]; kapi_rand(rr, 6); for (int i = 0; i < 6; i++) snprintf(s_rs.sid + 2 * i, 3, "%02x", rr[i]);
        cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "session", s_rs.sid); cJSON_AddNumberToObject(o, "chunkMax", KAPI_CHUNK_MAX);
        cJSON *plan = cJSON_AddArrayToObject(o, "plan");
        cJSON_ArrayForEach(f, fs) {
            const char *n = gstr(f, "name");
            if (ap) { bool in = false; cJSON *x; cJSON_ArrayForEach(x, ap) if (!strcmp(x->valuestring, n)) in = true; if (!in) continue; }
            bool dup = false; for (int k = 0; k < s_rs.n; k++) if (!strcmp(s_rs.name[k], n)) dup = true;
            if (dup) continue;
            int i = s_rs.n++; cpy(s_rs.name[i], 24, n); s_rs.size[i] = (uint32_t)cJSON_GetObjectItem(f, "size")->valuedouble; s_rs.crc[i] = (uint32_t)cJSON_GetObjectItem(f, "crc32")->valuedouble; s_rs.tot += s_rs.size[i];
            char pp[256]; remove(rs_part(pp, sizeof pp, i));
            /* 先展示将替换的实际集合：设备上现在的条数 / 大小 与备份里的 */
            cJSON *pl = cJSON_CreateObject(); cJSON_AddStringToObject(pl, "name", n); cJSON_AddStringToObject(pl, "action", "replace");
            if (!strcmp(n, "settings.json")) { cJSON *c = cJSON_AddObjectToObject(pl, "current"); cJSON_AddNumberToObject(c, "count", 1); cJSON_AddNullToObject(c, "size"); }
            else { char cp[256]; long sz = kfs_size(dpath(cp, sizeof cp, n));
                if (sz < 0) cJSON_AddNullToObject(pl, "current");
                else { cJSON *c = cJSON_AddObjectToObject(pl, "current"); cJSON_AddNumberToObject(c, "size", (double)sz);
                    char *cs = sz <= 256 * 1024 ? kfs_read(cp, 256 * 1024, NULL, NULL) : NULL;
                    if (cs) cJSON_AddNumberToObject(c, "count", bk_count_items(n, cs)); else cJSON_AddNullToObject(c, "count"); free(cs); } }
            cJSON *bk = cJSON_AddObjectToObject(pl, "backup"); cJSON_AddNumberToObject(bk, "size", s_rs.size[i]);
            cJSON *cn = cJSON_GetObjectItem(f, "count"); if (cJSON_IsNumber(cn)) cJSON_AddNumberToObject(bk, "count", cn->valuedouble); else cJSON_AddNullToObject(bk, "count");
            cJSON_AddItemToArray(plan, pl);
        }
        cJSON_Delete(b);
        task_t *t = tk_new("restore"); t->prog = 0; cpy(s_rs.tk, sizeof s_rs.tk, t->id); cpy(s_rs_last_tk, sizeof s_rs_last_tk, t->id); tk_set(t, TK_RUNNING, NULL, NULL);
        tk_attach(o, t); rs_json(rs, 200, o); return;
    }
    if (seg(p, "/api/v1/restore/files", &r) && r) {
        NEED("PUT"); if (!s_rs.on || NOW() - s_rs.t > RS_IDLE_SEC) { if (s_rs.on) { tk_set(tk_find(s_rs.tk), TK_EXPIRED, "timeout", "会话超时"); rs_free(); } err(rs, 404, "not_found", "没有进行中的恢复", NULL); return; }
        char n[48]; cpy(n, sizeof n, r); url_decode(n); int i = -1; for (int k = 0; k < s_rs.n; k++) if (!strcmp(s_rs.name[k], n)) i = k;
        if (i < 0) { err(rs, 404, "not_found", "清单里没有这个文件", NULL); return; }
        if (rq->body_len > KAPI_CHUNK_MAX) { err(rs, 413, "too_large", "每块 ≤ 64 KiB", NULL); return; }
        char v[16]; long off = -1; if (qget(rq->query, "offset", v, sizeof v)) (void)parse_int(v, &off);
        if (off != (long)s_rs.got[i]) { char m[64]; snprintf(m, sizeof m, "需要按顺序上传，下一个 offset=%u", (unsigned)s_rs.got[i]); err(rs, 400, "bad_value", m, "offset"); return; }
        if (s_rs.got[i] + rq->body_len > s_rs.size[i]) { err(rs, 400, "bad_value", "超出清单大小", "offset"); return; }
        /* 边传边写临时文件 */
        char pp[256]; rs_part(pp, sizeof pp, i);
        FILE *fp = (kfs_readonly || (kfs_fail_match && strstr(pp, kfs_fail_match))) ? NULL : fopen(pp, s_rs.got[i] ? "ab" : "wb");
        bool wok = fp && (!rq->body_len || fwrite(rq->body, 1, rq->body_len, fp) == rq->body_len); if (fp && fclose(fp) != 0) wok = false;
        if (!wok) { task_t *t = tk_find(s_rs.tk); tk_fail_item(t, n, "io_error", "写临时文件失败"); tk_set(t, TK_FAIL, "io_error", "写临时文件失败"); rs_event("failed", "写临时文件失败"); rs_free(); store_err(rs, n); return; }
        s_rs.crun[i] = crc32_buf(s_rs.crun[i], rq->body, rq->body_len); s_rs.got[i] += (uint32_t)rq->body_len; s_rs.t = NOW();
        uint64_t before = s_rs.done; s_rs.done += rq->body_len;
        if (s_rs.got[i] == s_rs.size[i]) s_rs.ok[i] = 0;   /* 完整性在 commit 时统一校验（流式，不建树） */
        task_t *t = tk_find(s_rs.tk);
        if (t && s_rs.tot) { int p0 = (int)(before * 90 / s_rs.tot), p1 = (int)(s_rs.done * 90 / s_rs.tot); t->prog = p1; if (p0 / 25 != p1 / 25) tk_set(t, TK_RUNNING, NULL, NULL); }
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "received", s_rs.got[i]); cJSON_AddNumberToObject(o, "size", s_rs.size[i]); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/restore/commit")) {
        NEED("POST"); if (!s_rs.on) { err(rs, 404, "not_found", "没有进行中的恢复", NULL); return; }
        task_t *t = tk_find(s_rs.tk);
        /* 1) 全部文件：大小、crc32（上传时增量算）、JSON（流式校验；五个集合必须是数组）—— 任一不符，原数据不动 */
        for (int i = 0; i < s_rs.n; i++) {
            char pp[256]; size_t fl = 0; uint32_t fc = 0; int top = 0;
            if (s_rs.got[i] == s_rs.size[i] && s_rs.crun[i] == s_rs.crc[i]) top = kfs_json_check_file(rs_part(pp, sizeof pp, i), &fl, &fc);
            bool coll = false; for (int ci = 0; ci < NC; ci++) if (!strcmp(CD[ci].file, s_rs.name[i])) coll = true;
            bool okf = top > 0 && fl == s_rs.size[i] && fc == s_rs.crc[i] && (!coll || top == 2) && (strcmp(s_rs.name[i], "settings.json") || top == 1);
            if (!okf) { char m[80]; snprintf(m, sizeof m, "%s 大小、crc32 或 JSON 不符", s_rs.name[i]); rs_event("failed", m); tk_fail_item(t, s_rs.name[i], "bad_value", m); tk_set(t, TK_FAIL, "bad_value", m);
                char fn[24]; cpy(fn, sizeof fn, s_rs.name[i]); rs_free(); err(rs, 400, "bad_value", m, fn); return; }
        }
        /* 2) 设置先校验（只收合法字段），文件全部替换成功后才应用 */
        cJSON *patch = NULL, *skipped = cJSON_CreateArray(); int napplied = 0;
        for (int i = 0; i < s_rs.n; i++) if (!strcmp(s_rs.name[i], "settings.json")) {
            char pp[256]; char *sjs = kfs_read(rs_part(pp, sizeof pp, i), 256 * 1024, NULL, NULL); cJSON *sj = sjs ? cJSON_Parse(sjs) : NULL, *g, *it; free(sjs);
            patch = cJSON_CreateObject();
            cJSON_ArrayForEach(g, sj) { if (!group_ok(g->string) || !cJSON_IsObject(g)) { cJSON_AddItemToArray(skipped, cJSON_CreateString(g->string)); continue; } cJSON *pg = cJSON_AddObjectToObject(patch, g->string);
                cJSON_ArrayForEach(it, g) { const kf_t *f = ffind(g->string, it->string); kerr_t e; char fld[64]; snprintf(fld, sizeof fld, "%s.%s", g->string, it->string);
                    if (f && f->t != FT_PROVIDER && fcheck(f, it, &e)) { cJSON_AddItemToObject(pg, it->string, cJSON_Duplicate(it, true)); napplied++; } else if (!(f && f->t == FT_PROVIDER)) cJSON_AddItemToArray(skipped, cJSON_CreateString(fld)); } }
            cJSON_Delete(sj);
        }
        /* 3) 日志 → 逐个改名替换；失败全部改回 */
        cJSON *jn = cJSON_CreateObject(), *jf = cJSON_AddArrayToObject(jn, "files"); char jp[256]; dpath(jp, sizeof jp, ".rs.jnl");
        bool had[RS_MAXF] = {0};
        for (int i = 0; i < s_rs.n; i++) if (!strncmp(s_rs.name[i], "chats/", 6)) { char cdir[256]; mkdir(dpath(cdir, sizeof cdir, "chats"), 0755); break; }
        for (int i = 0; i < s_rs.n; i++) { if (!strcmp(s_rs.name[i], "settings.json")) continue; char tp[256]; had[i] = kfs_exists(dpath(tp, sizeof tp, s_rs.name[i]));
            cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "n", s_rs.name[i]); cJSON_AddNumberToObject(x, "i", i); cJSON_AddBoolToObject(x, "had", had[i]); cJSON_AddItemToArray(jf, x); }
        char *js = cJSON_PrintUnformatted(jn); cJSON_Delete(jn);
        bool jok = js && kfs_write_str(jp, js) == KFS_OK; free(js);
        int fail_i = -1, nf = 0; bool rb_ok = true;
        if (!jok) fail_i = -2;
        for (int i = 0; jok && i < s_rs.n; i++) {
            if (!strcmp(s_rs.name[i], "settings.json")) continue;
            char tp[256], op[256], pp[256]; dpath(tp, sizeof tp, s_rs.name[i]); rs_old(op, sizeof op, i); rs_part(pp, sizeof pp, i);
            remove(op);
            if (had[i] && kfs_rename(tp, op) != 0) { fail_i = i; break; }
            if (kfs_rename(pp, tp) != 0) { if (had[i]) kfs_rename(op, tp); fail_i = i; break; }
            nf++;
        }
        if (fail_i != -1) {
            for (int j = (fail_i >= 0 ? fail_i : 0) - 1; fail_i >= 0 && j >= 0; j--) {   /* 已替换的逆序改回 */
                if (!strcmp(s_rs.name[j], "settings.json")) continue;
                char tp[256], op[256]; dpath(tp, sizeof tp, s_rs.name[j]); rs_old(op, sizeof op, j);
                remove(tp); if (had[j] && rename(op, tp) != 0) rb_ok = false;
            }
            if (rb_ok) remove(jp);   /* 回滚没做完：保留日志，下次开机继续回滚 */
            const char *fn = fail_i >= 0 ? s_rs.name[fail_i] : ".rs.jnl"; char m[96]; snprintf(m, sizeof m, rb_ok ? "%s 写入失败，已回到恢复前的数据" : "%s 写入失败，回滚未完成，重启后继续", fn);
            tk_fail_item(t, fn, "io_error", "写入失败"); if (t) { cJSON_Delete(t->result); t->result = cJSON_CreateObject(); cJSON_AddBoolToObject(t->result, "rolledBack", rb_ok); }
            tk_set(t, TK_FAIL, "io_error", m); rs_event("failed", m);
            char fcopy[24]; cpy(fcopy, sizeof fcopy, fn); cJSON_Delete(patch); cJSON_Delete(skipped); rs_free();
            for (int ci = 0; ci < NC; ci++) kapi_touch(CD[ci].name);
            if (H->changed) H->changed("*");
            err(rs, 500, "io_error", m, fcopy); return;
        }
        /* 4) 全部替换成功：应用设置、清理旧档与日志 */
        if (patch) { kapi_resp_t tmp = {0}; settings_patch(patch, &tmp); free(tmp.body); cJSON_Delete(patch); nf++; }
        for (int i = 0; i < s_rs.n; i++) { char op[256]; remove(rs_old(op, sizeof op, i)); }
        remove(jp);
        rs_free();
        for (int ci = 0; ci < NC; ci++) kapi_touch(CD[ci].name);
        if (H->changed) H->changed("*");
        char m[48]; snprintf(m, sizeof m, "已恢复 %d 个文件", nf); rs_event("done", m);
        if (t) { cJSON_Delete(t->result); t->result = cJSON_CreateObject(); cJSON_AddNumberToObject(t->result, "files", nf); cJSON *sr = cJSON_AddObjectToObject(t->result, "settings"); cJSON_AddNumberToObject(sr, "applied", napplied); cJSON_AddItemToObject(sr, "skipped", skipped); skipped = NULL; }
        cJSON_Delete(skipped);
        tk_set(t, TK_OK, NULL, NULL);
        cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "state", "done"); cJSON_AddNumberToObject(o, "files", nf); tk_attach(o, t); rs_json(rs, 202, o); return;
    }
    if (!strcmp(p, "/api/v1/restore/abort")) { NEED("POST"); if (s_rs.on) tk_set(tk_find(s_rs.tk), TK_CANCEL, NULL, NULL); rs_free(); rs_json(rs, 200, ok_obj()); return; }
    /* ---- 存储 / 自检 / 维护 ---- */
    if (!strcmp(p, "/api/v1/storage")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); if (H->storage) H->storage(o); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/storage/clean")) {
        NEED("POST"); char pth[256]; long fr = 0; const char *C[] = {"wx_cache.json", "rec.wav", "memo_tmp.wav"};
        for (int i = 0; i < 3; i++) { long s = kfs_size(dpath(pth, sizeof pth, C[i])); if (s > 0 && remove(pth) == 0) fr += s; }
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "freed", fr); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/selftest")) {
        if (M(rq, "GET")) { cJSON *o = cJSON_CreateObject(); if (H->selftest_get) H->selftest_get(o); rs_json(rs, 200, o); return; }
        NEED("POST"); if (tk_active("selftest")) { err(rs, 409, "busy", "正在自检", NULL); return; }
        task_t *t = tk_new("selftest"); tk_set(t, TK_RUNNING, NULL, NULL);
        int st = H->selftest_start ? H->selftest_start() : 409; if (st) { tk_set(t, TK_FAIL, "busy", "正在自检"); err(rs, 409, "busy", "正在自检", NULL); return; }
        cJSON *o = cJSON_CreateObject(); if (H->selftest_get) H->selftest_get(o);
        if (cJSON_IsFalse(cJSON_GetObjectItem(o, "running")) && !tk_terminal(t)) tk_set(t, TK_OK, NULL, NULL);
        tk_attach(o, t); rs_json(rs, 202, o); return;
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
        cJSON_Delete(b);
        /* r4.1（评审 3.5 / 5）：需要机身确认；旧 App 收到 HTTP 成功就忘记设备，所以对旧客户端明确拒绝 */
        if (!v11) { err(rs, 428, "confirm_required", "恢复出厂需要在 Kobi 上确认，请升级 App 或在设备「设置 › 关于设备」里操作", NULL); return; }
        if (tk_active("factory_reset")) { err(rs, 409, "busy", "已有一个恢复出厂请求在等确认", NULL); return; }
        task_t *t = tk_new("factory_reset"); t->deadline = NOW() + TK_CONFIRM_SEC; tk_set(t, TK_AWAIT, NULL, NULL);
        if (H->confirm_request) H->confirm_request(t->id, t->kind, "App 请求恢复出厂设置：清除全部数据、设置与配对");
        cJSON *o = cJSON_CreateObject(); cJSON_AddFalseToObject(o, "resetting"); tk_attach(o, t); rs_json(rs, 202, o); return;
    }
    /* ---- OTA ---- */
    if (!strcmp(p, "/api/v1/ota")) { NEED("GET"); cJSON *o = cJSON_CreateObject(); ota_status(o, s_ota.on ? (s_ota.confirmed ? "receiving" : "awaiting_confirm") : (s_ota_msg[0] && strcmp(s_ota_msg, "已取消") ? "failed" : "idle")); tk_attach(o, tk_find(s_ota.tk)); rs_json(rs, 200, o); return; }
    if (!strcmp(p, "/api/v1/ota/begin")) {
        NEED("POST"); tick_r41(NOW());
        if (s_rs.on || s_ota.on) { err(rs, 409, "busy", "设备忙", NULL); return; }
        cJSON *b = parse_body(rq, rs, true); if (!b) return;
        const char *bd = gstr(b, "board"), *vv = gstr(b, "version"), *sh = gstr(b, "sha256"), *sg = gstr(b, "sig"); cJSON *sz = cJSON_GetObjectItem(b, "size");
        const char *why = NULL, *fld = NULL;
        if (!bd || strcmp(bd, KOBI_BOARD_ID)) { why = "板型不符"; fld = "board"; }
        else if (!vv || strlen(vv) >= 16 || ota_ver_cmp(vv, KOBI_FW_VERSION) <= 0) { why = "不是更新的版本"; fld = "version"; }
        else if (!cJSON_IsNumber(sz) || sz->valuedouble <= 0 || sz->valuedouble > 10485760) { why = "大小不合理"; fld = "size"; }
        else if (!sh || strlen(sh) != 64 || strspn(sh, "0123456789abcdef") != 64) { why = "64 位十六进制"; fld = "sha256"; }
        else if (!sg || strlen(sg) < 16) { why = "签名格式不完整"; fld = "sig"; }
        /* r4.1：升级需要机身确认；旧客户端（没有 OTA 流程）明确拒绝 —— 放在验签前，避免旧客户端擦写分区 */
        if (!why && !v11) { cJSON_Delete(b); err(rs, 428, "confirm_required", "升级需要在 Kobi 上确认，请使用新版 App", NULL); return; }
        if (!why) { if (!H->ota_begin) why = "设备不支持"; else why = H->ota_begin(bd, vv, (uint32_t)sz->valuedouble, sh, sg); fld = "sig"; }
        if (why) { cJSON_Delete(b); err(rs, 400, "bad_value", why, fld); return; }
        s_ota.on = true; s_ota.confirmed = false; s_ota.size = (uint32_t)sz->valuedouble; s_ota.got = 0; s_ota.t = NOW(); cpy(s_ota.ver, sizeof s_ota.ver, vv); s_ota_msg[0] = 0;
        cJSON_Delete(b);
        task_t *t = tk_new("ota"); t->prog = 0; t->deadline = NOW() + TK_CONFIRM_SEC; cpy(s_ota.tk, sizeof s_ota.tk, t->id); tk_set(t, TK_AWAIT, NULL, NULL);
        { char m[64]; snprintf(m, sizeof m, "App 请求把固件升级到 %s", s_ota.ver); if (H->confirm_request) H->confirm_request(t->id, t->kind, m); }
        cJSON *ev = cJSON_CreateObject(); ota_status(ev, "awaiting_confirm"); kapi_emit("ota", ev);
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "chunkMax", KAPI_CHUNK_MAX); tk_attach(o, t); rs_json(rs, 202, o); return;
    }
    if (!strcmp(p, "/api/v1/ota/chunk")) {
        NEED("PUT"); if (!s_ota.on) { err(rs, 404, "not_found", "没有进行中的 OTA", NULL); return; }
        if (!s_ota.confirmed) { err(rs, 409, "awaiting_confirm", "请先在 Kobi 上确认升级", NULL); return; }
        if (rq->body_len > KAPI_CHUNK_MAX) { err(rs, 413, "too_large", "每块 ≤ 64 KiB", NULL); return; }
        char v[16]; long off = -1; if (qget(rq->query, "offset", v, sizeof v)) (void)parse_int(v, &off);
        if (off != (long)s_ota.got) { char m[64]; snprintf(m, sizeof m, "需要按顺序，下一个 offset=%u", (unsigned)s_ota.got); err(rs, 400, "bad_value", m, "offset"); return; }
        if (s_ota.got + rq->body_len > s_ota.size) { err(rs, 400, "bad_value", "超出大小", "offset"); return; }
        const char *w = H->ota_write ? H->ota_write(rq->body, rq->body_len) : "设备不支持";
        if (w) { s_ota.on = false; cpy(s_ota_msg, sizeof s_ota_msg, w); if (H->ota_abort) H->ota_abort(); cJSON *ev = cJSON_CreateObject(); ota_status(ev, "failed"); kapi_emit("ota", ev); tk_set(tk_find(s_ota.tk), TK_FAIL, "internal", w); err(rs, 500, "internal", w, NULL); return; }
        s_ota.got += (uint32_t)rq->body_len; s_ota.t = NOW();
        if (s_ota.got == s_ota.size || (s_ota.got / 262144) != ((s_ota.got - rq->body_len) / 262144)) { cJSON *ev = cJSON_CreateObject(); ota_status(ev, "receiving"); kapi_emit("ota", ev); task_t *t = tk_find(s_ota.tk); if (t) { int pr = (int)((uint64_t)s_ota.got * 95 / s_ota.size); bool step = pr / 25 != t->prog / 25; t->prog = pr; if (step) tk_set(t, TK_RUNNING, NULL, NULL); } }
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "received", s_ota.got); rs_json(rs, 200, o); return;
    }
    if (!strcmp(p, "/api/v1/ota/commit")) {
        NEED("POST"); if (!s_ota.on) { err(rs, 404, "not_found", "没有进行中的 OTA", NULL); return; }
        if (!s_ota.confirmed) { err(rs, 409, "awaiting_confirm", "请先在 Kobi 上确认升级", NULL); return; }
        const char *w = s_ota.got != s_ota.size ? "大小不符" : H->ota_commit ? H->ota_commit() : "设备不支持";
        if (w) { s_ota.on = false; cpy(s_ota_msg, sizeof s_ota_msg, w); if (H->ota_abort) H->ota_abort(); cJSON *ev = cJSON_CreateObject(); ota_status(ev, "failed"); kapi_emit("ota", ev); tk_set(tk_find(s_ota.tk), TK_FAIL, "bad_value", w); err(rs, 400, "bad_value", w, "sha256"); return; }
        /* 成功与否由重启后的版本确认（hello.fw / info.health）：任务停在 running、进度 100 */
        task_t *t = tk_find(s_ota.tk); if (t) { t->prog = 100; cJSON_Delete(t->result); t->result = cJSON_CreateObject(); cJSON_AddTrueToObject(t->result, "rebooting"); cJSON_AddStringToObject(t->result, "version", s_ota.ver); tk_set(t, TK_RUNNING, NULL, NULL); }
        cJSON *o = cJSON_CreateObject(); ota_status(o, "rebooting"); kapi_emit("ota", cJSON_Duplicate(o, true)); tk_attach(o, t); rs_json(rs, 202, o); return;
    }
    if (!strcmp(p, "/api/v1/ota/abort")) { NEED("POST"); if (s_ota.on && H->ota_abort) H->ota_abort(); if (s_ota.on) tk_set(tk_find(s_ota.tk), TK_CANCEL, NULL, NULL); s_ota.on = false; cpy(s_ota_msg, sizeof s_ota_msg, "已取消"); rs_json(rs, 200, ok_obj()); return; }
    err(rs, 404, "not_found", "没有这个接口", NULL);
}

/* ====================================================================== r4.1：机身确认、定时维护、开机恢复 */
void kapi_confirm(const char *task_id, bool yes)
{
    task_t *t = tk_find(task_id);
    if (!H || !t || t->st != TK_AWAIT) return;
    if (!strcmp(t->kind, "tool")) { r42_tool_confirm(t, yes); return; }   /* r4.2：AI / App 的破坏性工具调用 */
    if (!strcmp(t->kind, "ota_install")) { if (yes) r42_ota_confirmed(t); else tk_set(t, TK_CANCEL, "cancelled", "已在设备上取消"); return; }   /* r4.2 设备拉取升级 */
    if (!yes) {
        tk_set(t, TK_CANCEL, "cancelled", "已在设备上取消");
        if (!strcmp(t->kind, "ota") && s_ota.on && !strcmp(s_ota.tk, t->id)) { if (H->ota_abort) H->ota_abort(); s_ota.on = false; cpy(s_ota_msg, sizeof s_ota_msg, "已在设备上取消"); }
        return;
    }
    if (!strcmp(t->kind, "factory_reset")) {
        tk_set(t, TK_RUNNING, NULL, NULL);   /* 尽力推送；结果在重启后由 hello.lastReset 核实 */
        if (H->factory_reset) H->factory_reset(); else tk_set(t, TK_FAIL, "internal", "设备不支持");
    } else if (!strcmp(t->kind, "clear_memory")) {
        cJSON *a = file_arr(3); if (!a) { tk_fail_item(t, "stars.json", s_cs[3].load == KAPI_CL_IO ? "io_error" : "data_corrupt", "读不出星星档"); tk_set(t, TK_FAIL, "data_corrupt", "读不出星星档，未清空"); return; }
        int n = cJSON_GetArraySize(a); cJSON_Delete(a);
        a = cJSON_CreateArray(); bool ok = coll_commit(3, a, true); cJSON_Delete(a);
        if (!ok) { tk_fail_item(t, "stars.json", "io_error", "写入失败"); tk_set(t, TK_FAIL, "io_error", "写入失败，星星未清空"); return; }
        cJSON *d = file_arr(4), *it; bool ch = false;
        cJSON_ArrayForEach(it, d) if (!cJSON_IsNull(cJSON_GetObjectItem(it, "starId"))) { cJSON_DeleteItemFromObject(it, "starId"); cJSON_AddNullToObject(it, "starId"); ch = true; }
        if (ch && !coll_commit(4, d, true)) tk_fail_item(t, "dreams.json", "io_error", "白日梦里的星星关联未清掉（读取时按 fromDreamId 推导，不影响显示）");
        cJSON_Delete(d);
        cJSON_Delete(t->result); t->result = cJSON_CreateObject(); cJSON_AddNumberToObject(t->result, "deleted", n);
        tk_set(t, TK_OK, NULL, NULL);
    } else if (!strcmp(t->kind, "ota")) {
        if (!s_ota.on || strcmp(s_ota.tk, t->id)) { tk_set(t, TK_FAIL, "not_found", "升级会话已结束"); return; }
        s_ota.confirmed = true; s_ota.t = NOW(); tk_set(t, TK_RUNNING, NULL, NULL);
        cJSON *ev = cJSON_CreateObject(); ota_status(ev, "receiving"); kapi_emit("ota", ev);
    }
}
static void tick_r41(int64_t now)
{
    ktools_tick();
    /* 等机身确认超时 → expired（收起确认框） */
    for (int i = 0; i < NTASK; i++) { task_t *t = &s_tk[i];
        if (t->id[0] && t->st == TK_AWAIT && t->deadline && now > t->deadline && strcmp(t->kind, "tool")) {   /* tool 任务由 ktools_tick 判超时 */
            tk_set(t, TK_EXPIRED, "timeout", "设备上 60 秒内没有确认");
            if (H->confirm_request) H->confirm_request(NULL, t->kind, NULL);
            if (!strcmp(t->kind, "ota") && s_ota.on && !strcmp(s_ota.tk, t->id)) { if (H->ota_abort) H->ota_abort(); s_ota.on = false; cpy(s_ota_msg, sizeof s_ota_msg, "确认超时"); }
        } }
    /* 配对码到期：收起浮层；配对窗口到期：关闭 */
    if (s_pair.on && now > s_pair.exp) { s_pair.on = false; if (H->show_pair_code) H->show_pair_code(NULL); }
    if (s_pwin_exp && now >= s_pwin_exp) { s_pwin_exp = 0; pwin_notify(); }
    /* 过期会话主动回收（评审 2·配套数据恢复）：手机开始后离开，不再等下一次上传才清理 */
    if (s_rs.on && now - s_rs.t > RS_IDLE_SEC) { tk_set(tk_find(s_rs.tk), TK_EXPIRED, "timeout", "5 分钟没有上传，已放弃"); rs_event("failed", "会话超时，已放弃"); rs_free(); }
    if (s_ota.on && now - s_ota.t > RS_IDLE_SEC && s_ota.confirmed) { if (H->ota_abort) H->ota_abort(); s_ota.on = false; cpy(s_ota_msg, sizeof s_ota_msg, "会话超时"); tk_set(tk_find(s_ota.tk), TK_EXPIRED, "timeout", "5 分钟没有上传，已放弃"); cJSON *ev = cJSON_CreateObject(); ota_status(ev, "failed"); kapi_emit("ota", ev); }
}
/* 开机：上次恢复中途掉电 → 按日志回滚到恢复前的一致版本，并留一个失败任务供 GET /restore 查看 */
static void rs_recover(void)
{
    char jp[256]; dpath(jp, sizeof jp, ".rs.jnl");
    char *js = kfs_read(jp, 64 * 1024, NULL, NULL);
    if (!js) { char bp[264]; snprintf(bp, sizeof bp, "%s.bak", jp); remove(bp); for (int i = 0; i < RS_MAXF; i++) { char pp[256]; rs_part(pp, sizeof pp, i); if (kfs_exists(pp)) remove(pp); } return; }
    cJSON *j = cJSON_Parse(js), *x; free(js);
    int n = cJSON_GetArraySize(cJSON_GetObjectItem(j, "files")); bool ok = true;
    for (int k = n - 1; k >= 0; k--) {
        x = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "files"), k);
        const char *nm = gstr(x, "n"); int i = (int)gnum(x, "i"); bool hd = cJSON_IsTrue(cJSON_GetObjectItem(x, "had"));
        if (!nm || !bk_name_ok(nm) || i < 0 || i >= RS_MAXF) continue;
        char tp[256], op[256], pp[256]; dpath(tp, sizeof tp, nm); rs_old(op, sizeof op, i); rs_part(pp, sizeof pp, i);
        if (kfs_exists(op)) { remove(tp); if (rename(op, tp) != 0) ok = false; }
        else if (!hd && !kfs_exists(pp)) remove(tp);   /* 恢复新加的文件（原来没有）：删掉 */
        remove(pp);
    }
    cJSON_Delete(j);
    if (ok) { remove(jp); char bp[264]; snprintf(bp, sizeof bp, "%s.bak", jp); remove(bp); }
    task_t *t = tk_new("restore"); tk_fail_item(t, "*", "interrupted", "恢复过程中断电或重启");
    t->result = cJSON_CreateObject(); cJSON_AddBoolToObject(t->result, "rolledBack", ok);
    t->st = TK_FAIL; cpy(t->code, sizeof t->code, "interrupted"); cpy(t->msg, sizeof t->msg, ok ? "上次恢复被中断，已回到恢复前的数据" : "上次恢复被中断，回滚未完成");
    cpy(s_rs_last_tk, sizeof s_rs_last_tk, t->id);
}

void kapi_handle(const kapi_req_t *rq, kapi_resp_t *rs)
{
    memset(rs, 0, sizeof *rs);
    if (!H) { err(rs, 500, "internal", "未初始化", NULL); return; }
    if (rq->body_len > KAPI_BODY_MAX) { err(rs, 413, "too_large", "请求体超过 512 KiB", NULL); return; }
    s_v12 = s_internal || (rq->proto && strcmp(rq->proto, "1.2") >= 0);   /* r4.2：X-Kobi-Proto: 1.2 才看得到新设置组 / 新预设 */
    s_v13 = s_internal || (rq->proto && strcmp(rq->proto, "1.3") >= 0);   /* r4.3 */
    route(rq, rs);
    s_v12 = s_v13 = true;
    if (!rs->body) { rs->body = strdup(""); rs->len = 0; if (!rs->body) rs->status = 500; }
}

void kapi_init(const kapi_host_t *h)
{
    H = h;
    kw_init(h->data_dir ? h->data_dir() : NULL);
    { uint8_t r[4]; kapi_rand(r, 4); snprintf(s_boot, sizeof s_boot, "%02x%02x%02x%02x", r[0], r[1], r[2], r[3]); }
    memset(s_tk, 0, sizeof s_tk); s_tkn = 0; s_pwin_exp = 0; s_lock_until = 0; memset(s_gfail, 0, sizeof s_gfail); s_last_tick_ts = 0;
    rs_recover();
    cli_load(); s_last_ncli = -1; cli_notify();
    s_rev = h->kv ? h->kv->get_i32("x_rev", 1) : 1; if (s_rev < 1) s_rev = 1;
    for (int i = 0; i < NC; i++) { cJSON_Delete(s_cs[i].meta); meta_load(i); }
    h->set->tz = KAPI_TZ_MIN[h->ext->tz_idx];
    s_v12 = s_v13 = true; cJSON_Delete(s_snap); s_snap = settings_json();
    for (int i = 0; i < NC; i++) kapi_touch(CD[i].name);
    r42_init();
}
