/* AI 服务（原型 pages-settings.js：aisvc / models / defmodel / voicesvc / stt / tts / chats）
 * 多个 OpenAI 兼容服务商：添加、编辑、删除、切换默认、获取模型列表、测试连接；配置存 /data/ai.json。
 * 聊天记录：多会话，存 /data/chats.json，可查看、删除、清空。 */
#include "kprov.h"
#include "kui.h"
#include "kapi.h"
#include "kobi_voice.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

ai_cfg_t g_ai;
chatlog_t g_chats;
static bool s_ai_loaded, s_chats_loaded;
static uint32_t s_ai_remote_revision;

/* ---------------- 存储（r3：原子写；读失败时不覆盖原档） ---------------- */
static bool s_ai_corrupt;
static void sync_settings(void)
{
    const ai_prov_t *d = ai_cfg_default(&g_ai);
    snprintf(g_set.ai_base, sizeof g_set.ai_base, "%s", d ? d->base : "");
    snprintf(g_set.ai_key, sizeof g_set.ai_key, "%s", d ? d->key : "");
    snprintf(g_set.ai_model, sizeof g_set.ai_model, "%s", d ? d->model : "");
    snprintf(g_set.stt_model, sizeof g_set.stt_model, "%s", g_ai.stt.model);
    snprintf(g_set.tts_model, sizeof g_set.tts_model, "%s", g_ai.tts.model);
}
void kui_ai_load(void)
{
    if (s_ai_loaded) return;
    s_ai_loaded = true;
    kp_keys_backend(kui_kv());   /* r4.2：Key 后端必须在读 ai.json 之前设好（app.c 先于 kapi 初始化调用本函数），否则 NVS 读写全空、迁移不生效 */
    char *j = kui_load_file("ai.json", 64 * 1024, &s_ai_corrupt);
    if (!j || !ai_cfg_from_json(&g_ai, j)) {
        ai_cfg_defaults(&g_ai);
        /* r1 的单一配置迁移为一个服务商 */
        if (!s_ai_corrupt && ai_cfg_migrate(&g_ai, g_set.ai_base, g_set.ai_key, g_set.ai_model)) kui_ai_save();
    } else if (g_set.ai_key[0] && !ai_cfg_default(&g_ai)) {
        if (ai_cfg_migrate(&g_ai, g_set.ai_base, g_set.ai_key, g_set.ai_model)) kui_ai_save();
    }
    free(j);
    /* r4.2：r4.1 旧档里的明文 Key → NVS，并把 ai.json 重写为不含 Key 的版本（写 NVS 失败的那项仍留在 JSON，下次再搬） */
    if (!s_ai_corrupt && g_ai.had_plain_keys) { g_ai.had_plain_keys = false; kui_ai_save(); }
    /* 第 4 节：API Key 唯一存储在 ai.json；旧版 NVS 里的 ai_key 迁移完就擦掉 */
    if (!s_ai_corrupt && kobi_settings_drop_legacy_key(kui_kv())) { /* 已擦除 */ }
    sync_settings();
}
void kui_ai_save(void)
{
    if (s_ai_corrupt) { kui_toast("AI 配置文件损坏，已停止保存以保护原档"); return; }
    char *j = ai_cfg_to_json(&g_ai);
    if (!j) return;
    bool ok = kui_save_file("ai.json", j);
    memset(j, 0, strlen(j)); free(j);
    if (!ok) return;
    sync_settings();
    kui_settings_save();
    kapi_local_llm_saved();
    extern void kvui_cfg_changed(void); kvui_cfg_changed();
}
bool kui_ai_cfg(hal_ai_cfg_t *c)
{
    kui_ai_load();
    const ai_prov_t *d = ai_cfg_default(&g_ai);
    if (!d) return false;
    snprintf(c->base, sizeof c->base, "%s", d->base); snprintf(c->key, sizeof c->key, "%s", d->key); snprintf(c->model, sizeof c->model, "%s", d->model);
    return true;
}
/* 聊天：r3 按会话存储（chats/index.json 只含标题与条数，chats/s<id>.json 每会话一个文件），r2 的整库 chats.json 首次加载时迁移 */
void kui_chats_load(void)
{
    if (s_chats_loaded) return;
    s_chats_loaded = true;
    cl_init(&g_chats);
    int m = cl_store_migrate(hal_data_dir());
    if (m < 0) kui_toast("旧聊天记录迁移失败，原文件已保留");
    if (cl_store_load_index(&g_chats, hal_data_dir()) < 0) kui_toast("聊天记录索引损坏，已停止写入以保护原档");
}
void kui_chats_save(void) { cl_store_save_index(&g_chats, hal_data_dir()); }
bool kui_chat_sess_save(cl_session_t *s)
{
    extern kapi_ext_t g_ext;
    if (!g_ext.save_chats) return true;   /* r4.3 memory.saveChats=false：新对话不落盘（只在内存） */
    bool ok = cl_store_save_sess(&g_chats, s, hal_data_dir()) == KFS_OK;
    if (ok) { kapi_chats_changed(s->id, s->n <= 1 ? "created" : "updated"); kapi_chats_rotate(); }   /* r4.3：推 chats.changed，超总量轮转 */
    return ok;
}
bool kui_chat_sess_load(cl_session_t *s) { return cl_store_load_sess(s, hal_data_dir()); }
void chats_reload(void) { cl_free(&g_chats); s_chats_loaded = false; kui_chats_load(); }

