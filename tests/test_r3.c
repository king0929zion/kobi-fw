/* r3 主机回归：每个 TEST 名字在 docs/REVIEW-r3.md 中引用。运行：tests/run_tests.sh */
#include "kobi_core.h"
#include "kobi_calc.h"
#include "kobi_r3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <sys/stat.h>

static int pass, fail, ntest;
static const char *cur;
#define CHECK(c) do { if (c) pass++; else { fail++; printf("FAIL [%s] %s:%d  %s\n", cur, __FILE__, __LINE__, #c); } } while (0)
#define TEST(name) static void name(void)
#define RUN(name) do { cur = #name; ntest++; if (getenv("R3V")) printf("== %s\n", #name); name(); } while (0)
#define DIR "build-host/r3data"

static char got[200000]; static size_t got_n;
static void on_d(const char *d, void *ud) { (void)ud; size_t l = strlen(d); memcpy(got + got_n, d, l); got_n += l; got[got_n] = 0; }
static void feed_chunks(sse_parser_t *p, const char *s, size_t step) { size_t n = strlen(s); for (size_t i = 0; i < n; i += step) sse_feed(p, s + i, n - i < step ? n - i : step, on_d, NULL); }
static char *sse_event(const char *content, bool finish)
{
    size_t n = strlen(content);
    char *b = malloc(n + 256);
    sprintf(b, "data: {\"choices\":[{\"delta\":{\"content\":\"%s\"},\"finish_reason\":%s}]}\n\n", content, finish ? "\"stop\"" : "null");
    return b;
}

