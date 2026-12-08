/* kobi_voice 协议：DashScope（Paraformer / CosyVoice / Qwen-Omni-Realtime）与 OpenAI 兼容 chat/completions（含 tools）。
 * 字段与事件名一律以阿里云百炼、DeepSeek 官方文档为准（链接见 docs/VOICE-r4.md），不臆造。 */
#include "kv_core.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static char *dump(cJSON *o) { char *s = cJSON_PrintUnformatted(o); cJSON_Delete(o); return s; }
static cJSON *dash_header(const char *action, const char *task_id)
{
    cJSON *h = cJSON_CreateObject();
    cJSON_AddStringToObject(h, "action", action);
    cJSON_AddStringToObject(h, "task_id", task_id);
    cJSON_AddStringToObject(h, "streaming", "duplex");
    return h;
}

/* Paraformer run-task：task_group=audio task=asr function=recognition，parameters.format=pcm sample_rate */
char *kv_asr_run_task(const char *task_id, const char *model, int sample_rate, const char *lang_hint)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "header", dash_header("run-task", task_id));
    cJSON *p = cJSON_AddObjectToObject(o, "payload");
    cJSON_AddStringToObject(p, "task_group", "audio");
    cJSON_AddStringToObject(p, "task", "asr");
    cJSON_AddStringToObject(p, "function", "recognition");
    cJSON_AddStringToObject(p, "model", model);
    cJSON *pa = cJSON_AddObjectToObject(p, "parameters");
    cJSON_AddStringToObject(pa, "format", "pcm");
    cJSON_AddNumberToObject(pa, "sample_rate", sample_rate);
    cJSON_AddBoolToObject(pa, "punctuation_prediction_enabled", 1);
    cJSON_AddNumberToObject(pa, "max_sentence_silence", 800);     /* VAD 断句静音阈值（ms），交互场景 */
    if (lang_hint && *lang_hint) { cJSON *a = cJSON_AddArrayToObject(pa, "language_hints"); cJSON_AddItemToArray(a, cJSON_CreateString(lang_hint)); }
    cJSON_AddObjectToObject(p, "input");
    return dump(o);
}
char *kv_dash_finish_task(const char *task_id, bool cancel)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "header", dash_header("finish-task", task_id));
    cJSON *p = cJSON_AddObjectToObject(o, "payload");
    cJSON *in = cJSON_AddObjectToObject(p, "input");
    if (cancel) cJSON_AddStringToObject(in, "directive", "cancel");
    return dump(o);
}
/* CosyVoice run-task：task=tts function=SpeechSynthesizer，parameters.text_type=PlainText voice format sample_rate */
float kv_tts_rate(int speed)
{
    if (speed < 0 || speed > 100) speed = 50;
    float r = powf(2.f, (speed - 50) / 50.f);
    r = floorf(r * 100.f + .5f) / 100.f;
    return r < .5f ? .5f : r > 2.f ? 2.f : r;
}
char *kv_tts_run_task(const char *task_id, const char *model, const char *voice, int sample_rate, int volume, float rate)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "header", dash_header("run-task", task_id));
    cJSON *p = cJSON_AddObjectToObject(o, "payload");
    cJSON_AddObjectToObject(p, "input");
    cJSON_AddStringToObject(p, "task_group", "audio");
    cJSON_AddStringToObject(p, "task", "tts");
    cJSON_AddStringToObject(p, "function", "SpeechSynthesizer");
    cJSON_AddStringToObject(p, "model", model);
    cJSON *pa = cJSON_AddObjectToObject(p, "parameters");
    cJSON_AddStringToObject(pa, "text_type", "PlainText");
    cJSON_AddStringToObject(pa, "voice", voice);
    cJSON_AddStringToObject(pa, "format", "pcm");
    cJSON_AddNumberToObject(pa, "sample_rate", sample_rate);
    cJSON_AddNumberToObject(pa, "volume", volume < 0 ? 50 : volume > 100 ? 100 : volume);
    if (!(rate >= .5f && rate <= 2.f)) rate = 1.f;
    cJSON_AddNumberToObject(pa, "rate", floor(rate * 100. + .5) / 100.);   /* CosyVoice 语速 0.5–2（官方参数 rate） */
    return dump(o);
}
char *kv_tts_continue(const char *task_id, const char *text)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "header", dash_header("continue-task", task_id));
    cJSON *p = cJSON_AddObjectToObject(o, "payload");
    cJSON *in = cJSON_AddObjectToObject(p, "input");
    cJSON_AddStringToObject(in, "text", text);
    return dump(o);
}