/* ---------------- AI 与语音：与手机相同的设置分组 ---------------- */
static bool eng(void) { return g_set.ui_lang == 1; }
static const char *tr(const char *zh, const char *en) { return eng() ? en : zh; }
static void ai_nav(lv_event_t *e) { nav_go((const kui_page_def_t *)lv_event_get_user_data(e), NULL, VIA_SUB); }
static void ai_advanced_create(lv_obj_t *root, void *p);
static void ai_adv_destroy(void);
const kui_page_def_t PAGE_AI_ADV = {"aiAdv", ai_advanced_create, ai_adv_destroy, false};
static void aisvc_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, tr("AI 与语音", "AI & voice"), NULL);
    lv_obj_t *b = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(b, 12, 0);
    lv_obj_set_style_pad_row(b, 8, 0);
    lv_obj_t *l = kui_list(b);
    kui_row(l, "key", tr("模型与服务商", "Models & providers"), NULL, true, ai_nav, (void *)&PAGE_MODELS);
    kui_row(l, "cube", tr("默认模型", "Default model"), NULL, true, ai_nav, (void *)&PAGE_DEFMODEL);
    kui_row(l, "wave", tr("语音", "Voice"), NULL, true, ai_nav, (void *)&PAGE_VOICECHAT);
    kui_row(l, "tune", tr("AI 高级", "Advanced AI"), NULL, true, ai_nav, (void *)&PAGE_AI_ADV);
    kui_row(l, "bulb", tr("对话记忆", "Conversation memory"), NULL, true, ai_nav, (void *)&PAGE_MEMORY);
    kui_list_done(l);
}
const kui_page_def_t PAGE_AISVC = {"aisvc", aisvc_create, NULL, false};

static bool ai_patch(const char *group, const char *body)
{
    char path[36]; snprintf(path, sizeof path, "/api/v1/settings/%s", group);
    if (kapi_internal("PATCH", path, NULL, body, NULL) == 200) return true;
    kui_toast(tr("设置未保存", "Setting was not saved"));
    return false;
}
static lv_obj_t *s_adv;
static void ai_adv_draw(void);
static const int TOKENS[] = {0, 256, 512, 1024}, CONTEXT[] = {2000, 6000, 12000, 24000};
static void ai_lang(int i)
{
    static const char *const p[] = {"{\"replyLang\":\"zh\"}", "{\"replyLang\":\"en\"}", "{\"replyLang\":\"auto\"}"};
    if (i >= 0 && i < 3) ai_patch("device", p[i]);
}
static void ai_pick(int i, void *ud)
{
    if (i < 0 || i >= 4) return;
    bool context = (intptr_t)ud != 0;
    char b[48];
    snprintf(b, sizeof b, "{\"%s\":%d}", context ? "ctxBudget" : "maxTokens", context ? CONTEXT[i] : TOKENS[i]);
    ai_patch("ai", b);
    ai_adv_draw();
}
static void ai_pick_menu(lv_event_t *e)
{
    bool context = (intptr_t)lv_event_get_user_data(e) != 0;
    const char *const tv[] = {tr("不限", "Unlimited"), "256", "512", "1024"};
    static const char *const cv[] = {"2000", "6000", "12000", "24000"};
    const char *icons[] = {NULL, NULL, NULL, NULL};
    const int *opts = context ? CONTEXT : TOKENS;
    int current = context ? g_set.ctx_budget : g_set.max_tokens;
    for (int i = 0; i < 4; i++) if (opts[i] == current) icons[i] = "check";
    lv_area_t a; lv_obj_get_coords(lv_event_get_target(e), &a);
    kui_menu(164, LV_CLAMP(8, a.y1, 84), context ? cv : tv, icons, 4, -1, ai_pick, (void *)(intptr_t)context);
}
static void ai_bool(lv_event_t *e)
{
    bool tools = (intptr_t)lv_event_get_user_data(e) != 0;
    char b[32];
    snprintf(b, sizeof b, "{\"%s\":%s}", tools ? "tools" : "useMemory", (tools ? g_ext.ai_tools : g_set.ltm_on) ? "false" : "true");
    if (!ai_patch("ai", b)) {
        /* The switch animates optimistically. Rebuild after its event returns. */
        extern void kui_ai_settings_changed(void); kui_ai_settings_changed();
    }
}
static void ai_adv_draw(void)
{
    if (!s_adv || strcmp(nav_top_id(), "aiAdv")) return;
    int pos = lv_obj_get_scroll_y(s_adv);
    lv_obj_clean(s_adv);
    kui_sec(s_adv, tr("回复语言", "Reply language"));
    static const char *const zh_langs[] = {"中文", "English", "自动"}, *const en_langs[] = {"中文", "English", "Auto"};
    kui_seg(s_adv, eng() ? en_langs : zh_langs, NULL, 3, g_set.lang, 36, ai_lang);
    lv_obj_t *l = kui_list(s_adv);
    char tok[24], ctx[20];
    if (g_set.max_tokens) snprintf(tok, sizeof tok, "%d", g_set.max_tokens);
    else snprintf(tok, sizeof tok, "%s", tr("不限", "Unlimited"));
    snprintf(ctx, sizeof ctx, "%d", g_set.ctx_budget);
    kui_row(l, "chat", tr("回复长度上限", "Reply token limit"), tok, true, ai_pick_menu, NULL);
    kui_row(l, "note", tr("上下文预算", "Context budget"), ctx, true, ai_pick_menu, (void *)(intptr_t)1);
    lv_obj_t *r = kui_row(l, "bulb", tr("使用记忆", "Use memory"), NULL, false, NULL, NULL);
    kui_switch(r, g_set.ltm_on, ai_bool, NULL);
    r = kui_row(l, "tune", tr("AI 工具调用", "AI tools"), NULL, false, NULL, NULL);
    kui_switch(r, g_ext.ai_tools, ai_bool, (void *)(intptr_t)1);
    kui_list_done(l);
    lv_obj_update_layout(s_adv);
    lv_obj_scroll_to_y(s_adv, pos, LV_ANIM_OFF);
}
static void ai_adv_destroy(void) { s_adv = NULL; }
/* Static callback also re-renders the active page after a phone-side PATCH. */
static void ai_adv_refresh(void *data) { (void)data; ai_adv_draw(); }
void kui_ai_settings_changed(void) { if (s_adv && !strcmp(nav_top_id(), "aiAdv")) lv_async_call(ai_adv_refresh, NULL); }
static void ai_advanced_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_bar(root, tr("AI 高级", "Advanced AI"), NULL);
    s_adv = kui_scroll_body(root, 40);
    lv_obj_set_style_pad_hor(s_adv, 12, 0);
    lv_obj_set_style_pad_row(s_adv, 8, 0);
    lv_obj_set_style_pad_bottom(s_adv, 12, 0);
    ai_adv_draw();
}

