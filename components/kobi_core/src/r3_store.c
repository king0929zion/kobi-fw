/* r3：原子文件、GET 响应预算、FAT 挂载策略、备份清单、CRC */
#include "kobi_r3.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>

int kfs_fault_stage = -1;
bool kfs_readonly = false;
const char *kfs_fail_match = NULL;   /* r4.1 测试钩子：路径含该子串的写入 / 改名失败（模拟单个文件 I/O 故障） */
static bool fail_hit(const char *p) { return kfs_fail_match && p && strstr(p, kfs_fail_match); }
int kfs_rename(const char *from, const char *to)
{
    if (kfs_readonly) return -1;
    if (fail_hit(from) || fail_hit(to)) return -1;
    return rename(from, to);
}
static int s_stage;
static bool hit(void) { s_stage++; return kfs_fault_stage >= 0 && s_stage == kfs_fault_stage; }

bool kfs_exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
long kfs_size(const char *p) { struct stat st; return stat(p, &st) == 0 ? (long)st.st_size : -1; }

/* Avoid replacing a valid rollback copy with a byte-identical duplicate.
 * Limit comparisons to small settings and metadata, with bounded stack usage. */
static bool same_small_file(const char *path,const void *data,size_t len)
{
    if (len>8192 || kfs_size(path)!=(long)len) return false;
    FILE *f=fopen(path,"rb");
    if (!f) return false;
    uint8_t buf[192];
    const uint8_t *p=data;
    bool same=true;
    while (len) {
        size_t count=len>sizeof buf?sizeof buf:len;
        if (fread(buf,1,count,f)!=count || memcmp(buf,p,count)) {same=false;break;}
        len-=count;p+=count;
    }
    if (same) same=fgetc(f)==EOF && !ferror(f);
    return fclose(f)==0 && same;
}
kfs_err_t kfs_write(const char *path, const void *data, size_t len)
{
    if (kfs_readonly) return KFS_READONLY;
    if (!path || fail_hit(path) || (len && !data)) return KFS_IOERR;
    if (kfs_fault_stage<0 && same_small_file(path,data,len)) return KFS_OK;
    char tmp[160], bak[160];
    snprintf(tmp, sizeof tmp, "%s.tmp", path); snprintf(bak, sizeof bak, "%s.bak", path);
    s_stage = 0;
    if (hit()) return KFS_IOERR;                                  /* 1 打开前掉电 */
    FILE *f = fopen(tmp, "wb");
    if (!f) return KFS_IOERR;
    size_t half = len / 2;
    if (hit()) { fwrite(data, 1, half, f); fclose(f); return KFS_IOERR; }   /* 2 写一半掉电 */
    if (len && fwrite(data, 1, len, f) != len) { fclose(f); remove(tmp); return KFS_IOERR; }
    if (fflush(f) != 0) { fclose(f); remove(tmp); return KFS_IOERR; }
    if (hit()) { fclose(f); return KFS_IOERR; }                   /* 3 fsync 前掉电 */
    fsync(fileno(f));
    if (hit()) { fclose(f); return KFS_IOERR; }                   /* 4 关闭前掉电 */
    if (fclose(f) != 0) { remove(tmp); return KFS_IOERR; }
    if (kfs_size(tmp) != (long)len) { remove(tmp); return KFS_IOERR; }   /* 写满 / 截断：不替换 */
    if (hit()) return KFS_IOERR;                                  /* 5 旧档改名前掉电 */
    if (kfs_exists(path)) {
        remove(bak);
        if (rename(path, bak) != 0) { remove(tmp); return KFS_IOERR; }
    }
    if (hit()) return KFS_IOERR;                                  /* 6 新档改名前掉电（此时只有 .bak + .tmp） */
    if (rename(tmp, path) != 0) { rename(bak, path); return KFS_IOERR; }
    return KFS_OK;
}
kfs_err_t kfs_write_str(const char *path, const char *s) { return kfs_write(path, s, s ? strlen(s) : 0); }