static const char *gstr(const cJSON *o, const char *k) { const cJSON *x = cJSON_GetObjectItemCaseSensitive(o, k); return cJSON_IsString(x) ? x->valuestring : NULL; }
static void cpy(char *d, size_t cap, const char *s) { if (cap) snprintf(d, cap, "%s", s ? s : ""); }

bool kv_dash_parse(const char *json, kd_event_t *e)
{
    memset(e, 0, sizeof *e);
    cJSON *o = cJSON_Parse(json);
    if (!o) return false;
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(o, "header");
    const char *ev = gstr(h, "event");
    cpy(e->task_id, sizeof e->task_id, gstr(h, "task_id"));
    if (!ev) e->ev = KD_UNKNOWN;
    else if (!strcmp(ev, "task-started")) e->ev = KD_STARTED;
    else if (!strcmp(ev, "result-generated")) e->ev = KD_RESULT;
    else if (!strcmp(ev, "task-finished")) e->ev = KD_FINISHED;
    else if (!strcmp(ev, "task-failed")) { e->ev = KD_FAILED; cpy(e->err_code, sizeof e->err_code, gstr(h, "error_code")); cpy(e->err_msg, sizeof e->err_msg, gstr(h, "error_message")); }
    if (e->ev == KD_RESULT) {
        const cJSON *out = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(o, "payload"), "output");
        const cJSON *s = cJSON_GetObjectItemCaseSensitive(out, "sentence");
        cpy(e->text, sizeof e->text, gstr(s, "text"));
        e->sentence_end = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "sentence_end"));
        e->heartbeat = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "heartbeat"));
        cpy(e->out_type, sizeof e->out_type, gstr(out, "type"));
    }
    cJSON_Delete(o);
    return true;
}

