/* r4.2 供应商连通性测试（协议 POST /api/v1/providers/test 与诊断页共用）
 *   LLM：经 kprov 发一条 1 token 的请求（与聊天同一路径，OpenAI 兼容 / Anthropic / Gemini 都适用）
 *   ASR：OpenAI 兼容 / 火山 → 上传 0.5 秒静音 WAV，200 且能解析即通过（静音返回空文本也算通过）
 *   TTS：OpenAI 兼容 / 火山 → 合成「你好」，拿到 PCM 即通过
 *   dashscope（识别或合成）→ 语音组件自带测试（建 WebSocket 合成一句）
 * 结果：kapi_task_done("provider_test", …) + 可选界面回调；任何输出都不含 Key。 */
#include "kui.h"
#include "kapi.h"
#include "kprov.h"
#include "kobi_voice.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

extern void kvui_speech_load(kp_speech_t *sp);
extern bool kvui_test_start2(void (*done)(int err, const char *why), int *sync_err);

typedef void (*ptest_ui_cb_t)(int kind, const char *id, bool ok, const char *why, int ms);
static struct { bool busy, api; int kind; char id[16]; uint32_t t0; ptest_ui_cb_t ui; } P;

static const char *ae_text(int e)
{
    static const char *const R[] = {"", "Key 无效", "请求太频繁或额度不足", "超时", "无法连接", "服务端错误", "模型不存在", "连接中断", "回复过长", "请求被拒绝"};
    return e > 0 && e < 10 ? R[e] : "未知错误";
}
static const char *ae_code(int e)
{
    static const char *const C[] = {"ok", "auth", "quota", "timeout", "network", "server", "model", "cut", "too_long", "other"};
    return e >= 0 && e < 10 ? C[e] : "other";
}
/* 现版 Android 的标题只识别固定分类；精确分类仍保留在 task.error.code。 */
static const char *app_error(const char *code)
{
    if (!code) return "other";
    if (!strcmp(code, "auth") || !strcmp(code, "quota") || !strcmp(code, "timeout") || !strcmp(code, "nocfg")) return code;
    if (!strcmp(code, "network")) return "net";
    if (!strcmp(code, "invalid_request")) return "bad_request";
    if (!strcmp(code, "endpoint") || !strcmp(code, "model")) return "not_found";
    if (!strcmp(code, "rate_limit")) return "quota";
    if (!strcmp(code, "other")) return code;
    return "server";
}
static void finish(bool ok, const char *code, const char *why)
{
    int ms = (int)(kui_ms() - P.t0);
    static const char *const KN[] = {"llm", "asr", "tts"};
    if (P.api) {
        cJSON *r = cJSON_CreateObject();
        cJSON_AddStringToObject(r, "kind", KN[P.kind]); cJSON_AddStringToObject(r, "id", P.id);
        cJSON_AddBoolToObject(r, "ok", ok); cJSON_AddNumberToObject(r, "ms", ms);
        /* 保留旧协议字段；现版 App 的 ProvTest.ofTask 从 result 读取这些字段。 */
        cJSON_AddNumberToObject(r, "latencyMs", ms);
        if (!ok) {
            cJSON_AddStringToObject(r, "reason", why ? why : "");
            cJSON_AddStringToObject(r, "error", app_error(code));
            cJSON_AddStringToObject(r, "message", why ? why : "");
        }
        kapi_task_done("provider_test", ok, ok ? NULL : code, ok ? NULL : why, r);
    }
    if (P.ui) P.ui(P.kind, P.id, ok, why, ms);
    P.busy = false; P.api = false; P.ui = NULL;
}
/* ---- LLM ---- */
static void llm_cb(const char *d, bool done, int err, void *ud)
{
    (void)d; (void)ud;
    if (!done || !P.busy) return;
    finish(err == 0, ae_code(err), err ? ae_text(err) : NULL);
}
/* ---- ASR / TTS（HTTP） ---- */
static void sp_cb(int st, const char *body, size_t len, const char *hv, void *ud)
{
    int kind = (int)(intptr_t)ud;
    if (!P.busy) return;
    int idx = kp_speech_index(kind, P.id);
    int api = idx == KP_DEEPSEEK ? KPA_DEEPSEEK : idx == 2 ? KPA_VOLC : KPA_OPENAI;
    if (kind == KP_TTS) {
        kv_err_t e = kv_tts_http_error(st);
        if (!e && api == KPA_VOLC) {
            size_t n = 0; ai_err_t ae; uint8_t *p = kp_tts_volc_pcm(body ? body : "", &n, &ae);
            if (!p) e = ae == AE_AUTH ? KV_E_TTS_AUTH : KV_E_TTS_REJECTED;
            else if (n < 2) e = KV_E_TTS_NO_AUDIO;
            else if (n % 2) e = KV_E_TTS_ALIGNMENT;
            free(p);
        } else if (!e) {
            if (!kv_tts_pcm_media(hv)) e = KV_E_TTS_FORMAT;
            else if (len < 2) e = KV_E_TTS_NO_AUDIO;
            else if (len % 2) e = KV_E_TTS_ALIGNMENT;
        }
        finish(!e, kv_tts_error_code(e), e ? kv_err_reason(e) : NULL);
        return;
    }
    if (st < 0) { finish(false, st == -2 ? "timeout" : "network", st == -2 ? "超时" : "无法连接"); return; }
    ai_err_t e;
    char *t = kp_asr_parse(api, st, hv, body ? body : "", &e);
    free(t);
    finish(e == AE_NONE, ae_code(e), e ? ae_text(e) : NULL);
}
static void ds_done(int err, const char *why) { if (P.busy) finish(err == 0, err ? "test_failed" : NULL, why); }

