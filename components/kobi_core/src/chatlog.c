/* 聊天记录：多会话（原型 AI.sessions），JSON 持久化到 /data/chats.json */
#include "kobi_core.h"
#include "cJSON.h"
#include "kobi_r3.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static char *dup(const char *s) { size_t n = strlen(s ? s : ""); char *d = (char *)malloc(n + 1); if (d) memcpy(d, s ? s : "", n + 1); return d; }
static void sess_free(cl_session_t *s) { if (!s) return; for (int i = 0; i < s->n; i++) free(s->m[i].text); free(s->sum); free(s); }

void cl_init(chatlog_t *c) { memset(c, 0, sizeof *c); c->next_id = 1; }
void cl_free(chatlog_t *c) { for (int i = 0; i < c->n; i++) sess_free(c->s[i]); c->n = 0; }

cl_session_t *cl_new_session(chatlog_t *c, int64_t ts)
{
    cl_session_t *s = (cl_session_t *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->id = c->next_id++; s->ts = ts; s->created = ts;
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
    s->m[s->n].ai = ai; s->m[s->n].cut = false; s->m[s->n].text = dup(text); s->m[s->n].q = ++s->next_q; s->m[s->n].ts = ts;
    if (!s->created) s->created = ts;
    if (s->m[s->n].text && strlen(s->m[s->n].text) > CL_MSG_MAX) {   /* r3：单条上限，保证会话文件读写大小对称 */
        char *t = s->m[s->n].text; size_t k = CL_MSG_MAX; while (k && (t[k] & 0xC0) == 0x80) k--; t[k] = 0;
    }
    s->n++; s->cnt = s->n; s->loaded = true;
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
        s->loaded = true; s->cnt = s->n;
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
        else {
            const char *alt = text_alt_for(cp);   /* r3：常见 emoji / 符号给出可读替代 */
            if (alt && strlen(alt) <= 8) { size_t al = strlen(alt); memcpy(o + n, alt, al); n += al; }
            else { memcpy(o + n, "\xE2\x96\xA1", 3); n += 3; }
        }
    }
    o[n] = 0;
    return o;
}

/* ================= r3：恢复范围、按会话存储与索引 ================= */
int cl_restore_from(int n, int max) { return n > max ? n - max : 0; }