/* ================= Qwen-Omni-Realtime ================= */
static uint32_t s_evn;
static void add_event_id(cJSON *o) { char id[32]; snprintf(id, sizeof id, "event_kobi_%u", (unsigned)++s_evn); cJSON_AddStringToObject(o, "event_id", id); }
char *kv_rt_session_update(const kv_config_t *c, const char *tools_json)
{
    cJSON *o = cJSON_CreateObject();
    add_event_id(o);
    cJSON_AddStringToObject(o, "type", "session.update");
    cJSON *s = cJSON_AddObjectToObject(o, "session");
    cJSON *m = cJSON_AddArrayToObject(s, "modalities");
    cJSON_AddItemToArray(m, cJSON_CreateString("text")); cJSON_AddItemToArray(m, cJSON_CreateString("audio"));
    cJSON_AddStringToObject(s, "voice", c->set.rt_voice);
    /* 输入：PCM 16 kHz（所有 Omni-Realtime 型号都支持；设备 24 kHz 采集后重采样）；输出：PCM 24 kHz（文档默认） */
    cJSON *au = cJSON_AddObjectToObject(s, "audio");
    cJSON *fi = cJSON_AddObjectToObject(cJSON_AddObjectToObject(au, "input"), "format");
    cJSON_AddStringToObject(fi, "type", "pcm"); cJSON_AddNumberToObject(fi, "sample_rate", 16000);
    cJSON *fo = cJSON_AddObjectToObject(cJSON_AddObjectToObject(au, "output"), "format");
    cJSON_AddStringToObject(fo, "type", "pcm"); cJSON_AddNumberToObject(fo, "sample_rate", 24000);
    cJSON *tr = cJSON_AddObjectToObject(s, "input_audio_transcription");
    cJSON_AddStringToObject(tr, "model", "qwen3-asr-flash-realtime");
    if (c->instructions[0]) cJSON_AddStringToObject(s, "instructions", c->instructions);
    cJSON_AddNullToObject(s, "turn_detection");     /* Manual 模式：设备本地 VAD/按住说话决定何时 commit + response.create（半双工） */
    if (tools_json && *tools_json) { cJSON *t = cJSON_Parse(tools_json); if (t) cJSON_AddItemToObject(s, "tools", t); }
    return dump(o);
}
char *kv_rt_append(const int16_t *pcm, int n)
{
    size_t bl = (size_t)n * 2, el = kv_b64_enc_len(bl);
    char *b64 = (char *)malloc(el + 1); if (!b64) return NULL;
    kv_b64_encode((const uint8_t *)pcm, bl, b64);
    char head[96]; snprintf(head, sizeof head, "{\"event_id\":\"event_kobi_%u\",\"type\":\"input_audio_buffer.append\",\"audio\":\"", (unsigned)++s_evn);
    size_t hl = strlen(head);
    char *out = (char *)malloc(hl + el + 3);
    if (out) { memcpy(out, head, hl); memcpy(out + hl, b64, el); memcpy(out + hl + el, "\"}", 3); }
    free(b64);
    return out;
}
char *kv_rt_simple(const char *type)
{
    cJSON *o = cJSON_CreateObject(); add_event_id(o); cJSON_AddStringToObject(o, "type", type); return dump(o);
}
char *kv_rt_tool_output(const char *call_id, const char *output)
{
    cJSON *o = cJSON_CreateObject(); add_event_id(o);
    cJSON_AddStringToObject(o, "type", "conversation.item.create");
    cJSON *it = cJSON_AddObjectToObject(o, "item");
    cJSON_AddStringToObject(it, "type", "function_call_output");
    cJSON_AddStringToObject(it, "call_id", call_id);
    cJSON_AddStringToObject(it, "output", output);
    return dump(o);
}
static char *sdup(const char *s) { return s ? strdup(s) : NULL; }
bool kv_rt_parse(const char *json, kr_event_t *e)
{
    memset(e, 0, sizeof *e);
    cJSON *o = cJSON_Parse(json);
    if (!o) return false;
    const char *t = gstr(o, "type");
    if (!t) { cJSON_Delete(o); e->ev = KR_UNKNOWN; return true; }
    struct { const char *n; kr_ev_t e; } M[] = {
        {"session.created", KR_SESSION_CREATED}, {"session.updated", KR_SESSION_UPDATED}, {"error", KR_ERROR},
        {"input_audio_buffer.speech_started", KR_SPEECH_STARTED}, {"input_audio_buffer.speech_stopped", KR_SPEECH_STOPPED},
        {"input_audio_buffer.committed", KR_COMMITTED}, {"conversation.item.input_audio_transcription.completed", KR_USER_TRANSCRIPT},
        {"response.created", KR_RESP_CREATED}, {"response.audio.delta", KR_AUDIO_DELTA}, {"response.audio.done", KR_AUDIO_DONE},
        {"response.audio_transcript.delta", KR_TRANSCRIPT_DELTA}, {"response.audio_transcript.done", KR_TRANSCRIPT_DONE},
        {"response.text.delta", KR_TEXT_DELTA}, {"response.text.done", KR_TEXT_DONE},
        {"response.function_call_arguments.done", KR_FUNC_DONE}, {"response.done", KR_RESP_DONE},
    };
    e->ev = KR_OTHER;
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) if (!strcmp(t, M[i].n)) { e->ev = M[i].e; break; }
    switch (e->ev) {
    case KR_ERROR: {
        const cJSON *er = cJSON_GetObjectItemCaseSensitive(o, "error");
        e->text = sdup(gstr(er, "message")); cpy(e->err_code, sizeof e->err_code, gstr(er, "code"));
        break;
    }
    case KR_AUDIO_DELTA: {
        const char *d = gstr(o, "delta");
        if (d) { size_t n = strlen(d); e->audio = (uint8_t *)malloc(n * 3 / 4 + 4); long k = e->audio ? kv_b64_decode(d, n, e->audio, n * 3 / 4 + 4) : -1; e->audio_len = k > 0 ? (size_t)k : 0; }
        break;
    }
    case KR_TRANSCRIPT_DELTA: case KR_TEXT_DELTA: e->text = sdup(gstr(o, "delta")); break;
    case KR_TRANSCRIPT_DONE: case KR_USER_TRANSCRIPT: e->text = sdup(gstr(o, "transcript")); break;
    case KR_TEXT_DONE: e->text = sdup(gstr(o, "text")); break;
    case KR_FUNC_DONE:
        cpy(e->call_id, sizeof e->call_id, gstr(o, "call_id")); cpy(e->name, sizeof e->name, gstr(o, "name"));
        e->args = sdup(gstr(o, "arguments"));
        break;
    case KR_RESP_DONE: cpy(e->status, sizeof e->status, gstr(cJSON_GetObjectItemCaseSensitive(o, "response"), "status")); break;
    default: break;
    }
    cJSON_Delete(o);
    return true;
}
void kv_rt_event_free(kr_event_t *e) { free(e->text); free(e->audio); free(e->args); e->text = NULL; e->audio = NULL; e->args = NULL; }

