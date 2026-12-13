/* Kobi r4 语音协议测试：纯逻辑单元测试 + 连本地 mock 服务器（tests/mock_voice_server.py）的端到端场景。
 * 覆盖：状态机、流式播放缓冲、打断、超时、错误显示（「错误」/「未配置」）、函数调用、实时模式。 */
#include "kv_core.h"
#include "kprov.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#include <unistd.h>

extern const kv_os_t KV_POSIX;
extern volatile int g_mic_pos, g_mic_speech_from, g_mic_speech_to, g_mic_fail, g_speed, g_wn_hit_after, g_wn_feeds;
extern volatile long g_spk_samples, g_spk_writes;
extern char g_log[];

static int g_pass, g_fail;
#define CHECK(c, ...) do { if (c) g_pass++; else { g_fail++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static const char *MOCKLOG = "/tmp/kvmock.log";
int mock_port;
static int PORT = 18765;

/* ---------------- 事件记录 ---------------- */
static pthread_mutex_t emx = PTHREAD_MUTEX_INITIALIZER;
static char states[256]; static int nstates;
static char user_final[512], user_partial[512], ai_text[1024], ai_done[1024], emo[32], tool_name[64], tool_args[256], err_text[128], test_text[128], test_reason[160], done_detail[32];
static kv_err_t last_err, ai_done_err, test_err; static int n_err, n_done, n_wake, n_test, n_tool, n_level, n_user_final;
static void reset_ev(void)
{
    pthread_mutex_lock(&emx);
    states[0] = 0; nstates = 0; user_final[0] = user_partial[0] = ai_text[0] = ai_done[0] = emo[0] = tool_name[0] = tool_args[0] = err_text[0] = test_text[0] = test_reason[0] = done_detail[0] = 0;
    last_err = ai_done_err = test_err = KV_OK; n_err = n_done = n_wake = n_test = n_tool = n_level = n_user_final = 0;
    pthread_mutex_unlock(&emx);
    g_spk_samples = g_spk_writes = 0; g_mic_pos = 0; g_mic_fail = 0; g_mic_speech_from = 12000; g_mic_speech_to = 48000;
    FILE *f = fopen(MOCKLOG, "a"); if (f) { fputs("----\n", f); fclose(f); }
}
static void on_event(const kv_event_t *e, void *ud)
{
    (void)ud;
    pthread_mutex_lock(&emx);
    static const char C[] = "ICLTSE";
    switch (e->type) {
    case KV_EV_STATE: if (nstates < 250) { states[nstates++] = C[e->state]; states[nstates] = 0; } break;
    case KV_EV_USER_PARTIAL: snprintf(user_partial, sizeof user_partial, "%s", e->text); break;
    case KV_EV_USER_FINAL: if (e->text && *e->text) { snprintf(user_final, sizeof user_final, "%s", e->text); n_user_final++; } break;
    case KV_EV_AI_DELTA: snprintf(ai_text, sizeof ai_text, "%s", e->text); break;
    case KV_EV_AI_DONE: snprintf(ai_done, sizeof ai_done, "%s", e->text); ai_done_err = e->err; snprintf(done_detail, sizeof done_detail, "%s", e->detail ? e->detail : ""); n_done++; break;
    case KV_EV_EMOTION: snprintf(emo, sizeof emo, "%s", e->text); break;
    case KV_EV_TOOL: snprintf(tool_name, sizeof tool_name, "%s", e->text); n_tool++; break;
    case KV_EV_ERROR: last_err = e->err; n_err++; snprintf(err_text, sizeof err_text, "%s", kv_err_text(e->err)); break;
    case KV_EV_WAKE: n_wake++; break;
    case KV_EV_LEVEL: n_level++; break;
    case KV_EV_READ_DONE:
    case KV_EV_TEST: test_err = e->err; n_test++; snprintf(test_text, sizeof test_text, "%s", e->err ? kv_err_text(e->err) : "OK"); snprintf(test_reason, sizeof test_reason, "%s", e->text ? e->text : ""); break;
    }
    pthread_mutex_unlock(&emx);
}
static bool tool_exec(const char *name, const char *args, char *res, size_t cap, void *ud)
{
    (void)ud;
    pthread_mutex_lock(&emx); snprintf(tool_args, sizeof tool_args, "%s:%s", name, args); pthread_mutex_unlock(&emx);
    if (strstr(args, "11")) { snprintf(res, cap, "{\"ok\":false,\"status\":\"awaiting_confirm\"}"); return true; }
    if (strstr(args, "13")) { snprintf(res, cap, "{\"ok\":false,\"error\":\"bad_args\"}"); return false; }
    snprintf(res, cap, "{\"ok\":true}");
    return true;
}
static char *build_msgs(const char *user, void *ud)
{
    (void)ud;
    cJSON *a = cJSON_CreateArray(), *s = cJSON_CreateObject(), *u = cJSON_CreateObject();
    cJSON_AddStringToObject(s, "role", "system"); cJSON_AddStringToObject(s, "content", "你是 Kobi。回复开头加 [emo:情绪]。");
    cJSON_AddStringToObject(u, "role", "user"); cJSON_AddStringToObject(u, "content", user);
    cJSON_AddItemToArray(a, s); cJSON_AddItemToArray(a, u);
    char *r = cJSON_PrintUnformatted(a); cJSON_Delete(a); return r;
}
static bool wait_idle(int ms) { for (int i = 0; i < ms / 20; i++) { if (!kv_busy()) return true; usleep(20000); } return false; }
static bool wait_state(kv_state_t s, int ms) { for (int i = 0; i < ms / 10; i++) { if (kv_state() == s) return true; usleep(10000); } return false; }
static int mock_count(const char *needle, const char *since_marker_last)
{
    (void)since_marker_last;
    FILE *f = fopen(MOCKLOG, "r"); if (!f) return -1;
    static char buf[1 << 20]; size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0;
    char *last = buf, *p; while ((p = strstr(last, "----\n"))) last = p + 5;   /* 只看本场景 */
    int c = 0; for (p = last; (p = strstr(p, needle)); p++) c++;
    return c;
}
static int mock_violations_total(void)
{
    FILE *f = fopen(MOCKLOG, "r"); if (!f) return -1;
    static char buf[1 << 20]; size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0;
    int c = 0; for (char *p = buf; (p = strstr(p, "VIOLATION")); p++) { c++; if (c < 5) { char l[160]; sscanf(p, "%159[^\n]", l); printf("  mock: %s\n", l); } }
    return c;
}
static kv_config_t cfg(const char *ds_key, const char *chat_key, int mode)
{
    kv_config_t c; memset(&c, 0, sizeof c);
    kv_settings_defaults(&c.set);
    c.set.mode = mode; c.set.continuous = false;
    snprintf(c.set.ds_host, sizeof c.set.ds_host, "ws://127.0.0.1:%d", PORT);
    snprintf(c.ds_key, sizeof c.ds_key, "%s", ds_key);
    snprintf(c.chat_base, sizeof c.chat_base, "http://127.0.0.1:%d/v1", PORT);
    snprintf(c.chat_key, sizeof c.chat_key, "%s", chat_key);
    snprintf(c.chat_model, sizeof c.chat_model, "deepseek-chat");
    snprintf(c.lang_hint, sizeof c.lang_hint, "zh");
    snprintf(c.instructions, sizeof c.instructions, "你是 Kobi。");
    return c;
}

