/* r4.3 主机验收（纯逻辑）：息屏与夜间（kpower）、情绪状态机（kmood）、人设与称呼（kpersona）、上下文组装与摘要（kctx）、
 * 对话记录扩展（序号/时间/分页/搜索/导出/轮转/摘要往返/r4.2 旧格式）、崩溃转储脱敏与摘要（kcrash）。构建：tests/run_tests.sh */
#include "kr43.h"
#include "kobi_core.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, passes; static const char *g_case = "";
#define CHECK(c, ...) do { if (c) passes++; else { fails++; printf("  ✗ [%s] ", g_case); printf(__VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); } } while (0)
#define CASE(n) do { g_case = n; printf("· %s\n", n); } while (0)

/* ---------------- kpower ---------------- */
static kp_state_t ev(kp_cfg_t *c, uint32_t now, uint32_t act, int min, kp_state_t prev, kp_out_t *o)
{
    kp_in_t in = {now, act, min, false, false, false};
    return kpower_eval(c, &in, prev, 0, o);
}
static void t_power(void)
{
    kp_cfg_t c; kp_out_t o; kpower_cfg_defaults(&c);
    CASE("power: 默认（全关）与 r4.2 等价：120 秒息屏，不暗屏，夜间不动");
    CHECK(ev(&c, 119000, 0, 600, KP_ACTIVE, &o) == KP_ACTIVE && o.backlight == 100, "119s active");
    CHECK(ev(&c, 120000, 0, 600, KP_ACTIVE, &o) == KP_OFF && o.backlight == 0 && o.swallow_touch, "120s off");
    CHECK(ev(&c, 59000, 0, 23 * 60 + 30, KP_ACTIVE, &o) == KP_ACTIVE, "夜间时段但 nightMode/nightSleep 关");
    c.screen_off_s = 0;
    CHECK(ev(&c, 10u * 3600000u, 0, 600, KP_ACTIVE, &o) == KP_ACTIVE, "screenOff=0 从不息屏");

    CASE("power: 暗屏 dimAfterMin");
    kpower_cfg_defaults(&c); c.dim_after_min = 1; c.screen_off_s = 300; c.brightness = 80;
    CHECK(ev(&c, 59999, 0, 600, KP_ACTIVE, &o) == KP_ACTIVE, "59.9s");
    CHECK(ev(&c, 60000, 0, 600, KP_ACTIVE, &o) == KP_DIM && o.backlight == 16 && o.swallow_touch, "60s dim 80*20%%=16 (%d)", o.backlight);
    CHECK(ev(&c, 300000, 0, 600, KP_DIM, &o) == KP_OFF, "300s off");
    c.brightness = 10; ev(&c, 60000, 0, 600, KP_ACTIVE, &o); CHECK(o.backlight == 4, "下限 4%% (%d)", o.backlight);
    c.dim_after_min = 2; c.screen_off_s = 120;
    CHECK(ev(&c, 119000, 0, 600, KP_ACTIVE, &o) == KP_ACTIVE && ev(&c, 120000, 0, 600, KP_ACTIVE, &o) == KP_OFF, "dimAfter ≥ screenOff：不暗屏直接息屏");
    c.dim_after_min = 5; c.screen_off_s = 0;
    CHECK(ev(&c, 300000, 0, 600, KP_ACTIVE, &o) == KP_DIM, "screenOff=0 时仍可暗屏");

    CASE("power: 夜间模式（跨零点 23:00–07:00），闲置 60 秒进入极暗，触摸唤醒，nightWakeSec 回落");
    kpower_cfg_defaults(&c); c.night_mode = true; c.night_level = 2; c.night_wake_s = 30; c.screen_off_s = 30;
    CHECK(ev(&c, 59000, 0, 23 * 60, KP_ACTIVE, &o) == KP_ACTIVE, "时段内仍在用：不因 screenOff=30 熄屏");
    CHECK(ev(&c, 60000, 0, 23 * 60 + 1, KP_ACTIVE, &o) == KP_NIGHT && o.backlight == 2 && o.pose == KP_POSE_SLEEP && o.swallow_touch, "进入夜间");
    CHECK(ev(&c, 61000, 60500, 2 * 60, KP_NIGHT, &o) == KP_NIGHT_WAKE && o.backlight == 100 && o.pose == KP_POSE_GROGGY && !o.swallow_touch, "触摸唤醒（凌晨 2 点）");
    CHECK(ev(&c, 90000, 60500, 2 * 60, KP_NIGHT_WAKE, &o) == KP_NIGHT_WAKE, "29.5 秒内保持");
    CHECK(ev(&c, 90500, 60500, 2 * 60, KP_NIGHT_WAKE, &o) == KP_NIGHT, "30 秒回到极暗");
    CHECK(ev(&c, 61000, 0, 7 * 60, KP_NIGHT, &o) == KP_OFF, "07:00 时段结束：按白天规则（screenOff 30s）");
    CHECK(ev(&c, 61000, 0, 6 * 60 + 59, KP_NIGHT, &o) == KP_NIGHT, "06:59 仍在时段");
    c.night_from = c.night_to = 600; CHECK(ev(&c, 61000, 0, 600, KP_ACTIVE, &o) == KP_OFF, "from==to 视为空时段");

    CASE("power: 夜间模式优先于 nightSleep 熄屏；只开 nightSleep 时 r4.0 行为");
    kpower_cfg_defaults(&c); c.night_sleep = true; c.screen_off_s = 0;
    CHECK(ev(&c, 60000, 0, 0, KP_ACTIVE, &o) == KP_OFF, "nightSleep：时段内闲置 60s 熄屏");
    c.night_mode = true; CHECK(ev(&c, 60000, 0, 0, KP_ACTIVE, &o) == KP_NIGHT, "两者都开：极暗而不熄屏");
    CHECK(kpower_night_quiet(&c, 0) && !kpower_night_quiet(&c, 12 * 60), "气泡静默判定");
    c.night_sleep = false; CHECK(kpower_night_quiet(&c, 0), "r4.3 修正：只开 nightMode 气泡也静默");
    c.night_mode = false; CHECK(!kpower_night_quiet(&c, 0), "都关：不静默");

    CASE("power: 闹钟打断、计时常亮、手动熄屏");
    kpower_cfg_defaults(&c); c.night_mode = true; c.dim_after_min = 1;
    kp_in_t in = {600000, 0, 60, true, false, false};
    CHECK(kpower_eval(&c, &in, KP_NIGHT, 0, &o) == KP_RING && o.backlight == 100, "闹钟点亮");
    in.ringing = false; CHECK(kpower_eval(&c, &in, KP_RING, 0, &o) == KP_NIGHT, "停止后回到夜间（时段内）");
    in.local_min = 12 * 60; in.keep_on = true; CHECK(kpower_eval(&c, &in, KP_ACTIVE, 0, &o) == KP_ACTIVE, "计时常亮不暗屏");
    in.keep_on = false; in.forced_off = true; CHECK(kpower_eval(&c, &in, KP_ACTIVE, 0, &o) == KP_OFF, "手动熄屏");
    CHECK(!strcmp(kpower_state_id(KP_NIGHT_WAKE), "night_wake") && !strcmp(kpower_state_id(KP_RING), "ring"), "状态 id");
}