/* ---------- 第 1 节 ---------- */
TEST(t1_sse_long_event_128B_chunks)
{
    char *body = malloc(2101); memset(body, 'a', 2100); body[2100] = 0;
    char *ev = sse_event(body, false);
    sse_parser_t p; sse_init(&p); got_n = 0; got[0] = 0;
    feed_chunks(&p, ev, 128); feed_chunks(&p, "data: [DONE]\n\n", 128);
    CHECK(got_n == 2100);                                   /* r2 交付 0 */
    CHECK(sse_end_status(&p) == SSE_END_OK);
    sse_free(&p); free(ev);
    /* 20 字节短事件 */
    ev = sse_event("01234567890123456789", true); sse_init(&p); got_n = 0; feed_chunks(&p, ev, 128);
    CHECK(got_n == 20 && sse_end_status(&p) == SSE_END_OK);   /* 只有 finish_reason、没有 [DONE] 的兼容服务不误报 */
    sse_free(&p); free(ev);
    /* 跨块中文（每 7 字节切一刀，必然切进汉字中间） */
    ev = sse_event("你好，今天上海阴转小雨，最高十七度。", false); sse_init(&p); got_n = 0; feed_chunks(&p, ev, 7);
    CHECK(!strcmp(got, "你好，今天上海阴转小雨，最高十七度。"));
    CHECK(sse_end_status(&p) == SSE_END_CUT);                /* 没有结束标记：判为中断 */
    sse_free(&p); free(ev);
    /* 超预算：明确报错，不静默丢 */
    body = realloc(body, 70001); memset(body, 'b', 70000); body[70000] = 0;
    ev = sse_event(body, false); sse_init(&p); got_n = 0; feed_chunks(&p, ev, 512); feed_chunks(&p, "data: [DONE]\n", 64);
    CHECK(got_n == 0 && p.overflow && sse_end_status(&p) == SSE_END_OVERFLOW);
    sse_free(&p); free(ev); free(body);
    /* 仅思考内容 */
    sse_init(&p); got_n = 0; feed_chunks(&p, "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"嗯\"}}]}\n", 16);
    CHECK(p.n_reasoning == 1 && p.n_content == 0);
    sse_free(&p);
    /* 服务端错误事件 */
    sse_init(&p); feed_chunks(&p, "data: {\"error\":{\"message\":\"x\"}}\n", 9); CHECK(sse_end_status(&p) == SSE_END_API_ERROR); sse_free(&p);
}
TEST(t1_wifi_reconnect_backoff)
{
    wr_t w; wr_init(&w);
    CHECK(wr_start(&w, true, 0) && w.connects == 1);
    wr_got_ip(&w);
    /* 已连接状态连续 3 次断开（r2 为 1、1、1） */
    uint32_t t = 1000;
    CHECK(wr_disconnected(&w, t));                      /* 刚掉线：立即重连 */
    CHECK(!wr_disconnected(&w, t + 10));                /* 连接失败：进入退避 */
    CHECK(!wr_tick(&w, t + 500) && wr_tick(&w, t + 1010));
    CHECK(!wr_disconnected(&w, t + 1100));
    CHECK(!wr_tick(&w, t + 2000) && wr_tick(&w, t + 3200));
    CHECK(w.connects == 4);
    /* 开机连接失败也重试（路由器晚开） */
    wr_t b; wr_init(&b); CHECK(wr_start(&b, true, 0));
    for (int i = 0; i < 10; i++) { wr_disconnected(&b, i * 100000); CHECK(wr_tick(&b, i * 100000 + 60001)); }
    CHECK(b.connects == 11 && wr_backoff_ms(20) == 60000);
    wr_got_ip(&b); CHECK(b.st == WR_CONNECTED && b.attempt == 0);
    /* 手动关闭 / 忘记网络：停止 */
    wr_stop(&b); CHECK(!wr_disconnected(&b, 0) && !wr_tick(&b, 999999));
    wr_t c; wr_init(&c); CHECK(!wr_start(&c, false, 0));   /* 没有已存网络：不连 */
}
TEST(t1_restore_latest_40)
{
    chatlog_t c; cl_init(&c); cl_session_t *s = cl_new_session(&c, 1000);
    char b[16]; for (int i = 1; i <= 60; i++) { snprintf(b, sizeof b, "%d", i); cl_add(s, i % 2 == 0, b, 1000 + i); }
    int from = cl_restore_from(s->n, 40);
    CHECK(from == 20 && !strcmp(s->m[from].text, "21") && !strcmp(s->m[s->n - 1].text, "60"));
    CHECK(cl_restore_from(10, 40) == 0);
    cl_free(&c);
}
TEST(t1_chat_size_symmetry_and_guard)
{
    char dir[] = DIR "/chat1"; mkdir(dir, 0755);
    chatlog_t c; cl_init(&c); CHECK(cl_store_load_index(&c, dir) == 0);
    cl_session_t *s = cl_new_session(&c, 5);
    char *big = malloc(20001); memset(big, 'x', 20000); big[20000] = 0;
    for (int i = 0; i < CL_MAX_MSG; i++) cl_add(s, i & 1, big, 10 + i);
    CHECK(strlen(s->m[0].text) == CL_MSG_MAX);                  /* 单条上限 */
    char *j = cl_sess_to_json(s); CHECK(strlen(j) < CL_SESS_READ_MAX); free(j);   /* 写得出就读得回 */
    CHECK(cl_store_save_sess(&c, s, dir) == KFS_OK);
    uint32_t id = s->id; cl_free(&c);
    chatlog_t d; cl_init(&d); CHECK(cl_store_load_index(&d, dir) == 1 && d.s[0]->id == id && d.s[0]->cnt == CL_MAX_MSG && !d.s[0]->loaded);
    CHECK(cl_store_load_sess(d.s[0], dir) && d.s[0]->n == CL_MAX_MSG);
    cl_free(&d);
    /* 读失败禁止覆盖：会话文件损坏（主档 + .bak 都坏）→ 不加载，保存被拒，原档字节不变 */
    char p[128]; snprintf(p, sizeof p, "%s/chats/s%u.json", dir, (unsigned)id);
    FILE *f = fopen(p, "wb"); fputs("{broken", f); fclose(f);
    char pb[140]; snprintf(pb, sizeof pb, "%s.bak", p); f = fopen(pb, "wb"); fputs("{broken", f); fclose(f);
    CHECK(cl_store_load_index(&d, dir) == 1);
    CHECK(!cl_store_load_sess(d.s[0], dir) && !d.s[0]->loaded);
    CHECK(cl_store_save_sess(&d, d.s[0], dir) != KFS_OK);
    size_t l; kfs_err_t e; char *raw = kfs_read(p, 100, &l, &e); CHECK(raw && !strcmp(raw, "{broken")); free(raw);
    cl_free(&d);
    /* 索引损坏 → 整体只读 */
    snprintf(p, sizeof p, "%s/chats/index.json", dir); f = fopen(p, "wb"); fputs("nope", f); fclose(f);
    snprintf(pb, sizeof pb, "%s.bak", p); remove(pb);
    CHECK(cl_store_load_index(&d, dir) < 0 && cl_store_readonly);
    CHECK(cl_store_save_index(&d, dir) == KFS_READONLY);
    cl_free(&d); cl_store_readonly = false; free(big);
}
TEST(t1_chat_migrate_over_512k)
{
    char dir[] = DIR "/chat2"; mkdir(dir, 0755);
    chatlog_t c; cl_init(&c);
    char *t = malloc(6001); memset(t, 'y', 6000); t[6000] = 0;
    for (int k = 0; k < 4; k++) { cl_session_t *s = cl_new_session(&c, 100 + k); for (int i = 0; i < 30; i++) cl_add(s, i & 1, t, 100 + i); }
    char *js = cl_to_json(&c); CHECK(strlen(js) > 512 * 1024);
    char p[128]; snprintf(p, sizeof p, "%s/chats.json", dir); CHECK(kfs_write_str(p, js) == KFS_OK); free(js);
    CHECK(cl_store_migrate(dir) == 4);
    CHECK(!kfs_exists(p));
    chatlog_t d; cl_init(&d); CHECK(cl_store_load_index(&d, dir) == 4);
    CHECK(cl_store_load_sess(d.s[0], dir) && d.s[0]->n == 30 && strlen(d.s[0]->m[0].text) == 6000);
    cl_free(&c); cl_free(&d); free(t);
}
TEST(t1_calc_negate_reciprocal)
{
    char e[200]; calc_val_t v, ans = {0};
    strcpy(e, "5"); CHECK(calc_toggle(e, sizeof e, 0) && !strcmp(e, "−5"));
    CHECK(calc_eval_x(e, true, &ans, &v) && fabs(v.v + 5) < 1e-12);
    CHECK(calc_toggle(e, sizeof e, 0) && !strcmp(e, "5"));
    strcpy(e, "4"); CHECK(calc_toggle(e, sizeof e, 1) && !strcmp(e, "(1÷4)"));
    CHECK(calc_eval_x(e, true, &ans, &v) && fabs(v.v - .25) < 1e-12);
    char ex[64], de[64]; calc_present(&v, false, ex, sizeof ex, de, sizeof de); CHECK(!strcmp(ex, "1/4"));
    CHECK(calc_toggle(e, sizeof e, 1) && !strcmp(e, "4"));
    strcpy(e, "3−5"); CHECK(calc_toggle(e, sizeof e, 0) && !strcmp(e, "3−(−5)") && calc_eval_x(e, true, &ans, &v) && fabs(v.v - 8) < 1e-12);
    CHECK(calc_toggle(e, sizeof e, 0) && !strcmp(e, "3−5"));
    strcpy(e, "2×3"); CHECK(calc_toggle(e, sizeof e, 1) && calc_eval_x(e, true, &ans, &v) && fabs(v.v - 2.0 / 3) < 1e-12);
    strcpy(e, "√(2)"); CHECK(calc_toggle(e, sizeof e, 0) && !strcmp(e, "−√(2)"));
    /* 算完后作用于整个算式 */
    strcpy(e, "5"); CHECK(calc_toggle_whole(e, sizeof e, 0) && !strcmp(e, "−5") && calc_toggle_whole(e, sizeof e, 0) && !strcmp(e, "5"));
    strcpy(e, "4"); CHECK(calc_toggle_whole(e, sizeof e, 1) && calc_eval_x(e, true, &ans, &v) && fabs(v.v - .25) < 1e-12 && calc_toggle_whole(e, sizeof e, 1) && !strcmp(e, "4"));
    strcpy(e, "2+2"); CHECK(calc_toggle_whole(e, sizeof e, 1) && !strcmp(e, "(1÷(2+2))") && calc_toggle_whole(e, sizeof e, 1) && !strcmp(e, "2+2"));
    strcpy(e, "2+3"); CHECK(calc_toggle_whole(e, sizeof e, 0) && calc_eval_x(e, true, &ans, &v) && fabs(v.v + 5) < 1e-12 && calc_toggle_whole(e, sizeof e, 0) && !strcmp(e, "2+3"));
    strcpy(e, "+"); CHECK(!calc_toggle(e, sizeof e, 0));
}