/* ================= 纯逻辑单元测试 ================= */
static void unit(void)
{
    printf("[unit]\n");
    char b[64]; kv_b64_encode((const uint8_t *)"Man", 3, b); CHECK(!strcmp(b, "TWFu"), "b64 %s", b);
    kv_b64_encode((const uint8_t *)"Ma", 2, b); CHECK(!strcmp(b, "TWE="), "b64 pad");
    uint8_t d[16]; CHECK(kv_b64_decode("TWE=", 4, d, 16) == 2 && d[1] == 'a', "b64 dec");
    CHECK(kv_b64_decode("T$E=", 4, d, 16) < 0, "b64 invalid");
    uint8_t h[20]; kv_sha1((const uint8_t *)"abc", 3, h);
    CHECK(h[0] == 0xa9 && h[1] == 0x99 && h[19] == 0x9d, "sha1 abc");
    /* RFC 6455 示例：dGhlIHNhbXBsZSBub25jZQ== → s3pPLMBiTxaQ9kYGzzhZRbK+xOo= */
    const char *cat = "dGhlIHNhbXBsZSBub25jZQ==258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    kv_sha1((const uint8_t *)cat, strlen(cat), h); kv_b64_encode(h, 20, b);
    CHECK(!strcmp(b, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="), "ws accept %s", b);
    kv_url_t u;
    CHECK(kv_url_parse("wss://dashscope.aliyuncs.com/api-ws/v1/inference", &u) && u.tls && u.port == 443 && !strcmp(u.host, "dashscope.aliyuncs.com") && !strcmp(u.path, "/api-ws/v1/inference"), "url wss");
    CHECK(kv_url_parse("ws://127.0.0.1:9000/api-ws/v1/realtime?model=x", &u) && !u.tls && u.port == 9000 && !strcmp(u.path, "/api-ws/v1/realtime?model=x"), "url ws port");
    CHECK(!kv_url_parse("ftp://x/", &u), "url bad scheme");
    /* 重采样 24k→16k：样本数 2/3，正弦频率保持 */
    int16_t in[2400], out[1700]; kv_rs_t rs = {0};
    for (int i = 0; i < 2400; i++) in[i] = (int16_t)(8000 * __builtin_sin(2 * 3.14159265 * 500 * i / 24000.0));
    int m = kv_resample_24_16(&rs, in, 2400, out);
    CHECK(m == 1600, "resample count %d", m);
    int zc = 0; for (int i = 1; i < m; i++) if ((out[i - 1] < 0) != (out[i] < 0)) zc++;
    CHECK(zc >= 95 && zc <= 105, "resample freq zc=%d", zc);   /* 0.1 s × 500 Hz × 2 ≈ 100 */
    /* VAD */
    kv_vad_t v; kv_vad_init(&v, 800, 6000, 15000);
    int16_t sil[2400] = {0}, sp[2400]; for (int i = 0; i < 2400; i++) sp[i] = (int16_t)(5000 * __builtin_sin(i * .2));
    bool e = false; for (int i = 0; i < 5; i++) e = kv_vad_feed(&v, sil, 2400, 24000);
    CHECK(!e && !v.speaking, "vad silence");
    for (int i = 0; i < 10; i++) e = kv_vad_feed(&v, sp, 2400, 24000);
    CHECK(!e && v.speaking, "vad speaking");
    for (int i = 0; i < 9 && !e; i++) e = kv_vad_feed(&v, sil, 2400, 24000);
    CHECK(e && v.ended && v.quiet_ms >= 800, "vad end after silence");
    kv_vad_init(&v, 800, 1000, 15000); e = false; for (int i = 0; i < 12 && !e; i++) e = kv_vad_feed(&v, sil, 2400, 24000);
    CHECK(e && v.nospeech, "vad nospeech");
    kv_vad_init(&v, 800, 6000, 2000); e = false; for (int i = 0; i < 30 && !e; i++) e = kv_vad_feed(&v, sp, 2400, 24000);
    CHECK(e && v.timeout && v.ended, "vad max length");
    /* 环形缓冲：预缓冲、欠载、溢出、打断清空、eos */
    static int16_t mem[1000]; kv_ring_t r; kv_ring_init(&r, mem, 1000, 300);
    int16_t x[600] = {0}, y[600];
    kv_ring_write(&r, x, 200); CHECK(kv_ring_read(&r, y, 100) == 0, "ring prebuffer holds");
    kv_ring_write(&r, x, 200); CHECK(kv_ring_read(&r, y, 100) == 100, "ring starts after prebuf");
    CHECK(kv_ring_read(&r, y, 600) == 300, "ring read rest");
    CHECK(kv_ring_read(&r, y, 10) == 0 && r.underruns == 1, "ring underrun counted");
    CHECK(kv_ring_write(&r, x, 600) == 600 && kv_ring_write(&r, x, 600) == 400 && r.overflows == 1, "ring overflow partial");
    kv_ring_flush(&r); CHECK(r.count == 0 && kv_ring_drained(&r), "ring flush = drained");
    kv_ring_write(&r, x, 50); kv_ring_eos(&r); CHECK(kv_ring_read(&r, y, 100) == 50 && kv_ring_drained(&r), "ring eos plays short tail");
    /* 分句 */
    const char *t = "你好呀！我是 Kobi。今天想聊点什么";
    int c1 = kv_sentence_cut(t, 0, false); CHECK(c1 > 0 && !strncmp(t, "你好呀！", (size_t)c1), "cut 1 (%d)", c1);
    int c2 = kv_sentence_cut(t, c1, false); CHECK(c2 > c1 && !strncmp(t + c1, "我是 Kobi。", (size_t)(c2 - c1)), "cut 2");
    CHECK(kv_sentence_cut(t, c2, false) == -1, "cut incomplete waits");
    CHECK(kv_sentence_cut(t, c2, true) == (int)strlen(t), "cut force");
    CHECK(kv_sentence_cut("pi is 3.14 ok", 0, false) == -1, "cut no split on decimal");
    /* 情绪标记 */
    char em[24]; const char *vis; bool pend;
    CHECK(kv_strip_emo("[emo:happy]你好", em, sizeof em, &vis, &pend) && !strcmp(em, "happy") && !strcmp(vis, "你好"), "emo full");
    CHECK(!kv_strip_emo("[em", em, sizeof em, &vis, &pend) && pend, "emo pending prefix");
    CHECK(!kv_strip_emo("[emo:hap", em, sizeof em, &vis, &pend) && pend, "emo pending body");
    CHECK(!kv_strip_emo("你好", em, sizeof em, &vis, &pend) && !pend && !strcmp(vis, "你好"), "emo none");
    /* 错误文本：UI 只显示「未配置」或「错误」 */
    CHECK(!strcmp(kv_err_text(KV_E_NOCFG), "未配置") && !strcmp(kv_err_text(KV_E_AUTH), "错误") && !strcmp(kv_err_text(KV_E_TIMEOUT), "错误"), "err text");
    /* 状态机 */
    kv_state_t s = KV_ST_IDLE;
    s = kv_sm_next(s, KVE_START); CHECK(s == KV_ST_CONNECTING, "sm start");
    s = kv_sm_next(s, KVE_CONNECTED); CHECK(s == KV_ST_LISTENING, "sm listen");
    s = kv_sm_next(s, KVE_FIRST_AUDIO); CHECK(s == KV_ST_SPEAKING, "sm speak (rt)");
    s = kv_sm_next(KV_ST_LISTENING, KVE_SPEECH_END); CHECK(s == KV_ST_THINKING, "sm think");
    CHECK(kv_sm_next(KV_ST_SPEAKING, KVE_INTERRUPT) == KV_ST_IDLE, "sm interrupt");
    CHECK(kv_sm_next(KV_ST_SPEAKING, KVE_RELISTEN) == KV_ST_LISTENING, "sm relisten");
    CHECK(kv_sm_next(KV_ST_THINKING, KVE_ERROR) == KV_ST_ERROR, "sm error");
    /* 协议：请求体字段与文档一致 */
    char *j = kv_asr_run_task("t1", "paraformer-realtime-v2", 24000, "zh");
    cJSON *o = cJSON_Parse(j);
    CHECK(!strcmp(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "header"), "action")->valuestring, "run-task"), "asr action");
    cJSON *pl = cJSON_GetObjectItem(o, "payload");
    CHECK(!strcmp(cJSON_GetObjectItem(pl, "function")->valuestring, "recognition") && cJSON_GetObjectItem(cJSON_GetObjectItem(pl, "parameters"), "sample_rate")->valueint == 24000, "asr payload");
    cJSON_Delete(o); free(j);
    j = kv_dash_finish_task("t1", true); CHECK(strstr(j, "\"directive\":\"cancel\"") != NULL, "tts cancel directive"); free(j);
    j = kv_tts_run_task("t2", "cosyvoice-v3-flash", "longxiaochun_v3", 24000, 50, 1.f);
    CHECK(strstr(j, "\"function\":\"SpeechSynthesizer\"") && strstr(j, "\"text_type\":\"PlainText\"") && strstr(j, "\"format\":\"pcm\"") && strstr(j, "\"rate\":1"), "tts run-task"); free(j);
    /* r4.0 语速：voice.ttsSpeed 0..100 → rate = 2^((speed−50)/50)，0.5–2 倍，两位小数；越界按 1 倍 */
    CHECK(kv_tts_rate(0) == 0.5f && kv_tts_rate(50) == 1.f && kv_tts_rate(100) == 2.f, "rate 端点 %.3f %.3f %.3f", kv_tts_rate(0), kv_tts_rate(50), kv_tts_rate(100));
    CHECK(fabsf(kv_tts_rate(75) - 1.41f) < 1e-4f && fabsf(kv_tts_rate(25) - 0.71f) < 1e-4f, "rate 75→1.41 25→0.71（%.3f %.3f）", kv_tts_rate(75), kv_tts_rate(25));
    CHECK(kv_tts_rate(-1) == 1.f && kv_tts_rate(101) == 1.f, "rate 越界按 50");
    { float prev = 0; bool mono = true; for (int s = 0; s <= 100; s++) { float r = kv_tts_rate(s); if (r < prev) mono = false; prev = r; } CHECK(mono, "rate 单调不减"); }
    j = kv_tts_run_task("t3", "cosyvoice-v3-flash", "longxiaochun_v3", 24000, 50, kv_tts_rate(100)); CHECK(strstr(j, "\"rate\":2") != NULL, "run-task rate 2：%s", j); free(j);
    j = kv_tts_run_task("t4", "cosyvoice-v3-flash", "longxiaochun_v3", 24000, 50, kv_tts_rate(75)); CHECK(strstr(j, "\"rate\":1.41") != NULL, "run-task rate 1.41：%s", j); free(j);
    j = kv_tts_run_task("t5", "cosyvoice-v3-flash", "longxiaochun_v3", 24000, 50, 9.f); CHECK(strstr(j, "\"rate\":1") != NULL, "run-task 越界 rate → 1"); free(j);
    { kv_settings_t vs; kv_settings_defaults(&vs); CHECK(vs.tts_speed == 50, "默认语速 50"); vs.tts_speed = 300; kv_settings_sanitize(&vs); CHECK(vs.tts_speed == 50, "语速越界回默认"); vs.tts_speed = 0; kv_settings_sanitize(&vs); CHECK(vs.tts_speed == 0, "语速 0 合法"); }
    /* 文档示例事件解析 */
    kd_event_t ev;
    CHECK(kv_dash_parse("{\"header\":{\"task_id\":\"x\",\"event\":\"result-generated\",\"attributes\":{}},\"payload\":{\"output\":{\"sentence\":{\"begin_time\":170,\"end_time\":null,\"text\":\"好，我知道了\",\"heartbeat\":false,\"sentence_end\":true,\"words\":[]}},\"usage\":{\"duration\":3}}}", &ev)
          && ev.ev == KD_RESULT && ev.sentence_end && !strcmp(ev.text, "好，我知道了"), "dash result");
    CHECK(kv_dash_parse("{\"header\":{\"task_id\":\"x\",\"event\":\"task-failed\",\"error_code\":\"CLIENT_ERROR\",\"error_message\":\"request timeout after 23 seconds.\",\"attributes\":{}},\"payload\":{}}", &ev)
          && ev.ev == KD_FAILED && !strcmp(ev.err_code, "CLIENT_ERROR"), "dash failed");
    kr_event_t re;
    CHECK(kv_rt_parse("{\"event_id\":\"e\",\"type\":\"response.function_call_arguments.done\",\"response_id\":\"r\",\"item_id\":\"i\",\"output_index\":0,\"name\":\"get_current_weather\",\"call_id\":\"call_2be\",\"arguments\":\" {\\\"location\\\": \\\"北京\\\"}\"}", &re)
          && re.ev == KR_FUNC_DONE && !strcmp(re.call_id, "call_2be") && strstr(re.args, "北京"), "rt func done"); kv_rt_event_free(&re);
    CHECK(kv_rt_parse("{\"type\":\"response.audio.delta\",\"delta\":\"AAABAA==\"}", &re) && re.ev == KR_AUDIO_DELTA && re.audio_len == 4, "rt audio"); kv_rt_event_free(&re);
    CHECK(kv_rt_parse("{\"type\":\"error\",\"error\":{\"type\":\"invalid_request_error\",\"code\":\"invalid_value\",\"message\":\"m\"}}", &re) && re.ev == KR_ERROR && !strcmp(re.err_code, "invalid_value"), "rt error"); kv_rt_event_free(&re);
    kv_config_t kc = cfg("k", "k", KV_MODE_REALTIME);
    j = kv_rt_session_update(&kc, kv_tools_realtime());
    CHECK(strstr(j, "\"turn_detection\":null") && strstr(j, "\"qwen3-asr-flash-realtime\"") && strstr(j, "\"tools\":[{\"type\":\"function\""), "rt session.update"); free(j);
    int16_t pcm[4] = {0, 1, 2, 3}; j = kv_rt_append(pcm, 4); CHECK(strstr(j, "\"type\":\"input_audio_buffer.append\"") && strstr(j, "\"audio\":\"AAABAAIAAwA=\""), "rt append b64"); free(j);
    /* SSE：百炼 Function Calling 文档的流式 tool_calls 片段 */
    kv_sse_t sse; kv_sse_init(&sse);
    const char *s1 = "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_8f08\",\"type\":\"function\",\"function\":{\"name\":\"get_current_weather\",\"arguments\":\"{\\\"location\\\":\"}}]}}]}\n\n"
                     "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"\",\"function\":{\"arguments\":\" \\\"杭州\\\"}\"}}]},\"finish_reason\":\"tool_calls\"}]}\n\ndata: [DONE]\n\n";
    for (size_t i = 0; i < strlen(s1); i += 7) kv_sse_feed(&sse, s1 + i, strlen(s1) - i < 7 ? strlen(s1) - i : 7, NULL, NULL);   /* 任意切块 */
    CHECK(sse.n_tc == 1 && !strcmp(sse.tc[0].id, "call_8f08") && !strcmp(sse.tc[0].name, "get_current_weather") && !strcmp(sse.tc[0].args, "{\"location\": \"杭州\"}") && sse.done && !strcmp(sse.finish, "tool_calls"), "sse tool_calls accumulate");
    const char *res[1] = {"{\"ok\":true}"};
    j = kv_msgs_append_tools("[{\"role\":\"user\",\"content\":\"q\"}]", &sse, res);
    CHECK(strstr(j, "\"tool_call_id\":\"call_8f08\"") && strstr(j, "\"role\":\"tool\""), "msgs append tools"); free(j);
    kv_sse_free(&sse);
    j = kv_chat_body("deepseek-chat", "[]", kv_tools_openai(), 0, "https://api.deepseek.com/v1");
    CHECK(strstr(j, "\"thinking\":{\"type\":\"disabled\"}") && strstr(j, "\"stream\":true"), "deepseek thinking off"); free(j);
    j = kv_chat_body("qwen-plus", "[]", kv_tools_openai(), 0, "https://dashscope.aliyuncs.com/compatible-mode/v1");
    CHECK(strstr(j, "\"enable_thinking\":false") != NULL, "qwen thinking off"); free(j);
    cJSON *tl = cJSON_Parse(kv_tools_openai()); CHECK(tl && cJSON_GetArraySize(tl) == 6, "tools json valid (6)"); cJSON_Delete(tl);
    /* 配置检查：缺 Key = 未配置 */
    kc = cfg("", "k", KV_MODE_PIPE); const char *what;
    CHECK(kv_config_check(&kc, &what) == KV_E_NOCFG && what, "nocfg ds key");
    kc = cfg("k", "", KV_MODE_PIPE); CHECK(kv_config_check(&kc, &what) == KV_E_NOCFG, "nocfg chat");
    kc = cfg("k", "", KV_MODE_REALTIME); CHECK(kv_config_check(&kc, &what) == KV_OK, "realtime needs no chat key");
    /* 9 语种 */
    for (int l = 0; l < KV_LANG_N; l++) for (int i = 0; i < KS__N; i++) if (!kv_str((kv_str_id_t)i, l)[0]) { CHECK(0, "i18n empty %d/%d", l, i); }
    CHECK(!strcmp(kv_str(KS_NOCFG, 0), "未配置") && !strcmp(kv_str(KS_ERROR, 0), "错误") && !strcmp(kv_str(KS_NOCFG, 99), "未配置"), "i18n zh + fallback");
}