static cJSON *sess_obj(const cl_session_t *s, bool msgs)
{
    cJSON *x = cJSON_CreateObject();
    cJSON_AddNumberToObject(x, "id", s->id); cJSON_AddNumberToObject(x, "ts", (double)s->ts);
    cJSON_AddStringToObject(x, "title", s->title); cJSON_AddNumberToObject(x, "cnt", s->n ? s->n : s->cnt);
    if (msgs) {
        cJSON *m = cJSON_AddArrayToObject(x, "msgs");
        for (int k = 0; k < s->n; k++) {
            cJSON *y = cJSON_CreateObject();
            cJSON_AddStringToObject(y, "r", s->m[k].ai ? "a" : "u");
            cJSON_AddStringToObject(y, "t", s->m[k].text ? s->m[k].text : "");
            if (s->m[k].cut) cJSON_AddBoolToObject(y, "cut", 1);
            cJSON_AddNumberToObject(y, "q", s->m[k].q); cJSON_AddNumberToObject(y, "ts", (double)s->m[k].ts);
            cJSON_AddItemToArray(m, y);
        }
        cJSON_AddNumberToObject(x, "nq", s->next_q);
        if (s->sum && s->sum[0]) { cJSON *u = cJSON_AddObjectToObject(x, "sum"); cJSON_AddStringToObject(u, "x", s->sum); cJSON_AddNumberToObject(u, "u", s->sum_upto); cJSON_AddNumberToObject(u, "at", (double)s->sum_at); cJSON_AddNumberToObject(u, "v", 1); }
        if (s->sum_fail) cJSON_AddNumberToObject(x, "sf", s->sum_fail);
    } else { cJSON_AddNumberToObject(x, "bytes", s->bytes); if (s->sum_at) cJSON_AddNumberToObject(x, "sa", (double)s->sum_at); }
    if (s->created) cJSON_AddNumberToObject(x, "cr", (double)s->created);
    return x;
}
char *cl_sess_to_json(const cl_session_t *s) { cJSON *x = sess_obj(s, true); char *r = cJSON_PrintUnformatted(x); cJSON_Delete(x); return r; }
bool cl_sess_load_json(cl_session_t *s, const char *json)
{
    cJSON *x = json ? cJSON_Parse(json) : NULL;
    if (!cJSON_IsObject(x)) { cJSON_Delete(x); return false; }
    for (int i = 0; i < s->n; i++) free(s->m[i].text);
    s->n = 0;
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(x, "msgs"), *y;
    cJSON_ArrayForEach(y, m) {
        const cJSON *r = cJSON_GetObjectItemCaseSensitive(y, "r"), *t = cJSON_GetObjectItemCaseSensitive(y, "t");
        if (!cJSON_IsString(t) || s->n >= CL_MAX_MSG) continue;
        s->m[s->n].ai = cJSON_IsString(r) && r->valuestring[0] == 'a';
        s->m[s->n].cut = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(y, "cut"));
        const cJSON *q = cJSON_GetObjectItemCaseSensitive(y, "q"), *tt = cJSON_GetObjectItemCaseSensitive(y, "ts");
        uint32_t prevq = s->n ? s->m[s->n - 1].q : 0;
        uint32_t qq = cJSON_IsNumber(q) && q->valuedouble > prevq ? (uint32_t)q->valuedouble : prevq + 1;   /* r4.2 旧文件：按顺序补序号 */
        s->m[s->n].q = qq; s->m[s->n].ts = cJSON_IsNumber(tt) ? (int64_t)tt->valuedouble : s->ts;
        s->m[s->n].text = dup(t->valuestring); s->n++;
    }
    const cJSON *tl = cJSON_GetObjectItemCaseSensitive(x, "title");
    if (!s->title[0] && cJSON_IsString(tl)) snprintf(s->title, sizeof s->title, "%s", tl->valuestring);
    const cJSON *nq = cJSON_GetObjectItemCaseSensitive(x, "nq"), *cr = cJSON_GetObjectItemCaseSensitive(x, "cr"), *su = cJSON_GetObjectItemCaseSensitive(x, "sum"), *sf = cJSON_GetObjectItemCaseSensitive(x, "sf");
    s->next_q = s->n ? s->m[s->n - 1].q : 0;
    if (cJSON_IsNumber(nq) && nq->valuedouble > s->next_q) s->next_q = (uint32_t)nq->valuedouble;
    if (cJSON_IsNumber(cr)) s->created = (int64_t)cr->valuedouble; else if (!s->created) s->created = s->ts;
    free(s->sum); s->sum = NULL; s->sum_upto = 0; s->sum_at = 0;
    if (cJSON_IsObject(su)) {
        const cJSON *sx = cJSON_GetObjectItemCaseSensitive(su, "x"), *u = cJSON_GetObjectItemCaseSensitive(su, "u"), *at = cJSON_GetObjectItemCaseSensitive(su, "at");
        if (cJSON_IsString(sx) && sx->valuestring[0] && strlen(sx->valuestring) <= CL_SUM_MAX && cJSON_IsNumber(u))
            cl_set_summary(s, sx->valuestring, (uint32_t)u->valuedouble, cJSON_IsNumber(at) ? (int64_t)at->valuedouble : 0);
    }
    s->sum_fail = cJSON_IsNumber(sf) ? (uint8_t)sf->valueint : 0;
    s->loaded = true; s->cnt = s->n;
    cJSON_Delete(x);
    return true;
}
char *cl_index_to_json(const chatlog_t *c)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "next", c->next_id); cJSON_AddNumberToObject(o, "v", 3);
    cJSON *a = cJSON_AddArrayToObject(o, "sessions");
    for (int i = 0; i < c->n; i++) if (c->s[i]->n || c->s[i]->cnt) cJSON_AddItemToArray(a, sess_obj(c->s[i], false));
    char *r = cJSON_PrintUnformatted(o); cJSON_Delete(o); return r;
}
bool cl_index_from_json(chatlog_t *c, const char *json)
{
    cl_free(c); cl_init(c);
    cJSON *o = json ? cJSON_Parse(json) : NULL;
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return false; }
    const cJSON *nx = cJSON_GetObjectItemCaseSensitive(o, "next"), *x; uint32_t maxid = 0;
    cJSON_ArrayForEach(x, cJSON_GetObjectItemCaseSensitive(o, "sessions")) {
        if (c->n >= CL_MAX_SESS) break;
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(x, "id"), *ts = cJSON_GetObjectItemCaseSensitive(x, "ts"), *ti = cJSON_GetObjectItemCaseSensitive(x, "title"), *cn = cJSON_GetObjectItemCaseSensitive(x, "cnt");
        if (!cJSON_IsNumber(id) || !(uint32_t)id->valuedouble) continue;
        cl_session_t *s = (cl_session_t *)calloc(1, sizeof *s); if (!s) break;
        s->id = (uint32_t)id->valuedouble; s->ts = cJSON_IsNumber(ts) ? (int64_t)ts->valuedouble : 0;
        if (cJSON_IsString(ti)) snprintf(s->title, sizeof s->title, "%s", ti->valuestring);
        s->cnt = cJSON_IsNumber(cn) ? cn->valueint : 0;
        const cJSON *by = cJSON_GetObjectItemCaseSensitive(x, "bytes"), *cr = cJSON_GetObjectItemCaseSensitive(x, "cr");
        s->bytes = cJSON_IsNumber(by) && by->valuedouble > 0 ? (uint32_t)by->valuedouble : 0;
        s->created = cJSON_IsNumber(cr) ? (int64_t)cr->valuedouble : s->ts;
        { const cJSON *sa = cJSON_GetObjectItemCaseSensitive(x, "sa"); s->sum_at = cJSON_IsNumber(sa) ? (int64_t)sa->valuedouble : 0; }
        if (s->id > maxid) maxid = s->id;
        c->s[c->n++] = s;
    }
    c->next_id = cJSON_IsNumber(nx) && (uint32_t)nx->valuedouble > maxid ? (uint32_t)nx->valuedouble : maxid + 1;
    cJSON_Delete(o);
    return true;
}