/* ================= 配置表单（原型 cfgForm：就地子视图） ================= */
typedef enum { F_PROV, F_STT, F_TTS } form_kind_t;
typedef struct {
    form_kind_t kind;
    bool edit;                 /* 编辑已有服务商（显示删除） */
    ai_prov_t prov;            /* F_PROV */
    ai_voice_cfg_t voice;      /* F_STT / F_TTS */
    lv_obj_t *ov, *body, *msg_l, *save_b;
    char msg[96];
    bool busy;
    bool as_page;              /* 旧表单兼容 */
    uint32_t remote_revision;
} form_t;
static form_t F;
static void form_draw(void);
static void (*s_after_save)(void);

static const ai_preset_t *presets(int *n)
{
    if (F.kind == F_PROV) { *n = AI_PRESET_N; return AI_PRESETS; }
    if (F.kind == F_STT) { *n = STT_PRESET_N; return STT_PRESETS; }
    *n = TTS_PRESET_N; return TTS_PRESETS;
}
static const char *cur_preset(void) { return F.kind == F_PROV ? F.prov.preset : F.voice.preset; }
static void cur_conn(char *base, size_t bc, char *key, size_t kc)
{
    if (F.kind == F_PROV) { snprintf(base, bc, "%s", F.prov.base); snprintf(key, kc, "%s", F.prov.key); return; }
    char m[64];
    ai_cfg_t tmp = g_ai;
    if (!ai_voice_resolve(&tmp, &F.voice, base, bc, key, kc, m, sizeof m)) {
        if (!strcmp(F.voice.preset, "same")) { const ai_prov_t *d = ai_cfg_default(&g_ai); snprintf(base, bc, "%s", d ? d->base : ""); snprintf(key, kc, "%s", d ? d->key : ""); }
        else { snprintf(base, bc, "%s", F.voice.base); snprintf(key, kc, "%s", F.voice.key); }
    }
}
static void set_msg(const char *m) { snprintf(F.msg, sizeof F.msg, "%s", m ? m : ""); if (F.msg_l) lv_label_set_text(F.msg_l, F.msg); }

/* 关闭表单：原型 Spring 反向（opacity + translateX 28）→ 平移 + 遮罩 */
static void form_close_exec(void *o, int32_t v)
{
    lv_obj_t *ov = (lv_obj_t *)o;
    lv_obj_set_style_translate_x(ov, (int32_t)((1024 - v) * 28 / 1024), 0);
    lv_obj_t *veil = lv_obj_get_child(ov, -1);
    if (veil) lv_obj_set_style_bg_opa(veil, (lv_opa_t)LV_CLAMP(0, 255 - v * 255 / 1024, 255), 0);
}
static void form_close_done(lv_anim_t *a) { lv_obj_delete((lv_obj_t *)a->var); }
static void form_open_exec(void *o, int32_t v)
{
    lv_obj_t *ov = (lv_obj_t *)o;
    lv_obj_set_style_translate_x(ov, (int32_t)((1024 - v) * 28 / 1024), 0);
    lv_obj_t *veil = lv_obj_get_child(ov, -1);
    int32_t a = 255 - v * 255 * 14 / 10240; if (a < 0) a = 0;
    if (veil) lv_obj_set_style_bg_opa(veil, (lv_opa_t)a, 0);
}
static void form_open_done(lv_anim_t *a) { lv_obj_t *ov = (lv_obj_t *)a->var; lv_obj_t *veil = lv_obj_get_child(ov, -1); if (veil) lv_obj_add_flag(veil, LV_OBJ_FLAG_HIDDEN); }
static void form_close(void)
{
    if (F.as_page) { F.ov = NULL; nav_back(); return; }
    if (!F.ov) return;
    lv_obj_t *ov = F.ov; F.ov = NULL; F.body = F.msg_l = NULL;
    lv_obj_t *veil = lv_obj_get_child(ov, -1); lv_obj_remove_flag(veil, LV_OBJ_FLAG_HIDDEN);
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, ov); lv_anim_set_exec_cb(&a, form_close_exec);
    lv_anim_set_values(&a, 1024, 0); lv_anim_set_duration(&a, kui_spring_dur(1)); lv_anim_set_path_cb(&a, kui_spring_path_def);
    lv_anim_set_completed_cb(&a, form_close_done);
    lv_anim_start(&a);
}
static void form_back(lv_event_t *e) { (void)e; form_close(); }

