/* Kobi OS r4.1 纯逻辑：见 include/kobi_r41.h（主机测试 tests/test_r41.c） */
#include "kobi_r41.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* ====================================================================== 日程默认值 */
void sch_new_default(const struct tm *now, int sel_y, int sel_m, int sel_d, int lead, sch_ev_t *out)
{
    memset(out, 0, sizeof *out);
    int ty = now->tm_year + 1900, tm = now->tm_mon + 1, td = now->tm_mday;
    bool today = !sel_y || (sel_y == ty && sel_m == tm && sel_d == td);
    if (today) {
        /* 按完整时间加一小时：sch_min 是本地分钟序，跨午夜 / 月末 / 年末都由 sch_from_min 进位 */
        int64_t m = sch_min(ty, tm, td, now->tm_hour, 0) + 60;
        sch_from_min(m, &out->y, &out->m, &out->d, &out->hh, &out->mm);
    } else {
        out->y = sel_y; out->m = sel_m; out->d = sel_d; out->hh = (now->tm_hour + 1) % 24; out->mm = 0;
    }
    static const int OK[] = {0, 5, 10, 15, 30, 60};
    out->remind = 10; for (int i = 0; i < 6; i++) if (OK[i] == lead) out->remind = lead;
    out->repeat = 0; out->fired = -1;
}

/* ====================================================================== 作品排序 */
int arts_order(const cJSON *arts, int *idx, int max)
{
    int n = 0; const cJSON *o; int i = 0;
    double *ts = malloc(sizeof(double) * (max > 0 ? max : 1)); int *id = malloc(sizeof(int) * (max > 0 ? max : 1));
    if (!ts || !id) { free(ts); free(id); return 0; }
    cJSON_ArrayForEach(o, arts) {
        if (n >= max) break;
        const cJSON *t = cJSON_GetObjectItem(o, "ts"), *d = cJSON_GetObjectItem(o, "id");
        if (!cJSON_IsNumber(d)) { i++; continue; }
        idx[n] = i; ts[n] = cJSON_IsNumber(t) ? t->valuedouble : 0; id[n] = d->valueint; n++; i++;
    }
    for (int a = 1; a < n; a++) for (int b = a; b > 0 && (ts[b] > ts[b - 1] || (ts[b] == ts[b - 1] && id[b] > id[b - 1])); b--) {
        double x = ts[b]; ts[b] = ts[b - 1]; ts[b - 1] = x; int y = id[b]; id[b] = id[b - 1]; id[b - 1] = y; y = idx[b]; idx[b] = idx[b - 1]; idx[b - 1] = y;
    }
    free(ts); free(id); return n;
}

/* ====================================================================== 提炼记账 */
bool mx_should_auto(uint32_t sess, int n, const mx_mark_t *m, int min_new, int *from)
{
    int done = m && m->sess == sess ? m->upto : 0;
    if (done > n) done = 0;   /* 会话被清空重来 */
    if (from) *from = done;
    return n - done >= min_new;
}
void mx_on_result(mx_mark_t *m, uint32_t sess, int upto, int result)
{
    if (!m) return;
    if (result == MX_OK_ITEMS || result == MX_OK_EMPTY) { m->sess = sess; m->upto = upto; }
}
int mx_window_start(int from, int n, int max_msgs) { int s = n - max_msgs; return s > from ? s : from; }

/* ====================================================================== AI 自检 */
static void at_d(aitest_t *t, int i, const char *why) { snprintf(t->d[i], sizeof t->d[i], "%s", why ? why : ""); }
void aitest_start(aitest_t *t, int target)
{
    memset(t, 0, sizeof *t); t->running = true; t->target = target;
    t->st[0] = AT_RUN; t->st[1] = AT_WAIT; t->st[2] = AT_WAIT;
}
static void at_end(aitest_t *t)
{
    t->running = false; t->has_ok = true; t->ok = true;
    for (int i = 0; i < 3; i++) { if (t->st[i] == AT_RUN || t->st[i] == AT_WAIT) t->st[i] = AT_SKIP; if (t->st[i] == AT_FAIL) t->ok = false; }
}
void aitest_finish_chat(aitest_t *t, int err, const char *why)
{
    t->st[0] = AT_PASS; t->st[1] = AT_PASS; t->st[2] = AT_PASS;
    if (err == 1) { t->st[0] = AT_FAIL; at_d(t, 0, why); t->st[1] = t->st[2] = AT_SKIP; }
    else if (err == 2) { t->st[1] = AT_FAIL; at_d(t, 1, why); t->st[2] = AT_SKIP; }
    else if (err) { t->st[2] = AT_FAIL; at_d(t, 2, why); }
    at_end(t);
}
void aitest_finish_voice(aitest_t *t, int net, int stt, int tts, const char *why_stt, const char *why_tts)
{
    t->st[0] = net; t->st[1] = stt; t->st[2] = tts;
    if (net == AT_FAIL) { t->st[1] = t->st[2] = AT_SKIP; }
    if (stt == AT_FAIL) at_d(t, 1, why_stt);
    if (tts == AT_FAIL) at_d(t, 2, why_tts);
    at_end(t);
}
void aitest_abort(aitest_t *t, int step, const char *why)
{
    if (step < 0 || step > 2) step = 1;
    for (int i = 0; i < 3; i++) t->st[i] = i < step ? (t->st[i] == AT_RUN || t->st[i] == AT_WAIT ? AT_SKIP : t->st[i]) : i == step ? AT_FAIL : AT_SKIP;
    at_d(t, step, why);
    at_end(t);
}
cJSON *aitest_json(const aitest_t *t)
{
    static const char *const CN[] = {"联网", "服务鉴权", "模型存在"}, *const VN[] = {"联网", "语音识别", "语音合成"}, *const SN[] = {"wait", "run", "pass", "fail", "skip"};
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "running", t->running); cJSON_AddStringToObject(o, "target", t->target == AT_VOICE ? "voice" : "chat");
    if (t->has_ok && !t->running) cJSON_AddBoolToObject(o, "ok", t->ok); else cJSON_AddNullToObject(o, "ok");
    cJSON *a = cJSON_AddArrayToObject(o, "steps");
    for (int i = 0; i < 3; i++) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "n", t->target == AT_VOICE ? VN[i] : CN[i]); cJSON_AddStringToObject(x, "s", SN[t->st[i] >= 0 && t->st[i] < 5 ? t->st[i] : 0]); cJSON_AddStringToObject(x, "d", t->d[i]); cJSON_AddItemToArray(a, x); }
    return o;
}