/* ================= r3：聊天存储（目录 <dir>/chats/：index.json + s<id>.json），原子写，读失败禁止覆盖 ================= */
#include "kobi_r3.h"
#include <sys/stat.h>
bool cl_store_readonly;
static void sp(char *o, size_t c, const char *dir, const char *f) { snprintf(o, c, "%s/chats/%s", dir, f); }
static void sess_path(char *o, size_t c, const char *dir, uint32_t id) { char f[24]; snprintf(f, sizeof f, "s%u.json", (unsigned)id); sp(o, c, dir, f); }
int cl_store_load_index(chatlog_t *c, const char *dir)   /* c 须已 cl_init（会先释放原内容） */
{
    char p[160]; snprintf(p, sizeof p, "%s/chats", dir); mkdir(p, 0755);
    sp(p, sizeof p, dir, "index.json");
    kfs_recover(p);
    kfs_err_t e; char *j = kfs_read_valid(p, 256 * 1024, kfs_json_valid, NULL, &e, NULL);
    cl_store_readonly = false;
    if (!j) {
        cl_init(c);
        if (e != KFS_NOTFOUND) { cl_store_readonly = true; return -1; }   /* 索引坏了：不覆盖，等用户处理 */
        return 0;
    }
    bool ok = cl_index_from_json(c, j); free(j);
    if (!ok) { cl_store_readonly = true; return -1; }
    return c->n;
}
bool cl_store_load_sess(cl_session_t *s, const char *dir)
{
    if (s->loaded) return true;
    char p[160]; sess_path(p, sizeof p, dir, s->id); kfs_recover(p);
    kfs_err_t e; char *j = kfs_read_valid(p, CL_SESS_READ_MAX, kfs_json_valid, NULL, &e, NULL);
    if (!j) { if (e == KFS_NOTFOUND) { s->loaded = true; s->n = 0; return true; } return false; }   /* 读失败：保持未加载，禁止写回 */
    bool ok = cl_sess_load_json(s, j); free(j); return ok;
}
int cl_store_save_sess(const chatlog_t *c, const cl_session_t *s, const char *dir)
{
    if (cl_store_readonly) return KFS_READONLY;
    if (!s->loaded) return KFS_INVALID;          /* 未成功读取的会话绝不写回（避免空历史覆盖原档） */
    char p[160]; sess_path(p, sizeof p, dir, s->id);
    char *j = cl_sess_to_json(s); kfs_err_t e = j ? kfs_write_str(p, j) : KFS_IOERR;
    if (j && !e) ((cl_session_t *)s)->bytes = (uint32_t)strlen(j);   /* r4.3：记录文件大小供轮转 */
    free(j);
    if (e) return e;
    char *ix = cl_index_to_json(c); sp(p, sizeof p, dir, "index.json"); e = ix ? kfs_write_str(p, ix) : KFS_IOERR; free(ix);
    return e;
}
int cl_store_save_index(const chatlog_t *c, const char *dir)
{
    if (cl_store_readonly) return KFS_READONLY;
    char p[160]; sp(p, sizeof p, dir, "index.json");
    char *ix = cl_index_to_json(c); kfs_err_t e = ix ? kfs_write_str(p, ix) : KFS_IOERR; free(ix); return e;
}
void cl_store_delete_sess(const char *dir, uint32_t id)
{
    char p[160], b[170]; sess_path(p, sizeof p, dir, id); remove(p); snprintf(b, sizeof b, "%s.bak", p); remove(b);
}
/* r2 的整库 chats.json（可超过 512 KiB）迁移为按会话存储；成功后改名 chats.json.migrated。返回迁移会话数，失败 -1（原档不动） */
int cl_store_migrate(const char *dir)
{
    char p[160], d[170]; snprintf(p, sizeof p, "%s/chats.json", dir);
    if (!kfs_exists(p)) return 0;
    kfs_err_t e; char *j = kfs_read(p, 8 * 1024 * 1024, NULL, &e);
    if (!j) return -1;
    chatlog_t c; cl_init(&c);
    bool ok = cl_from_json(&c, j); free(j);
    if (!ok) { cl_free(&c); return -1; }
    snprintf(d, sizeof d, "%s/chats", dir); mkdir(d, 0755);
    bool was_ro = cl_store_readonly; cl_store_readonly = false;
    int n = 0;
    for (int i = 0; i < c.n; i++) {
        cl_session_t *s = c.s[i];
        for (int k = 0; k < s->n; k++) if (s->m[k].text && strlen(s->m[k].text) > CL_MSG_MAX) { char *t = s->m[k].text; size_t q = CL_MSG_MAX; while (q && (t[q] & 0xC0) == 0x80) q--; t[q] = 0; }
        char sp2[160]; sess_path(sp2, sizeof sp2, dir, s->id);
        char *sj = cl_sess_to_json(s); e = sj ? kfs_write_str(sp2, sj) : KFS_IOERR; free(sj);
        if (e) { cl_free(&c); cl_store_readonly = was_ro; return -1; }
        n++;
    }
    e = cl_store_save_index(&c, dir);
    cl_free(&c); cl_store_readonly = was_ro;
    if (e) return -1;
    snprintf(d, sizeof d, "%s/chats.json.migrated", dir); remove(d); rename(p, d);
    return n;
}