/* ---------- 第 2 节 ---------- */
static void put(const char *p, const char *s) { FILE *f = fopen(p, "wb"); fputs(s, f); fclose(f); }
TEST(t2_01_atomic_write_interrupt)
{
    char p[] = DIR "/atom.json";
    for (int st = 1; st <= 6; st++) {
        char b1[64]; snprintf(b1, sizeof b1, "%s.bak", p); remove(b1); remove(p);
        kfs_fault_stage = -1; CHECK(kfs_write_str(p, "[\"old\"]") == KFS_OK);
        kfs_fault_stage = st; CHECK(kfs_write_str(p, "[\"new-content\"]") != KFS_OK);
        kfs_fault_stage = -1;
        kfs_recover(p);   /* 模拟重启 */
        kfs_err_t e; bool bak; char *r = kfs_read_valid(p, 1000, kfs_json_valid, NULL, &e, &bak);
        CHECK(r && (!strcmp(r, "[\"old\"]") || !strcmp(r, "[\"new-content\"]")));
        free(r);
    }
    /* 正常写：保留上一版 */
    CHECK(kfs_write_str(p, "[1]") == KFS_OK && kfs_write_str(p, "[2]") == KFS_OK);
    size_t l; kfs_err_t e; char bk[64]; snprintf(bk, sizeof bk, "%s.bak", p); char *r = kfs_read(bk, 100, &l, &e); CHECK(r && !strcmp(r, "[1]")); free(r);
    CHECK(kfs_write_str(p,"[2]")==KFS_OK);
    r=kfs_read(bk,100,&l,&e);CHECK(r && !strcmp(r,"[1]"));free(r);
    /* 主档损坏（半截 JSON）→ 读 .bak */
    put(p, "[2"); bool fb; r = kfs_read_valid(p, 100, kfs_json_valid, NULL, &e, &fb); CHECK(r && fb && !strcmp(r, "[1]")); free(r);
    /* 停写模式 */
    kfs_readonly = true; CHECK(kfs_write_str(p, "[3]") == KFS_READONLY); kfs_readonly = false;
    /* 读取上限 */
    r = kfs_read(p, 1, &l, &e); CHECK(!r && e == KFS_TOOBIG);
}
TEST(t2_05_no_demo_memory_in_request)
{
    const char *texts[] = {"你好"}; int roles[] = {0};
    char *m = ai_build_messages3("Kobi", 1, 0, NULL, 0, texts, roles, 1, 6000);
    CHECK(m && !strstr(m, "你记得") && !strstr(m, "画画") && !strstr(m, "咖啡")); free(m);
}
TEST(t2_07_error_classes)
{
    CHECK(ai_classify(401, false, false) == AE_AUTH && ai_classify(429, false, false) == AE_RATE);
    CHECK(ai_classify(-1, false, true) == AE_NET && ai_classify(-1, true, false) == AE_TIMEOUT && ai_classify(404, false, false) == AE_MODEL);
    CHECK(strcmp(ai_err_hint(AE_AUTH), ai_err_hint(AE_RATE)) && strcmp(ai_err_hint(AE_RATE), ai_err_hint(AE_NET)) && strcmp(ai_err_hint(AE_AUTH), ai_err_hint(AE_NET)));
}
TEST(t2_08_request_ids_five_switches)
{
    rq_reg_t r; rq_init(&r);
    uint32_t prev = 0, ids[6];
    for (int i = 0; i < 6; i++) {           /* 连续切换：每次取消上一个再开新请求 */
        if (prev) rq_cancel(&r, prev);
        ids[i] = rq_begin(&r); prev = ids[i];
        for (int k = 0; k < i; k++) CHECK(ids[k] != ids[i]);
    }
    for (int i = 0; i < 5; i++) CHECK(rq_cancelled(&r, ids[i]));   /* 迟到的旧回调全部丢弃 */
    CHECK(!rq_cancelled(&r, ids[5]));
    rq_end(&r, ids[5]); CHECK(rq_cancelled(&r, ids[5]));
    for (int i = 0; i < 100; i++) { uint32_t x = rq_begin(&r); CHECK(x != 0); }
}
TEST(t2_09_record_start_fail_and_clip)
{
    vp_t v = {0};
    vp_press(&v, true, 0); CHECK(vp_release(&v, false, 2000) == VP_ACT_UPLOAD);      /* 成功录 A */
    vp_press(&v, false, 3000); CHECK(vp_release(&v, false, 6000) == VP_ACT_NONE);    /* 麦克风忙：零个转写请求 */
    vp_press(&v, true, 0); CHECK(vp_release(&v, false, 200) == VP_ACT_CANCEL);       /* 太短 */
    vp_press(&v, true, 0); CHECK(!vp_tick(&v, 14000) && vp_tick(&v, 15000) && !vp_tick(&v, 15100));   /* 15 秒上限只提示一次 */
    int16_t shared[4] = {1, 2, 3, 4}; audio_clip_t a, b;
    CHECK(clip_take(&a, shared, 4));
    shared[0] = 9; shared[1] = 9; CHECK(clip_take(&b, shared, 2));            /* 慢网：B 覆盖共享缓存 */
    CHECK(a.pcm[0] == 1 && a.pcm[1] == 2 && a.n == 4 && b.pcm[0] == 9 && b.n == 2);
    clip_free(&a); clip_free(&b);
    CHECK(!strcmp(stt_lang_code(0), "zh") && !strcmp(stt_lang_code(1), "en") && stt_lang_code(2) == NULL);
}
TEST(t2_10_ble_single_terminal)
{
    bp_t p;
    bp_begin(&p, 1); CHECK(bp_event(&p, BP_EV_ENC_OK) && p.ok); CHECK(!bp_event(&p, BP_EV_DISCONNECT) && p.ok);   /* 成功 → 断开：只通知一次成功 */
    bp_begin(&p, 2); CHECK(bp_event(&p, BP_EV_REJECT) && !p.ok); CHECK(!bp_event(&p, BP_EV_DISCONNECT));
    bp_begin(&p, 3); CHECK(bp_event(&p, BP_EV_TIMEOUT) && !strcmp(p.msg, "确认超时")); CHECK(!bp_event(&p, BP_EV_ENC_OK) && !p.ok);
    bt_entry_t l[8] = {{"耳机", "AA:AA:AA:AA:AA:01", 0}, {"手环", "AA:AA:AA:AA:AA:02", 0}};
    const char bonds[2][18] = {"aa:aa:aa:aa:aa:02", "BB:BB:BB:BB:BB:03"};
    int n = bt_reconcile(l, 2, 8, bonds, 2);
    CHECK(n == 2 && !strcmp(l[0].name, "手环") && !strcmp(l[1].name, "未知设备"));
}
TEST(t2_12_tts_queue_12_sentences)
{
    tq_t q; tq_init(&q);
    char text[400] = ""; for (int i = 1; i <= 12; i++) { char s[16]; snprintf(s, sizeof s, "第%d句。", i); strcat(text, s); }
    int pos = tq_feed(&q, text, 0, false);
    CHECK(q.n == 8 && pos > 0 && pos < (int)strlen(text));   /* 满 8 句停在第 9 句开头，不前移 */
    int spoken = 0; char order[400] = "";
    while (spoken < 12) {
        char *s = tq_pop(&q); if (!s) { pos = tq_feed(&q, text, pos, true); continue; }
        strcat(order, s); free(s); spoken++;
        pos = tq_feed(&q, text, pos, true);
    }
    CHECK(!strcmp(order, text));                               /* 句序完整、每句一次 */
    uint32_t g = q.gen; tq_stop(&q); CHECK(!tq_done_valid(&q, g) && tq_done_valid(&q, q.gen));   /* 打断后旧回调失效 */
}
TEST(t2_13_beep_retry)
{
    snd_retry_t s = {0}; snd_request(&s, 0, 8000);
    CHECK(snd_tick(&s, 100)); snd_result(&s, false);
    CHECK(snd_tick(&s, 3000)); snd_result(&s, true); CHECK(!snd_tick(&s, 3100));
    snd_request(&s, 0, 1000); CHECK(!snd_tick(&s, 2000));   /* 过期放弃，但通知仍在列表 */
}
TEST(t2_11_dnd_policy_and_queue)
{
    np_t p = notif_policy(true, false, NK_INFO, false); CHECK(p.list && !p.banner && !p.wake && !p.sound);
    p = notif_policy(true, true, NK_TIMER, true); CHECK(p.list && p.banner && p.wake && p.sound);
    p = notif_policy(true, false, NK_CAL, true); CHECK(p.list && !p.sound && !p.wake && !p.banner);
    p = notif_policy(false, false, NK_INFO, false); CHECK(p.banner && p.sound);
    nq_t q = {0}; nq_item_t a = {"timer", "计时结束", "", "timer", 0}, b = {"cal", "周会", "", "calendar", 7}, o;
    nq_push(&q, &a); nq_push(&q, &b);
    CHECK(nq_pop(&q, &o) && !strcmp(o.page, "timer") && nq_pop(&q, &o) && !strcmp(o.page, "calendar") && o.param == 7 && !nq_pop(&q, &o));
}
TEST(t2_16_voice_json_roundtrip)
{
    const char *t = "中文\"引号\" 反斜杠\\ 换行\n制表\t回车\r";
    char *b = ai_build_tts_body("tts-1", "nova", t, 1.f);
    CHECK(b && strstr(b, "\\t") && strstr(b, "\\r") && strstr(b, "\\n"));
    CHECK(kfs_json_valid(b, strlen(b)));
    char *wrap = malloc(strlen(b) + 32); sprintf(wrap, "{\"text\":%s}", strstr(b, "\"input\":") + 8);
    *strstr(wrap, ",\"response_format\"") = '}'; strstr(wrap, "}")[1] = 0;
    char *back = ai_parse_stt_text(wrap); CHECK(back && !strcmp(back, t));
    free(back); free(wrap); free(b);
    back = ai_parse_stt_text("{\"text\":\"\\u4f60\\u597d\"}"); CHECK(back && !strcmp(back, "你好")); free(back);
    CHECK(ai_parse_stt_text("{\"txt\":1}") == NULL);
}
TEST(t2_17_sched_bad_entry_isolated)
{
    const char *js = "[{\"id\":1,\"title\":\"A\",\"date\":\"2026-12-07\",\"time\":\"09:00\",\"remind\":0,\"repeat\":0},"
                     "{\"title\":\"缺 id\",\"date\":\"2026-12-07\",\"time\":\"10:00\"},"
                     "{\"id\":3,\"title\":\"坏日期\",\"date\":\"2026-02-30\",\"time\":\"10:00\"},"
                     "{\"id\":4,\"title\":\"B\",\"date\":\"2026-12-08\",\"time\":\"25:00\"},"
                     "{\"id\":5,\"title\":\"C\",\"date\":\"2026-12-09\",\"time\":\"08:30\",\"fired\":\"20261209\"}]";
    sch_ev_t e[SCH_MAX]; char *bad; int nb;
    int n = sch_parse(js, e, SCH_MAX, &bad, &nb);
    CHECK(n == 2 && nb == 3 && e[0].id == 1 && e[1].id == 5);
    CHECK(e[1].fired == sch_min(2026, 12, 9, 8, 30));        /* r2 旧格式 fired 迁移 */
    char *out = sch_to_json(e, n, bad);                       /* 坏条目保留在档里（标记 _bad） */
    CHECK(strstr(out, "缺 id") && strstr(out, "_bad"));
    sch_ev_t e2[SCH_MAX]; char *bad2; int nb2; CHECK(sch_parse(out, e2, SCH_MAX, &bad2, &nb2) == 2 && nb2 == 3);
    free(out); free(bad); free(bad2);
    CHECK(sch_parse("{", e, SCH_MAX, &bad, &nb) == -1);
}
TEST(t40_sched_legacy_kapi_format)
{
    /* r4.0 修正：r4.0-wip 的 kapi 把 App 新建的日程写成 {y,m,d,hh,mm}，设备读档整条隔离（加 _bad）、到点不提醒。
     * 现在 kapi 写 date / time；设备也认旧数字格式和协议写法的 repeat 字符串，被隔离过的旧条目读回来 */
    const char *js = "[{\"title\":\"旧\",\"remind\":5,\"repeat\":2,\"y\":2026,\"m\":12,\"d\":20,\"hh\":9,\"mm\":5,\"fired\":-1,\"id\":1,\"_bad\":true},"
                     "{\"id\":2,\"title\":\"协议 repeat\",\"date\":\"2026-12-24\",\"time\":\"20:00\",\"repeat\":\"monthly\"},"
                     "{\"id\":3,\"title\":\"未知 repeat\",\"date\":\"2026-12-24\",\"time\":\"20:00\",\"repeat\":\"yearly\"},"
                     "{\"id\":4,\"title\":\"旧格式缺分钟\",\"y\":2026,\"m\":12,\"d\":20,\"hh\":9},"
                     "{\"id\":5,\"title\":\"旧格式坏日期\",\"y\":2026,\"m\":2,\"d\":30,\"hh\":9,\"mm\":0}]";
    sch_ev_t e[SCH_MAX]; char *bad; int nb;
    int n = sch_parse(js, e, SCH_MAX, &bad, &nb);
    CHECK(n == 2 && nb == 3 && e[0].id == 1 && e[1].id == 2);
    CHECK(e[0].y == 2026 && e[0].m == 12 && e[0].d == 20 && e[0].hh == 9 && e[0].mm == 5 && e[0].remind == 5 && e[0].repeat == 2);
    CHECK(e[1].repeat == 3);
    char *out = sch_to_json(e, n, bad);                       /* 写回：统一成 date / time，旧数字键不再出现在有效条目里 */
    CHECK(strstr(out, "\"date\":\"2026-12-20\",\"time\":\"09:05\""));
    sch_ev_t e2[SCH_MAX]; char *bad2; int nb2; CHECK(sch_parse(out, e2, SCH_MAX, &bad2, &nb2) == 2 && nb2 == 3 && e2[0].repeat == 2);
    /* 修好后当天到点照常提醒（提前 5 分钟） */
    CHECK(sch_due(&e2[0], sch_min(2026, 12, 20, 9, 0)) == sch_min(2026, 12, 20, 9, 5));
    free(out); free(bad); free(bad2);
}
TEST(t2_18_sched_full_time_reminders)
{
    /* 次日 00:05 提前 15 分钟 → 今天 23:50 准时 */
    sch_ev_t e = {1, "早班", 2026, 12, 8, 0, 5, 15, 0, 0};
    CHECK(sch_due(&e, sch_min(2026, 12, 7, 23, 49)) < 0);
    int64_t o = sch_due(&e, sch_min(2026, 12, 7, 23, 50)); CHECK(o == sch_min(2026, 12, 8, 0, 5));
    e.fired = o; CHECK(sch_due(&e, sch_min(2026, 12, 7, 23, 55)) < 0);
    /* 当天已提醒后改到 15:00 → 再提醒 */
    sch_ev_t w = {2, "周会", 2026, 12, 7, 10, 0, 15, 0, 0};
    w.fired = sch_due(&w, sch_min(2026, 12, 7, 9, 45)); CHECK(w.fired > 0);
    sch_ev_t nw = w; nw.hh = 15; sch_edit_apply(&w, &nw); CHECK(w.fired == 0);
    CHECK(sch_due(&w, sch_min(2026, 12, 7, 14, 45)) == sch_min(2026, 12, 7, 15, 0));
    /* 只改标题 → 不重复 */
    w.fired = sch_min(2026, 12, 7, 15, 0); nw = w; snprintf(nw.title, sizeof nw.title, "周会（改名）"); sch_edit_apply(&w, &nw);
    CHECK(w.fired != 0 && sch_due(&w, sch_min(2026, 12, 7, 14, 50)) < 0);
    /* 每天重复：第二天还会提醒 */
    sch_ev_t d = {3, "吃药", 2026, 12, 1, 8, 0, 0, 1, sch_min(2026, 12, 6, 8, 0)};
    CHECK(sch_due(&d, sch_min(2026, 12, 7, 8, 0)) == sch_min(2026, 12, 7, 8, 0));
    /* Reboot/time correction back to an already consumed prior occurrence. */
    CHECK(sch_due(&d, sch_min(2026, 12, 5, 8, 0)) < 0);
    int64_t f; CHECK(sch_next_occ(&d, sch_min(2026, 12, 7, 9, 0), &f) == sch_min(2026, 12, 8, 8, 0));
}
TEST(t3_calendar_input_leap_minute_year)
{
    CHECK(sch_dim(2028, 2) == 29 && sch_dim(2026, 2) == 28 && sch_dim(2100, 2) == 28 && sch_dim(2000, 2) == 29);
    sch_ev_t e = {1, "x", 2028, 2, 29, 7, 43, 0, 0, 0}; CHECK(sch_valid(&e));
    e.y = 2027; CHECK(!sch_valid(&e));
    int lo, hi; sch_year_range(2026, &lo, &hi); CHECK(lo == 2025 && hi == 2034);
    sch_year_range(2031, &lo, &hi); CHECK(lo == 2030 && hi == 2039);
    int y, m, d, hh, mm; sch_from_min(sch_min(2028, 2, 29, 7, 43), &y, &m, &d, &hh, &mm); CHECK(y == 2028 && m == 2 && d == 29 && hh == 7 && mm == 43);
    CHECK(sch_wday(2026, 12, 7) == 1);
}
TEST(t2_20_get_budget)
{
    rbuf_t r; rb_init(&r, 100);
    char x[60]; memset(x, 'a', 60);
    CHECK(rb_append(&r, x, 60) && r.len == 60);
    CHECK(!rb_append(&r, x, 60) && r.over && !r.buf);           /* 超限：清理 */
    rb_free(&r); rb_init(&r, 100); CHECK(rb_append(&r, x, 10) && r.len == 10 && r.buf[10] == 0); rb_free(&r);   /* 随后普通请求仍成功 */
    CHECK(rb_budget_for("https://api.open-meteo.com/v1/forecast?x") == RB_WEATHER && rb_budget_for("https://a/v1/models") == RB_MODELS);
}
/* 内存 KV，记录写入次数和提交次数 */
typedef struct { char k[32]; char v[256]; } ent_t;
static ent_t kv[64]; static int nkv, nwrites, ncommit; static char lastkey[32];
static ent_t *fk(const char *k) { for (int i = 0; i < nkv; i++) if (!strcmp(kv[i].k, k)) return &kv[i]; return NULL; }
static bool g_s(const char *k, char *o, size_t c) { ent_t *e = fk(k); if (!e) return false; snprintf(o, c, "%s", e->v); return true; }
static void s_s(const char *k, const char *v) { ent_t *e = fk(k); if (!e) { e = &kv[nkv++]; snprintf(e->k, 32, "%s", k); } snprintf(e->v, 256, "%s", v); nwrites++; snprintf(lastkey, 32, "%s", k); }
static int32_t g_i(const char *k, int32_t d) { ent_t *e = fk(k); return e ? atoi(e->v) : d; }
static void s_i(const char *k, int32_t v) { char b[16]; snprintf(b, 16, "%d", (int)v); s_s(k, b); }
static void er(const char *k) { for (int i = 0; i < nkv; i++) if (!strcmp(kv[i].k, k)) { kv[i] = kv[--nkv]; return; } }
static void cm(void) { ncommit++; }
static const kv_backend_t KV = {g_s, s_s, g_i, s_i, er, cm};
TEST(t2_21_settings_diff_commit)
{
    nkv = 0; kobi_settings_t a, b; kobi_settings_defaults(&a); kobi_settings_save(&a, &KV);
    nwrites = 0; ncommit = 0; b = a; b.volume = 35;
    CHECK(kobi_settings_save_diff(&a, &b, &KV) == 1 && nwrites == 1 && !strcmp(lastkey, "vol") && ncommit == 1);
    kobi_settings_t c; kobi_settings_load(&c, &KV); CHECK(c.volume == 35);    /* 重启能恢复 */
    nwrites = 0; ncommit = 0; CHECK(kobi_settings_save_diff(&b, &b, &KV) == 0 && ncommit == 0);
}
TEST(t4_api_key_single_store_migration)
{
    nkv = 0; s_s("ai_key", "sk-legacy-123456789"); s_s("ai_base", "https://api.deepseek.com/v1"); s_s("ai_model", "deepseek-chat");
    kobi_settings_t s; kobi_settings_load(&s, &KV); CHECK(!strcmp(s.ai_key, "sk-legacy-123456789"));
    ai_cfg_t c; ai_cfg_defaults(&c); CHECK(ai_cfg_migrate(&c, s.ai_base, s.ai_key, s.ai_model));   /* 升级后原服务商仍可用 */
    CHECK(ai_prov_ready(ai_cfg_default(&c)));
    CHECK(kobi_settings_drop_legacy_key(&KV)); char tmp[64]; CHECK(!g_s("ai_key", tmp, sizeof tmp));
    kobi_settings_save(&s, &KV); CHECK(!g_s("ai_key", tmp, sizeof tmp));                            /* 保存不再写回 NVS */
    char *j = ai_cfg_to_json(&c); char *st = bk_strip_secrets(j); CHECK(strstr(j, "sk-legacy") && !strstr(st, "sk-legacy")); free(j); free(st);   /* 导出不带 Key */
}

