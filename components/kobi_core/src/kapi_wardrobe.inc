/* Authenticated wardrobe. These routes run on the UI task, not the HTTP worker. */
static cJSON *wardrobe_item_json(const kw_item_t *i, int slot)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    if ((slot >= 0 && !cJSON_AddNumberToObject(o, "slot", slot))
        || !cJSON_AddStringToObject(o, "name", i->name)
        || !cJSON_AddNumberToObject(o, "x", i->x)
        || !cJSON_AddNumberToObject(o, "y", i->y)
        || !cJSON_AddNumberToObject(o, "width", i->width)
        || !cJSON_AddNumberToObject(o, "rotation", i->rotation)) { cJSON_Delete(o); return NULL; }
    return o;
}
static cJSON *wardrobe_state(void)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    int which = kw_selected();
    if (!cJSON_AddNumberToObject(o, "rev", kw_rev())
        || !(which == KW_NONE ? cJSON_AddNullToObject(o, "active") : cJSON_AddNumberToObject(o, "active", which))) {
        cJSON_Delete(o); return NULL;
    }
    cJSON *a = cJSON_AddArrayToObject(o, "items");
    if (!a) { cJSON_Delete(o); return NULL; }
    for (int s = 0; s < KW_SLOTS; ++s) {
        const kw_item_t *i = kw_item(s);
        if (!i) continue;
        cJSON *one = wardrobe_item_json(i, s);
        if (!one || !cJSON_AddItemToArray(a, one)) { cJSON_Delete(one); cJSON_Delete(o); return NULL; }
    }
    return o;
}
static void wardrobe_error(kapi_resp_t *rs, kw_err_t e)
{
    switch (e) {
    case KW_MISSING: err(rs, 404, "not_found", "没有这个自定义装饰", "slot"); return;
    case KW_INVALID: err(rs, 400, "bad_value", "自定义装饰参数无效", NULL); return;
    case KW_NOMEM: err(rs, 503, "busy", "设备内存不足", NULL); return;
    case KW_CONFLICT: {
        kerr_t conflict = {409, "conflict", "衣橱已被其他操作修改，请刷新再试", "ifRev"};
        rs_err(rs, &conflict, wardrobe_state());
        return;
    }
    default: err(rs, 507, "storage", "衣橱读取或保存失败", NULL); return;
    }
}
static void wardrobe_send_state(kapi_resp_t *rs)
{
    cJSON *o = wardrobe_state();
    if (o) rs_json(rs, 200, o); else wardrobe_error(rs, KW_NOMEM);
}
static void wardrobe_refresh(void) { if (H->changed) H->changed("wardrobe"); }

bool kapi_wardrobe_use_custom(int slot, uint32_t seen_rev)
{
    if (!seen_rev || slot < 0 || slot >= KW_SLOTS) return false;
    int old = kw_selected();
    if (kw_select_if(slot, seen_rev) != KW_OK) return false;
    if (H && old != slot) wardrobe_refresh();
    return true;
}

bool kapi_wardrobe_use_builtin(void)
{
    if (kw_selected() == KW_NONE) return true;
    if (kw_select(KW_NONE) != KW_OK) return false;
    if (H) wardrobe_refresh();
    return true;
}

/* User-controlled JSON is a small flat object. Reject nesting before cJSON
 * recursion, NUL escapes (cJSON strings are NUL terminated), and trailing data. */