/* ================= r4.3：分页 / 搜索 / 导出 / 轮转 / 单条删除 / 摘要 ================= */
int cl_page(const cl_session_t *s, uint32_t before, int limit, int *from)
{
    int end = s->n;
    if (before) { end = 0; while (end < s->n && s->m[end].q < before) end++; }
    if (limit < 1) limit = 1;
    int st = end - limit < 0 ? 0 : end - limit;
    if (from) *from = st;
    return end - st;
}
bool cl_delete_msg(cl_session_t *s, uint32_t q)
{
    for (int i = 0; i < s->n; i++) if (s->m[i].q == q) {
        free(s->m[i].text);
        memmove(&s->m[i], &s->m[i + 1], sizeof(cl_msg_t) * (s->n - i - 1));
        s->n--; s->cnt = s->n;
        return true;
    }
    return false;
}
static int lc(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static const char *ci_find(const char *h, const char *n)
{
    size_t nl = strlen(n); if (!nl) return NULL;
    for (; *h; h++) { size_t i = 0; while (i < nl && h[i] && lc((unsigned char)h[i]) == lc((unsigned char)n[i])) i++; if (i == nl) return h; }
    return NULL;
}
static void snippet(char *o, size_t cap, const char *t, const char *hit)
{
    /* 命中处往前退最多 20 字，共取最多 60 字 */
    const char *b = hit; int back = 0;
    while (b > t && back < 20) { b--; while (b > t && ((unsigned char)*b & 0xC0) == 0x80) b--; back++; }
    size_t n = 0; int ch = 0;
    if (b > t && n + 3 < cap) { memcpy(o, "\xE2\x80\xA6", 3); n = 3; }
    const char *p = b;
    while (*p && ch < 60) {
        unsigned char c = (unsigned char)*p; int l = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
        if (n + l + 4 > cap) break;
        if (c == '\n' || c == '\r') { o[n++] = ' '; p++; ch++; continue; }
        memcpy(o + n, p, l); n += l; p += l; ch++;
    }
    if (*p && n + 3 < cap) { memcpy(o + n, "\xE2\x80\xA6", 3); n += 3; }
    o[n] = 0;
}
int cl_search_sess(const cl_session_t *s, const char *q, cl_hit_t *h, int max)
{
    int k = 0;
    if (!q || !q[0]) return 0;
    for (int i = s->n - 1; i >= 0 && k < max; i--) {       /* 新的在前 */
        const char *t = s->m[i].text; if (!t) continue;
        const char *f = ci_find(t, q); if (!f) continue;
        h[k].q = s->m[i].q; h[k].ai = s->m[i].ai; h[k].ts = s->m[i].ts; snippet(h[k].snip, sizeof h[k].snip, t, f); k++;
    }
    return k;
}
size_t cl_total_bytes(const chatlog_t *c) { size_t t = 0; for (int i = 0; i < c->n; i++) t += c->s[i]->bytes; return t; }
int cl_rotate(chatlog_t *c, uint32_t keep, size_t max, uint32_t *rm, int maxr)
{
    int k = 0;
    while (cl_total_bytes(c) > max && k < maxr) {
        int v = -1;
        for (int i = 0; i < c->n; i++) { if (c->s[i]->id == keep) continue; if (v < 0 || c->s[i]->ts < c->s[v]->ts) v = i; }   /* 最后更新最早的 */
        if (v < 0) break;
        rm[k++] = c->s[v]->id; cl_delete(c, c->s[v]->id);
    }
    return k;
}
char *cl_export_md(const cl_session_t *s, const char *kname)
{
    size_t cap = 256; for (int i = 0; i < s->n; i++) cap += (s->m[i].text ? strlen(s->m[i].text) : 0) + 48;
    if (s->sum) cap += strlen(s->sum) + 32;
    char *o = (char *)malloc(cap); if (!o) return NULL;
    size_t n = 0;
    n += snprintf(o + n, cap - n, "# %s\n\n", s->title[0] ? s->title : "对话");
    if (s->sum && s->sum[0]) n += snprintf(o + n, cap - n, "> 摘要：%s\n\n", s->sum);
    for (int i = 0; i < s->n && n < cap; i++) {
        char tb[24] = ""; time_t tt = (time_t)s->m[i].ts; struct tm tm;
        if (tt > 0 && gmtime_r(&tt, &tm)) strftime(tb, sizeof tb, "%Y-%m-%d %H:%M", &tm);
        n += snprintf(o + n, cap - n, "**%s**（%s UTC）\n\n%s\n\n", s->m[i].ai ? (kname && kname[0] ? kname : "Kobi") : "我", tb, s->m[i].text ? s->m[i].text : "");
    }
    return o;
}
int cl_covered(const cl_session_t *s)
{
    if (!s->sum || !s->sum_upto) return 0;
    int i = 0; while (i < s->n && s->m[i].q <= s->sum_upto) i++;
    return i;
}
void cl_set_summary(cl_session_t *s, const char *text, uint32_t upto, int64_t at)
{
    free(s->sum); s->sum = NULL; s->sum_upto = 0; s->sum_at = 0;
    if (!text || !text[0]) return;
    size_t l = strlen(text); if (l > CL_SUM_MAX) { l = CL_SUM_MAX; while (l && (text[l] & 0xC0) == 0x80) l--; }
    s->sum = (char *)malloc(l + 1); if (!s->sum) return;
    memcpy(s->sum, text, l); s->sum[l] = 0; s->sum_upto = upto; s->sum_at = at; s->sum_fail = 0;
}