/* ---------- 第 3 节 ---------- */
TEST(t3_fat_mount_no_autoformat)
{
    CHECK(fat_mount_decide(true, true, false) == FM_MOUNTED);
    CHECK(fat_mount_decide(false, false, true) == FM_FORMAT_FIRST);     /* 真正首次 */
    CHECK(fat_mount_decide(false, true, false) == FM_READONLY_ERROR);   /* 已有卷异常：停写，不格式化 */
    CHECK(fat_mount_decide(false, false, false) == FM_READONLY_ERROR);  /* 无记录但分区有数据（r2 升级）：也不格式化 */
}
TEST(t3_timer_restore_rtc)
{
    int64_t boot = sch_min(2026, 12, 13, 3, 15) * 60;
    tp_state_t t = {1, 600, boot + 600, 600, 0, 0}; char s[96]; tp_to_str(&t, s, sizeof s);
    tp_state_t r; CHECK(tp_from_str(&r, s)); bool due;
    CHECK(tp_restore(&r, boot + 180, &due) == 420 && !due);
    CHECK(tp_restore(&r, boot + 700, &due) == 0 && due && r.st == 0);
    CHECK(tp_restore(&r, boot + 800, &due) == 600 && !due);
    r = t; CHECK(tp_restore(&r, 0, &due) == 600 && !due && r.st == 2);
    r = t; CHECK(tp_restore(&r, boot - 8 * 3600, &due) == 600 && !due && r.st == 2);
    r = t; r.end_epoch = 600; CHECK(tp_restore(&r, boot, &due) == 600 && !due && r.st == 2);
    tp_state_t p = {2, 600, 0, 123, 0, 0}; CHECK(tp_restore(&p, boot, &due) == 123 && !due && p.st == 2);
    CHECK(!tp_from_str(&r, "garbage"));
    CHECK(!tp_from_str(&r, "1 90000 0 43200 0 0"));
}
typedef struct { int format, fail_format, format_writes, rtc_writes; bool fail_rtc; int64_t rtc; } rtc_test_t;
static bool test_rtc_format(int fmt, void *arg)
{
    rtc_test_t *s = arg;
    s->format_writes++;
    if (fmt == s->fail_format) return false;
    s->format = fmt;
    return true;
}
static bool test_rtc_write(int64_t epoch, void *arg)
{
    rtc_test_t *s = arg;
    s->rtc_writes++;
    if (s->fail_rtc) return false;
    s->rtc = epoch;
    return true;
}
TEST(t3_rtc_migration_two_boots)
{
    const int64_t local = sch_min(2026, 12, 14, 0, 5) * 60;
    const int64_t actual = sch_min(2026, 12, 13, 16, 5) * 60;
    int64_t utc = 0;
    rtc_test_t s = {.fail_format = -1, .rtc = local};
    CHECK(rtc_restore_utc(s.format, s.rtc, test_rtc_format, test_rtc_write, &s, &utc));
    CHECK(utc == actual && s.rtc == actual && s.format == RTC_FMT_UTC && s.rtc_writes == 1);
    /* New offline boot, real chip advanced by 180 seconds. */
    s.rtc += 180;
    CHECK(rtc_restore_utc(s.format, s.rtc, test_rtc_format, test_rtc_write, &s, &utc));
    CHECK(utc == actual + 180 && s.rtc_writes == 1 && s.format_writes == 2);
    CHECK(!rtc_restore_utc(RTC_FMT_UTC, 0, test_rtc_format, test_rtc_write, &s, &utc));
    s = (rtc_test_t){.fail_format = RTC_FMT_UTC, .rtc = local};
    CHECK(!rtc_restore_utc(s.format, s.rtc, test_rtc_format, test_rtc_write, &s, &utc));
    CHECK(s.format == RTC_FMT_PENDING && s.rtc == actual);
    CHECK(!rtc_restore_utc(s.format, s.rtc, test_rtc_format, test_rtc_write, &s, &utc));
    CHECK(s.rtc_writes == 1 && s.rtc == actual);
    s = (rtc_test_t){.fail_format = RTC_FMT_PENDING, .rtc = local};
    CHECK(!rtc_restore_utc(s.format, s.rtc, test_rtc_format, test_rtc_write, &s, &utc));
    CHECK(s.rtc_writes == 0 && s.format == RTC_FMT_LEGACY_LOCAL && s.rtc == local);
}
TEST(t3_ai_cut_marked_not_success)
{
    sse_parser_t p; sse_init(&p); got_n = 0;
    char *ev = sse_event("第一段", false); feed_chunks(&p, ev, 5); free(ev);
    CHECK(got_n > 0 && sse_end_status(&p) == SSE_END_CUT);   /* 首段后断网：保留文字，状态为中断 */
    sse_free(&p);
}