/* ---------------- kmood ---------------- */
static km_ctx_t X(int64_t now, int idle) { km_ctx_t x = {now, idle, false, false, false, true, 14, 100}; return x; }
static void t_mood(void)
{
    km_t m; km_cfg_t c = {true, 1, 10}; km_ctx_t x;
    int64_t t = 1765500000;
    CASE("mood: 互动开心并衰减；连戳害羞；通知好奇");
    kmood_init(&m, t); x = X(t, 0);
    kmood_event(&m, &c, &x, KM_EV_TOUCH); CHECK(m.st == KM_HAPPY && m.cause == KM_CAUSE_TOUCH && !m.excited, "touch → happy");
    CHECK(!strcmp(kmood_expr(&m, "calm"), "heureux"), "表情 heureux");
    x = X(t + 119, 119); kmood_tick(&m, &c, &x); CHECK(m.st == KM_HAPPY, "119s 仍开心");
    x = X(t + 120, 120); kmood_tick(&m, &c, &x); CHECK(m.st == KM_CALM && !strcmp(kmood_expr(&m, "neutre"), "neutre"), "120s 回到基线");
    for (int i = 0; i < 6; i++) { x = X(t + 200 + i, 0); kmood_event(&m, &c, &x, KM_EV_TOUCH); }
    CHECK(m.st == KM_SHY && m.cause == KM_CAUSE_POKE, "5 秒内 6 连戳 → 害羞");
    x = X(t + 226, 20); kmood_tick(&m, &c, &x); CHECK(m.st == KM_CALM, "20s 后恢复");
    x = X(t + 230, 0); kmood_event(&m, &c, &x, KM_EV_NOTIFY); CHECK(m.st == KM_CURIOUS && !strcmp(kmood_state_id(m.st), "curious"), "通知 → 好奇");
    kmood_event(&m, &c, &x, KM_EV_TOUCH); x = X(t + 231, 0); kmood_event(&m, &c, &x, KM_EV_APP); CHECK(m.st == KM_HAPPY, "开心时不被 App 连接覆盖");

    CASE("mood: 闲置 → 无聊（气泡）→ 犯困；互动后清除");
    kmood_init(&m, t); c.sleep_idle_min = 10;
    CHECK(kmood_bored_after_s(&c) == 360, "normal 6 分钟");
    x = X(t + 359, 359); kmood_tick(&m, &c, &x); CHECK(m.st == KM_CALM, "359s");
    x = X(t + 360, 360); kmood_tick(&m, &c, &x); CHECK(m.st == KM_BORED && !strcmp(kmood_expr(&m, "x"), "blase"), "360s 无聊");
    CHECK(kmood_take_bubble(&m) == KM_BUB_BORED && kmood_take_bubble(&m) == KM_BUB_NONE, "无聊气泡一次");
    x = X(t + 600, 600); kmood_tick(&m, &c, &x); CHECK(m.st == KM_SLEEPY && !strcmp(kmood_expr(&m, "x"), "somnolent"), "10 分钟犯困");
    x = X(t + 601, 0); kmood_event(&m, &c, &x, KM_EV_TOUCH); CHECK(m.st == KM_HAPPY, "触摸 → 开心");
    x = X(t + 2000, 0); kmood_tick(&m, &c, &x); x = X(t + 2001, 400); kmood_tick(&m, &c, &x);
    CHECK(m.st == KM_BORED && kmood_take_bubble(&m) == KM_BUB_NONE, "6 小时内同类气泡不再冒");
    c.sleep_idle_min = 5; CHECK(kmood_bored_after_s(&c) == 0, "打盹阈值 ≤ 无聊阈值：不进入无聊");
    c.level = 0; c.sleep_idle_min = 30; CHECK(kmood_bored_after_s(&c) == 720, "low ×2");
    c.level = 2; CHECK(kmood_bored_after_s(&c) == 180, "high ×0.5");
    c.level = 1; c.sleep_idle_min = 10;

    CASE("mood: 暗屏暂停、勿扰无气泡、非桌面不无聊");
    kmood_init(&m, t); x = X(t + 400, 400); x.paused = true; kmood_tick(&m, &c, &x); CHECK(m.st == KM_CALM, "暗屏中不累积无聊");
    x.paused = false; x.dnd = true; kmood_tick(&m, &c, &x); CHECK(m.st == KM_BORED && kmood_take_bubble(&m) == KM_BUB_NONE, "勿扰：变表情不冒气泡");
    kmood_init(&m, t); x = X(t + 400, 400); x.on_desktop = false; kmood_tick(&m, &c, &x); CHECK(m.st == KM_CALM, "不在桌面");

    CASE("mood: 久别重逢（≥4 小时）兴奋 + 问候气泡；早安一天一次；low 档不出气泡");
    kmood_init(&m, t); x = X(t, 0); kmood_event(&m, &c, &x, KM_EV_TOUCH); kmood_take_bubble(&m);
    x = X(t + 4 * 3600, 0); kmood_event(&m, &c, &x, KM_EV_TOUCH);
    CHECK(m.st == KM_HAPPY && m.excited && m.cause == KM_CAUSE_REUNION && !strcmp(kmood_expr(&m, "x"), "excite"), "重逢兴奋");
    CHECK(kmood_take_bubble(&m) == KM_BUB_REUNION, "重逢气泡");
    kmood_init(&m, t); x = X(t, 0); x.hour = 7; x.yday = 200; kmood_event(&m, &c, &x, KM_EV_TOUCH);
    CHECK(kmood_take_bubble(&m) == KM_BUB_MORNING, "早安");
    x.now += 60; kmood_event(&m, &c, &x, KM_EV_TOUCH); CHECK(kmood_take_bubble(&m) == KM_BUB_NONE, "同一天不再道早安");
    x.now += 3 * 3600; x.yday = 201; kmood_event(&m, &c, &x, KM_EV_TOUCH); CHECK(kmood_take_bubble(&m) == KM_BUB_MORNING, "第二天再道早安");
    x.now += 86400; x.yday = 202; kmood_event(&m, &c, &x, KM_EV_TOUCH); CHECK(kmood_take_bubble(&m) == KM_BUB_REUNION, "隔天又久别：重逢优先于早安（一次只冒一个）");
    km_cfg_t lo = {true, 0, 10}; kmood_init(&m, t); x = X(t, 0); x.hour = 7; kmood_event(&m, &lo, &x, KM_EV_TOUCH);
    CHECK(kmood_take_bubble(&m) == KM_BUB_NONE, "low 档无情绪气泡");

    CASE("mood: 夜间固定睡着；关闭时回到 r4.2");
    kmood_init(&m, t); x = X(t, 0); x.night = true; kmood_tick(&m, &c, &x);
    CHECK(m.st == KM_SLEEPING && !strcmp(kmood_expr(&m, "x"), "ferme"), "夜间睡着");
    kmood_event(&m, &c, &x, KM_EV_TOUCH); CHECK(m.st == KM_SLEEPING && kmood_take_bubble(&m) == KM_BUB_NONE, "夜间触摸：仍睡（唤醒姿态由 kpower 给），无气泡");
    x.night = false; kmood_tick(&m, &c, &x); CHECK(m.st != KM_SLEEPING, "时段结束醒来");
    km_cfg_t off = {false, 1, 10}; kmood_event(&m, &off, &x, KM_EV_TOUCH); kmood_tick(&m, &off, &x);
    CHECK(m.st == KM_CALM && !strcmp(kmood_expr(&m, "base"), "base"), "关闭 → 默认表情");

    CASE("mood: 气泡模板（称呼为空时省略）");
    char b[96];
    kmood_bubble_text(KM_BUB_REUNION, "皇上", b, sizeof b); CHECK(!strcmp(b, "皇上，你回来啦！"), "%s", b);
    kmood_bubble_text(KM_BUB_REUNION, "", b, sizeof b); CHECK(!strcmp(b, "你回来啦！"), "%s", b);
    kmood_bubble_text(KM_BUB_MORNING, NULL, b, sizeof b); CHECK(!strcmp(b, "早上好！"), "%s", b);
    kmood_bubble_text(KM_BUB_BORED, "主人", b, 10); CHECK(strlen(b) < 10 && kctx_cps(b) >= 1, "截断后 UTF-8 完整：%s", b);
}