static char *read_raw(const char *path, size_t max, size_t *len, kfs_err_t *err)
{
    FILE *f = fopen(path, "rb");
    if (!f) { *err = KFS_NOTFOUND; return NULL; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); *err = KFS_IOERR; return NULL; }
    if ((size_t)n > max) { fclose(f); *err = KFS_TOOBIG; return NULL; }
    char *b = (char *)malloc((size_t)n + 1);
    if (!b) { fclose(f); *err = KFS_IOERR; return NULL; }
    size_t r = fread(b, 1, (size_t)n, f);
    fclose(f);
    if (r != (size_t)n) { free(b); *err = KFS_IOERR; return NULL; }
    b[r] = 0; if (len) *len = r; *err = KFS_OK;
    return b;
}
char *kfs_read(const char *path, size_t max, size_t *len, kfs_err_t *err)
{
    kfs_err_t e; char *b = read_raw(path, max, len, &e);
    if (err) *err = e;
    return b;
}
bool kfs_json_valid(const char *s, size_t n)
{
    (void)n;
    cJSON *o = cJSON_Parse(s); bool ok = o != NULL; cJSON_Delete(o); return ok;
}
char *kfs_read_valid(const char *path, size_t max, bool (*valid)(const char *, size_t), size_t *len, kfs_err_t *err, bool *from_bak)
{
    if (from_bak) *from_bak = false;
    size_t l = 0; kfs_err_t e;
    char *b = read_raw(path, max, &l, &e);
    if (b && (!valid || valid(b, l)) && l) { if (len) *len = l; if (err) *err = KFS_OK; return b; }
    kfs_err_t first = b ? KFS_INVALID : e;
    free(b);
    if (first == KFS_TOOBIG) { if (err) *err = first; return NULL; }   /* 太大：不回退旧档，交给调用方迁移 */
    char bak[160]; snprintf(bak, sizeof bak, "%s.bak", path);
    b = read_raw(bak, max, &l, &e);
    if (b && (!valid || valid(b, l)) && l) { if (len) *len = l; if (err) *err = KFS_OK; if (from_bak) *from_bak = true; return b; }
    free(b);
    if (err) *err = first;
    return NULL;
}
bool kfs_recover(const char *path)
{
    char tmp[160], bak[160];
    snprintf(tmp, sizeof tmp, "%s.tmp", path); snprintf(bak, sizeof bak, "%s.bak", path);
    bool did = false;
    if (!kfs_exists(path) && kfs_exists(bak)) { did = rename(bak, path) == 0; }
    if (kfs_exists(tmp)) remove(tmp);   /* 未完成的新档：丢弃（主档或 .bak 仍完整） */
    return did;
}
const char *kfs_err_text(kfs_err_t e)
{
    switch (e) {
    case KFS_OK: return "";
    case KFS_NOTFOUND: return "文件不存在";
    case KFS_TOOBIG: return "文件过大";
    case KFS_INVALID: return "内容损坏";
    case KFS_READONLY: return "数据分区异常，已停止写入";
    default: return "读写失败";
    }
}

/* ---------------- r4.1：流式 JSON 校验（恢复时不把整份文件读进内存） ----------------
 * 逐字节状态机，只检查语法（与 cJSON 一样不校验 UTF-8）；同时算 CRC32 和长度。返回顶层类型：0 无效 1 对象 2 数组 3 其他。 */