/* ---- 字段编辑 ---- */
enum { FLD_NAME, FLD_BASE, FLD_KEY, FLD_MODEL };
static int s_fld;
static void fld_done(const char *t, void *ud)
{
    (void)ud;
    if (!t) return;
    char v[200]; snprintf(v, sizeof v, "%s", t);
    /* 去掉首尾空白 */
    char *a = v; while (*a == ' ') a++;
    size_t n = strlen(a); while (n && a[n - 1] == ' ') a[--n] = 0;
    if (F.kind == F_PROV) {
        switch (s_fld) {
        case FLD_NAME: snprintf(F.prov.name, sizeof F.prov.name, "%s", a); break;
        case FLD_BASE: snprintf(F.prov.base, sizeof F.prov.base, "%s", a); F.prov.tested = false; break;
        case FLD_KEY: if (*a) { snprintf(F.prov.key, sizeof F.prov.key, "%s", a); F.prov.tested = false; } break;
        default: snprintf(F.prov.model, sizeof F.prov.model, "%s", a); break;
        }
    } else {
        switch (s_fld) {
        case FLD_BASE: snprintf(F.voice.base, sizeof F.voice.base, "%s", a); break;
        case FLD_KEY: if (*a) snprintf(F.voice.key, sizeof F.voice.key, "%s", a); break;
        default: snprintf(F.voice.model, sizeof F.voice.model, "%s", a); break;
        }
    }
    form_draw();
}
static void fld_cb(lv_event_t *e)
{
    s_fld = (int)(intptr_t)lv_event_get_user_data(e);
    static const char *const T_[] = {"名称", "Base URL", "API Key", "模型 ID"};
    const char *init = "";
    if (F.kind == F_PROV) init = s_fld == FLD_NAME ? F.prov.name : s_fld == FLD_BASE ? F.prov.base : s_fld == FLD_MODEL ? F.prov.model : "";
    else init = s_fld == FLD_BASE ? F.voice.base : s_fld == FLD_MODEL ? F.voice.model : "";
    const char *title = F.kind != F_PROV && s_fld == FLD_BASE ? "接口地址" : F.kind != F_PROV && s_fld == FLD_MODEL ? "模型" : T_[s_fld];
    kb_mode_t m = s_fld == FLD_KEY ? KB_KEY : s_fld == FLD_NAME ? KB_TEXT : KB_URL;
    kui_keyboard_open_ex(title, init, m, s_fld == FLD_NAME ? 24 : 190, fld_done, NULL);
}
/* ---- 获取模型列表 / 测试连接（GET {base}/models） ---- */
static char s_models[8][64]; static int s_nmodels;
static void model_pick(int i, void *ud) { (void)ud; if (i >= 0 && i < s_nmodels) { snprintf(F.prov.model, sizeof F.prov.model, "%s", s_models[i]); form_draw(); } }
static void list_got(int status, const char *body, size_t len, void *ud)
{
    (void)len; (void)ud;
    F.busy = false;
    if (!F.ov && !F.as_page) return;
    s_nmodels = status == 200 ? ai_parse_models(body, s_models, 8) : 0;
    if (!s_nmodels) { set_msg("无法获取，请手动输入"); return; }
    set_msg("");
    const char *labels[8]; for (int i = 0; i < s_nmodels; i++) labels[i] = s_models[i];
    kui_menu(150, 100, labels, NULL, s_nmodels, -1, model_pick, NULL);
}
static void list_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    if (!F.prov.base[0] || !F.prov.key[0]) { set_msg("请先填写地址和 API Key"); return; }
    if (F.busy) return;
    F.busy = true; set_msg("正在获取…");
    char url[220]; ai_join_url(url, sizeof url, F.prov.base, "/models");
    hal_http_get_auth_async(url, F.prov.key, list_got, NULL);
}
static void (*s_test_then)(bool ok);
static void test_got(int status, const char *body, size_t len, void *ud)
{
    (void)body; (void)len; (void)ud;
    F.busy = false;
    bool ok = status == 200;
    char m[64];
    if (ok) snprintf(m, sizeof m, "连接成功");
    else if (status > 0) snprintf(m, sizeof m, "连接失败：HTTP %d", status);
    else snprintf(m, sizeof m, "连接失败：%s", hal_wifi_state(NULL, 0) == HAL_WIFI_CONNECTED ? "无法连接" : "设备离线");
    if (F.kind == F_PROV) F.prov.tested = ok;
    if (F.ov || F.as_page) set_msg(m);
    void (*then)(bool) = s_test_then; s_test_then = NULL;
    if (then) then(ok);
}
static int s_ping_err;
static void ping_cb(const char *delta, bool done, int err, void *ud)
{
    (void)delta; (void)ud;
    if (!done) return;
    F.busy = false;
    bool ok = err == 0;
    static const char *const R[] = {"", "Key 无效", "请求太频繁或额度不足", "超时", "无法连接", "服务端错误", "模型不存在", "连接中断", "回复过长", "请求被拒绝"};
    char m[64]; if (ok) snprintf(m, sizeof m, "连接成功"); else snprintf(m, sizeof m, "连接失败：%s", err > 0 && err < 10 ? R[err] : "未知错误");
    F.prov.tested = ok;
    if (F.ov || F.as_page) set_msg(m);
    void (*then)(bool) = s_test_then; s_test_then = NULL;
    if (then) then(ok);
}
static void run_test(void (*then)(bool))
{
    char base[160], key[200];
    cur_conn(base, sizeof base, key, sizeof key);
    if (!base[0] || !key[0]) { set_msg(F.kind == F_PROV ? "连接失败：请填写地址和 API Key" : "连接失败：请填写地址和 API Key（或先配置默认服务商）"); if (then) then(false); return; }
    if (F.busy) return;
    F.busy = true; s_test_then = then;
    set_msg("正在测试…");
    if (F.kind == F_PROV && kp_llm_api(F.prov.preset, F.prov.base) != KPA_OPENAI) {
        /* r4.2：Anthropic / Gemini 原生接口没有 Bearer 的 /models：发一条 1 token 的请求（经 kprov，与聊天同一路径） */
        s_ping_err = 0;
        hal_llm_async(&F.prov, "[{\"role\":\"user\",\"content\":\"ping\"}]", NULL, 1, true, ping_cb, NULL, NULL);
        return;
    }
    char url[220]; ai_join_url(url, sizeof url, base, "/models");
    hal_http_get_auth_async(url, key, test_got, NULL);
}
static void test_cb(lv_event_t *e) { (void)e; run_test(NULL); }