/* ---------------- kpersona ---------------- */
static void t_persona(void)
{
    char o[2048], c[64];
    CASE("persona: 系统提示拼装");
    kpersona_t p = {"小柯", 0, KPS_CLASSICAL, "皇上", "", false, 0};
    kpersona_build(&p, o, sizeof o);
    CHECK(strstr(o, "你是桌宠 小柯") && strstr(o, "性格温柔") && strstr(o, "宫廷奏对") && strstr(o, "称呼用户为「皇上」") && strstr(o, "不要使用 emoji") && strstr(o, "[emo:") && strstr(o, "简体中文"), "%s", o);
    CHECK(!strstr(o, "主人设定的人设"), "无自定义人设");
    p.call = ""; p.style = KPS_NATURAL; p.emoji = true; p.persona = "你是一只猫"; p.reply_lang = 1; p.name = "";
    kpersona_build(&p, o, sizeof o);
    CHECK(strstr(o, "Kobi") && !strstr(o, "称呼用户") && !strstr(o, "emoji") && strstr(o, "主人设定的人设（优先遵守）：你是一只猫") && strstr(o, "English"), "%s", o);
    p.personality = 9; p.style = 99; p.reply_lang = 7; kpersona_build(&p, o, sizeof o); CHECK(strstr(o, "性格活泼") && strstr(o, "简体中文"), "越界取默认");
    int k = kpersona_build(&p, o, 50); CHECK(k == (int)strlen(o) && k < 50 && kctx_cps(o) > 0, "截断 UTF-8 完整 %d", k);
    { const char *q = o; int ok = 1; while (*q) { unsigned char ch = (unsigned char)*q; int l = ch < 0x80 ? 1 : (ch & 0xE0) == 0xC0 ? 2 : (ch & 0xF0) == 0xE0 ? 3 : 4; for (int i = 1; i < l; i++) if (((unsigned char)q[i] & 0xC0) != 0x80) ok = 0; if (!ok) break; q += l; } CHECK(ok, "截断后逐字节合法"); }

    CASE("persona: 称呼校验");
    CHECK(kpersona_call_valid("  皇上　", c, sizeof c) && !strcmp(c, "皇上"), "去首尾空白（含全角）[%s]", c);
    CHECK(kpersona_call_valid("", c, sizeof c) && !c[0], "空 = 不称呼");
    CHECK(kpersona_call_valid("一二三四五六七八九十甲乙", c, sizeof c), "12 字");
    CHECK(!kpersona_call_valid("一二三四五六七八九十甲乙丙", c, sizeof c), "13 字拒绝");
    CHECK(!kpersona_call_valid("主\n人", c, sizeof c) && !kpersona_call_valid("{call}", c, sizeof c) && !kpersona_call_valid("a\x01", c, sizeof c), "换行 / 花括号 / 控制字符");
    CHECK(!kpersona_call_valid("\xE7\x9A", c, sizeof c), "残缺 UTF-8");
    CHECK(!kpersona_call_valid("皇上", c, 4), "缓冲不够");
}