enum { JV_VAL, JV_AFTER, JV_KEY, JV_KEY1, JV_COLON, JV_STR, JV_ESC, JV_HEX, JV_NUM, JV_LIT, JV_VAL1 };
void jv_init(jv_t *v) { memset(v, 0, sizeof *v); v->st = JV_VAL; }
static bool jv_close(jv_t *v, char c)
{
    if (!v->dep || v->stk[v->dep - 1] != (c == '}' ? '{' : '[')) return false;
    v->dep--; v->st = JV_AFTER; if (!v->dep) v->done = true; return true;
}
static bool jv_value_start(jv_t *v, char c)
{
    if (!v->top) v->top = c == '{' ? 1 : c == '[' ? 2 : 3;
    else if (v->done) return false;
    switch (c) {
    case '{': if (v->dep >= (int)sizeof v->stk) return false; v->stk[v->dep++] = '{'; v->st = JV_KEY1; return true;
    case '[': if (v->dep >= (int)sizeof v->stk) return false; v->stk[v->dep++] = '['; v->st = JV_VAL1; return true;
    case '"': v->key = false; v->st = JV_STR; return true;
    case 't': v->lit = "true"; v->li = 1; v->st = JV_LIT; return true;
    case 'f': v->lit = "false"; v->li = 1; v->st = JV_LIT; return true;
    case 'n': v->lit = "null"; v->li = 1; v->st = JV_LIT; return true;
    default:
        if (c == '-' || (c >= '0' && c <= '9')) { v->st = JV_NUM; return true; }
        return false;
    }
}
static void jv_scalar_done(jv_t *v) { v->st = JV_AFTER; if (!v->dep) v->done = true; }
static bool jv_ch(jv_t *v, char c)
{
    bool ws = c == ' ' || c == '\t' || c == '\n' || c == '\r';
    switch (v->st) {
    case JV_VAL: case JV_VAL1:
        if (ws) return true;
        if (v->st == JV_VAL1 && c == ']') return jv_close(v, c);
        if (v->done) return false;
        return jv_value_start(v, c);
    case JV_KEY: case JV_KEY1:
        if (ws) return true;
        if (v->st == JV_KEY1 && c == '}') return jv_close(v, c);
        if (c != '"') return false;
        v->key = true; v->st = JV_STR; return true;
    case JV_COLON: if (ws) return true; if (c != ':') return false; v->st = JV_VAL; return true;
    case JV_STR:
        if (c == '\\') { v->st = JV_ESC; return true; }
        if (c == '"') { if (v->key) v->st = JV_COLON; else jv_scalar_done(v); return true; }
        return true;
    case JV_ESC:
        if (c == 'u') { v->li = 0; v->st = JV_HEX; return true; }
        if (strchr("\"\\/bfnrt", c) && c) { v->st = JV_STR; return true; }
        return false;
    case JV_HEX:
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
        if (++v->li == 4) v->st = JV_STR; return true;
    case JV_NUM:
        if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') return true;
        jv_scalar_done(v); return jv_ch(v, c);
    case JV_LIT:
        if (c != v->lit[v->li]) return false;
        if (!v->lit[++v->li]) jv_scalar_done(v); return true;
    case JV_AFTER:
        if (ws) return true;
        if (!v->dep) return false;
        if (c == ',') { v->st = v->stk[v->dep - 1] == '{' ? JV_KEY : JV_VAL; return true; }
        if (c == '}' || c == ']') return jv_close(v, c);
        return false;
    }
    return false;
}
bool jv_feed(jv_t *v, const void *d, size_t n)
{
    const char *p = (const char *)d;
    for (size_t i = 0; i < n && !v->bad; i++) { if (!p[i] || !jv_ch(v, p[i])) v->bad = true; }
    return !v->bad;
}
int jv_finish(jv_t *v)
{
    if (!v->bad && v->st == JV_NUM) jv_scalar_done(v);
    return !v->bad && v->done && v->dep == 0 && v->st == JV_AFTER ? v->top : 0;
}
int kfs_json_check_file(const char *path, size_t *len, uint32_t *crc)
{
    FILE *f = fopen(path, "rb"); if (!f) return -1;
    jv_t v; jv_init(&v); uint32_t c = 0; size_t tot = 0; char buf[1024]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) { c = crc32_buf(c, buf, n); tot += n; jv_feed(&v, buf, n); }
    bool err = ferror(f) != 0; fclose(f);
    if (len) *len = tot; if (crc) *crc = c;
    return err ? -1 : jv_finish(&v);
}

