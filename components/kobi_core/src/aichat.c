#include "kobi_core.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

char *ai_build_messages(const char *kobi_name, const char *const *texts, const int *roles, int n)
{
    return ai_build_messages2(kobi_name, 0, NULL, 0, texts, roles, n);
}
char *ai_build_messages2(const char *kobi_name, int lang, const char *const *memories, int nmem, const char *const *texts, const int *roles, int n)
{
    cJSON *arr = cJSON_CreateArray();
    char sys[1400];
    int k = snprintf(sys, sizeof sys, "你是桌宠 %s，回答简短口语化。回复第一行以 [emo:calm|happy|curious|puzzled|surprised|aggrieved] 标记情绪，标记不会展示给用户。",
             kobi_name && kobi_name[0] ? kobi_name : "Kobi");
    /* 语言（设置 › 性格与语言）：0 简体中文 1 English 2 自动 */
    static const char *const LR[] = {"请用简体中文回答。", "Always reply in English.", "使用用户提问所用的语言回答。"};
    if (lang >= 0 && lang <= 2 && k < (int)sizeof sys) k += snprintf(sys + k, sizeof sys - k, "%s", LR[lang]);
    /* 长期记忆（设置 › 对话记忆 › 长期记忆，开关打开时） */
    if (memories && nmem > 0 && k < (int)sizeof sys) {
        k += snprintf(sys + k, sizeof sys - k, "你记得关于用户的这些事：");
        for (int i = 0; i < nmem && k < (int)sizeof sys - 8; i++) if (memories[i] && memories[i][0]) k += snprintf(sys + k, sizeof sys - k, "%s%s", i ? "；" : "", memories[i]);
        if (k < (int)sizeof sys) snprintf(sys + k, sizeof sys - k, "。");
    }
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "system");
    cJSON_AddStringToObject(m, "content", sys);
    cJSON_AddItemToArray(arr, m);
    for (int i = 0; i < n; i++) {
        if (!texts[i] || !texts[i][0]) continue;
        m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "role", roles[i] ? "assistant" : "user");
        cJSON_AddStringToObject(m, "content", texts[i]);
        cJSON_AddItemToArray(arr, m);
    }
    char *s = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return s;
}

char *ai_build_chat_body(const char *model, const char *messages_json)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "model", model);
    cJSON_AddBoolToObject(o, "stream", true);
    cJSON *msgs = cJSON_Parse(messages_json);
    if (!msgs) msgs = cJSON_CreateArray();
    cJSON_AddItemToObject(o, "messages", msgs);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

void sse_init(sse_parser_t *p) { memset(p, 0, sizeof(*p)); }

static void sse_line(sse_parser_t *p, char *ln, void (*on_delta)(const char *, void *), void *ud)
{
    while (*ln == ' ' || *ln == '\r') ln++;
    size_t n = strlen(ln);
    while (n && (ln[n - 1] == '\r' || ln[n - 1] == ' ')) ln[--n] = 0;
    if (strncmp(ln, "data:", 5) != 0) return;
    ln += 5;
    while (*ln == ' ') ln++;
    if (!*ln) return;
    if (strcmp(ln, "[DONE]") == 0) { p->done = true; return; }
    cJSON *o = cJSON_Parse(ln);
    if (!o) return;
    cJSON *ch = cJSON_GetArrayItem(cJSON_GetObjectItem(o, "choices"), 0);
    cJSON *delta = cJSON_GetObjectItem(ch, "delta");
    cJSON *c = cJSON_GetObjectItem(delta, "content");
    if (cJSON_IsString(c) && c->valuestring[0]) on_delta(c->valuestring, ud);
    cJSON_Delete(o);
}

void sse_feed(sse_parser_t *p, const char *data, size_t len, void (*on_delta)(const char *d, void *ud), void *ud)
{
    for (size_t i = 0; i < len; i++) {
        char ch = data[i];
        if (ch == '\n') {
            p->line[p->len] = 0;
            sse_line(p, p->line, on_delta, ud);
            p->len = 0;
        } else if (p->len + 1 < sizeof p->line) {
            p->line[p->len++] = ch;
        }
    }
}

const char *ai_strip_emo(const char *raw, const char **visible, bool *pending)
{
    static char emo[16];
    const char *s = raw;
    if (pending) *pending = false;
    while (*s == ' ' || *s == '\n' || *s == '\r') s++;
    if (*s != '[') { *visible = raw; return NULL; }
    /* 可能是不完整的标记 */
    const char *pfx = "[emo:";
    size_t k = 0;
    while (pfx[k] && s[k] == pfx[k]) k++;
    if (!s[k] && pfx[k]) { if (pending) *pending = true; *visible = s + k; return NULL; }
    if (pfx[k]) { *visible = raw; return NULL; }
    const char *e = s + 5;
    size_t j = 0;
    while (*e && *e != ']' && j < sizeof emo - 1) {
        char c = *e;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')) break;
        emo[j++] = c; e++;
    }
    emo[j] = 0;
    if (!*e) { if (pending) *pending = true; *visible = e; return NULL; }
    if (*e != ']') { *visible = raw; return NULL; }
    e++;
    while (*e == ' ' || *e == '\n' || *e == '\r') e++;
    *visible = e;
    return emo;
}

void ai_join_url(char *out, size_t cap, const char *base, const char *path)
{
    size_t n = strlen(base);
    while (n && base[n - 1] == '/') n--;
    snprintf(out, cap, "%.*s%s", (int)n, base, path);
}

int ai_next_sentence_end(const char *t, int from)
{
    /* 句号、问号、感叹号（中英文）或换行 */
    static const char *ends[] = {"。", "！", "？", "!", "?", "\n", "；", NULL};
    int len = (int)strlen(t);
    for (int i = from; i < len; i++) {
        for (int k = 0; ends[k]; k++) {
            size_t el = strlen(ends[k]);
            if (strncmp(t + i, ends[k], el) == 0) return i + (int)el;
        }
    }
    return -1;
}