/* ---------- 第 4 节 ---------- */
TEST(t4_memory_rules)
{
    char out[4][64];
    CHECK(ltm_rules("我叫你过来一下", out, 4) == 0);
    CHECK(ltm_rules("我叫小明，你好", out, 4) == 1 && !strcmp(out[0], "用户叫小明"));
    CHECK(ltm_rules("我不喜欢下雨", out, 4) == 0);
    CHECK(ltm_rules("我喜欢下雨吗？", out, 4) == 0);
    CHECK(ltm_rules("如果我住在北京会怎样", out, 4) == 0);
    CHECK(ltm_rules("我喜欢画画。", out, 4) == 1 && !strcmp(out[0], "喜欢画画"));
    CHECK(ltm_rules("我住在上海",out,4)==1 && !strcmp(out[0],"常在上海"));
    CHECK(ltm_rules("我住在上饶上学",out,4)==1 && !strcmp(out[0],"常在上饶"));
    CHECK(ltm_rules("他说我喜欢吃草莓",out,4)==0);
    CHECK(ltm_rules("我住在上海市浦东新区",out,4)==1 && !strcmp(out[0],"常在上海市浦东新区"));
    CHECK(ltm_rules("我住在杭州工作", out, 4) == 1 && !strcmp(out[0], "常在杭州"));
}
TEST(t4_persona_and_reply_language)
{
    const char *texts[] = {"今天几号"}; int roles[] = {0}; const char *mem[] = {"用户叫小明"};
    char *a = ai_build_messages3("Kobi", 0, 1, mem, 1, texts, roles, 1, 0), *b = ai_build_messages3("Kobi", 2, 0, NULL, 0, texts, roles, 1, 0);
    CHECK(strstr(a, "温柔") && strstr(a, "Always reply in English") && strstr(a, "用户叫小明"));
    CHECK(strstr(b, "平静") && strstr(b, "简体中文") && !strstr(b, "用户叫小明"));
    free(a); free(b);
    const char *h[] = {"aaaaaaaaaa", "bbbbbbbbbb", "cccccccccc", "最新"}; int r4[] = {0, 1, 0, 0};
    char *c = ai_build_messages3("K", 1, 0, NULL, 0, h, r4, 4, 20);
    CHECK(!strstr(c, "aaaa") && strstr(c, "cccc") && strstr(c, "最新")); free(c);
    char *body = ai_build_chat_body2("m", "[]", 512); CHECK(strstr(body, "\"max_tokens\":512")); free(body);
}
TEST(t4_text_alternatives)
{
    char *t = text_placeholder("好👍❤️😀𠀀", NULL, NULL); CHECK(!strcmp(t, "好👍❤😀𠀀")); free(t);   /* 变体选择符去掉 */
    extern bool gb_only(uint32_t, void *);
    t = text_placeholder("好👍❤️😀𠀀", gb_only, NULL); if (strcmp(t, "好[赞][心][表情]□")) printf("got %s\n", t); CHECK(!strcmp(t, "好[赞][心][表情]□")); free(t);
}
bool gb_only(uint32_t cp, void *ud) { (void)ud; return cp < 0x2000 || (cp >= 0x4E00 && cp <= 0x9FA5); }
TEST(t4_boot_record_safe_mode)
{
    boot_rec_t b = {0};
    boot_rec_update(&b, 0, false); CHECK(b.crash_streak == 0 && !b.safe_mode);
    boot_rec_update(&b, BS_SENSORS, false); boot_rec_update(&b, BS_SENSORS, false); CHECK(!b.safe_mode);
    boot_rec_update(&b, BS_SENSORS, false); CHECK(b.safe_mode && b.crash_streak == 3 && !strcmp(boot_stage_name(b.last_stage), "传感器"));
    boot_rec_update(&b, BS_RUNNING, false); CHECK(!b.safe_mode && b.crash_streak == 0);
    boot_rec_update(&b, BS_RUNNING, true); CHECK(b.crash_streak == 1);   /* 运行中 panic 也计数 */
}
TEST(t4_ota_metadata)
{
    const char *j = "{\"board\":\"esp32c5-touch-lcd-2.8\",\"version\":\"r4\",\"size\":7000000,\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\",\"sig\":\"MEUCIQDxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx==\",\"url\":\"https://x/fw.bin\"}";
    ota_meta_t m; CHECK(ota_meta_parse(j, &m));
    CHECK(ota_meta_check(&m, KOBI_BOARD_ID, "r3", 10 * 1024 * 1024) == NULL);
    CHECK(ota_meta_check(&m, "other-board", "r3", 10 * 1024 * 1024) != NULL);
    CHECK(ota_meta_check(&m, KOBI_BOARD_ID, "r4", 10 * 1024 * 1024) != NULL);
    CHECK(ota_meta_check(&m, KOBI_BOARD_ID, "r3", 1000) != NULL);
    m.url[0] = 0;
    CHECK(ota_push_check(&m, KOBI_BOARD_ID, "r3", 10000000) == NULL);
    CHECK(ota_meta_check(&m, KOBI_BOARD_ID, "r3", 10000000) != NULL);
    CHECK(ota_push_check(&m, KOBI_BOARD_ID, "r4", 10000000) != NULL);
    CHECK(ota_ver_cmp("r3", "r10") < 0 && ota_ver_cmp("r3.1", "r3") > 0 && ota_ver_cmp("r3", "r3") == 0);
    uint8_t b[8]; CHECK(hex_decode("00ff10", b, 8) == 3 && b[1] == 0xff); CHECK(b64_decode("aGk=", b, 8) == 2 && b[0] == 'h');
    CHECK(!ota_meta_parse("{\"board\":1}", &m));
}
TEST(t4_battery_percent)
{
    CHECK(battery_percent(4.25f) == 100 && battery_percent(3.2f) == 0 && battery_percent(3.8f) == 50);
    int prev = -1; for (float v = 3.3f; v <= 4.2f; v += .01f) { int p = battery_percent(v); CHECK(p >= prev); prev = p; }
}