static cJSON *wardrobe_body(const kapi_req_t *rq, kapi_resp_t *rs, int required_fields)
{
    if (rq->body_len > KW_BODY_MAX) { err(rs, 413, "too_large", "自定义装饰请求体过大", NULL); return NULL; }
    if (!rq->body || !rq->body_len) goto bad;
    bool quoted = false, opened = false, closed = false;
    for (size_t j = 0; j < rq->body_len; ++j) {
        const char c = rq->body[j];
        if (!c) goto bad;
        if (quoted) {
            if (c == '\\') {
                if (++j >= rq->body_len || !rq->body[j]) goto bad;
                if (rq->body[j] == 'u' && rq->body_len - j >= 5 && !memcmp(rq->body + j + 1, "0000", 4)) goto bad;
            } else if (c == '"') quoted = false;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
        if (closed) goto bad;
        if (!opened) { if (c != '{') goto bad; opened = true; continue; }
        if (c == '"') quoted = true;
        else if (c == '}') closed = true;
        else if (c == '{' || c == '[' || c == ']') goto bad;
    }
    if (!opened || !closed || quoted) goto bad;
    cJSON *b = cJSON_ParseWithLength(rq->body, rq->body_len);
    bool has_rev = cJSON_GetObjectItemCaseSensitive(b, "ifRev") != NULL;
    if (!cJSON_IsObject(b) || cJSON_GetArraySize(b) != required_fields + (has_rev ? 1 : 0)) {
        cJSON_Delete(b); goto bad;
    }
    return b;
bad:
    err(rs, 400, "bad_json", "衣橱请求需要固定字段的 JSON 对象", NULL);
    return NULL;
}
static bool wardrobe_int(cJSON *b, const char *key, int lo, int hi, int16_t *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(b, key);
    if (!cJSON_IsNumber(v) || v->valuedouble != v->valueint || v->valueint < lo || v->valueint > hi) return false;
    *out = (int16_t)v->valueint;
    return true;
}
static bool wardrobe_rev_json(const cJSON *b, uint32_t *rev)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(b, "ifRev");
    *rev = KW_REV_ANY;
    if (!v) return true;
    if (!cJSON_IsNumber(v) || v->valuedouble != v->valueint || v->valueint < 1 || v->valueint > KW_REV_MAX)
        return false;
    *rev = (uint32_t)v->valueint;
    return true;
}
static bool wardrobe_rev_query(const char *q, uint32_t *rev)
{
    *rev = KW_REV_ANY;
    if (!q || !*q) return true;  /* old App */
    if (strncmp(q, "ifRev=", 6)) return false;
    q += 6;
    if (*q < '1' || *q > '9') return false;
    while (*q) {
        if (*q < '0' || *q > '9') return false;
        unsigned digit = (unsigned)(*q++ - '0');
        if (*rev > (KW_REV_MAX - digit) / 10u) return false;
        *rev = *rev * 10u + digit;
    }
    return true;
}