/* ---- 保存 ---- */
static void do_save(void)
{
    if (F.kind == F_PROV) {
        if (!F.prov.name[0]) snprintf(F.prov.name, sizeof F.prov.name, "未命名");
        if (F.edit && F.remote_revision != s_ai_remote_revision) {
            set_msg(tr("手机刚修改了模型设置，请返回后重开", "Provider changed on phone. Reopen to edit."));
            return;
        }
        if (ai_cfg_upsert(&g_ai, &F.prov, lv_tick_get() ^ (uint32_t)time(NULL)) < 0) { kui_toast("最多保存 8 个服务商"); return; }
        if (!g_ai.def_id[0] || !ai_prov_ready(ai_cfg_find(&g_ai, g_ai.def_id))) {
            const ai_prov_t *d = ai_cfg_default(&g_ai); if (d) snprintf(g_ai.def_id, sizeof g_ai.def_id, "%s", d->id);
        }
    } else if (F.kind == F_STT) g_ai.stt = F.voice;
    else g_ai.tts = F.voice;
    kui_ai_save();
    void (*after)(void) = s_after_save;
    form_close();
    if (after) after();
}
static void fail_choice(int i, void *ud)
{
    (void)ud;
    if (i == 0) do_save();               /* 仍然保存 */
    else if (i == 1) run_test(NULL);     /* 重试 */
}
static void save_tested(bool ok)
{
    if (ok) { do_save(); return; }
    char t[128]; snprintf(t, sizeof t, "%s。可以检查地址和密钥后重试。", F.msg[0] ? F.msg + (strncmp(F.msg, "连接失败：", 15) ? 0 : 15) : "无法连接");
    static const char *const L[] = {"仍然保存", "重试"}; static const btn_style_t S[] = {BTN_TEXT, BTN_PTONAL};
    lv_obj_t *d = kui_dialog("连接失败", t, L, S, 2, fail_choice, NULL);
    kui_dialog_show(d);
}
static void save_cb(lv_event_t *e) { (void)e; run_test(save_tested); }
static void del_yes(bool y, void *ud)
{
    (void)ud;
    if (!y) return;
    if (F.remote_revision != s_ai_remote_revision) {
        set_msg(tr("手机刚修改了模型设置，请返回后重开", "Provider changed on phone. Reopen to edit."));
        return;
    }
    ai_cfg_remove(&g_ai, F.prov.id);
    kui_ai_save();
    void (*after)(void) = s_after_save;
    form_close();
    if (after) after();
}
static void del_cb(lv_event_t *e) { (void)e; kui_confirm("删除这个配置？", "", "删除", true, del_yes, NULL); }