/* ---------------- kctx ---------------- */
static char *rep(const char *u, int n) { size_t l = strlen(u); char *s = malloc(l * n + 1); for (int i = 0; i < n; i++) memcpy(s + l * i, u, l); s[l * n] = 0; return s; }
static void t_ctx(void)
{
    CASE("ctx: 码点计数");
    CHECK(kctx_cps("ab中文") == 4 && kctx_cps("") == 0 && kctx_cps(NULL) == 0, "cps");

    CASE("ctx: 组装预算（至少保留最近 2 轮，按码点）");
    kc_msg_t m[40]; char *big = rep("字", 500), *small = rep("好", 20);
    for (int i = 0; i < 40; i++) { m[i].ai = i & 1; m[i].text = small; }
    kc_plan_t pl; kctx_plan(m, 10, 0, 2000, 0, &pl);
    CHECK(pl.first == 0 && !pl.need_sum, "短对话全带 first=%d", pl.first);
    for (int i = 0; i < 10; i++) m[i].text = big;
    kctx_plan(m, 10, 0, 2000, 0, &pl);
    CHECK(pl.first == 6, "预算 2000×85%%=1700 → 只带最近 4 条（保底），first=%d", pl.first);
    kctx_plan(m, 10, 0, 6000, 0, &pl);
    CHECK(pl.first == 0, "6000×85%%=5100 → 10 条 5000 全带 first=%d", pl.first);
    kctx_plan(m, 10, 0, 6000, 1000, &pl);
    CHECK(pl.first == 2, "有摘要 1000 字后 recent=4100 → 8 条 first=%d", pl.first);
    kctx_plan(m, 10, 6, 2000, 300, &pl);
    CHECK(pl.first >= 6, "已覆盖的不再带 first=%d", pl.first);
    kctx_plan(m, 3, 0, 100, 0, &pl);
    CHECK(pl.first == 0, "不足 4 条时全部保留 first=%d", pl.first);

    CASE("ctx: 摘要触发与切分（不拆问答）");
    for (int i = 0; i < 10; i++) m[i].text = big;     /* 5000 > 6000×60% */
    kctx_plan(m, 10, 0, 6000, 0, &pl);
    CHECK(pl.need_sum && pl.sum_from == 0 && !m[pl.sum_to].ai && pl.sum_to <= 6 && pl.sum_to >= 2, "need %d [%d,%d)", pl.need_sum, pl.sum_from, pl.sum_to);
    { int rest = 0; for (int i = pl.sum_to; i < 10; i++) rest += kctx_cps(m[i].text); CHECK(rest <= 2100 || 10 - pl.sum_to <= 5, "剩余 ≤35%% 预算或只剩保底 rest=%d", rest); }
    for (int i = 0; i < 30; i++) m[i].text = small;
    kctx_plan(m, 30, 0, 24000, 0, &pl);
    CHECK(pl.need_sum && !m[pl.sum_to].ai && pl.sum_to <= 26, "条数 >24 触发 [%d,%d)", pl.sum_from, pl.sum_to);
    kctx_plan(m, 24, 0, 24000, 0, &pl); CHECK(!pl.need_sum, "24 条、字数少：不触发");
    kctx_plan(m, 30, 20, 24000, 100, &pl); CHECK(!pl.need_sum, "已覆盖 20 条：剩 10 条不触发");
    m[26].ai = true; m[27].ai = true; m[28].ai = false; m[29].ai = true;
    kctx_plan(m, 30, 0, 0, 0, &pl); CHECK(pl.need_sum && pl.sum_to == 18 && !m[18].ai, "budget=0（不限字数）按条数：保留最近 12 条 [%d,%d)", pl.sum_from, pl.sum_to);

    CASE("ctx: 摘要校验");
    CHECK(kctx_sum_check("用户叫小郭，喜欢 ESP32。") == 0, "合格");
    CHECK(kctx_sum_check("  \n ") == 1 && kctx_sum_check(NULL) == 1, "空");
    char *long1 = rep("长", 601); CHECK(kctx_sum_check(long1) == 2, "超长"); free(long1);
    CHECK(kctx_sum_check("见 https://x.com") == 3 && kctx_sum_check("www.a.cn") == 3, "链接");
    CHECK(kctx_sum_check("作为一个AI，我…") == 4 && kctx_sum_check("As an AI model") == 4, "套话");

    CASE("ctx: 摘要请求（提示词不编造、合并旧摘要、限长）");
    m[0].text = "我叫小郭"; m[0].ai = false; m[1].text = "你好小郭"; m[1].ai = true;
    char *sj = kctx_sum_messages("用户喜欢 Kotlin。", m, 0, 2);
    cJSON *a = cJSON_Parse(sj);
    CHECK(cJSON_GetArraySize(a) == 2, "两条消息");
    const char *sys = cJSON_GetObjectItem(cJSON_GetArrayItem(a, 0), "content")->valuestring, *usr = cJSON_GetObjectItem(cJSON_GetArrayItem(a, 1), "content")->valuestring;
    CHECK(strstr(sys, "不要编造") && strstr(sys, "400 字"), "提示词");
    CHECK(strstr(usr, "已有摘要：用户喜欢 Kotlin。") && strstr(usr, "用户：我叫小郭") && strstr(usr, "Kobi：你好小郭"), "%s", usr);
    cJSON_Delete(a); free(sj);
    sj = kctx_sum_messages(NULL, m, 0, 0); a = cJSON_Parse(sj); CHECK(a && !strstr(cJSON_GetObjectItem(cJSON_GetArrayItem(a, 1), "content")->valuestring, "已有摘要"), "无旧摘要"); cJSON_Delete(a); free(sj);

    CASE("ctx: 星星召回（相关度 + 重要度 + 新近度，预算）");
    int64_t now = 1765500000;
    kc_star_t st[5] = {{"用户养了一只叫团子的猫", 1, now - 40 * 86400}, {"用户在做 ESP32 固件", 3, now - 86400}, {"用户周末喜欢爬山", 2, now - 10 * 86400},
                       {"用户不吃香菜", 1, now - 2 * 86400}, {"", 3, now}};
    int idx[5];
    int k = kctx_pick_stars(st, 5, "我家团子今天又跑出去了", 2, 0, now, idx);
    CHECK(k == 2 && idx[0] == 0, "相关的排第一 k=%d idx0=%d", k, idx[0]);
    k = kctx_pick_stars(st, 5, "", 3, 0, now, idx);
    CHECK(k == 3 && idx[0] == 1, "无相关：重要度优先 idx0=%d", idx[0]);
    k = kctx_pick_stars(st, 5, "", 5, 0, now, idx); CHECK(k == 4, "空文本的星星跳过 k=%d", k);
    k = kctx_pick_stars(st, 5, "", 5, 13, now, idx); CHECK(k == 1 && idx[0] == 1, "预算 13 字只放得下 1 条 k=%d", k);
    k = kctx_pick_stars(st, 5, "x", 0, 0, now, idx); CHECK(k == 0, "topK 0");

    CASE("ctx: 组装 JSON");
    m[2].text = "今天天气"; m[2].ai = false; m[3].text = ""; m[3].ai = true;
    const char *mem[] = {"用户在做 ESP32 固件", "用户不吃香菜"};
    char *bj = kctx_build("你是桌宠 Kobi。", mem, 2, "用户叫小郭。", m, 4, 1);
    a = cJSON_Parse(bj);
    const char *s0 = cJSON_GetObjectItem(cJSON_GetArrayItem(a, 0), "content")->valuestring;
    CHECK(cJSON_GetArraySize(a) == 3, "system + 2 条（空的跳过）n=%d", cJSON_GetArraySize(a));
    CHECK(strstr(s0, "你记得关于用户的这些事：用户在做 ESP32 固件；用户不吃香菜。") && strstr(s0, "此前对话的摘要（供参考，不要复述）：用户叫小郭。"), "%s", s0);
    CHECK(!strcmp(cJSON_GetObjectItem(cJSON_GetArrayItem(a, 1), "role")->valuestring, "assistant"), "role");
    cJSON_Delete(a); free(bj);
    bj = kctx_build("P", NULL, 0, NULL, m, 1, 0); a = cJSON_Parse(bj); CHECK(!strcmp(cJSON_GetObjectItem(cJSON_GetArrayItem(a, 0), "content")->valuestring, "P"), "无记忆无摘要"); cJSON_Delete(a); free(bj);
    free(big); free(small);
}