/* 返回 0 已开始；404 没有这个服务商；412 未配置；409 忙 */
int r42_provider_test_ex(int kind, const char *id, bool api, ptest_ui_cb_t ui)
{
    if (P.busy) return 409;
    kui_ai_load();
    memset(&P, 0, sizeof P); P.kind = kind; P.api = api; P.ui = ui; P.t0 = kui_ms();
    if (kind == KP_LLM) {
        const ai_prov_t *p = NULL;
        if (!id || !*id) p = ai_cfg_default(&g_ai);
        else for (int i = 0; i < g_ai.n; i++) if (!strcmp(g_ai.p[i].preset, id) || !strcmp(g_ai.p[i].id, id)) { p = &g_ai.p[i]; break; }
        if (!p) return id && *id ? 404 : 412;
        if (!p->key[0] || !p->model[0] || !p->base[0]) return 412;
        snprintf(P.id, sizeof P.id, "%s", p->preset[0] ? p->preset : p->id);
        P.busy = true;
        hal_llm_async(p, "[{\"role\":\"user\",\"content\":\"ping\"}]", NULL, 1, true, llm_cb, NULL, NULL);
        return 0;
    }
    kp_speech_t *sp = (kp_speech_t *)malloc(sizeof *sp); if (!sp) return 409;
    kvui_speech_load(sp);
    const char *sid = id && *id ? id : kind == KP_ASR ? sp->asr : sp->tts;
    int idx = kp_speech_index(kind, sid);
    if (idx < 0) { free(sp); return 404; }
    snprintf(P.id, sizeof P.id, "%s", sid);
    char key[200], kf[16];
    bool ready = kp_speech_ready(sp, &g_ai, kind, sid, key, sizeof key, kf, sizeof kf);
    if (!ready) { memset(key, 0, sizeof key); free(sp); return 412; }
    int rc = 0;
    if (idx == 0) {   /* dashscope：语音组件自测（建会话合成一句） */
        int se = 0; P.busy = true;
        if (!kvui_test_start2(ds_done, &se)) { P.busy = false; rc = se == KV_E_NOCFG ? 412 : 409; }
    } else {
        kp_req_t r; bool ok; char uuid[37]; snprintf(uuid, sizeof uuid, "%08x-0000-4000-8000-%012x", (unsigned)hal_rand(), (unsigned)(hal_rand() & 0xFFFFFF));
        int api_ = idx == KP_DEEPSEEK ? KPA_DEEPSEEK : idx == 2 ? KPA_VOLC : KPA_OPENAI;
        if (kind == KP_ASR) {
            /* 0.5 秒 24 kHz 静音：堆上（PSRAM），不占内部 SRAM 静态区（r4.2 B：曾是 24 KB 静态数组，内部余量掉到 7.6 KB） */
            enum { WAVN = 44 + 24000 };
            uint8_t *wav = (uint8_t *)calloc(1, WAVN);
            if (!wav) { memset(key, 0, sizeof key); free(sp); return 409; } memcpy(wav, "RIFF", 4); uint32_t v = WAVN - 8; memcpy(wav + 4, &v, 4); memcpy(wav + 8, "WAVEfmt ", 8);
            v = 16; memcpy(wav + 16, &v, 4); uint16_t w = 1; memcpy(wav + 20, &w, 2); memcpy(wav + 22, &w, 2); v = 24000; memcpy(wav + 24, &v, 4); v = 48000; memcpy(wav + 28, &v, 4);
            w = 2; memcpy(wav + 32, &w, 2); w = 16; memcpy(wav + 34, &w, 2); memcpy(wav + 36, "data", 4); v = 24000; memcpy(wav + 40, &v, 4);
            ok = kp_asr_request(api_, &sp->a[idx], key, wav, WAVN, NULL, uuid, &r);
            free(wav);   /* kp_asr_request 已把音频拷进请求体 */
        } else ok = kp_tts_request(api_, &sp->t[idx], key, "你好", 1.0f, uuid, &r);
        if (!ok) rc = 412;
        else { P.busy = true; hal_http_req_async(&r, 64 * 1024, kind == KP_TTS ? "Content-Type" : api_ == KPA_VOLC ? "X-Api-Status-Code" : NULL, sp_cb, (void *)(intptr_t)kind); kp_req_free(&r); }
    }
    memset(key, 0, sizeof key); free(sp);
    return rc;
}
int r42_provider_test(int kind, const char *id) { return r42_provider_test_ex(kind, id, true, NULL); }
bool r42_provider_test_busy(void) { return P.busy; }