static void wardrobe_put(const kapi_req_t *rq, kapi_resp_t *rs, int slot)
{
    cJSON *b = wardrobe_body(rq, rs, 6);
    if (!b) return;
    kw_item_t item = {0};
    const char *name = gstr(b, "name"), *src = gstr(b, "bitmap");
    const char *bad = NULL;
    uint32_t expected;
    if (!wardrobe_rev_json(b, &expected)) bad = "ifRev";
    else if (!kw_name_valid(name)) bad = "name";
    else if (!wardrobe_int(b, "x", -110, 110, &item.x)) bad = "x";
    else if (!wardrobe_int(b, "y", -125, 110, &item.y)) bad = "y";
    else if (!wardrobe_int(b, "width", 12, 160, &item.width)) bad = "width";
    else if (!wardrobe_int(b, "rotation", -180, 180, &item.rotation)) bad = "rotation";
    else if (!src || strlen(src) != KW_B64_CHARS || strpbrk(src, "-_=")) bad = "bitmap";
    if (bad) { cJSON_Delete(b); err(rs, 400, "bad_value", "参数、名称或贴图格式无效", bad); return; }
    if (expected != KW_REV_ANY && expected != kw_rev()) {
        cJSON_Delete(b); wardrobe_error(rs, KW_CONFLICT); return;
    }
    memcpy(item.name, name, strlen(name) + 1);
    uint8_t *raw = malloc(KW_BMP_BYTES);
    if (!raw) { cJSON_Delete(b); wardrobe_error(rs, KW_NOMEM); return; }
    int decoded = kc_b64dec(src, raw, KW_BMP_BYTES);
    cJSON_Delete(b);
    if (decoded != KW_BMP_BYTES) { free(raw); err(rs, 400, "bad_value", "贴图必须为 64×64 RGB565+A8", "bitmap"); return; }
    int old = kw_selected();
    kw_err_t e = kw_put_if(slot, &item, raw, expected);
    if (e != KW_OK) { free(raw); wardrobe_error(rs, e); return; }
    if (old == slot) wardrobe_refresh();
    wardrobe_send_state(rs);
}
static void wardrobe_get_item(kapi_resp_t *rs, int slot)
{
    const kw_item_t *i = kw_item(slot);
    if (!i) { wardrobe_error(rs, KW_MISSING); return; }
    uint8_t *raw;
    kw_err_t e = kw_read_bitmap(slot, &raw);
    if (e != KW_OK) { wardrobe_error(rs, e); return; }
    char *enc = malloc(KW_B64_CHARS + 1);
    if (!enc) { free(raw); wardrobe_error(rs, KW_NOMEM); return; }
    int n = kc_b64enc(raw, KW_BMP_BYTES, enc, KW_B64_CHARS + 1, false);
    free(raw);
    cJSON *o = n == KW_B64_CHARS ? wardrobe_item_json(i, -1) : NULL;
    cJSON *bit = cJSON_CreateStringReference(enc);
    if (o && bit && cJSON_AddItemToObjectCS(o, "bitmap", bit)) rs_json(rs, 200, o);
    else { cJSON_Delete(bit); cJSON_Delete(o); wardrobe_error(rs, KW_NOMEM); }
    free(enc);
}
static bool route_wardrobe(const kapi_req_t *rq, kapi_resp_t *rs, const char *path)
{
    const char *r;
    if (!seg(path, "/api/v1/wardrobe", &r)) return false;
    if (!rq->auth || strncmp(rq->auth, "Bearer ", 7) || tok_find(rq->auth + 7) < 0) {
        err(rs, 403, "forbidden", "需要已配对的 App", NULL); return true;
    }
    xh_add(rs, "Cache-Control", "no-store");
    if (!kw_ready()) { wardrobe_error(rs, KW_STORAGE); return true; }
    if (!r && M(rq, "GET")) { wardrobe_send_state(rs); return true; }
    if (r && !strcmp(r, "active")) {
        if (M(rq, "PUT")) {
            cJSON *b = wardrobe_body(rq, rs, 1);
            if (!b) return true;
            const cJSON *value = cJSON_GetObjectItemCaseSensitive(b, "slot");
            int16_t slot = KW_NONE;
            uint32_t expected;
            bool valid_rev = wardrobe_rev_json(b, &expected);
            bool ok = cJSON_IsNull(value) || wardrobe_int(b, "slot", 0, KW_SLOTS - 1, &slot);
            cJSON_Delete(b);
            if (!valid_rev) { err(rs, 400, "bad_value", "ifRev 需要为正整数", "ifRev"); return true; }
            if (!ok) { err(rs, 400, "bad_value", "slot 需要为 0..5 或 null", "slot"); return true; }
            int old = kw_selected();
            kw_err_t e = kw_select_if(slot, expected);
            if (e != KW_OK) wardrobe_error(rs, e);
            else { if (old != slot) wardrobe_refresh(); wardrobe_send_state(rs); }
            return true;
        }
    } else if (r && !strncmp(r, "items/", 6) && '0' <= r[6] && r[6] < '0' + KW_SLOTS && !r[7]) {
        int slot = r[6] - '0';
        if (M(rq, "GET")) { wardrobe_get_item(rs, slot); return true; }
        if (M(rq, "PUT")) { wardrobe_put(rq, rs, slot); return true; }
        if (M(rq, "DELETE")) {
            uint32_t expected;
            if (!wardrobe_rev_query(rq->query, &expected)) {
                err(rs, 400, "bad_value", "ifRev 需要为正整数", "ifRev"); return true;
            }
            int old = kw_selected();
            kw_err_t e = kw_delete_if(slot, expected);
            if (e != KW_OK) wardrobe_error(rs, e);
            else { if (old == slot) wardrobe_refresh(); wardrobe_send_state(rs); }
            return true;
        }
    } else if (r) { err(rs, 404, "not_found", "没有这个衣橱接口", NULL); return true; }
    err(rs, 405, "method_not_allowed", "不支持该请求方法", NULL);
    return true;
}