/* ================= OpenAI 兼容 chat/completions ================= */
char *kv_chat_body(const char *model, const char *messages_json, const char *tools_json, int max_tokens, const char *base_url)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "model", model);
    cJSON *m = cJSON_Parse(messages_json ? messages_json : "[]");
    cJSON_AddItemToObject(o, "messages", m ? m : cJSON_CreateArray());
    cJSON_AddBoolToObject(o, "stream", 1);
    if (max_tokens > 0) cJSON_AddNumberToObject(o, "max_tokens", max_tokens);
    if (tools_json && *tools_json) { cJSON *t = cJSON_Parse(tools_json); if (t) cJSON_AddItemToObject(o, "tools", t); }
    /* 语音要低延迟：关闭思考。DeepSeek：thinking.type=disabled（Tool Calls 文档示例；思考模式带 tools 时后续请求必须回传 reasoning_content）；
     * 百炼 Qwen：enable_thinking=false（Function Calling 文档示例） */
    if (base_url && strstr(base_url, "deepseek")) { cJSON *th = cJSON_AddObjectToObject(o, "thinking"); cJSON_AddStringToObject(th, "type", "disabled"); }
    else if (base_url && (strstr(base_url, "dashscope") || strstr(base_url, "aliyuncs"))) cJSON_AddBoolToObject(o, "enable_thinking", 0);
    return dump(o);
}

