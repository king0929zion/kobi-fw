/* Kobi OS r4.3：协议 v1.3 新接口（CHANGES-r4.3.md）—— 被 kapi.c 在 route() 之前 #include，共用其静态工具函数。
 *   /power  ·  /kobi/mood  ·  /persona/preview  ·  /chats（列表 / 详情 / 消息分页 / 搜索 / 导出 / 删除 / 摘要）  ·  /coredump（扩展、file、DELETE） */
#include "kr43.h"

static uint32_t s_chat_rev = 1;
static bool s_cd_announced;
void kapi_chats_changed(uint32_t id, const char *op)
{
    s_chat_rev++;
    cJSON *d = cJSON_CreateObject(); char b[16];
    if (id) { snprintf(b, sizeof b, "%u", (unsigned)id); cJSON_AddStringToObject(d, "id", b); } else cJSON_AddNullToObject(d, "id");
    cJSON_AddStringToObject(d, "op", op ? op : "updated"); cJSON_AddNumberToObject(d, "rev", s_chat_rev);
    kapi_emit("chats.changed", d);
}
static void xh_add(kapi_resp_t *rs, const char *k, const char *v)
{
    size_t n = strlen(rs->xh);
    if (n + strlen(k) + strlen(v) + 4 < sizeof rs->xh) snprintf(rs->xh + n, sizeof rs->xh - n, "%s: %s\n", k, v);
}
static bool q_long(const kapi_req_t *rq, const char *k, long dflt, long lo, long hi, long *out, kapi_resp_t *rs)
{
    char v[24]; *out = dflt;
    if (!qget(rq->query, k, v, sizeof v)) return true;
    if (!parse_int(v, out) || *out < lo || *out > hi) { char m[48]; snprintf(m, sizeof m, "%s 范围 %ld..%ld", k, lo, hi); err(rs, 400, "bad_value", m, k); return false; }
    return true;
}

/* ---------------- 人设预览 ---------------- */
static int persona_text(char *o, size_t cap)
{
    kpersona_t p = {H->set->kobi_name, H->set->personality, H->ext->speech_style, H->ext->call_user, H->ext->persona, H->ext->emoji, H->set->lang};
    return kpersona_build(&p, o, cap);
}