/* ---------------- GET 响应预算 ---------------- */
void rb_init(rbuf_t *r, size_t budget) { memset(r, 0, sizeof *r); r->budget = budget; }
bool rb_append(rbuf_t *r, const void *d, size_t n)
{
    if (r->over) return false;
    if (r->len + n > r->budget) { r->over = true; free(r->buf); r->buf = NULL; r->len = r->cap = 0; return false; }
    if (r->len + n + 1 > r->cap) {
        size_t nc = (r->len + n + 1) * 2; if (nc > r->budget + 1) nc = r->budget + 1;
        char *nb = (char *)realloc(r->buf, nc);
        if (!nb) { r->over = true; free(r->buf); r->buf = NULL; r->len = r->cap = 0; return false; }
        r->buf = nb; r->cap = nc;
    }
    memcpy(r->buf + r->len, d, n); r->len += n; r->buf[r->len] = 0;
    return true;
}
void rb_free(rbuf_t *r) { free(r->buf); memset(r, 0, sizeof *r); }
size_t rb_budget_for(const char *url)
{
    if (strstr(url, "geocoding")) return RB_GEOCODE;
    if (strstr(url, "open-meteo")) return RB_WEATHER;
    if (strstr(url, "/models")) return RB_MODELS;
    return RB_DEFAULT;
}

/* ---------------- FAT 挂载策略 ---------------- */
fm_decision_t fat_mount_decide(bool mount_ok, bool ever_mounted, bool blank)
{
    if (mount_ok) return FM_MOUNTED;
    if (!ever_mounted && blank) return FM_FORMAT_FIRST;   /* 真正的首次：空分区 */
    return FM_READONLY_ERROR;                            /* 已有卷异常：不格式化，停写，等用户决定 */
}

/* ---------------- CRC32 ---------------- */
uint32_t crc32_buf(uint32_t crc, const void *d, size_t n)
{
    const uint8_t *p = (const uint8_t *)d; crc = ~crc;
    while (n--) { crc ^= *p++; for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1))); }
    return ~crc;
}

/* ---------------- 备份 ---------------- */
const bk_file_t BK_FILES[] = {
    {"notes.json", BK_NOTES}, {"events.json", BK_EVENTS}, {"arts.json", BK_ARTS}, {"draw_draft.json", BK_ARTS},
    {"chats/index.json", BK_CHATS}, {"ltm.json", BK_CHATS}, {"ai.json", BK_CREDS}, {"voicememo.json", BK_NOTES},
};
const int BK_FILE_N = sizeof BK_FILES / sizeof BK_FILES[0];
char *bk_strip_secrets(const char *ai_json)
{
    cJSON *o = cJSON_Parse(ai_json); if (!o) return NULL;
    cJSON *p; cJSON_ArrayForEach(p, cJSON_GetObjectItem(o, "providers")) cJSON_DeleteItemFromObject(p, "key");
    cJSON *v; if ((v = cJSON_GetObjectItem(o, "stt"))) cJSON_DeleteItemFromObject(v, "key");
    if ((v = cJSON_GetObjectItem(o, "tts"))) cJSON_DeleteItemFromObject(v, "key");
    char *s = cJSON_PrintUnformatted(o); cJSON_Delete(o); return s;
}
char *bk_manifest_json(const bk_manifest_t *m)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "ver", m->ver); cJSON_AddNumberToObject(o, "ts", (double)m->ts);
    cJSON *a = cJSON_AddArrayToObject(o, "files");
    for (int i = 0; i < m->n; i++) {
        cJSON *f = cJSON_CreateObject();
        cJSON_AddStringToObject(f, "n", m->f[i].name); cJSON_AddNumberToObject(f, "len", (double)m->f[i].len);
        cJSON_AddNumberToObject(f, "crc", (double)m->f[i].crc); cJSON_AddNumberToObject(f, "cnt", m->f[i].count);
        cJSON_AddItemToArray(a, f);
    }
    char *s = cJSON_PrintUnformatted(o); cJSON_Delete(o); return s;
}
bool bk_manifest_parse(const char *json, bk_manifest_t *m)
{
    memset(m, 0, sizeof *m);
    cJSON *o = cJSON_Parse(json); if (!o) return false;
    cJSON *v = cJSON_GetObjectItem(o, "ver"), *ts = cJSON_GetObjectItem(o, "ts"), *f;
    if (!cJSON_IsString(v) || !cJSON_IsNumber(ts)) { cJSON_Delete(o); return false; }
    snprintf(m->ver, sizeof m->ver, "%s", v->valuestring); m->ts = (int64_t)ts->valuedouble;
    cJSON_ArrayForEach(f, cJSON_GetObjectItem(o, "files")) {
        if (m->n >= 24) break;
        cJSON *n = cJSON_GetObjectItem(f, "n"), *l = cJSON_GetObjectItem(f, "len"), *c = cJSON_GetObjectItem(f, "crc");
        if (!cJSON_IsString(n) || !cJSON_IsNumber(l) || !cJSON_IsNumber(c) || strstr(n->valuestring, "..")) { cJSON_Delete(o); return false; }
        bk_entry_t *e = &m->f[m->n++];
        snprintf(e->name, sizeof e->name, "%s", n->valuestring); e->len = (long)l->valuedouble; e->crc = (uint32_t)c->valuedouble;
        cJSON *cn = cJSON_GetObjectItem(f, "cnt"); e->count = cJSON_IsNumber(cn) ? cn->valueint : 0;
    }
    cJSON_Delete(o);
    return true;
}
int bk_count_items(const char *name, const char *json)
{
    cJSON *o = cJSON_Parse(json); if (!o) return 0;
    int n = 0;
    if (cJSON_IsArray(o)) n = cJSON_GetArraySize(o);
    else if (cJSON_GetObjectItem(o, "sessions")) n = cJSON_GetArraySize(cJSON_GetObjectItem(o, "sessions"));
    else if (cJSON_GetObjectItem(o, "strokes")) n = 1;
    (void)name;
    cJSON_Delete(o); return n;
}

