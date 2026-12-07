/* 聊天记录：多会话（原型 AI.sessions），JSON 持久化到 /data/chats.json */
#include "kobi_core.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static char *dup(const char *s) { size_t n = strlen(s ? s : ""); char *d = (char *)malloc(n + 1); if (d) memcpy(d, s ? s : "", n + 1); return d; }
static void sess_free(cl_session_t *s) { if (!s) return; for (int i = 0; i < s->n; i++) free(s->m[i].text); free(s); }

void cl_init(chatlog_t *c) { memset(c, 0, sizeof *c); c->next_id = 1; }
void cl_free(chatlog_t *c) { for (int i = 0; i < c->n; i++) sess_free(c->s[i]); c->n = 0; }

cl_session_t *cl_new_session(chatlog_t *c, int64_t ts)
{
    cl_session_t *s = (cl_session_t *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->id = c->next_id++; s->ts = ts;
    if (c->n == CL_MAX_SESS) { sess_free(c->s[c->n - 1]); c->n--; }
    memmove(&c->s[1], &c->s[0], sizeof(c->s[0]) * c->n);
    c->s[0] = s; c->n++;
    return s;
}

/* 取前 maxch 个 UTF-8 字符 */
static void take_chars(char *o, size_t cap, const char *s, int maxch)
{
    size_t n = 0; int ch = 0;
    while (*s && ch < maxch) {
        unsigned char c = (unsigned char)*s;
        int l = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
        if (n + l + 1 > cap) break;
        if (c == '\n') { o[n++] = ' '; s++; ch++; continue; }
        memcpy(o + n, s, l); n += l; s += l; ch++;
    }
    o[n] = 0;
}

void cl_add(cl_session_t *s, bool ai, const char *text, int64_t ts)
{
    if (!s || !text) return;
    if (s->n == CL_MAX_MSG) { free(s->m[0].text); memmove(&s->m[0], &s->m[1], sizeof(cl_msg_t) * (CL_MAX_MSG - 1)); s->n--; }
    s->m[s->n].ai = ai; s->m[s->n].text = dup(text); s->n++;
    s->ts = ts;
    if (!s->title[0] && !ai) take_chars(s->title, sizeof s->title, text, 16);
}

cl_session_t *cl_find(chatlog_t *c, uint32_t id) { for (int i = 0; i < c->n; i++) if (c->s[i]->id == id) return c->s[i]; return NULL; }

bool cl_delete(chatlog_t *c, uint32_t id)
{
    for (int i = 0; i < c->n; i++) if (c->s[i]->id == id) {
        sess_free(c->s[i]);
        memmove(&c->s[i], &c->s[i + 1], sizeof(c->s[0]) * (c->n - i - 1));
        c->n--;
        return true;
    }
    return false;
}

void cl_drop_empty(chatlog_t *c)
{
    for (int i = c->n - 1; i >= 0; i--) if (!c->s[i]->n) cl_delete(c, c->s[i]->id);
}

char *cl_to_json(const chatlog_t *c)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "next", c->next_id);
    cJSON *a = cJSON_AddArrayToObject(o, "sessions");
    for (int i = 0; i < c->n; i++) {
        const cl_session_t *s = c->s[i];
        if (!s->n) continue;
        cJSON *x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "id", s->id); cJSON_AddNumberToObject(x, "ts", (double)s->ts);
        cJSON_AddStringToObject(x, "title", s->title);
        cJSON *m = cJSON_AddArrayToObject(x, "msgs");
        for (int k = 0; k < s->n; k++) {
            cJSON *y = cJSON_CreateObject();
            cJSON_AddStringToObject(y, "r", s->m[k].ai ? "a" : "u");
            cJSON_AddStringToObject(y, "t", s->m[k].text ? s->m[k].text : "");
            cJSON_AddItemToArray(m, y);
        }
        cJSON_AddItemToArray(a, x);
    }
    char *r = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return r;
}

bool cl_from_json(chatlog_t *c, const char *json)
{
    cl_free(c); cl_init(c);
    cJSON *o = json ? cJSON_Parse(json) : NULL;
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return false; }
    const cJSON *nx = cJSON_GetObjectItemCaseSensitive(o, "next");
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(o, "sessions"), *x;
    uint32_t maxid = 0;
    cJSON_ArrayForEach(x, a) {
        if (c->n >= CL_MAX_SESS) break;
        cl_session_t *s = (cl_session_t *)calloc(1, sizeof *s);
        if (!s) break;
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(x, "id"), *ts = cJSON_GetObjectItemCaseSensitive(x, "ts"),
                    *ti = cJSON_GetObjectItemCaseSensitive(x, "title"), *m = cJSON_GetObjectItemCaseSensitive(x, "msgs"), *y;
        s->id = cJSON_IsNumber(id) ? (uint32_t)id->valuedouble : 0;
        s->ts = cJSON_IsNumber(ts) ? (int64_t)ts->valuedouble : 0;
        if (cJSON_IsString(ti)) snprintf(s->title, sizeof s->title, "%s", ti->valuestring);
        cJSON_ArrayForEach(y, m) {
            const cJSON *r = cJSON_GetObjectItemCaseSensitive(y, "r"), *t = cJSON_GetObjectItemCaseSensitive(y, "t");
            if (!cJSON_IsString(t) || s->n >= CL_MAX_MSG) continue;
            s->m[s->n].ai = cJSON_IsString(r) && r->valuestring[0] == 'a';
            s->m[s->n].text = dup(t->valuestring); s->n++;
        }
        if (!s->id || !s->n) { sess_free(s); continue; }
        if (s->id > maxid) maxid = s->id;
        c->s[c->n++] = s;
    }
    c->next_id = cJSON_IsNumber(nx) && (uint32_t)nx->valuedouble > maxid ? (uint32_t)nx->valuedouble : maxid + 1;
    cJSON_Delete(o);
    return true;
}

/* ---------------- 文本工具 ---------------- */
uint32_t utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    uint32_t c = *p;
    int l = 1;
    if (c >= 0xF0 && p[1] && p[2] && p[3]) { c = ((c & 7) << 18) | ((p[1] & 63) << 12) | ((p[2] & 63) << 6) | (p[3] & 63); l = 4; }
    else if (c >= 0xE0 && p[1] && p[2]) { c = ((c & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); l = 3; }
    else if (c >= 0xC0 && p[1]) { c = ((c & 31) << 6) | (p[1] & 63); l = 2; }
    *pp += l;
    return c;
}

char *text_placeholder(const char *s, bool (*has_glyph)(uint32_t cp, void *ud), void *ud)
{
    if (!s) return dup("");
    size_t cap = strlen(s) * 2 + 4, n = 0;   /* □ 是 3 字节，最坏是 1 字节字符替换为 3 字节 */
    char *o = (char *)malloc(cap * 2);
    if (!o) return NULL;
    const char *p = s;
    while (*p) {
        const char *q = p;
        uint32_t cp = utf8_next(&p);
        bool keep = cp < 0x20 || cp == ' ' || (has_glyph ? has_glyph(cp, ud) : true);
        /* 变体选择符、零宽字符：直接去掉，不占位 */
        if ((cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0x200B || cp == 0x200C || cp == 0x200D) continue;
        if (keep) { memcpy(o + n, q, (size_t)(p - q)); n += (size_t)(p - q); }
        else { memcpy(o + n, "\xE2\x96\xA1", 3); n += 3; }
    }
    o[n] = 0;
    return o;
}