/* ---------- 第 5 节 ---------- */
TEST(t5_backup_manifest_and_exclude_creds)
{
    bk_manifest_t m = {"r3", 1765000000, {{"notes.json", 120, 0xDEADBEEF, 3}}, 1};
    char *j = bk_manifest_json(&m); bk_manifest_t r; CHECK(bk_manifest_parse(j, &r) && r.n == 1 && r.f[0].crc == 0xDEADBEEF && r.f[0].count == 3); free(j);
    CHECK(!bk_manifest_parse("{\"ver\":\"r3\",\"ts\":1,\"files\":[{\"n\":\"../x\",\"len\":1,\"crc\":1}]}", &r));   /* 拒绝路径穿越 */
    CHECK(crc32_buf(0, "123456789", 9) == 0xCBF43926u);
    bool has_cred = false; for (int i = 0; i < BK_FILE_N; i++) if (BK_FILES[i].cat == BK_CREDS) has_cred = true; CHECK(has_cred);
    CHECK(bk_count_items("notes.json", "[{},{},{}]") == 3);
}
TEST(t5_backup_restore_pull_card)
{
    char data[] = DIR "/bkdata", card[] = DIR "/bkcard", dst[] = DIR "/bkcard/b1", fresh[] = DIR "/bkfresh";
    mkdir(data, 0755); mkdir(card, 0755); mkdir(fresh, 0755);
    char p[160];
    snprintf(p, sizeof p, "%s/notes.json", data); kfs_write_str(p, "[{\"id\":1},{\"id\":2}]");
    snprintf(p, sizeof p, "%s/events.json", data); kfs_write_str(p, "[{\"id\":1}]");
    snprintf(p, sizeof p, "%s/ai.json", data); kfs_write_str(p, "{\"providers\":[{\"key\":\"sk-secret\"}]}");
    chatlog_t c; cl_init(&c); cl_store_load_index(&c, data); cl_session_t *s = cl_new_session(&c, 9); cl_add(s, false, "你好", 9); cl_store_save_sess(&c, s, data); cl_free(&c);
    int n = bk_create(data, dst, BK_NOTES | BK_EVENTS | BK_ARTS | BK_CHATS, 1765000000);   /* 默认不含凭据 */
    CHECK(n >= 4);
    snprintf(p, sizeof p, "%s/ai.json", dst); CHECK(!kfs_exists(p));
    bk_manifest_t m; CHECK(bk_read_manifest(dst, &m) && m.n == n && !strcmp(m.ver, KOBI_FW_VERSION));
    char err[96];
    CHECK(bk_restore(dst, fresh, BK_NOTES | BK_EVENTS | BK_CHATS, err, sizeof err) == n);
    snprintf(p, sizeof p, "%s/notes.json", fresh); char *r = kfs_read(p, 1000, NULL, NULL); CHECK(r && strstr(r, "\"id\":2")); free(r);
    chatlog_t d; cl_init(&d); CHECK(cl_store_load_index(&d, fresh) == 1 && cl_store_load_sess(d.s[0], fresh) && !strcmp(d.s[0]->m[0].text, "你好")); cl_free(&d);
    /* 模拟中途拔卡 / 卡上文件损坏：校验失败，原数据完好 */
    snprintf(p, sizeof p, "%s/notes.json", data); kfs_write_str(p, "[{\"id\":7}]");
    snprintf(p, sizeof p, "%s/events.json", dst); remove(p);
    CHECK(bk_restore(dst, data, BK_NOTES | BK_EVENTS, err, sizeof err) < 0 && strstr(err, "未做任何改动"));
    snprintf(p, sizeof p, "%s/notes.json", data); r = kfs_read(p, 1000, NULL, NULL); CHECK(r && !strcmp(r, "[{\"id\":7}]")); free(r);
    /* 没写完清单的备份不会被当成可恢复 */
    snprintf(p, sizeof p, "%s/manifest.json", dst); remove(p); CHECK(bk_restore(dst, data, BK_NOTES, err, sizeof err) < 0);
}
TEST(t5_provision_form)
{
    prov_form_t f; CHECK(prov_parse_form("ssid=Kobi+Home&pass=abc%2B12345&base=https%3A%2F%2Fapi.deepseek.com%2Fv1%2F&model=deepseek-chat&key=sk-1", &f));
    CHECK(!strcmp(f.ssid, "Kobi Home") && !strcmp(f.pass, "abc+12345") && !strcmp(f.base, "https://api.deepseek.com/v1") && prov_form_check(&f) == NULL);
    prov_parse_form("ssid=a&pass=123", &f); CHECK(prov_form_check(&f) != NULL);
    prov_parse_form("base=ftp://x&model=m&key=k", &f); CHECK(prov_form_check(&f) != NULL);
    char c1[7], c2[7]; pair_code_gen(1, c1); pair_code_gen(2, c2); CHECK(strlen(c1) == 6 && strcmp(c1, c2));
}
TEST(t5_selftest_report_has_version)
{
    st_item_t it[2] = {{"lcd", "屏幕四色", ST_PASS, ""}, {"mic", "录音", ST_FAIL, "无输入电平"}};
    char *r = selftest_report(it, 2, KOBI_FW_VERSION, KOBI_BOARD_ID, "2026-12-07 14:30");
    CHECK(strstr(r, "\"firmware\":\t\"" KOBI_FW_VERSION "\"") || strstr(r, "\"firmware\": \"" KOBI_FW_VERSION "\""));
    CHECK(strstr(r, "\"fail\":\t1") || strstr(r, "\"fail\": 1")); CHECK(strstr(r, "无输入电平")); free(r);
}
TEST(t5_rain_window)
{
    int p[8] = {0, 10, 40, 70, 55, 20, 60, 0}, h[8] = {14, 15, 16, 17, 18, 19, 20, 21}, a, b, mx;
    CHECK(wx_rain_window(p, h, 8, 40, &a, &b, &mx) && a == 16 && b == 19 && mx == 70);
    int z[3] = {0, 5, 10}; CHECK(!wx_rain_window(z, h, 3, 40, &a, &b, &mx));
}
TEST(t5_imu_pick_flat_invert)
{
    imu_det_t d; imu_det_init(&d); int ev = 0;
    for (int i = 0; i < 10; i++) ev |= imu_det_feed(&d, 0, 0, 1, 20) << 4; CHECK(ev == 0);
    for (int i = 0; i < 10 && !ev; i++) ev = imu_det_feed(&d, .2f, .1f, 1.4f, 20); CHECK(ev == 1);   /* 拿起 */
    ev = 0; for (int i = 0; i < 40 && !ev; i++) ev = imu_det_feed(&d, 0, 0, 1, 20); CHECK(ev == 2);  /* 放平回弹 */
    ev = 0; int t = 0; for (; t < 5000 && ev != 3; t += 50) ev = imu_det_feed(&d, 0, 0, -1, 50); CHECK(ev == 3 && t >= 2950);  /* 持续倒置才建议旋转 */
    CHECK(imu_det_feed(&d, 0, 0, -1, 50) == 0);
    imu_det_init(&d); ev = 0; for (int i = 0; i < 3; i++) ev |= imu_det_feed(&d, 0, 0, 1.4f, 20); CHECK(ev == 0);   /* 短暂抖动不触发 */
}
TEST(t5_wifi_saved_networks)
{
    wl_list_t l; wl_init(&l);
    wl_commit(&l, "A", "goodpass");           /* A 连通 */
    /* 尝试 B（错误密码）：连接失败 → 不 commit；列表仍只有 A */
    CHECK(l.cnt == 1 && wl_find(&l, "A") && !wl_find(&l, "B"));
    wl_commit(&l, "C", "cpass1234"); CHECK(!strcmp(l.n[0].ssid, "C"));
    CHECK(wl_forget(&l, "A") && !wl_find(&l, "A") && wl_find(&l, "C") && !wl_forget(&l, "Z"));   /* 按 SSID 删除 */
    char *j = wl_to_json(&l); wl_list_t r; CHECK(wl_from_json(&r, j) && r.cnt == 1 && !strcmp(r.n[0].pass, "cpass1234")); free(j);
    for (int i = 0; i < 9; i++) { char s[8]; snprintf(s, 8, "N%d", i); wl_commit(&l, s, "12345678"); } CHECK(l.cnt == WL_MAX);
}
TEST(t5_voice_memo_index)
{
    vm_item_t v[2] = {{1, 100, 3200, "买牛奶", 1}, {2, 200, 1500, "", 0}};
    char *j = vm_to_json(v, 2); vm_item_t r[4]; CHECK(vm_from_json(j, r, 4) == 2 && r[0].ms == 3200 && !strcmp(r[0].text, "买牛奶") && r[1].state == 0); free(j);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    mkdir("build-host", 0755); mkdir(DIR, 0755);
    system("rm -rf " DIR "/*");
    RUN(t1_sse_long_event_128B_chunks); RUN(t1_wifi_reconnect_backoff); RUN(t1_restore_latest_40); RUN(t1_chat_size_symmetry_and_guard);
    RUN(t1_chat_migrate_over_512k); RUN(t1_calc_negate_reciprocal);
    RUN(t2_01_atomic_write_interrupt); RUN(t2_05_no_demo_memory_in_request); RUN(t2_07_error_classes); RUN(t2_08_request_ids_five_switches);
    RUN(t2_09_record_start_fail_and_clip); RUN(t2_10_ble_single_terminal); RUN(t2_11_dnd_policy_and_queue); RUN(t2_12_tts_queue_12_sentences);
    RUN(t2_13_beep_retry); RUN(t2_16_voice_json_roundtrip); RUN(t2_17_sched_bad_entry_isolated); RUN(t40_sched_legacy_kapi_format); RUN(t2_18_sched_full_time_reminders);
    RUN(t2_20_get_budget); RUN(t2_21_settings_diff_commit);
    RUN(t3_calendar_input_leap_minute_year); RUN(t3_fat_mount_no_autoformat); RUN(t3_timer_restore_rtc); RUN(t3_ai_cut_marked_not_success);
    RUN(t3_rtc_migration_two_boots);
    RUN(t4_api_key_single_store_migration); RUN(t4_memory_rules); RUN(t4_persona_and_reply_language); RUN(t4_text_alternatives);
    RUN(t4_boot_record_safe_mode); RUN(t4_ota_metadata); RUN(t4_battery_percent);
    RUN(t5_backup_manifest_and_exclude_creds); RUN(t5_backup_restore_pull_card); RUN(t5_provision_form); RUN(t5_selftest_report_has_version); RUN(t5_rain_window);
    RUN(t5_imu_pick_flat_invert); RUN(t5_wifi_saved_networks); RUN(t5_voice_memo_index);
    printf("r3 回归：%d 个用例，通过 %d 项检查，失败 %d 项\n", ntest, pass, fail);
    return fail ? 1 : 0;
}