/* ================= SD 备份引擎（第 5 节） =================
 * 备份：按类别复制到 <dst>/，每个文件记长度、CRC32、条数，最后写 manifest.json（没有清单的目录视为未完成，不会被恢复）。
 * 恢复：先把清单里所有选中的文件读进内存并逐个校验长度与 CRC，全部通过才开始写；写入走原子写（保留 .bak）。
 *       校验阶段拔卡 → 失败退出，原数据不动；写入阶段数据已在内存里，与 SD 无关。 */
#include <dirent.h>
static bool copy_one(const char *src, const char *dst, bk_entry_t *e, const char *name)
{
    size_t n = 0; kfs_err_t er; char *b = kfs_read(src, 8 * 1024 * 1024, &n, &er);
    if (!b) return er == KFS_NOTFOUND;   /* 没有这个文件：跳过 */
    FILE *f = fopen(dst, "wb"); bool ok = f && fwrite(b, 1, n, f) == n;
    if (f) { ok = fflush(f) == 0 && ok; fsync(fileno(f)); ok = fclose(f) == 0 && ok; }
    if (ok) { snprintf(e->name, sizeof e->name, "%s", name); e->len = (long)n; e->crc = crc32_buf(0, b, n); e->count = bk_count_items(name, b); }
    free(b);
    return ok;
}
int bk_create(const char *data_dir, const char *dst, int mask, int64_t ts)
{
    if (mkdir(dst, 0755) != 0 && !kfs_exists(dst)) return -1;
    bk_manifest_t m; memset(&m, 0, sizeof m); snprintf(m.ver, sizeof m.ver, "%s", KOBI_FW_VERSION); m.ts = ts;
    char s[200], d[200];
    for (int i = 0; i < BK_FILE_N && m.n < 24; i++) {
        if (!(BK_FILES[i].cat & mask)) continue;
        if (!strncmp(BK_FILES[i].name, "chats/", 6)) continue;
        snprintf(s, sizeof s, "%s/%s", data_dir, BK_FILES[i].name); snprintf(d, sizeof d, "%s/%s", dst, BK_FILES[i].name);
        bk_entry_t e; memset(&e, 0, sizeof e);
        if (!copy_one(s, d, &e, BK_FILES[i].name)) return -1;
        if (e.name[0]) m.f[m.n++] = e;
    }
    if (mask & BK_CHATS) {   /* 聊天：索引 + 每个会话文件（最多 24 个会话） */
        snprintf(d, sizeof d, "%s/chats", dst); mkdir(d, 0755);
        snprintf(s, sizeof s, "%s/chats", data_dir);
        DIR *dir = opendir(s); struct dirent *de;
        while (dir && (de = readdir(dir)) && m.n < 24) {
            size_t l = strlen(de->d_name);
            if (l < 6 || strcmp(de->d_name + l - 5, ".json")) continue;
            char nm[40]; snprintf(nm, sizeof nm, "chats/%s", de->d_name);
            snprintf(s, sizeof s, "%s/%s", data_dir, nm); snprintf(d, sizeof d, "%s/%s", dst, nm);
            bk_entry_t e; memset(&e, 0, sizeof e);
            if (!copy_one(s, d, &e, nm)) { closedir(dir); return -1; }
            if (e.name[0]) m.f[m.n++] = e;
        }
        if (dir) closedir(dir);
    }
    char *j = bk_manifest_json(&m);
    snprintf(d, sizeof d, "%s/manifest.json", dst);
    kfs_err_t er = j ? kfs_write_str(d, j) : KFS_IOERR; free(j);
    return er == KFS_OK ? m.n : -1;
}
bool bk_read_manifest(const char *dir, bk_manifest_t *m)
{
    char p[200]; snprintf(p, sizeof p, "%s/manifest.json", dir);
    char *j = kfs_read(p, 64 * 1024, NULL, NULL); bool ok = j && bk_manifest_parse(j, m); free(j); return ok;
}
static int cat_of(const char *name)
{
    if (!strncmp(name, "chats/", 6)) return BK_CHATS;
    for (int i = 0; i < BK_FILE_N; i++) if (!strcmp(BK_FILES[i].name, name)) return BK_FILES[i].cat;
    return 0;
}
int bk_restore(const char *src, const char *data_dir, int mask, char *err, size_t ecap)
{
    bk_manifest_t m;
    if (!bk_read_manifest(src, &m)) { snprintf(err, ecap, "备份清单缺失或损坏"); return -1; }
    char *buf[24] = {0}; size_t len[24] = {0}; int use[24], nu = 0; size_t total = 0;
    char p[200];
    for (int i = 0; i < m.n; i++) {
        int c = cat_of(m.f[i].name);
        if (!c || !(c & mask)) continue;
        snprintf(p, sizeof p, "%s/%s", src, m.f[i].name);
        kfs_err_t er; buf[nu] = kfs_read(p, 8 * 1024 * 1024, &len[nu], &er);
        if (!buf[nu] || (long)len[nu] != m.f[i].len || crc32_buf(0, buf[nu], len[nu]) != m.f[i].crc || (total += len[nu]) > 16u * 1024 * 1024) {
            snprintf(err, ecap, "%s 校验失败，未做任何改动", m.f[i].name);
            for (int k = 0; k <= nu; k++) free(buf[k]);
            return -1;
        }
        use[nu++] = i;
    }
    if (!nu) { snprintf(err, ecap, "备份里没有所选内容"); return -1; }
    snprintf(p, sizeof p, "%s/chats", data_dir); mkdir(p, 0755);
    int done = 0;
    for (int k = 0; k < nu; k++) {
        snprintf(p, sizeof p, "%s/%s", data_dir, m.f[use[k]].name);
        if (kfs_write(p, buf[k], len[k]) == KFS_OK) done++;
        else snprintf(err, ecap, "写入 %s 失败（该文件保留原样）", m.f[use[k]].name);
    }
    for (int k = 0; k < nu; k++) free(buf[k]);
    return done;
}