void kv_sse_init(kv_sse_t *s) { memset(s, 0, sizeof *s); }
void kv_sse_free(kv_sse_t *s)
{
    free(s->line);
    for (int i = 0; i < s->n_tc; i++) free(s->tc[i].args);
    memset(s, 0, sizeof *s);
}
static void sse_line(kv_sse_t *s, const char *line, void (*on_content)(const char *, void *), void *ud)
{
    if (strncmp(line, "data:", 5)) return;
    line += 5; while (*line == ' ') line++;
    if (!strcmp(line, "[DONE]")) { s->done = true; return; }
    cJSON *o = cJSON_Parse(line);
    if (!o) return;
    s->n_events++;
    const cJSON *er = cJSON_GetObjectItemCaseSensitive(o, "error");
    if (er) { s->api_error = true; cpy(s->err_msg, sizeof s->err_msg, gstr(er, "message")); }
    const cJSON *ch = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(o, "choices"), 0);
    if (ch) {
        const cJSON *d = cJSON_GetObjectItemCaseSensitive(ch, "delta");
        const char *c = gstr(d, "content");
        if (c && *c && on_content) on_content(c, ud);
        const cJSON *tcs = cJSON_GetObjectItemCaseSensitive(d, "tool_calls");
        const cJSON *tc;
        cJSON_ArrayForEach(tc, tcs) {
            const cJSON *ix = cJSON_GetObjectItemCaseSensitive(tc, "index");
            int i = cJSON_IsNumber(ix) ? ix->valueint : 0;
            if (i < 0 || i >= KV_TC_MAX) continue;
            if (i >= s->n_tc) s->n_tc = i + 1;
            kv_toolcall_t *t = &s->tc[i];
            const char *id = gstr(tc, "id"); if (id && *id) cpy(t->id, sizeof t->id, id);
            const cJSON *f = cJSON_GetObjectItemCaseSensitive(tc, "function");
            const char *nm = gstr(f, "name"); if (nm && *nm) cpy(t->name, sizeof t->name, nm);
            const char *a = gstr(f, "arguments");
            if (a && *a) {
                size_t al = strlen(a);
                if (t->args_len + al < 4096) { char *x = (char *)realloc(t->args, t->args_len + al + 1); if (x) { t->args = x; memcpy(x + t->args_len, a, al + 1); t->args_len += al; } }
            }
        }
        const char *fr = gstr(ch, "finish_reason"); if (fr) cpy(s->finish, sizeof s->finish, fr);
    }
    cJSON_Delete(o);
}
void kv_sse_feed(kv_sse_t *s, const char *d, size_t n, void (*on_content)(const char *, void *), void *ud)
{
    for (size_t i = 0; i < n; i++) {
        char ch = d[i];
        if (ch == '\n') {
            if (s->line_len && s->line[s->line_len - 1] == '\r') s->line_len--;
            if (s->line) { s->line[s->line_len] = 0; sse_line(s, s->line, on_content, ud); }
            s->line_len = 0;
            continue;
        }
        if (s->line_len + 2 > s->line_cap) {
            if (s->line_cap >= 64 * 1024) { s->api_error = true; cpy(s->err_msg, sizeof s->err_msg, "event too long"); continue; }
            size_t nc = s->line_cap ? s->line_cap * 2 : 1024; char *x = (char *)realloc(s->line, nc); if (!x) continue;
            s->line = x; s->line_cap = nc;
        }
        s->line[s->line_len++] = ch;
    }
    /* 非流式错误体（HTTP 4xx 时整段 JSON 没有 data: 前缀）：交给调用方按状态码处理 */
}
char *kv_msgs_append_tools(const char *messages_json, const kv_sse_t *s, const char *const *results)
{
    cJSON *m = cJSON_Parse(messages_json); if (!m) return NULL;
    cJSON *a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "role", "assistant");
    cJSON_AddStringToObject(a, "content", "");
    cJSON *arr = cJSON_AddArrayToObject(a, "tool_calls");
    for (int i = 0; i < s->n_tc; i++) {
        cJSON *t = cJSON_CreateObject();
        cJSON_AddStringToObject(t, "id", s->tc[i].id);
        cJSON_AddStringToObject(t, "type", "function");
        cJSON *f = cJSON_AddObjectToObject(t, "function");
        cJSON_AddStringToObject(f, "name", s->tc[i].name);
        cJSON_AddStringToObject(f, "arguments", s->tc[i].args ? s->tc[i].args : "{}");
        cJSON_AddItemToArray(arr, t);
    }
    cJSON_AddItemToArray(m, a);
    for (int i = 0; i < s->n_tc; i++) {
        cJSON *t = cJSON_CreateObject();
        cJSON_AddStringToObject(t, "role", "tool");
        cJSON_AddStringToObject(t, "tool_call_id", s->tc[i].id);
        cJSON_AddStringToObject(t, "content", results && results[i] ? results[i] : "{\"ok\":false}");
        cJSON_AddItemToArray(m, t);
    }
    return dump(m);
}
char *kv_msgs_append_assistant(const char *messages_json, const char *text)
{
    cJSON *m = cJSON_Parse(messages_json); if (!m) return NULL;
    cJSON *a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "role", "assistant"); cJSON_AddStringToObject(a, "content", text ? text : "");
    cJSON_AddItemToArray(m, a);
    return dump(m);
}