/* ================= 端到端（mock） ================= */
static void scen(const char *name) { printf("[%s]\n", name); reset_ev(); }
static void e2e(void)
{
    kv_config_t c;
    scen("pipe ok (VAD)");
    c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE);
    CHECK(kv_start(&c, false) == KV_OK, "start");
    CHECK(wait_idle(20000), "finished");
    CHECK(!strcmp(user_final, "你好，我知道了"), "user final '%s'", user_final);
    CHECK(!strcmp(ai_done, "你好呀！我是 Kobi。今天想聊点什么？") && ai_done_err == KV_OK, "ai done '%s' err=%d", ai_done, ai_done_err);
    CHECK(!strcmp(emo, "happy"), "emotion '%s'", emo);
    CHECK(strstr(states, "CLTSI") != NULL, "states %s", states);
    CHECK(g_spk_samples > 24000 / 2, "played %ld samples", g_spk_samples);
    CHECK(mock_count("tts text=", NULL) >= 2, "tts got sentences streamed (%d)", mock_count("tts text=", NULL));
    CHECK(mock_count("enable_thinking=None", NULL) >= 1 && mock_count("thinking=None", NULL) >= 1, "no vendor flag for unknown host");
    CHECK(n_level >= 1 && n_err == 0, "levels %d errs %d", n_level, n_err);
    CHECK(mock_count("tts rate=1.00", NULL) == 1, "默认语速：rate=1.00 上线（%d）", mock_count("tts rate=1.00", NULL));

    scen("pipe tts speed 100 (r4.0 voice.ttsSpeed)");
    c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE); c.set.tts_speed = 100;
    CHECK(kv_start(&c, false) == KV_OK, "start");
    CHECK(wait_idle(20000), "finished");
    CHECK(mock_count("tts rate=2.00", NULL) == 1 && mock_count("tts rate=1.00", NULL) == 0, "语速 100 → rate=2.00 发到服务端");
    CHECK(n_err == 0 && g_spk_samples > 0, "errs %d", n_err);

    scen("pipe tts speed 0");
    c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE); c.set.tts_speed = 0;
    CHECK(kv_start(&c, false) == KV_OK, "start");
    CHECK(wait_idle(20000), "finished");
    CHECK(mock_count("tts rate=0.50", NULL) == 1, "语速 0 → rate=0.50");

    scen("pipe tool call (set_volume)");
    c = cfg("sk-tool", "sk-tool", KV_MODE_PIPE);
    CHECK(kv_start(&c, false) == KV_OK, "start");
    CHECK(wait_idle(20000), "finished");
    CHECK(!strcmp(user_final, "把音量调到三十。"), "user '%s'", user_final);
    CHECK(n_tool == 1 && !strcmp(tool_name, "set_volume") && strstr(tool_args, "\"level\": 30"), "tool %s %s", tool_name, tool_args);
    CHECK(!strcmp(ai_done, "好的，音量调到 30 了。"), "ai '%s'", ai_done);
    CHECK(mock_count("last_role=tool", NULL) == 1, "second round carries tool result");

    /* r4.2：识别 / 合成走 HTTP 供应商（OpenAI 兼容、火山），对话仍走 mock chat；三种 ASR × 三种 TTS 的关键组合 */
    {
        static const struct { int asr, tts; const char *name; } COMBO[] = {
            {KV_SP_DEEPSEEK,KV_SP_DEEPSEEK,"DeepSeek ASR and TTS"},
            {KV_SP_OPENAI, KV_SP_OPENAI, "asr openai + tts openai"}, {KV_SP_VOLC, KV_SP_VOLC, "asr volc + tts volc"},
            {KV_SP_OPENAI, KV_SP_DASHSCOPE, "asr openai + tts dashscope"}, {KV_SP_DASHSCOPE, KV_SP_OPENAI, "asr dashscope + tts openai"},
            {KV_SP_VOLC, KV_SP_OPENAI, "asr volc + tts openai"}, {KV_SP_DASHSCOPE, KV_SP_VOLC, "asr dashscope + tts volc"},
        };
        for (int k = 0; k < (int)(sizeof COMBO / sizeof COMBO[0]); k++) {
            scen(COMBO[k].name);
            c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE);
            c.asr_api = COMBO[k].asr; c.tts_api = COMBO[k].tts;
            snprintf(c.asr_base, sizeof c.asr_base, "http://127.0.0.1:%d%s", PORT, c.asr_api == KV_SP_OPENAI ? "/v1" : "");
            snprintf(c.asr_model, sizeof c.asr_model, "%s", c.asr_api == KV_SP_OPENAI ? "whisper-1" : "volc.bigasr.auc_turbo");
            snprintf(c.asr_app, sizeof c.asr_app, "app123"); snprintf(c.asr_key, sizeof c.asr_key, "%s", c.asr_api == KV_SP_VOLC ? "vk-ok" : "sk-ok");
            snprintf(c.tts_base, sizeof c.tts_base, "http://127.0.0.1:%d%s", PORT, c.tts_api == KV_SP_OPENAI ? "/v1" : "");
            snprintf(c.tts_model, sizeof c.tts_model, "%s", c.tts_api == KV_SP_OPENAI ? "tts-1" : "volcano_tts");
            snprintf(c.tts_voice, sizeof c.tts_voice, "%s", c.tts_api == KV_SP_DEEPSEEK ? "stella" : c.tts_api == KV_SP_OPENAI ? "alloy" : "zh_female_cancan_mars_bigtts");
            snprintf(c.tts_app, sizeof c.tts_app, "app123"); snprintf(c.tts_key, sizeof c.tts_key, "%s", c.tts_api == KV_SP_VOLC ? "vk-ok" : "sk-ok");
            if (c.asr_api != KV_SP_DASHSCOPE && c.tts_api != KV_SP_DASHSCOPE) c.ds_key[0] = 0;   /* 都不用百炼：不需要它的 Key */
            CHECK(kv_config_check(&c, NULL) == KV_OK, "配置齐全");
            CHECK(kv_start(&c, false) == KV_OK, "start");
            CHECK(wait_idle(20000), "finished");
            CHECK(!strcmp(user_final, "你好，我知道了"), "识别 '%s'", user_final);
            CHECK(!strcmp(ai_done, "你好呀！我是 Kobi。今天想聊点什么？") && ai_done_err == KV_OK, "回答 '%s' err=%d", ai_done, ai_done_err);
            CHECK(g_spk_samples >= 24000 * 3 / 10, "播放了 %ld 样本", g_spk_samples);
            const char *an = c.asr_api == KV_SP_DEEPSEEK ? "deepseek-asr" : c.asr_api == KV_SP_OPENAI ? "oa-asr model=whisper-1" : c.asr_api == KV_SP_VOLC ? "volc-asr app=app123" : "asr audio bytes=";
            const char *tn = c.tts_api == KV_SP_DEEPSEEK ? "deepseek-tts" : c.tts_api == KV_SP_OPENAI ? "oa-tts text=" : c.tts_api == KV_SP_VOLC ? "volc-tts text=" : "tts text=";
            CHECK(mock_count(an, NULL) >= 1, "识别请求到了正确的供应商（%s：%d）", an, mock_count(an, NULL));
            CHECK(mock_count(tn, NULL) >= 2, "合成按句请求到正确的供应商（%s：%d）", tn, mock_count(tn, NULL));
            CHECK(n_err == 0, "errs %d", n_err);
            if (c.asr_api == KV_SP_OPENAI) CHECK(mock_count("rate=24000", NULL) >= 1, "WAV 头 24 kHz");
        }
        scen("asr volc 鉴权失败 → 错误");
        c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE); c.asr_api = KV_SP_VOLC; c.tts_api = KV_SP_OPENAI;
        snprintf(c.asr_base, sizeof c.asr_base, "http://127.0.0.1:%d", PORT); snprintf(c.asr_model, sizeof c.asr_model, "volc.bigasr.auc_turbo");
        snprintf(c.asr_app, sizeof c.asr_app, "app123"); snprintf(c.asr_key, sizeof c.asr_key, "vk-bad");
        snprintf(c.tts_base, sizeof c.tts_base, "http://127.0.0.1:%d/v1", PORT); snprintf(c.tts_model, sizeof c.tts_model, "tts-1"); snprintf(c.tts_key, sizeof c.tts_key, "sk-ok");
        kv_start(&c, false); CHECK(wait_idle(10000), "finished");
        CHECK(n_err == 1 && last_err == KV_E_AUTH && n_done == 0, "volc 45000010 → 错误（%d）", last_err);
        scen("tts openai 401 → 错误，文字保留");
        c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE); c.tts_api = KV_SP_OPENAI;
        snprintf(c.tts_base, sizeof c.tts_base, "http://127.0.0.1:%d/v1", PORT); snprintf(c.tts_model, sizeof c.tts_model, "tts-1"); snprintf(c.tts_key, sizeof c.tts_key, "sk-bad");
        kv_start(&c, false); CHECK(wait_idle(20000), "finished");
        CHECK(ai_done_err == KV_E_TTS_AUTH && !strcmp(ai_done, "你好呀！我是 Kobi。今天想聊点什么？") && g_spk_samples == 0, "合成鉴权失败 err=%d", ai_done_err);
        scen("缺识别 Key → 未配置");
        c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE); c.asr_api = KV_SP_OPENAI; snprintf(c.asr_base, sizeof c.asr_base, "http://x/v1"); snprintf(c.asr_model, sizeof c.asr_model, "whisper-1");
        CHECK(kv_start(&c, false) == KV_E_NOCFG, "nocfg");
    }

    scen("pipe 401 → 错误");
    c = cfg("sk-ok", "sk-bad", KV_MODE_PIPE);
    kv_start(&c, false); CHECK(wait_idle(20000), "finished");
    CHECK(n_err == 1 && last_err == KV_E_AUTH && !strcmp(err_text, "错误"), "auth err=%d '%s'", last_err, err_text);
    CHECK(g_spk_samples == 0, "nothing played on auth error");

    scen("ws 401 → 错误");
    c = cfg("sk-bad", "sk-ok", KV_MODE_PIPE);
    kv_start(&c, false); CHECK(wait_idle(10000), "finished");
    CHECK(last_err == KV_E_AUTH, "ws auth err=%d", last_err);

    scen("未配置");
    c = cfg("", "sk-ok", KV_MODE_PIPE);
    CHECK(kv_start(&c, false) == KV_E_NOCFG && !strcmp(kv_err_text(KV_E_NOCFG), "未配置"), "nocfg");
    CHECK(!kv_busy(), "not started");

    scen("asr task-failed");
    c = cfg("sk-asrfail", "sk-ok", KV_MODE_PIPE);
    kv_start(&c, false); CHECK(wait_idle(10000), "finished");
    CHECK(last_err == KV_E_SERVER && strchr(states, 'E'), "asr fail err=%d states=%s", last_err, states);

    scen("tts task-failed (text kept)");
    c = cfg("sk-ttsfail", "sk-ok", KV_MODE_PIPE);
    /* ASR 用同一个 Key：mock 的 sk-ttsfail 只让 TTS 失败 */
    kv_start(&c, false); CHECK(wait_idle(20000), "finished");
    CHECK(!strcmp(ai_done, "你好呀！我是 Kobi。今天想聊点什么？"), "text still shown '%s'", ai_done);
    CHECK(ai_done_err == KV_E_TTS_REJECTED && n_err == 0 && !strcmp(done_detail, "tts"), "tts fail err=%d", last_err);

    scen("timeout (no task-started)");
    c = cfg("sk-silent", "sk-ok", KV_MODE_PIPE);
    uint32_t t0 = KV_POSIX.now_ms();
    kv_start(&c, false); CHECK(wait_idle(15000), "finished");
    uint32_t dt = KV_POSIX.now_ms() - t0;
    CHECK(last_err == KV_E_TIMEOUT && dt >= 5500 && dt < 9000, "timeout err=%d after %u ms", last_err, dt);

    scen("stream cut → 中断");
    c = cfg("sk-ok", "sk-cut", KV_MODE_PIPE);
    kv_start(&c, false); CHECK(wait_idle(20000), "finished");
    CHECK(last_err == KV_E_NET && ai_done_err == KV_E_NET, "cut err=%d/%d", last_err, ai_done_err);
    CHECK(strstr(ai_done, "你好呀！") != NULL, "partial text kept '%s'", ai_done);

    scen("interrupt while speaking");
    g_speed = 1;   /* 实时速度播放，才来得及打断 */
    c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE);
    kv_start(&c, false);
    CHECK(wait_state(KV_ST_SPEAKING, 15000), "reached speaking");
    usleep(150000);
    long before = g_spk_samples;
    uint32_t ti = KV_POSIX.now_ms();
    kv_interrupt();
    CHECK(wait_idle(3000), "stopped quickly (%u ms)", KV_POSIX.now_ms() - ti);
    CHECK(KV_POSIX.now_ms() - ti < 1500, "interrupt latency %u ms", KV_POSIX.now_ms() - ti);
    CHECK(g_spk_samples - before < 24000, "playback stopped (%ld more)", g_spk_samples - before);
    usleep(200000);
    /* 合成比播放快：打断时若合成任务还在，必须发 finish-task directive=cancel；若已 task-finished，只需停播放 */
    CHECK(mock_count("tts finish directive=cancel", NULL) == 1 || mock_count("tts finish directive=None", NULL) == 1, "cosyvoice task ended (cancel or finished)");
    CHECK(kv_state() == KV_ST_IDLE && n_err == 0, "idle, no error (state %d errs %d)", kv_state(), n_err);
    g_speed = 20;

    scen("push to talk");
    g_mic_speech_from = 0; g_mic_speech_to = 1 << 30;   /* 一直在说：只能靠松开结束 */
    c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE);
    kv_start(&c, true);
    CHECK(wait_state(KV_ST_LISTENING, 5000), "listening");
    usleep(400000);
    CHECK(kv_state() == KV_ST_LISTENING, "still listening while held");
    kv_ptt_release();
    CHECK(wait_idle(20000), "finished");
    CHECK(!strcmp(user_final, "你好，我知道了") && n_done == 1, "ptt turn done");

    scen("no speech → 没听清");
    g_mic_speech_from = 1 << 30;
    c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE);
    kv_start(&c, false); CHECK(wait_idle(12000), "finished");
    CHECK(last_err == KV_E_NOSPEECH && n_done == 0 && mock_count("chat model", NULL) == 0, "nospeech err=%d", last_err);

    scen("continuous: second turn silent ends quietly");
    c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE); c.set.continuous = true;
    kv_start(&c, false); CHECK(wait_idle(30000), "finished");
    CHECK(n_done == 1 && n_err == 0 && mock_count("run-task task=asr", NULL) == 2, "relistened once, ended quietly (done %d err %d asr %d)", n_done, n_err, mock_count("run-task task=asr", NULL));

    scen("mic failure");
    g_mic_fail = 1;
    c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE);
    kv_start(&c, false); CHECK(wait_idle(10000), "finished");
    CHECK(last_err == KV_E_AUDIO, "audio err=%d", last_err);

    scen("realtime ok");
    c = cfg("sk-ok", "", KV_MODE_REALTIME);
    CHECK(kv_start(&c, false) == KV_OK, "start");
    CHECK(wait_idle(20000), "finished");
    CHECK(!strcmp(user_final, "喂，你好。"), "user '%s'", user_final);
    CHECK(!strcmp(ai_done, "你好呀！有什么我可以帮你的吗？") && !strcmp(emo, "happy"), "ai '%s' emo '%s'", ai_done, emo);
    CHECK(strstr(states, "CLTSI") != NULL, "states %s", states);
    CHECK(g_spk_samples >= 3 * 4800, "played %ld", g_spk_samples);
    CHECK(mock_count("rt audio bytes=", NULL) == 1, "commit sent");

    scen("realtime tool (set_brightness)");
    c = cfg("sk-tool", "", KV_MODE_REALTIME);
    kv_start(&c, false); CHECK(wait_idle(20000), "finished");
    CHECK(n_tool == 1 && strstr(tool_args, "set_brightness") && strstr(tool_args, "40"), "tool %s", tool_args);
    CHECK(mock_count("rt tool output={\"ok\":true}", NULL) == 1, "function_call_output sent");
    CHECK(!strcmp(ai_done, "你好呀！有什么我可以帮你的吗？"), "continued answer '%s'", ai_done);

    scen("realtime error event");
    c = cfg("sk-rtfail", "", KV_MODE_REALTIME);
    kv_start(&c, false); CHECK(wait_idle(10000), "finished");
    CHECK(last_err == KV_E_SERVER && !strcmp(err_text, "错误"), "rt err=%d", last_err);

    scen("realtime interrupt");
    g_speed = 1;
    c = cfg("sk-ok", "", KV_MODE_REALTIME);
    kv_start(&c, false);
    CHECK(wait_state(KV_ST_SPEAKING, 15000), "speaking");
    kv_interrupt();
    CHECK(wait_idle(3000), "stopped");
    g_speed = 20;

    scen("reply audio busy must complete");
    c = cfg("sk-ok", "", KV_MODE_PIPE);
    CHECK(KV_POSIX.audio_acquire(0), "mock takes audio channel");
    CHECK(kv_say(&c,"你好，我是 Kobi。")==KV_OK && wait_idle(3000), "reply worker exits after acquire failure");
    CHECK(n_test==1 && test_err==KV_E_AUDIO && n_err==0 && !g_spk_samples, "READ_DONE emitted exactly once with audio error");
    CHECK(!KV_POSIX.audio_acquire(0), "failed worker did not release another owner's audio");
    KV_POSIX.audio_release();

    scen("reply audio recovers after busy");
    c = cfg("sk-ok", "", KV_MODE_PIPE);
    CHECK(kv_say(&c,"你好，我是 Kobi。")==KV_OK && wait_idle(10000) && n_test==1 && test_err==KV_OK && g_spk_samples>0,"text reply played");
    scen("speaker error");
    extern volatile int fail_spk; fail_spk=1;
    CHECK(kv_say(&c,"你好，我是 Kobi。")==KV_OK && wait_idle(10000) && n_test==1 && test_err==KV_E_AUDIO && !g_spk_samples,"write failure surfaced");
    fail_spk=0;
    scen("cancel holds audio ownership until player exits");
    extern volatile int g_spk_tail_hold_ms, g_audio_released_while_speaker_on;
    g_spk_tail_hold_ms = 1500;
    g_audio_released_while_speaker_on = 0;
    CHECK(kv_say(&c,"你好，我是 Kobi。")==KV_OK && wait_state(KV_ST_SPEAKING,5000), "reply starts speaking");
    CHECK(kv_test(&c) == KV_E_TTS_LOCAL_BUSY, "a running voice session is not reported as a provider error");
    kv_interrupt();
    CHECK(wait_idle(5000) && n_test==1, "cancel completes");
    CHECK(!g_audio_released_while_speaker_on, "audio owner is released after amp off");
    g_spk_tail_hold_ms = 0;

    scen("test button");
    c = cfg("sk-ok", "", KV_MODE_PIPE);
    kv_test(&c); CHECK(wait_idle(10000), "done");
    CHECK(n_test == 1 && test_err == KV_OK && g_spk_samples > 0, "test ok err=%d n=%d spk=%ld", test_err, n_test, g_spk_samples);
    reset_ev(); c = cfg("sk-bad", "", KV_MODE_PIPE);
    kv_test(&c); CHECK(wait_idle(10000), "done");
    CHECK(n_test == 1 && test_err == KV_E_TTS_AUTH && !strcmp(test_text, "错误"), "test auth err=%d n=%d", test_err, n_test);
    reset_ev(); c = cfg("sk-ok", "", KV_MODE_REALTIME);
    kv_test(&c); CHECK(wait_idle(10000), "done");
    CHECK(n_test == 1 && test_err == KV_OK, "test rt ok");

    static const struct { const char *key; kv_err_t expected; bool plays; } HTTP_TTS[] = {
        {"mock-tts-http-400", KV_E_TTS_REQUEST, false},
        {"mock-tts-http-401", KV_E_TTS_AUTH, false},
        {"mock-tts-http-402", KV_E_TTS_QUOTA, false},
        {"mock-tts-http-403", KV_E_TTS_AUTH, false},
        {"mock-tts-http-404", KV_E_TTS_ROUTE, false},
        {"mock-tts-http-429", KV_E_TTS_RATE, false},
        {"mock-tts-http-500", KV_E_TTS_REJECTED, false},
        {"mock-tts-http-503", KV_E_TTS_BUSY, false},
        {"mock-tts-http-504", KV_E_TTS_TIMEOUT, false},
        {"mock-tts-empty", KV_E_TTS_NO_AUDIO, false},
        {"mock-tts-single", KV_E_TTS_NO_AUDIO, false},
        {"mock-tts-odd", KV_E_TTS_ALIGNMENT, false},
        {"mock-tts-short-body", KV_E_TTS_CUT, false},
        {"mock-tts-cut-chunk", KV_E_TTS_CUT, false},
        {"mock-tts-cut-trailer", KV_E_TTS_CUT, false},
        {"mock-tts-bad-chunk", KV_E_TTS_FRAME, false},
        {"mock-tts-json200", KV_E_TTS_FORMAT, false},
        {"mock-tts-extended", KV_OK, true},
        {"mock-tts-close", KV_OK, true},
        {"mock-tts-retry", KV_OK, true},
        {"mock-tts-long-cut", KV_E_TTS_CUT, true},
    };
    for (size_t i = 0; i < sizeof HTTP_TTS / sizeof HTTP_TTS[0]; i++) {
        scen(HTTP_TTS[i].key);
        c = cfg("", "", KV_MODE_PIPE);
        c.tts_api = KV_SP_DEEPSEEK;
        snprintf(c.tts_key, sizeof c.tts_key, "%s", HTTP_TTS[i].key);
        CHECK(kv_test(&c) == KV_OK && wait_idle(10000), "probe finishes");
        CHECK(n_test == 1 && test_err == HTTP_TTS[i].expected && (g_spk_samples > 0) == HTTP_TTS[i].plays,
              "got %d want %d test %d samples %ld", test_err, HTTP_TTS[i].expected, n_test, g_spk_samples);
        CHECK(!strcmp(test_reason, test_err ? kv_err_reason(test_err) : "OK") && !strstr(test_reason, "SYNTHETIC_PRIVATE_RESPONSE"),
              "sanitized reason");
        if (!strcmp(HTTP_TTS[i].key, "mock-tts-retry")) {
            CHECK(mock_count("deepseek-tts", NULL) == 2 && g_spk_samples == 2, "retry once, no playback from first attempt");
        } else if (!strcmp(HTTP_TTS[i].key, "mock-tts-long-cut")) {
            CHECK(mock_count("deepseek-tts", NULL) == 1, "never replay a sentence that already began");
        }
    }
    static const struct { const char *key; int status; size_t transferred; int total; } PCM_PROBES[] = {
        {"mock-probe-large-cl", 200, 74000, 5000},
        {"mock-probe-large-chunk", 200, 74000, 5000},
        {"mock-probe-large-cut", KV_HTTP_INCOMPLETE, 74000, 5000},
        {"mock-probe-rst", KV_HTTP_INCOMPLETE, 2, 5000},
        {"mock-probe-stall", 200, 4, 5000},
        {"mock-probe-stall", -2, 1, 100},
    };
    for (size_t i = 0; i < sizeof PCM_PROBES / sizeof PCM_PROBES[0]; i++) {
        scen(PCM_PROBES[i].key);
        kp_speech_cfg_t cfg0 = {0}; kp_req_t req;
        CHECK(kp_tts_request(KPA_DEEPSEEK, &cfg0, PCM_PROBES[i].key, "测试", 1.0f, NULL, &req), "request");
        kv_http_audio_t info; size_t bytes;
        int r = kv_http_probe_pcm(req.url, req.headers, req.body, req.body_len, 2500, PCM_PROBES[i].total, &info, &bytes);
        CHECK(r == PCM_PROBES[i].status && bytes == PCM_PROBES[i].transferred &&
              !strcmp(info.content_type, "application/octet-stream") && g_spk_samples == 0,
              "probe returned %d/%zu, expected %d/%zu", r, bytes, PCM_PROBES[i].status, PCM_PROBES[i].transferred);
        kp_req_free(&req);
    }
    scen("cancel while waiting for TTS headers");
    c = cfg("", "", KV_MODE_PIPE); c.tts_api = KV_SP_DEEPSEEK;
    snprintf(c.tts_key, sizeof c.tts_key, "mock-tts-silent-head");
    CHECK(kv_test(&c) == KV_OK, "probe started");
    for (int i = 0; i < 100 && !mock_count("deepseek-tts", NULL); i++) usleep(10000);
    CHECK(mock_count("deepseek-tts", NULL) == 1, "request sent before interrupt");
    kv_interrupt();
    CHECK(wait_idle(800) && n_test == 1 && g_spk_samples == 0, "interrupt polls headers without waiting 20s");
    scen("tts second sentence disconnect is not masked by first playback");
    c = cfg("sk-ok", "sk-ok", KV_MODE_PIPE);
    c.tts_api = KV_SP_DEEPSEEK;
    snprintf(c.tts_key, sizeof c.tts_key, "mock-tts-second-drop");
    CHECK(kv_start(&c, false) == KV_OK && wait_idle(10000), "voice turn finishes");
    CHECK(ai_done_err == KV_E_TTS_NET && n_err == 0 && !strcmp(done_detail, "tts") && g_spk_samples > 0 && n_done == 1 && strstr(ai_done, "今天"),
          "previous audio and full text preserved, subsequent network failure reported (%d/%d/%ld)", ai_done_err, last_err, g_spk_samples);

    static const struct { const char *key, *expect; int requests, actions; bool no_tts; } TOOL_TURNS[] = {
        {"sk-tool-repeat", "工具调用上限", 4, 1, false},
        {"sk-tool-resume", "工具结果都已收到了", 4, 3, false},
        {"sk-tool-await", "确认前不会执行", 1, 1, false},
        {"sk-tool-failure", "有工具操作未完成", 1, 1, false},
        {"sk-tool-broken-json", "有工具操作未完成", 1, 0, false},
        {"sk-tool-id-collision", "有工具操作未完成", 2, 1, false},
        {"sk-tool-post-cut", "已完成 1 项工具操作", 2, 1, false},
        {"sk-tool-repeat", "工具调用上限", 4, 1, true},
    };
    for (size_t i = 0; i < sizeof TOOL_TURNS / sizeof TOOL_TURNS[0]; i++) {
        scen(TOOL_TURNS[i].key);
        c = cfg(TOOL_TURNS[i].no_tts ? "sk-ttsfail" : "sk-ok", TOOL_TURNS[i].key, KV_MODE_PIPE);
        CHECK(kv_start(&c, false) == KV_OK && wait_idle(12000), "turn finishes");
        CHECK(n_done == 1 && strstr(ai_done, TOOL_TURNS[i].expect), "one terminal text (%d/%s)", n_done, ai_done);
        CHECK(n_tool == TOOL_TURNS[i].actions && mock_count("chat model", NULL) == TOOL_TURNS[i].requests,
              "actual actions=%d and requests=%d", n_tool, mock_count("chat model", NULL));
        if (TOOL_TURNS[i].no_tts) CHECK(ai_done_err && !strcmp(done_detail, "tts") && n_err == 0, "terminal text survives failed TTS");
        if (!strcmp(TOOL_TURNS[i].key, "sk-tool-post-cut")) CHECK(ai_done_err && !strcmp(done_detail, "tool_result"), "means to persist known tool result on server disconnect");
    }
    scen("wake word thread");
    g_wn_hit_after = 6; g_wn_feeds = 0;
    kv_wake_enable(true);
    for (int i = 0; i < 100 && !n_wake; i++) usleep(20000);
    CHECK(n_wake == 1, "wake event (%d feeds)", g_wn_feeds);
    kv_wake_enable(false); usleep(200000);
    g_wn_hit_after = -1;

    CHECK(strstr(g_log, "sk-ok") == NULL && strstr(g_log, "sk-bad") == NULL && strstr(g_log, "Bearer") == NULL && !strstr(g_log, "SYNTHETIC_PRIVATE_RESPONSE"), "no key in logs");
    int v = mock_violations_total();
    CHECK(v == 0, "mock protocol violations: %d", v);
}

int main(int argc, char **argv)
{
    if (argc > 1) PORT = atoi(argv[1]);
    if (argc > 2) MOCKLOG = argv[2];
    mock_port=PORT; srand(1);
    kv_set_os(&KV_POSIX);
    kv_host_t h = {.on_event = on_event, .tool_exec = tool_exec, .build_msgs = build_msgs};
    if (!kv_init(&h)) { printf("init failed\n"); return 1; }
    unit();
    e2e();
    printf("voice tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