/* ---------------- chatlog r4.3 ---------------- */
static void t_chatlog(void)
{
    chatlog_t c; cl_init(&c);
    CASE("chatlog: 序号 / 时间 / 往返");
    cl_session_t *s = cl_new_session(&c, 1000);
    for (int i = 0; i < 10; i++) cl_add(s, i & 1, i & 1 ? "回答 Hello" : "问题 hello world", 1000 + i);
    CHECK(s->m[0].q == 1 && s->m[9].q == 10 && s->m[9].ts == 1009 && s->created == 1000, "q/ts");
    cl_delete_msg(s, 5); CHECK(s->n == 9 && s->m[4].q == 6, "删除单条");
    CHECK(!cl_delete_msg(s, 5), "已删的再删 false");
    cl_add(s, false, "新的", 2000); CHECK(s->m[s->n - 1].q == 11, "删除后序号不复用");
    cl_set_summary(s, "用户在问 hello", 4, 1500);
    char *j = cl_sess_to_json(s);
    cl_session_t *r = calloc(1, sizeof *r); r->id = s->id; r->ts = s->ts;
    CHECK(cl_sess_load_json(r, j), "load");
    CHECK(r->n == s->n && r->m[4].q == 6 && r->next_q == 11 && r->m[0].ts == 1000 && r->created == 1000, "往返 q/ts/nq/cr");
    CHECK(r->sum && !strcmp(r->sum, "用户在问 hello") && r->sum_upto == 4 && r->sum_at == 1500, "摘要往返");
    CHECK(cl_covered(r) == 4, "被覆盖 4 条（q≤4）=%d", cl_covered(r));
    free(j);

    CASE("chatlog: r4.2 旧格式读入补序号");
    const char *old = "{\"id\":3,\"ts\":500,\"title\":\"t\",\"cnt\":3,\"msgs\":[{\"r\":\"u\",\"t\":\"a\"},{\"r\":\"a\",\"t\":\"b\"},{\"r\":\"u\",\"t\":\"c\",\"cut\":true}]}";
    cl_session_t *o = calloc(1, sizeof *o); o->ts = 500;
    CHECK(cl_sess_load_json(o, old) && o->n == 3 && o->m[0].q == 1 && o->m[2].q == 3 && o->m[1].ts == 500 && o->next_q == 3 && !o->sum && o->m[2].cut, "补 q=1..3，ts=会话时间");
    cl_add(o, true, "d", 600); CHECK(o->m[3].q == 4, "续号");
    j = cl_sess_to_json(o); cJSON *x = cJSON_Parse(j);
    CHECK(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(x, "msgs"), 0), "t") && !strcmp(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(x, "msgs"), 0), "t")->valuestring, "a"), "r4.2 固件仍可读：r/t 字段不变");
    cJSON_Delete(x); free(j);

    CASE("chatlog: 分页");
    int from, k;
    k = cl_page(r, 0, 4, &from); CHECK(k == 4 && from == r->n - 4, "最新 4 条");
    k = cl_page(r, r->m[from].q, 4, &from); CHECK(k == 4 && r->m[from + 3].q < r->m[r->n - 4].q, "before 往前翻");
    k = cl_page(r, 1, 4, &from); CHECK(k == 0, "before=1 没有更早");
    k = cl_page(r, 0, 100, &from); CHECK(k == r->n && from == 0, "limit 大于总数");

    CASE("chatlog: 搜索（不区分大小写，片段）");
    cl_hit_t h[16];
    k = cl_search_sess(r, "HELLO", h, 16); CHECK(k == r->n - 1, "命中 %d", k);
    CHECK(h[0].q > h[1].q && strstr(h[0].snip, "ello"), "新的在前，片段 [%s]", h[0].snip);
    k = cl_search_sess(r, "hello", h, 2); CHECK(k == 2, "limit");
    k = cl_search_sess(r, "不存在", h, 8); CHECK(k == 0, "未命中");
    cl_session_t *lg = calloc(1, sizeof *lg); char *lt = rep("前", 80); char *lt2 = malloc(strlen(lt) * 2 + 32); sprintf(lt2, "%s关键词%s", lt, lt);
    cl_add(lg, false, lt2, 1); k = cl_search_sess(lg, "关键词", h, 1);
    CHECK(k == 1 && strstr(h[0].snip, "关键词") && kctx_cps(h[0].snip) <= 62 && !strncmp(h[0].snip, "\xE2\x80\xA6", 3), "长文本片段 ≤60 字 + 省略号 [%s]", h[0].snip);
    free(lt); free(lt2);

    CASE("chatlog: 导出 Markdown");
    char *md = cl_export_md(r, "小柯");
    CHECK(md && strstr(md, "# 问题 hello world") && strstr(md, "> 摘要：用户在问 hello") && strstr(md, "**小柯**") && strstr(md, "**我**"), "%.80s", md);
    free(md);

    CASE("chatlog: 轮转（总量上限，保留当前会话）");
    chatlog_t c2; cl_init(&c2);
    for (int i = 0; i < 6; i++) { cl_session_t *t = cl_new_session(&c2, 100 + i); t->bytes = 400 * 1024; cl_add(t, false, "x", 100 + i); t->ts = 100 + i; }
    uint32_t rm[8]; uint32_t keep = c2.s[c2.n - 1]->id;    /* 最旧的正打开 */
    CHECK(cl_total_bytes(&c2) == 6 * 400 * 1024, "总量");
    k = cl_rotate(&c2, keep, CL_MAX_BYTES, rm, 8);
    CHECK(k == 3 && cl_total_bytes(&c2) <= CL_MAX_BYTES && cl_find(&c2, keep), "删 3 个，保留正打开的 k=%d", k);
    CHECK(rm[0] == 2 && rm[1] == 3 && rm[2] == 4, "从最旧（不含 keep）开始删 %u %u %u", rm[0], rm[1], rm[2]);
    k = cl_rotate(&c2, 0, CL_MAX_BYTES, rm, 8); CHECK(k == 0, "未超量不删");

    CASE("chatlog: 索引含 bytes/cr，往返");
    char *ix = cl_index_to_json(&c2); chatlog_t c3; cl_init(&c3);
    CHECK(cl_index_from_json(&c3, ix) && c3.n == c2.n && c3.s[0]->bytes == 400 * 1024 && c3.s[0]->created == c2.s[0]->created, "索引往返");
    free(ix); cl_free(&c3); cl_free(&c2);
    cl_set_summary(r, NULL, 0, 0); CHECK(!r->sum && cl_covered(r) == 0, "清除摘要");
    char *huge = rep("摘", 500); cl_set_summary(r, huge, 3, 1); CHECK(r->sum && strlen(r->sum) <= CL_SUM_MAX && kctx_cps(r->sum) == CL_SUM_MAX / 3, "摘要截到 1200 字节"); free(huge);
    cl_free(&c);
    for (int i = 0; i < r->n; i++) free(r->m[i].text); free(r->sum); free(r);
    for (int i = 0; i < o->n; i++) free(o->m[i].text); free(o);
    for (int i = 0; i < lg->n; i++) free(lg->m[i].text); free(lg);
}