static void tools_seg_cb(int i) { F.prov.tools = (uint8_t)i; F.prov.tools_fb = 0; }
/* ---- 绘制 ---- */
static void chip_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e), n;
    const ai_preset_t *ps = presets(&n);
    if (F.kind == F_PROV) ai_cfg_apply_preset(&F.prov, &ps[i]);
    else {
        snprintf(F.voice.preset, sizeof F.voice.preset, "%s", ps[i].id);
        if (ps[i].base[0] || !strcmp(ps[i].id, "custom")) snprintf(F.voice.base, sizeof F.voice.base, "%s", ps[i].base);
        if (ps[i].model[0] || !strcmp(ps[i].id, "custom")) snprintf(F.voice.model, sizeof F.voice.model, "%s", ps[i].model);
    }
    F.msg[0] = 0;
    form_draw();
}
static void sw_cb(lv_event_t *e) { F.voice.stream = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); }
static void sw_row_cb(lv_event_t *e)
{
    lv_obj_t *row = lv_event_get_current_target(e);
    lv_obj_t *sw = lv_obj_get_child(row, -1);
    if (lv_event_get_target(e) != sw) lv_obj_send_event(sw, LV_EVENT_CLICKED, NULL);
}
static void field(const char *label, const char *val, const char *ph, bool secret, int id, const char *action, lv_event_cb_t act)
{
    char shown[64];
    bool empty = !val || !val[0];
    if (secret && !empty) kobi_mask_key(val, shown, sizeof shown);
    else snprintf(shown, sizeof shown, "%s", empty ? (ph ? ph : "未填写") : val);
    kui_field(F.body, label, shown, empty, action, fld_cb, (void *)(intptr_t)id, act);
}
static void form_draw(void)
{
    if (!F.body) return;
    int sy = lv_obj_get_scroll_y(F.body);
    lv_obj_clean(F.body);
    /* 服务商 chips（横向滚动） */
    lv_obj_t *hs = kui_obj(F.body);
    lv_obj_set_size(hs, lv_pct(100), 36);
    lv_obj_add_flag(hs, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(hs, LV_DIR_HOR); lv_obj_set_scrollbar_mode(hs, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(hs, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(hs, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hs, 6, 0);
    int n; const ai_preset_t *ps = presets(&n);
    for (int i = 0; i < n; i++) kui_chip(hs, ps[i].name, !strcmp(cur_preset(), ps[i].id), chip_cb, (void *)(intptr_t)i);
    if (F.kind == F_PROV) {
        field("名称", F.prov.name, NULL, false, FLD_NAME, NULL, NULL);
        field("Base URL", F.prov.base, "https://…/v1", false, FLD_BASE, NULL, NULL);
        field("API Key", F.prov.key, NULL, true, FLD_KEY, NULL, NULL);
        field("模型 ID", F.prov.model, NULL, false, FLD_MODEL, kp_llm_api(F.prov.preset, F.prov.base) == KPA_OPENAI ? "获取列表" : NULL, list_cb);
        /* r4.2：工具调用（function calling）：自动 = 先用原生 tools，模型不支持时自动改文本降级；开 = 总用原生；关 = 不让模型调用工具 */
        lv_obj_t *tl = kui_label(F.body, F.prov.tools_fb && F.prov.tools == 0 ? "工具调用（此模型不支持原生工具，已用文本方式）" : "工具调用", F_BODY_S, T.on_surface_var);
        lv_obj_set_width(tl, lv_pct(100)); lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_left(tl, 4, 0);
        static const char *const TL[] = {"自动", "开", "关"};
        kui_seg(F.body, TL, NULL, 3, F.prov.tools <= 2 ? F.prov.tools : 0, 30, tools_seg_cb);
    } else {
        bool same = !strcmp(F.voice.preset, "same");
        if (!same) {   /* 「同对话服务」= 原型「浏览器内置」的位置：只有开关，模型用预设（whisper-1 / tts-1） */
            field("模型", F.voice.model, NULL, false, FLD_MODEL, NULL, NULL);
            field("接口地址", F.voice.base, "https://…/v1", false, FLD_BASE, NULL, NULL);
            field("API Key", F.voice.key, NULL, true, FLD_KEY, NULL, NULL);
        }
        lv_obj_t *r = kui_obj(F.body);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(r, lv_pct(100), 44);
        lv_obj_set_style_radius(r, 12, 0); lv_obj_set_style_bg_color(r, T.sc_high, 0); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_hor(r, 10, 0);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *l = kui_label(r, F.kind == F_STT ? "自动发送" : "流式合成", F_BODY_M, T.on_surface); lv_obj_set_flex_grow(l, 1);
        kui_switch(r, F.voice.stream, sw_cb, NULL);
        lv_obj_add_event_cb(r, sw_row_cb, LV_EVENT_CLICKED, NULL);
        if (same && 0) {
            const ai_prov_t *d = ai_cfg_default(&g_ai);
            char h[96], host[64];
            if (d) snprintf(h, sizeof h, "使用默认服务商「%s」（%s）的地址和 Key", d->name, ai_host_of(d->base, host, sizeof host));
            else snprintf(h, sizeof h, "默认服务商未配置：请先在「模型与 API」里添加");
            lv_obj_t *hl = kui_label(F.body, h, F_BODY_S, T.on_surface_var); lv_obj_set_width(hl, lv_pct(100)); lv_label_set_long_mode(hl, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_pad_left(hl, 4, 0);
        }
    }
    lv_obj_t *tr = kui_obj(F.body);
    lv_obj_set_size(tr, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(tr, 2, 0);
    lv_obj_set_flex_flow(tr, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(tr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(tr, 6, 0);
    kui_btn(tr, "api", "测试连接", BTN_TONAL, test_cb, NULL);
    F.msg_l = kui_label(tr, F.msg, F_BODY_S, T.on_surface_var);
    lv_obj_set_flex_grow(F.msg_l, 1); lv_label_set_long_mode(F.msg_l, LV_LABEL_LONG_WRAP);
    lv_obj_update_layout(F.body);
    lv_obj_scroll_to_y(F.body, sy, LV_ANIM_OFF);
}
static lv_obj_t *form_build(lv_obj_t *root, const char *title, bool animate)
{
    lv_obj_t *ov = kui_obj(root);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(ov, KUI_W, KUI_H);
    lv_obj_set_style_bg_color(ov, T.bg, 0); lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
    lv_obj_t *right;
    lv_obj_t *bar = kui_bar(ov, title, &right);
    /* 栏上的返回键关闭表单（而不是退出页面） */
    lv_obj_t *bk = lv_obj_get_child(bar, 0);
    lv_obj_remove_event_cb(bk, NULL);
    lv_obj_add_event_cb(bk, form_back, LV_EVENT_CLICKED, NULL);
    if (F.edit) kui_ibtn(right, "del", 20, IB_PLAIN, del_cb, NULL);
    F.save_b = kui_ibtn(right, "check", 20, IB_FILLED, save_cb, NULL);
    F.body = kui_obj(ov);
    lv_obj_set_pos(F.body, 0, 40); lv_obj_set_size(F.body, KUI_W, KUI_H - 40);
    lv_obj_add_flag(F.body, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(F.body, LV_DIR_VER); lv_obj_set_scrollbar_mode(F.body, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_hor(F.body, 12, 0); lv_obj_set_style_pad_bottom(F.body, 14, 0);
    lv_obj_set_flex_flow(F.body, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(F.body, 6, 0);
    /* 进出场遮罩（最后一个子对象） */
    lv_obj_t *veil = kui_obj(ov);
    lv_obj_add_flag(veil, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(veil, KUI_W, KUI_H); lv_obj_set_style_bg_color(veil, T.bg, 0); lv_obj_set_style_bg_opa(veil, 0, 0);
    lv_obj_add_flag(veil, LV_OBJ_FLAG_HIDDEN);
    F.ov = ov;
    form_draw();
    if (animate) {
        lv_obj_remove_flag(veil, LV_OBJ_FLAG_HIDDEN);
        lv_anim_t a; lv_anim_init(&a);
        lv_anim_set_var(&a, ov); lv_anim_set_exec_cb(&a, form_open_exec);
        lv_anim_set_values(&a, 0, 1024); lv_anim_set_duration(&a, kui_spring_dur(1)); lv_anim_set_path_cb(&a, kui_spring_path_def);
        lv_anim_set_completed_cb(&a, form_open_done);
        form_open_exec(ov, 0);
        lv_anim_start(&a);
    }
    return ov;
}

/* ================= 模型与 API ================= */
static lv_obj_t *s_ml, *s_mroot;
static void models_draw(void);
static void edit_prov(int idx)
{
    memset(&F, 0, sizeof F);
    F.kind = F_PROV; F.remote_revision = s_ai_remote_revision;
    if (idx >= 0) { F.prov = g_ai.p[idx]; F.edit = true; }
    else { ai_cfg_apply_preset(&F.prov, &AI_PRESETS[0]); }
    s_after_save = models_draw;
    form_build(s_mroot, idx >= 0 ? "编辑配置" : "添加服务商", true);
}
static void prov_click(lv_event_t *e) { edit_prov((int)(intptr_t)lv_event_get_user_data(e)); }
static void add_click(lv_event_t *e) { (void)e; if (g_ai.n >= PROV_MAX) { kui_toast("最多保存 8 个服务商"); return; } edit_prov(-1); }
static void models_draw(void)
{
    if (!s_ml) return;
    lv_obj_clean(s_ml);
    lv_obj_t *l = kui_list(s_ml);
    if (!g_ai.n) {
        kui_row(l, "add", "添加服务商", NULL, false, add_click, NULL);
    }
    for (int i = 0; i < g_ai.n; i++) {
        const ai_prov_t *p = &g_ai.p[i];
        lv_obj_t *r = kui_row(l, "key", "", NULL, false, prov_click, (void *)(intptr_t)i);
        lv_obj_t *t = lv_obj_get_child(r, 1);
        lv_obj_delete(t);
        lv_obj_t *g = kui_obj(r); lv_obj_set_flex_grow(g, 1); lv_obj_set_height(g, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(g, LV_FLEX_FLOW_COLUMN);
        lv_obj_t *nm = kui_label(g, p->name[0] ? p->name : "未命名", &kobi_font_b12, T.on_surface); lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT); lv_obj_set_width(nm, lv_pct(100));
        char sub[128], host[64]; snprintf(sub, sizeof sub, "%s · %s", p->model[0] ? p->model : "未选择模型", ai_host_of(p->base, host, sizeof host));
        lv_obj_t *sl = kui_label(g, sub, F_BODY_S, T.on_surface_var); lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT); lv_obj_set_width(sl, lv_pct(100));
        kui_icon(r, p->tested ? "check" : "chev", 18, p->tested ? T.tertiary : T.outline);
    }
    kui_list_done(l);
}
static void models_create(lv_obj_t *root, void *p)
{
    (void)p;
    kui_ai_load();
    s_mroot = root;
    lv_obj_t *right;
    kui_bar(root, "模型与 API", &right);
    kui_ibtn(right, "add", 22, IB_PLAIN, add_click, NULL);
    s_ml = kui_scroll_body(root, 40);
    models_draw();
}
static void models_destroy(void) { s_ml = NULL; s_mroot = NULL; F.ov = NULL; F.body = NULL; F.msg_l = NULL; }
const kui_page_def_t PAGE_MODELS = {"models", models_create, models_destroy, false};

/* ================= 默认模型 ================= */
static lv_obj_t *s_dl;
static void def_draw(void);
static void def_click(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (!ai_prov_ready(&g_ai.p[i])) { kui_toast("请先填写这个服务商的 API Key"); return; }
    snprintf(g_ai.def_id, sizeof g_ai.def_id, "%s", g_ai.p[i].id);
    kui_ai_save();
    def_draw();
}
static void go_models(lv_event_t *e) { (void)e; nav_go(&PAGE_MODELS, NULL, VIA_SUB); }
static void def_draw(void)
{
    if (!s_dl) return;
    lv_obj_clean(s_dl);
    lv_obj_t *l = kui_list(s_dl);
    const ai_prov_t *d = ai_cfg_default(&g_ai);
    for (int i = 0; i < g_ai.n; i++) {
        const ai_prov_t *p = &g_ai.p[i];
        bool sel = d == p, ok = ai_prov_ready(p);
        lv_obj_t *r = kui_row(l, NULL, "", NULL, false, def_click, (void *)(intptr_t)i);
        lv_obj_delete(lv_obj_get_child(r, 0));
        lv_obj_t *ic = kui_icon(r, sel ? "sel" : "unsel", 20, sel ? T.primary : T.outline);
        lv_obj_move_to_index(ic, 0);
        lv_obj_t *g = kui_obj(r); lv_obj_set_flex_grow(g, 1); lv_obj_set_height(g, LV_SIZE_CONTENT); lv_obj_set_flex_flow(g, LV_FLEX_FLOW_COLUMN);
        lv_obj_t *nm = kui_label(g, p->name, &kobi_font_b12, T.on_surface); lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT); lv_obj_set_width(nm, lv_pct(100));
        lv_obj_t *sl = kui_label(g, p->model, F_BODY_S, T.on_surface_var); lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT); lv_obj_set_width(sl, lv_pct(100));
        if (!ok) lv_obj_set_style_opa(r, 128, 0);
    }
    if (!g_ai.n) {
        lv_obj_t *r = kui_row(l, "unsel", "未配置", "去添加", true, go_models, NULL);
        (void)r;
    }
    kui_list_done(l);
    if (!g_ai.n) return;   /* r3.2：未配置时只留「未配置 · 去添加」一行（与原型一致，不加说明文字） */
    lv_obj_t *h = kui_label(s_dl, "对话使用选中的服务商；未填写 Key 的服务商不能设为默认。", F_BODY_S, T.on_surface_var);
    lv_obj_set_width(h, lv_pct(100)); lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_hor(h, 12, 0); lv_obj_set_style_pad_top(h, 6, 0);
}
static void defmodel_create(lv_obj_t *root, void *p)
{
    (void)p; kui_ai_load();
    kui_bar(root, "默认模型", NULL);
    s_dl = kui_scroll_body(root, 40);
    def_draw();
}
static void defmodel_destroy(void) { s_dl = NULL; }
const kui_page_def_t PAGE_DEFMODEL = {"defmodel", defmodel_create, defmodel_destroy, false};

/* ================= 聊天记录 ================= */
void ai_session_deleted(uint32_t id);   /* page_ai.c：删除的是当前会话时清空 AI 页 */
void ai_clear(void);
static lv_obj_t *s_cl;
static void chats_draw(void);
static uint32_t s_del_id;
static void del_one_yes(bool y, void *ud) { (void)ud; if (!y) return; cl_delete(&g_chats, s_del_id); cl_store_delete_sess(hal_data_dir(), s_del_id); kui_chats_save(); ai_session_deleted(s_del_id); chats_draw(); }
static void del_one(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    s_del_id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    kui_confirm("删除这段会话？", "删除后无法恢复。", "删除", true, del_one_yes, NULL);
}
static void view_sess(lv_event_t *e)
{
    cl_session_t *s = cl_find(&g_chats, (uint32_t)(uintptr_t)lv_event_get_user_data(e));
    if (!s) return;
    if (!kui_chat_sess_load(s)) { kui_toast("这段会话文件损坏，无法打开"); return; }
    static const char *const L[] = {"关闭"};
    lv_obj_t *d = kui_dialog(s->title[0] ? s->title : "对话", NULL, L, NULL, 1, NULL, NULL);
    lv_obj_t *c = (lv_obj_t *)lv_obj_get_user_data(d);
    lv_obj_t *sc = kui_obj(c);
    lv_obj_set_size(sc, lv_pct(100), LV_SIZE_CONTENT); lv_obj_set_style_max_height(sc, 120, 0);
    lv_obj_add_flag(sc, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(sc, LV_DIR_VER); lv_obj_set_scrollbar_mode(sc, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(sc, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(sc, 3, 0); lv_obj_set_style_pad_bottom(sc, 8, 0);
    for (int i = 0; i < s->n; i++) {
        lv_obj_t *l = kui_label(sc, "", s->m[i].ai ? &kobi_font_r11 : &kobi_font_b12, s->m[i].ai ? T.on_surface : T.primary);
        lv_obj_set_width(l, lv_pct(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        kui_label_safe_text(l, s->m[i].text);
    }
    kui_dialog_show(d);
}
static void clr_yes(bool y, void *ud) { (void)ud; if (!y) return; for (int i = 0; i < g_chats.n; i++) cl_store_delete_sess(hal_data_dir(), g_chats.s[i]->id); cl_free(&g_chats); kui_chats_save(); ai_clear(); chats_draw(); }
static void clr_cb(lv_event_t *e) { (void)e; if (!g_chats.n) return; kui_confirm("清空全部聊天记录？", "长期记忆不受影响。", "清空", true, clr_yes, NULL); }
static void chats_draw(void)
{
    if (!s_cl) return;
    lv_obj_clean(s_cl);
    for (int i = g_chats.n - 1; i >= 0; i--) if (!g_chats.s[i]->n && !g_chats.s[i]->cnt) cl_delete(&g_chats, g_chats.s[i]->id);
    if (!g_chats.n) {
        lv_obj_t *e = kui_obj(s_cl); lv_obj_set_size(e, lv_pct(100), 150);
        lv_obj_t *i = kui_icon(e, "chat", 34, T.on_surface_var); lv_obj_center(i); lv_obj_set_style_image_opa(i, 140, 0);
        return;
    }
    time_t now = time(NULL); struct tm tn; localtime_r(&now, &tn);
    for (int g = 0; g < 2; g++) {
        lv_obj_t *l = NULL;
        for (int i = 0; i < g_chats.n; i++) {
            cl_session_t *s = g_chats.s[i];
            time_t ts = (time_t)s->ts; struct tm t; localtime_r(&ts, &t);
            bool today = t.tm_year == tn.tm_year && t.tm_yday == tn.tm_yday;
            if (today != (g == 0)) continue;
            if (!l) { kui_sec(s_cl, g == 0 ? "今天" : "更早"); l = kui_list(s_cl); }
            lv_obj_t *r = kui_row(l, "chat", "", NULL, false, view_sess, (void *)(uintptr_t)s->id);
            lv_obj_delete(lv_obj_get_child(r, 1));
            lv_obj_t *gc = kui_obj(r); lv_obj_set_flex_grow(gc, 1); lv_obj_set_height(gc, LV_SIZE_CONTENT); lv_obj_set_flex_flow(gc, LV_FLEX_FLOW_COLUMN);
            lv_obj_t *nm = kui_label(gc, "", &kobi_font_b12, T.on_surface); lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT); lv_obj_set_width(nm, lv_pct(100));
            kui_label_safe_text(nm, s->title[0] ? s->title : "对话");
            char rt[24], sub[48]; kui_rel_time(ts, rt, sizeof rt); snprintf(sub, sizeof sub, "%d 条 · %s", s->n ? s->n : s->cnt, rt);
            kui_label(gc, sub, F_BODY_S, T.on_surface_var);
            lv_obj_t *d = kui_ibtn(r, "del", 18, IB_PLAIN, del_one, (void *)(uintptr_t)s->id); lv_obj_set_size(d, 32, 32);
        }
        if (l) kui_list_done(l);
    }
}
static void chats_create(lv_obj_t *root, void *p)
{
    (void)p; kui_chats_load();
    lv_obj_t *right; kui_bar(root, "聊天记录", &right);
    kui_ibtn(right, "del", 20, IB_PLAIN, clr_cb, NULL);
    s_cl = kui_scroll_body(root, 40);
    chats_draw();
}
static void chats_destroy(void) { s_cl = NULL; }
const kui_page_def_t PAGE_CHATS = {"chats", chats_create, chats_destroy, false};
void kui_ai_reload(void) { s_ai_loaded = false; s_ai_corrupt = false; kui_ai_load(); }
void kui_ai_remote_reload(void)
{
    /* API already persisted ai.json. Refresh runtime without running first-boot migration:
     * g_set.ai_* are mirrored values and must not recreate a provider the App just deleted. */
    bool bad = false;
    char *json = kui_load_file("ai.json", 64 * 1024, &bad);
    ai_cfg_t *next = json ? malloc(sizeof *next) : NULL;
    if (next && ai_cfg_from_json(next, json)) {
        ++s_ai_remote_revision;
        g_ai = *next; s_ai_loaded = true; s_ai_corrupt = false;
        sync_settings();
    } else if (bad) s_ai_corrupt = true;
    if (json) { memset(json, 0, strlen(json)); free(json); }
    if (next) { memset(next, 0, sizeof *next); free(next); }
    /* Active list rows use indices; refresh before the next tap, but keep open form drafts intact. */
    if (!F.ov && !strcmp(nav_top_id(), "models")) models_draw();
    else if (!strcmp(nav_top_id(), "defmodel")) def_draw();
}

/* 配网：把手机填的服务地址 / 模型 / Key 写成一个服务商并设为默认（同地址同 Key 的已有服务商则更新） */
bool kui_ai_apply_prov(const char *base, const char *model, const char *key, const char *stt_model)
{
    kui_ai_load();
    ai_prov_t p; memset(&p, 0, sizeof p);
    for (int i = 0; i < g_ai.n; i++) if (!strcmp(g_ai.p[i].base, base)) { p = g_ai.p[i]; break; }
    if (!p.id[0]) { snprintf(p.preset, sizeof p.preset, "custom"); ai_host_of(base, p.name, sizeof p.name); }
    snprintf(p.base, sizeof p.base, "%s", base); snprintf(p.model, sizeof p.model, "%s", model); snprintf(p.key, sizeof p.key, "%s", key);
    int i = ai_cfg_upsert(&g_ai, &p, hal_rand());
    if (i < 0) return false;
    snprintf(g_ai.def_id, sizeof g_ai.def_id, "%s", g_ai.p[i].id);
    if (stt_model && *stt_model) { snprintf(g_ai.stt.preset, sizeof g_ai.stt.preset, "same"); snprintf(g_ai.stt.model, sizeof g_ai.stt.model, "%s", stt_model); }
    kui_ai_save();
    return true;
}