/* ================= Kobi 工具 =================
 * 与 MCP 等价的设备能力，经 OpenAI tools 字段暴露（DeepSeek / Qwen 均支持）；实时模式同一份 schema 放进 session.tools。 */
static const char TOOLS[] =
"[{\"type\":\"function\",\"function\":{\"name\":\"set_volume\",\"description\":\"设置 Kobi 扬声器音量（0-100）。用户说大声点/小声点时可用当前值±20。\","
"\"parameters\":{\"type\":\"object\",\"properties\":{\"level\":{\"type\":\"integer\",\"description\":\"音量 0-100\"}},\"required\":[\"level\"]}}},"
"{\"type\":\"function\",\"function\":{\"name\":\"set_brightness\",\"description\":\"设置屏幕亮度（8-100）。\","
"\"parameters\":{\"type\":\"object\",\"properties\":{\"level\":{\"type\":\"integer\",\"description\":\"亮度 8-100\"}},\"required\":[\"level\"]}}},"
"{\"type\":\"function\",\"function\":{\"name\":\"set_theme\",\"description\":\"切换浅色或深色外观。\","
"\"parameters\":{\"type\":\"object\",\"properties\":{\"mode\":{\"type\":\"string\",\"enum\":[\"light\",\"dark\"]}},\"required\":[\"mode\"]}}},"
"{\"type\":\"function\",\"function\":{\"name\":\"timer_control\",\"description\":\"开始或停止番茄钟或倒计时。\","
"\"parameters\":{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"pomodoro\",\"timer\"]},\"action\":{\"type\":\"string\",\"enum\":[\"start\",\"stop\"]},"
"\"minutes\":{\"type\":\"integer\",\"description\":\"倒计时分钟数（仅 timer start 需要，1-180）\"}},\"required\":[\"kind\",\"action\"]}}},"
"{\"type\":\"function\",\"function\":{\"name\":\"open_page\",\"description\":\"打开天气、日历或时钟页面。\","
"\"parameters\":{\"type\":\"object\",\"properties\":{\"page\":{\"type\":\"string\",\"enum\":[\"weather\",\"calendar\",\"clock\"]}},\"required\":[\"page\"]}}},"
"{\"type\":\"function\",\"function\":{\"name\":\"set_decoration\",\"description\":\"给 Kobi 换角色装饰：firehat 消防帽、chili 辣椒、propeller 竹蜻蜓、cowboy 牛仔帽、duck 小黄鸭、splash 水花、pencil 铅笔、cat 小白猫、scarf 围巾；none 取下。\","
"\"parameters\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\",\"enum\":[\"none\",\"firehat\",\"chili\",\"propeller\",\"cowboy\",\"duck\",\"splash\",\"pencil\",\"cat\",\"scarf\"]}},\"required\":[\"name\"]}}}]";
const char *kv_tools_openai(void) { return TOOLS; }
const char *kv_tools_realtime(void) { return TOOLS; }
bool kv_tool_known(const char *name)
{
    static const char *const N[] = {"set_volume", "set_brightness", "set_theme", "timer_control", "open_page", "set_decoration", NULL};
    for (int i = 0; N[i]; i++) if (name && !strcmp(name, N[i])) return true;
    return false;
}