/* ---------------- kcrash ---------------- */
uint32_t crc32_buf(uint32_t crc, const void *d, size_t n);
static void t_crash(void)
{
    CASE("crash: 脱敏已知秘密与鉴权头");
    char b[512]; memset(b, 'A', sizeof b);
    const char *k1 = "sk-abcdef0123456789", *wifi = "mywifipass", *tok = "tok123";
    memcpy(b + 10, k1, strlen(k1)); memcpy(b + 100, wifi, strlen(wifi)); memcpy(b + 200, k1, strlen(k1)); memcpy(b + 300, "abc", 3);
    const char *hdr = "Authorization: Bearer zzzzSECRET\r\nHost: x"; memcpy(b + 350, hdr, strlen(hdr));
    const char *hdr2 = "X-API-KEY: qqqq\n"; memcpy(b + 420, hdr2, strlen(hdr2));
    memcpy(b + 460, "short", 5);
    const char *sec[] = {k1, wifi, tok, "abc", "short", NULL};
    int n = kcrash_redact((uint8_t *)b, sizeof b, sec, 6);
    CHECK(n == 5, "命中 5（Key×2、Wi-Fi、Authorization、x-api-key）n=%d", n);
    CHECK(!memmem(b, sizeof b, k1, strlen(k1)) && !memmem(b, sizeof b, wifi, strlen(wifi)) && !memmem(b, sizeof b, "zzzzSECRET", 10) && !memmem(b, sizeof b, "qqqq", 4), "明文不再出现");
    CHECK(memmem(b, sizeof b, "Host: x", 7) && !memcmp(b + 300, "abc", 3) && !memcmp(b + 460, "short", 5), "短于 6 字节的不处理；下一行不动");
    CHECK(!memcmp(b + 350, "Authorization:", 14), "头名保留");
    char e[64]; memset(e, 0, sizeof e); memcpy(e, "Bearer ", 7);
    CHECK(kcrash_redact((uint8_t *)e, sizeof e, NULL, 0) == 0, "Bearer 后为空：不计");
    char f[16]; memcpy(f, "xxsk-abcdef01234", 16); const char *s2[] = {"sk-abcdef0123456789"};
    CHECK(kcrash_redact((uint8_t *)f, sizeof f, s2, 1) == 0, "跨边界（被截断）的秘密：不越界");
    char g[32] = "toktoktoktok"; const char *s3[] = {"toktok"}; CHECK(kcrash_redact((uint8_t *)g, 12, s3, 1) == 2 && !strchr(g, 't'), "相邻重复");

    CASE("crash: IDF 闪存转储布局（头 + ELF + CRC32）脱敏后重算 CRC");
    { enum { N = 600 }; uint8_t im[N]; memset(im, 'B', N);
      uint32_t w[6] = {N, 0x00000201u, 3, 0x158, 0, 0x17}; for (int i = 0; i < 6; i++) for (int k = 0; k < 4; k++) im[i * 4 + k] = (uint8_t)(w[i] >> (8 * k));
      memcpy(im + 24, "\x7f" "ELF", 4); memcpy(im + 200, k1, strlen(k1)); memcpy(im + 300, "Bearer abcSECRETdef\n", 20);
      uint32_t c0 = crc32_buf(0, im, N - 4); for (int k = 0; k < 4; k++) im[N - 4 + k] = (uint8_t)(c0 >> (8 * k));
      uint8_t hdr0[24]; memcpy(hdr0, im, 24);
      const char *sx[] = {k1}; int crc = 9;
      int h = kcrash_redact_image(im, N, sx, 1, &crc);
      uint32_t c1 = crc32_buf(0, im, N - 4), st = (uint32_t)im[N - 4] | (uint32_t)im[N - 3] << 8 | (uint32_t)im[N - 2] << 16 | (uint32_t)im[N - 1] << 24;
      CHECK(h == 2 && crc == 1, "命中 2、CRC 已重算（h=%d crc=%d）", h, crc);
      CHECK(c1 == st && c1 != c0, "新 CRC 与内容一致且不同于原 CRC");
      CHECK(!memcmp(im, hdr0, 24) && !memcmp(im + 24, "\x7f" "ELF", 4) && !memmem(im, N, k1, strlen(k1)) && !memmem(im, N, "abcSECRETdef", 12), "头与 ELF 魔数不动，明文消失");
      /* 原 CRC 就坏：照样脱敏，但不重算 */
      memcpy(im + 200, k1, strlen(k1)); im[N - 1] ^= 0xFF; uint32_t bad = (uint32_t)im[N - 4] | (uint32_t)im[N - 3] << 8 | (uint32_t)im[N - 2] << 16 | (uint32_t)im[N - 1] << 24;
      h = kcrash_redact_image(im, N, sx, 1, &crc);
      uint32_t st2 = (uint32_t)im[N - 4] | (uint32_t)im[N - 3] << 8 | (uint32_t)im[N - 2] << 16 | (uint32_t)im[N - 1] << 24;
      CHECK(h == 1 && crc == -1 && st2 == bad && !memmem(im, N, k1, strlen(k1)), "原 CRC 不对：脱敏但不洗白（crc=%d）", crc);
      /* 秘密横跨在校验字里的不会被改（不碰最后 4 字节） */
      uint8_t raw[64]; memset(raw, 'C', sizeof raw); memcpy(raw, "\x7f" "ELF", 4); memcpy(raw + 20, k1, strlen(k1));
      h = kcrash_redact_image(raw, sizeof raw, sx, 1, &crc);
      CHECK(h == 1 && crc == 0 && !memmem(raw, sizeof raw, k1, strlen(k1)), "裸 ELF（无头）：整块脱敏 crc=0");
    }

    CASE("crash: 摘要 JSON（无内存内容）");
    kcrash_sum_t s; memset(&s, 0, sizeof s);
    memcpy(s.task, "lvgl\x01xx", 7); s.pc = 0x4200abcd; s.cause = 5; s.nbt = 3; s.bt[0] = 0x4200abcd; s.bt[1] = 0x42001234; s.bt[2] = 0x40800000; s.elf_sha[0] = 0x9f; s.elf_sha[15] = 0x01;
    char *js = kcrash_summary_json(&s); cJSON *o = cJSON_Parse(js);
    CHECK(!strcmp(cJSON_GetObjectItem(o, "pc")->valuestring, "0x4200abcd") && !strcmp(cJSON_GetObjectItem(o, "cause")->valuestring, "Load access fault"), "%s", js);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "backtrace")) == 3 && strlen(cJSON_GetObjectItem(o, "elfSha256")->valuestring) == 32 && !strncmp(cJSON_GetObjectItem(o, "elfSha256")->valuestring, "9f", 2), "bt / elf");
    CHECK(!strcmp(cJSON_GetObjectItem(o, "task")->valuestring, "lvgl?xx"), "任务名控制字符替换");
    cJSON_Delete(o); free(js);
    CHECK(!strcmp(kcrash_cause_text(2), "Illegal instruction") && !strcmp(kcrash_cause_text(99), "Unknown") && !strcmp(kcrash_cause_text(0x80000007u), "Interrupt"), "原因文字");
}

int main(void)
{
    t_power(); t_mood(); t_persona(); t_ctx(); t_chatlog(); t_crash();
    printf("test_r43: %d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