/* ---------------- 对话记录 ---------------- */
static const char *chat_dir(void) { return H->data_dir ? H->data_dir() : "."; }
/* 确保会话已加载；*was 记下原来是否已加载（只为搜索 / 导出临时加载的，用完 chat_release 释放） */
static bool chat_ensure(cl_session_t *s, bool *was) { *was = s->loaded; return s->loaded || cl_store_load_sess(s, chat_dir()); }
static void chat_release(cl_session_t *s, bool was)
{
    if (was || !s->loaded) return;
    for (int i = 0; i < s->n; i++) { free(s->m[i].text); s->m[i].text = NULL; }
    free(s->sum); s->sum = NULL; s->cnt = s->n; s->n = 0; s->loaded = false;
}
static const char *sum_state(const cl_session_t *s, bool loaded)
{
    if (!H->ext->auto_sum || !ai_def_preset()[0]) return s->sum_at ? "ok" : "off";
    if (!loaded) return s->sum_at ? "ok" : "none";
    if (s->sum_fail >= 3) return "failed";
    kc_msg_t *m = malloc(sizeof(kc_msg_t) * (s->n ? s->n : 1)); if (!m) return s->sum ? "ok" : "none";
    for (int i = 0; i < s->n; i++) { m[i].text = s->m[i].text; m[i].ai = s->m[i].ai; }
    kc_plan_t pl; kctx_plan(m, s->n, cl_covered(s), H->set->ctx_budget, s->sum ? kctx_cps(s->sum) : 0, &pl); free(m);
    return pl.need_sum ? "pending" : s->sum ? "ok" : "none";
}
static cJSON *chat_obj(cl_session_t *s, bool full)
{
    cJSON *o = cJSON_CreateObject(); char b[16]; snprintf(b, sizeof b, "%u", (unsigned)s->id);
    cJSON_AddStringToObject(o, "id", b); cJSON_AddStringToObject(o, "title", s->title);
    cJSON_AddNumberToObject(o, "createdAt", (double)(s->created ? s->created : s->ts)); cJSON_AddNumberToObject(o, "updatedAt", (double)s->ts);
    cJSON_AddNumberToObject(o, "count", s->loaded ? s->n : s->cnt);
    if (full && s->loaded) { cJSON_AddNumberToObject(o, "firstQ", s->n ? s->m[0].q : 0); cJSON_AddNumberToObject(o, "lastQ", s->n ? s->m[s->n - 1].q : 0); }
    cJSON *u = cJSON_AddObjectToObject(o, "summary");
    if (full && s->loaded && s->sum) { cJSON_AddStringToObject(u, "text", s->sum); cJSON_AddNumberToObject(u, "upto", s->sum_upto); }
    if (s->sum_at) cJSON_AddNumberToObject(u, "at", (double)s->sum_at); else cJSON_AddNullToObject(u, "at");
    cJSON_AddStringToObject(u, "state", sum_state(s, full && s->loaded));
    cJSON_AddNumberToObject(o, "bytes", s->bytes);
    return o;
}
static cJSON *msg_obj(const cl_msg_t *m)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "q", m->q); cJSON_AddStringToObject(o, "role", m->ai ? "ai" : "user");
    cJSON_AddStringToObject(o, "text", m->text ? m->text : ""); cJSON_AddNumberToObject(o, "t", (double)m->ts);
    return o;
}
static cJSON *chat_export_obj(cl_session_t *s)
{
    cJSON *o = cJSON_CreateObject(); cJSON_AddItemToObject(o, "chat", chat_obj(s, true));
    cJSON *a = cJSON_AddArrayToObject(o, "messages"); for (int i = 0; i < s->n; i++) cJSON_AddItemToArray(a, msg_obj(&s->m[i]));
    return o;
}
static int chat_order(chatlog_t *c, int *ord)   /* 按 updatedAt 降序（同时间 id 大的在前） */
{
    for (int i = 0; i < c->n; i++) ord[i] = i;
    for (int i = 1; i < c->n; i++) { int v = ord[i], j = i - 1; while (j >= 0 && (c->s[ord[j]]->ts < c->s[v]->ts || (c->s[ord[j]]->ts == c->s[v]->ts && c->s[ord[j]]->id < c->s[v]->id))) { ord[j + 1] = ord[j]; j--; } ord[j + 1] = v; }
    return c->n;
}
static void chat_after_write(uint32_t id, const char *op) { if (H->changed) H->changed("chats"); kapi_chats_changed(id, op); }
static bool route_chats(const kapi_req_t *rq, kapi_resp_t *rs, const char *r)
{
    chatlog_t *c = H->chatlog ? H->chatlog() : NULL;
    if (!c) { err(rs, 404, "not_found", "设备不支持对话记录同步", NULL); return true; }
    if (!r) {
        if (M(rq, "DELETE")) {
            if (!rq->confirm || strcmp(rq->confirm, "clear-all")) { err(rs, 400, "bad_value", "需要请求头 X-Kobi-Confirm: clear-all", "X-Kobi-Confirm"); return true; }
            if (cl_store_readonly) { err(rs, 409, "readonly", "对话记录只读（索引损坏），先在设备上处理", NULL); return true; }
            while (c->n) { uint32_t id = c->s[0]->id; cl_delete(c, id); cl_store_delete_sess(chat_dir(), id); }
            cl_store_save_index(c, chat_dir()); chat_after_write(0, "cleared");
            rs->status = 204; return true;
        }
        if (!M(rq, "GET")) { err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
        long lim, off = 0; if (!q_long(rq, "limit", 20, 1, 50, &lim, rs)) return true;
        char cur[32];
        if (qget(rq->query, "cursor", cur, sizeof cur) && cur[0]) {
            unsigned rv = 0, ofs = 0;
            if (sscanf(cur, "%u.%u", &rv, &ofs) != 2 || rv != s_chat_rev || (int)ofs > c->n) { err(rs, 400, "bad_cursor", "游标已过期，请从头再拉", "cursor"); return true; }
            off = ofs;
        }
        int ord[CL_MAX_SESS]; int n = chat_order(c, ord);
        cJSON *o = cJSON_CreateObject(), *it = cJSON_AddArrayToObject(o, "items");
        cJSON_AddNumberToObject(o, "rev", s_chat_rev);
        long k = off; for (; k < n && k < off + lim; k++) cJSON_AddItemToArray(it, chat_obj(c->s[ord[k]], false));
        if (k < n) { char nx[32]; snprintf(nx, sizeof nx, "%u.%ld", (unsigned)s_chat_rev, k); cJSON_AddStringToObject(o, "next", nx); } else cJSON_AddNullToObject(o, "next");
        cJSON *us = cJSON_AddObjectToObject(o, "usage"); cJSON_AddNumberToObject(us, "sessions", c->n); cJSON_AddNumberToObject(us, "bytes", (double)cl_total_bytes(c));
        rs_json(rs, 200, o); return true;
    }
    if (!strcmp(r, "search")) {
        if (!M(rq, "GET")) { err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
        char q[140]; if (!qget(rq->query, "q", q, sizeof q) || !u8valid(q) || u8len(q) < 1 || u8len(q) > 32) { err(rs, 400, "bad_value", "q 1..32 字", "q"); return true; }
        long lim; if (!q_long(rq, "limit", 20, 1, 50, &lim, rs)) return true;
        int ord[CL_MAX_SESS]; int n = chat_order(c, ord); size_t scanned = 0; bool trunc = false;
        cl_hit_t *h = malloc(sizeof(cl_hit_t) * (size_t)lim); if (!h) { err(rs, 500, "internal", "内存不足", NULL); return true; }
        cJSON *o = cJSON_CreateObject(), *it = cJSON_AddArrayToObject(o, "items"); int got = 0;
        for (int i = 0; i < n && got < lim; i++) {
            cl_session_t *s = c->s[ord[i]]; bool was;
            if (scanned + s->bytes > CL_MAX_BYTES) { trunc = true; break; }
            if (!chat_ensure(s, &was)) continue;
            scanned += s->bytes;
            int k = cl_search_sess(s, q, h, (int)lim - got);
            char id[16]; snprintf(id, sizeof id, "%u", (unsigned)s->id);
            for (int j = 0; j < k; j++) { cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "chatId", id); cJSON_AddNumberToObject(x, "q", h[j].q); cJSON_AddStringToObject(x, "role", h[j].ai ? "ai" : "user"); cJSON_AddNumberToObject(x, "t", (double)h[j].ts); cJSON_AddStringToObject(x, "snippet", h[j].snip); cJSON_AddItemToArray(it, x); }
            got += k;
            chat_release(s, was);
        }
        if (got >= lim) trunc = true;
        free(h); cJSON_AddBoolToObject(o, "truncated", trunc); rs_json(rs, 200, o); return true;
    }
    if (!strcmp(r, "export")) {
        if (!M(rq, "GET")) { err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
        int ord[CL_MAX_SESS]; int n = chat_order(c, ord);
        cJSON *o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "exportedAt", (double)NOW()); cJSON_AddStringToObject(o, "fw", KOBI_FW_VERSION);
        cJSON *a = cJSON_AddArrayToObject(o, "chats");
        for (int i = 0; i < n; i++) { cl_session_t *s = c->s[ord[i]]; bool was; if (!chat_ensure(s, &was)) continue; cJSON_AddItemToArray(a, chat_export_obj(s)); chat_release(s, was); }
        xh_add(rs, "Content-Disposition", "attachment; filename=\"kobi-chats.json\"");
        rs_json(rs, 200, o); return true;
    }
    /* /chats/{id}[/messages[/{q}] | /export | /summary] */
    char ids[16]; const char *sl = strchr(r, '/'); size_t il = sl ? (size_t)(sl - r) : strlen(r);
    if (il == 0 || il >= sizeof ids) { err(rs, 404, "not_found", "没有这个会话", NULL); return true; }
    memcpy(ids, r, il); ids[il] = 0; long idn;
    cl_session_t *s = parse_int(ids, &idn) && idn > 0 ? cl_find(c, (uint32_t)idn) : NULL;
    if (!s) { err(rs, 404, "not_found", "没有这个会话", NULL); return true; }
    const char *sub = sl ? sl + 1 : NULL;
    bool was;
    if (!sub) {
        if (M(rq, "DELETE")) {
            if (cl_store_readonly) { err(rs, 409, "readonly", "对话记录只读（索引损坏）", NULL); return true; }
            uint32_t id = s->id; cl_delete(c, id); cl_store_delete_sess(chat_dir(), id); cl_store_save_index(c, chat_dir());
            chat_after_write(id, "deleted"); rs->status = 204; return true;
        }
        if (!M(rq, "GET")) { err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
        if (!chat_ensure(s, &was)) { err(rs, 500, "io_error", "会话文件读取失败", NULL); return true; }
        cJSON *o = chat_obj(s, true); chat_release(s, was); rs_json(rs, 200, o); return true;
    }
    if (!chat_ensure(s, &was)) { err(rs, 500, "io_error", "会话文件读取失败", NULL); return true; }
    if (!strcmp(sub, "messages")) {
        if (!M(rq, "GET")) { chat_release(s, was); err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
        long bf, lim; if (!q_long(rq, "before", 0, 0, 0x7fffffffL, &bf, rs) || !q_long(rq, "limit", 50, 1, 100, &lim, rs)) { chat_release(s, was); return true; }
        int from, k = cl_page(s, (uint32_t)bf, (int)lim, &from);
        cJSON *o = cJSON_CreateObject(), *it = cJSON_AddArrayToObject(o, "items");
        for (int i = from; i < from + k; i++) cJSON_AddItemToArray(it, msg_obj(&s->m[i]));
        if (k && from > 0) cJSON_AddNumberToObject(o, "next", s->m[from].q); else cJSON_AddNullToObject(o, "next");
        chat_release(s, was); rs_json(rs, 200, o); return true;
    }
    if (!strncmp(sub, "messages/", 9)) {
        if (!M(rq, "DELETE")) { chat_release(s, was); err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
        long q; if (!parse_int(sub + 9, &q) || q <= 0 || !cl_delete_msg(s, (uint32_t)q)) { chat_release(s, was); err(rs, 404, "not_found", "没有这条消息", NULL); return true; }
        uint32_t id = s->id;
        if (!s->n) { cl_delete(c, id); cl_store_delete_sess(chat_dir(), id); cl_store_save_index(c, chat_dir()); chat_after_write(id, "deleted"); }
        else { if (s->sum && (uint32_t)q <= s->sum_upto) cl_set_summary(s, NULL, 0, 0);   /* 被摘要覆盖的消息删了：摘要一并清掉（不留被删内容） */
                cl_store_save_sess(c, s, chat_dir()); chat_release(s, was); chat_after_write(id, "updated"); }
        rs->status = 204; return true;
    }
    if (!strcmp(sub, "summary")) {
        if (!M(rq, "DELETE")) { chat_release(s, was); err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
        cl_set_summary(s, NULL, 0, 0); s->sum_fail = 0; cl_store_save_sess(c, s, chat_dir()); uint32_t id = s->id; chat_release(s, was);
        chat_after_write(id, "summary"); rs->status = 204; return true;
    }
    if (!strcmp(sub, "export")) {
        if (!M(rq, "GET")) { chat_release(s, was); err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
        char f[8] = "md"; qget(rq->query, "format", f, sizeof f);
        char disp[96];
        if (!strcmp(f, "json")) { snprintf(disp, sizeof disp, "attachment; filename=\"kobi-chat-%u.json\"", (unsigned)s->id); xh_add(rs, "Content-Disposition", disp); rs_json(rs, 200, chat_export_obj(s)); chat_release(s, was); return true; }
        if (strcmp(f, "md")) { chat_release(s, was); err(rs, 400, "bad_value", "format 只能是 md 或 json", "format"); return true; }
        char *md = cl_export_md(s, H->set->kobi_name); chat_release(s, was);
        if (!md) { err(rs, 500, "internal", "内存不足", NULL); return true; }
        snprintf(disp, sizeof disp, "attachment; filename=\"kobi-chat-%ld.md\"", idn); xh_add(rs, "Content-Disposition", disp);
        rs->status = 200; rs->body = md; rs->len = strlen(md); rs->ctype = "text/markdown; charset=utf-8"; return true;
    }
    chat_release(s, was);
    err(rs, 404, "not_found", "没有这个接口", NULL); return true;
}

/* ---------------- 崩溃转储 ---------------- */
static bool cd_present(cJSON **info)
{
    cJSON *o = cJSON_CreateObject(); if (H->coredump) H->coredump(o); else cJSON_AddFalseToObject(o, "present");
    bool p = cJSON_IsTrue(cJSON_GetObjectItem(o, "present"));
    if (info) *info = o; else cJSON_Delete(o);
    return p;
}
static bool route_coredump(const kapi_req_t *rq, kapi_resp_t *rs, const char *r)
{
    if (!r) {
        if (M(rq, "DELETE")) { if (H->coredump_erase) H->coredump_erase(); s_cd_announced = false; rs->status = 204; return true; }
        if (!M(rq, "GET")) { err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
        cJSON *o; cd_present(&o);
        if (!s_v13) {   /* 旧客户端：只有 present / reason（与 r4.2 相同） */
            cJSON *p = cJSON_CreateObject(); cJSON *pr = cJSON_GetObjectItem(o, "present"), *rn = cJSON_GetObjectItem(o, "reason");
            cJSON_AddItemToObject(p, "present", pr ? cJSON_Duplicate(pr, 0) : cJSON_CreateFalse());
            if (rn) cJSON_AddItemToObject(p, "reason", cJSON_Duplicate(rn, 0));
            cJSON_Delete(o); o = p;
        } else if (!cJSON_GetObjectItem(o, "state")) cJSON_AddStringToObject(o, "state", cJSON_IsTrue(cJSON_GetObjectItem(o, "present")) ? "ok" : "none");
        rs_json(rs, 200, o); return true;
    }
    if (strcmp(r, "file")) { err(rs, 404, "not_found", "没有这个接口", NULL); return true; }
    if (!M(rq, "GET")) { err(rs, 405, "method_not_allowed", "方法不对", NULL); return true; }
    cJSON *info; bool pres = cd_present(&info);
    const char *st = gstr(info, "state");
    if (!pres) { cJSON_Delete(info); err(rs, 404, "not_found", "没有崩溃转储", NULL); return true; }
    if (st && (!strcmp(st, "overflow") || !strcmp(st, "corrupt"))) { cJSON_Delete(info); err(rs, 409, "corrupt", "转储不完整，只能看摘要", NULL); return true; }
    uint8_t *b = NULL; size_t n = 0;
    if (!H->coredump_raw || !H->coredump_raw(&b, &n) || !b || !n) { free(b); cJSON_Delete(info); err(rs, 404, "not_found", "没有崩溃转储", NULL); return true; }
    char *sec[24]; int ns = H->secrets ? H->secrets(sec, 24) : 0;
    int crc = 0, hits = kcrash_redact_image(b, n, (const char *const *)sec, ns, &crc);   /* 闪存转储布局：只在 ELF 区覆盖并重算 CRC32，esp-coredump 才能直接解析 */
    for (int i = 0; i < ns; i++) if (sec[i]) { memset(sec[i], 0, strlen(sec[i])); free(sec[i]); }
    uint8_t d[32]; kc_sha256(b, n, d); char hex[65], hb[16]; for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", d[i]);
    xh_add(rs, "X-Kobi-Sha256", hex); snprintf(hb, sizeof hb, "%d", hits); xh_add(rs, "X-Kobi-Redacted", hb);
    xh_add(rs, "X-Kobi-Format", crc == 1 ? "idf-raw-crc32" : crc < 0 ? "idf-raw-badcrc" : "elf");
    const char *es = gstr(info, "elfSha256"); if (es) xh_add(rs, "X-Kobi-Elf-Sha256", es);
    char disp[96]; snprintf(disp, sizeof disp, "attachment; filename=\"kobi-coredump-%s-%lld.elf\"", KOBI_FW_VERSION, (long long)gnum(info, "at")); xh_add(rs, "Content-Disposition", disp);
    cJSON_Delete(info);
    rs->status = 200; rs->body = (char *)b; rs->len = n; rs->ctype = "application/octet-stream"; snprintf(rs->xsize, sizeof rs->xsize, "%u", (unsigned)n);
    return true;
}

/* 宿主保存会话后调用：总量超过上限时从最旧整会话轮转（正打开的不删） */
int kapi_chats_rotate(void)
{
    chatlog_t *c = H && H->chatlog ? H->chatlog() : NULL; if (!c || cl_store_readonly) return 0;
    uint32_t rm[CL_MAX_SESS]; int k = cl_rotate(c, H->chat_open_id ? H->chat_open_id() : 0, CL_MAX_BYTES, rm, CL_MAX_SESS);
    for (int i = 0; i < k; i++) cl_store_delete_sess(chat_dir(), rm[i]);
    if (k) { cl_store_save_index(c, chat_dir()); kapi_chats_changed(0, "rotated"); }
    return k;
}
static bool route_r43(const kapi_req_t *rq, kapi_resp_t *rs, const char *p)
{
    const char *r;
    if (!strcmp(p, "/api/v1/events") && !s_cd_announced && H->coredump_raw) {   /* 有未上交转储：App 拉事件时推一次 coredump.available（每次开机 / 擦除后最多一次） */
        cJSON *o; if (cd_present(&o)) {
            s_cd_announced = true; cJSON *d = cJSON_CreateObject();
            cJSON_AddStringToObject(d, "state", gstr(o, "state") ? gstr(o, "state") : "ok"); cJSON_AddNumberToObject(d, "at", gnum(o, "at"));
            cJSON_AddStringToObject(d, "fw", gstr(o, "fw") ? gstr(o, "fw") : KOBI_FW_VERSION); cJSON_AddNumberToObject(d, "size", gnum(o, "size"));
            kapi_emit("coredump.available", d);
        }
        cJSON_Delete(o);
        return false;   /* 继续走原来的 /events */
    }
    if (!strcmp(p, "/api/v1/power")) { NEEDB("GET"); cJSON *o = cJSON_CreateObject(); if (H->power_get) H->power_get(o); else { cJSON_AddStringToObject(o, "state", "active"); cJSON_AddNumberToObject(o, "backlight", H->set->brightness); }
        if (!cJSON_GetObjectItem(o, "nightWindow")) cJSON_AddBoolToObject(o, "nightWindow", kapi_night_window()); rs_json(rs, 200, o); return true; }
    if (!strcmp(p, "/api/v1/kobi/mood")) { NEEDB("GET"); cJSON *o = cJSON_CreateObject(); if (H->mood_get) H->mood_get(o); else { cJSON_AddBoolToObject(o, "enabled", H->ext->mood); cJSON_AddStringToObject(o, "state", "calm"); } rs_json(rs, 200, o); return true; }
    if (!strcmp(p, "/api/v1/persona/preview")) { NEEDB("GET"); char *t = malloc(4200); if (!t) { err(rs, 500, "internal", "内存不足", NULL); return true; }
        persona_text(t, 4200); cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "text", t); cJSON_AddNumberToObject(o, "chars", kctx_cps(t)); free(t); rs_json(rs, 200, o); return true; }
    if (seg(p, "/api/v1/chats", &r)) return route_chats(rq, rs, r);
    if (seg(p, "/api/v1/coredump", &r)) return route_coredump(rq, rs, r);
    return false;
}