/* ====================================================================== OTA 健康确认 */
void ota_health_decide(const hh_in_t *in, hh_out_t *out)
{
    memset(out, 0, sizeof *out);
    if (in->ui_age_ms > HH_UI_MAX_AGE_MS) {   /* 界面失去响应：不确认，重启（启动分区仍是待验证 → 引导程序回滚旧版本） */
        out->reboot = true; snprintf(out->reason, sizeof out->reason, "界面 %u 毫秒无响应，未确认新版本", (unsigned)in->ui_age_ms); return;
    }
    if (!in->data_mounted || !in->data_rw_ok) {   /* 数据区不可用：不确认、不强制重启（屏幕提示；下次重启回到旧版本） */
        snprintf(out->reason, sizeof out->reason, "%s，未确认新版本", !in->data_mounted ? "数据分区未挂载" : "数据分区不可写"); return;
    }
    out->confirm = true;   /* 可选传感器缺失只降级 */
    if (!in->imu_ok) out->degraded |= HH_DEG_IMU;
    if (!in->env_ok) out->degraded |= HH_DEG_ENV;
    if (!in->rtc_ok) out->degraded |= HH_DEG_RTC;
    if (!in->audio_ok) out->degraded |= HH_DEG_AUDIO;
    if (out->degraded) snprintf(out->reason, sizeof out->reason, "已确认（部分传感器不可用，降级运行）");
}

/* ====================================================================== 读请求体总时限 */
int kr_read_body(kr_recv_fn rf, void *ctx, kr_now_fn now_ms, char *buf, size_t len, uint32_t total_ms, int max_timeouts)
{
    size_t got = 0; int tmo = 0; uint32_t t0 = now_ms ? now_ms() : 0;
    while (got < len) {
        if (now_ms && now_ms() - t0 > total_ms) return -2;
        int n = rf(ctx, buf + got, len - got);
        if (n == KR_TIMEOUT) { if (++tmo > max_timeouts) return -2; continue; }
        if (n <= 0) return -1;
        tmo = 0; got += (size_t)n;
    }
    return (int)got;
}

/* ====================================================================== 跨线程调用生命周期 */
struct kcall { int refs; int state; void *payload; void (*free_fn)(void *); };   /* state: 0 排队 1 进行 2 完成 3 已取消 */
kcall_t *kcall_new(void *payload, void (*free_fn)(void *))
{
    kcall_t *c = calloc(1, sizeof *c); if (!c) return NULL;
    c->refs = 2; c->payload = payload; c->free_fn = free_fn; return c;
}
void *kcall_payload(kcall_t *c) { return c ? c->payload : NULL; }
bool kcall_begin(kcall_t *c)
{
    int want = 0;   /* 只有排队状态才能开始；已取消就不做（不碰请求线程的数据） */
    return __atomic_compare_exchange_n(&c->state, &want, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
void kcall_finish(kcall_t *c) { int want = 1; __atomic_compare_exchange_n(&c->state, &want, 2, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE); }
bool kcall_done(kcall_t *c) { return __atomic_load_n(&c->state, __ATOMIC_ACQUIRE) == 2; }
void kcall_cancel(kcall_t *c)
{
    int want = 0;   /* 还在排队 → 直接标取消；已在进行 → 让它做完（负载由引用计数保活，HTTP 侧不再读结果） */
    __atomic_compare_exchange_n(&c->state, &want, 3, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
void kcall_release(kcall_t *c)
{
    if (!c) return;
    if (__atomic_sub_fetch(&c->refs, 1, __ATOMIC_ACQ_REL) == 0) { if (c->free_fn) c->free_fn(c->payload); free(c); }
}
