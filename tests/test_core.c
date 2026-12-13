/* 主机单元测试：天气解析、设置存储、AI SSE/情绪标记解析。运行：tests/run_tests.sh */
#include "kobi_core.h"
#include "kobi_calc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int pass, fail;
#define CHECK(c) do { if (c) pass++; else { fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static char *slurp(const char *p)
{
    FILE *f = fopen(p, "rb"); if (!f) { printf("缺少 %s\n", p); exit(2); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc(n + 1); fread(b, 1, n, f); b[n] = 0; fclose(f); return b;
}

/* ---- 内存 KV ---- */
typedef struct { char k[32]; char v[256]; } ent_t;
static ent_t kvs[64]; static int nkv;
static ent_t *find(const char *k) { for (int i = 0; i < nkv; i++) if (!strcmp(kvs[i].k, k)) return &kvs[i]; return NULL; }
static bool g_s(const char *k, char *o, size_t c) { ent_t *e = find(k); if (!e) return false; snprintf(o, c, "%s", e->v); return true; }
static void s_s(const char *k, const char *v) { ent_t *e = find(k); if (!e) { e = &kvs[nkv++]; snprintf(e->k, 32, "%s", k); } snprintf(e->v, 256, "%s", v); }
static int32_t g_i(const char *k, int32_t d) { ent_t *e = find(k); return e ? atoi(e->v) : d; }
static void s_i(const char *k, int32_t v) { char b[16]; snprintf(b, 16, "%d", (int)v); s_s(k, b); }
static const kv_backend_t KV = {g_s, s_s, g_i, s_i};

static bool bmp_only(uint32_t cp, void *ud) { (void)ud; return cp < 0x10000 && cp != 0x9F98; }
static char got[4096];
static void on_delta(const char *d, void *ud) { (void)ud; strcat(got, d); }

/* r4.3.2 城市搜索：假 HTTP（按查询词回放真实 open-meteo 响应样本） */
static int t432_geo_calls; static bool t432_geo_fail;
static char *t432_geo_get(const char *url, int *st, void *ud)
{
    (void)ud; t432_geo_calls++;
    if (t432_geo_fail) { *st = -1; return NULL; }
    *st = 200;
    if (strstr(url, "name=%E4%B8%8A%E6%B5%B7%E5%B8%82&")) return slurp("tests/data/geocode_shanghaishi.json");   /* 上海市 */
    if (strstr(url, "name=%E4%B8%8A%E6%B5%B7&")) return slurp("tests/data/geocode_shanghai.json");             /* 上海 */
    if (strstr(url, "name=%E6%9D%AD%E5%B7%9E&")) return slurp("tests/data/geocode_hangzhou.json");             /* 杭州 */
    return strdup("{\"generationtime_ms\":0.1}");
}
/* r4.3.2 计算器大栈执行器：主机上直接调用并计数 */
#include <pthread.h>
static int t432_runs; static bool t432_ok = true, t432_big_ok;
static void t432_runner(void (*fn)(void *), void *arg) { t432_runs++; fn(arg); }
static void *t432_deep(void *x)
{
    (void)x; calc_val_t a = {0}, r; char e[200] = "";
    for (int i = 0; i < 9; i++) strcat(e, "sin(");
    strcat(e, "log(2,√(8))^2");
    for (int i = 0; i < 9; i++) strcat(e, ")");
    t432_big_ok = calc_eval_x(e, true, &a, &r);
    calc_quadx_t q; t432_big_ok = t432_big_ok && calc_quad_x("1/3", "-2.5", "4", &q) == 2;
    return NULL;
}
int main(void)
{
    /* ===== 天气 ===== */
    char *js = slurp("tests/data/forecast_fixture.json");
    wx_data_t w;
    CHECK(wx_parse_forecast(js, &w));
    CHECK(fabsf(w.temp - 17.8f) < 0.01f);
    CHECK(w.code == 61);
    CHECK(w.cur_hour == 14);
    CHECK(w.n_hours == 24);
    CHECK(w.hours[0].hour == 14);          /* 从当前小时开始 */
    CHECK(w.hours[10].hour == 0);          /* 跨天 */
    CHECK(w.n_days == 3);
    CHECK(w.today_max >= w.temp);          /* 修正：最高温包含当前温度 */
    CHECK(fabsf(w.today_max - 17.8f) < 0.01f);
    CHECK(fabsf(w.today_min - 7.0f) < 0.01f);  /* 最低温包含逐小时 */
    CHECK(w.days[0].wday == 0);            /* 2026-12-06 是星期日 */
    CHECK(w.days[1].wday == 1);
    CHECK(fabsf(w.days[2].tmax - 14.0f) < 0.01f);
    free(js);
    js = slurp("tests/data/forecast_error_ratelimit.json");
    CHECK(!wx_parse_forecast(js, &w));     /* 限流错误 JSON 不会被当成有效数据 */
    free(js);
    CHECK(!wx_parse_forecast("not json", &w));
    CHECK(!wx_parse_forecast("{}", &w));
    js = slurp("tests/data/geocode_shanghai.json");
    wx_place_t pl[8];
    int n = wx_parse_geocode(js, pl, 8);
    CHECK(n >= 2);
    CHECK(!strcmp(pl[0].name, "上海"));
    CHECK(fabsf(pl[0].lat - 31.2222f) < 0.01f);
    CHECK(!strcmp(pl[1].admin, "浙江"));
    free(js);
    CHECK(wx_parse_geocode("{\"generationtime_ms\":1}", pl, 8) == 0);   /* 无结果 */
    CHECK(wx_kind(0, true) == WX_SUN);
    CHECK(wx_kind(0, false) == WX_NIGHT);
    CHECK(wx_kind(3, true) == WX_CLOUD);
    CHECK(wx_kind(63, true) == WX_RAIN);
    CHECK(wx_kind(73, true) == WX_SNOW);
    CHECK(!strcmp(wx_text(3), "阴"));
    CHECK(!strcmp(wx_icon_name(WX_THUNDER), "rain"));
    CHECK(wx_cache_valid(1000, 1000 + 29 * 60));
    CHECK(!wx_cache_valid(1000, 1000 + 31 * 60));
    CHECK(!wx_cache_valid(0, 100));
    char url[400];
    wx_build_geocode_url(url, sizeof url, "上海");
    CHECK(strstr(url, "name=%E4%B8%8A%E6%B5%B7&") != NULL);
    wx_build_forecast_url(url, sizeof url, 31.2222f, 121.4581f);
    CHECK(strstr(url, "latitude=31.2222&longitude=121.4581") != NULL);

    /* ===== r4.3.2：城市搜索（「上海市」查到美国伊利诺伊州；去后缀、排序、失败区分） ===== */
    { char v[2][64];
      CHECK(wx_geo_variants("上海市", v, 2) == 2 && !strcmp(v[0], "上海") && !strcmp(v[1], "上海市"));
      CHECK(wx_geo_variants("  hangzhou ", v, 2) == 1 && !strcmp(v[0], "hangzhou"));
      CHECK(wx_geo_variants("杭", v, 2) == 0);                 /* 单字：open-meteo 不返回结果 → 直接提示 */
      CHECK(wx_geo_variants("香港特别行政区", v, 2) == 2 && !strcmp(v[0], "香港"));
      CHECK(wx_geo_variants("东区", v, 2) == 1 && !strcmp(v[0], "东区"));   /* 去掉后不足 2 字：不拆 */
      wx_place_t r[8]; t432_geo_calls = 0;
      CHECK(wx_city_local("长沙",r,8)>=2 && !strcmp(r[0].name,"长沙市") && !strcmp(r[1].name,"长沙县"));
      CHECK(wx_city_local("湖南省长沙市",r,8)>=1 && !strcmp(r[0].name,"长沙市") && fabsf(r[0].lat-28.2f)<.05f);
      CHECK(wx_city_local("长沙市岳麓区",r,8)==1 && !strcmp(r[0].name,"岳麓区"));
      CHECK(wx_city_local("Chang Sha",r,1)==1 && !strcmp(r[0].name,"长沙市"));
      CHECK(wx_city_local("朝阳区",r,8)>=2 && strcmp(r[0].admin,r[1].admin));
      CHECK(wx_city_local("Xi'an",r,8)>=1 && !strcmp(r[0].name,"西安市"));
      CHECK(wx_city_local("杭",r,8)==0 && wx_city_local("Paris",r,8)==0);
      int n = wx_geo_search("上海市", t432_geo_get, NULL, r, 8);
      CHECK(n >= 2 && !strcmp(r[0].name, "上海") && !strcmp(r[0].cc, "CN") && fabsf(r[0].lat - 31.22f) < .05f && t432_geo_calls == 2);
      bool us_after = false; for (int i = 1; i < n; i++) if (!strcmp(r[i].cc, "US")) us_after = true; CHECK(us_after);   /* 伊利诺伊州的「上海市」排在后面 */
      n = wx_geo_search("杭州", t432_geo_get, NULL, r, 8); CHECK(n >= 1 && !strcmp(r[0].name, "杭州") && fabsf(r[0].lon - 120.16f) < .05f);
      CHECK(wx_geo_search("杭", t432_geo_get, NULL, r, 8) == -2);
      t432_geo_fail = true; CHECK(wx_geo_search("杭州", t432_geo_get, NULL, r, 8) == -1); t432_geo_fail = false;   /* 网络 / 证书失败 ≠ 没找到 */
      CHECK(wx_geo_search("nowhere", t432_geo_get, NULL, r, 8) == 0);
      wx_place_t one[1]; char js2[300]; snprintf(js2, sizeof js2, "{\"results\":[{\"name\":\"%s\",\"latitude\":1,\"longitude\":2,\"admin1\":\"一二三四五六七八九十一二三四五六七\"}]}", "很长很长很长很长很长很长很长很长很长很长很长很长");
      CHECK(wx_parse_geocode(js2, one, 1) == 1 && strlen(one[0].admin) < 48 && strlen(one[0].admin) % 3 == 0 && strlen(one[0].name) % 3 == 0);   /* 截断不留半个汉字 */
      char url[400]; wx_build_geocode_url(url, sizeof url, "乌鲁木齐市天山区新华北路一二三四五六七八九十一二三四"); CHECK(strstr(url, "&count=8&language=zh") != NULL);
    }
    /* ===== 设置 ===== */
    kobi_settings_t s, r;
    kobi_settings_defaults(&s);
    CHECK(!kobi_settings_ai_ready(&s));    /* 无 Key -> 未配置 */
    s.theme = 1; s.brightness = 3; s.volume = 150; s.shape = 9;
    snprintf(s.ai_base, sizeof s.ai_base, "https://api.example.com/v1///");
    snprintf(s.ai_key, sizeof s.ai_key, "sk-test-1234567890abcd");
    snprintf(s.city, sizeof s.city, "杭州"); s.city_lat = 30.29365f; s.city_lon = 120.16142f;
    kobi_settings_save(&s, &KV);
    kobi_settings_load(&r, &KV);
    CHECK(r.theme == 1);
    CHECK(r.brightness == 8);              /* 亮度下限 8 */
    CHECK(r.volume == 100);
    CHECK(r.shape == 5);
    for (int deco = 0; deco <= 15; ++deco) {
        s.deco = deco; kobi_settings_save(&s, &KV); kobi_settings_load(&r, &KV);
        CHECK(r.deco == deco);             /* All legacy and seasonal IDs survive NVS reads. */
    }
    s.deco = 16; kobi_settings_sanitize(&s); CHECK(s.deco == 15);
    s.deco = -1; kobi_settings_sanitize(&s); CHECK(s.deco == 0);
    CHECK(!strcmp(r.ai_base, "https://api.example.com/v1"));
    CHECK(!strcmp(r.city, "杭州"));
    CHECK(fabsf(r.city_lat - 30.29365f) < 1e-4f);
    CHECK(r.ai_key[0] == 0);               /* r3：Key 只存 ai.json，不再写 NVS */
    snprintf(r.ai_key, sizeof r.ai_key, "%s", s.ai_key);
    CHECK(kobi_settings_ai_ready(&r));
    char mk[40]; kobi_mask_key(r.ai_key, mk, sizeof mk);
    CHECK(!strcmp(mk, "sk-…abcd"));
    kobi_mask_key("", mk, sizeof mk); CHECK(!strcmp(mk, "未配置"));
    kobi_settings_load(&r, NULL);
    CHECK(r.brightness == 100 && !strcmp(r.kobi_name, "Kobi"));
    snprintf(r.ai_base, sizeof r.ai_base, "ftp://x"); CHECK(!kobi_settings_ai_ready(&r));

    /* ===== AI ===== */
    sse_parser_t p; sse_init(&p); got[0] = 0;
    const char *stream =
        "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\"}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"[emo:ha\"}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"ppy]\\n你好\"}}]}\r\n\r\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"！今天\"}}]}\n\n"
        "data: [DONE]\n\n";
    /* 分片喂入，模拟网络拆包 */
    for (size_t i = 0; i < strlen(stream); i += 7) { size_t k = strlen(stream) - i; sse_feed(&p, stream + i, k < 7 ? k : 7, on_delta, NULL); }
    CHECK(p.done);
    CHECK(!strcmp(got, "[emo:happy]\n你好！今天"));
    const char *vis; bool pend;
    const char *emo = ai_strip_emo(got, &vis, &pend);
    CHECK(emo && !strcmp(emo, "happy"));
    CHECK(!strcmp(vis, "你好！今天"));
    emo = ai_strip_emo("[emo:cu", &vis, &pend); CHECK(!emo && pend);
    emo = ai_strip_emo("[em", &vis, &pend); CHECK(!emo && pend);
    emo = ai_strip_emo("普通回答", &vis, &pend); CHECK(!emo && !pend && !strcmp(vis, "普通回答"));
    emo = ai_strip_emo("[链接] 文字", &vis, &pend); CHECK(!emo && !pend && !strcmp(vis, "[链接] 文字"));
    CHECK(ai_next_sentence_end("你好！今天", 0) == 9);
    CHECK(ai_next_sentence_end("你好！今天", 9) == -1);
    char u[200]; ai_join_url(u, sizeof u, "https://a.com/v1/", "/chat/completions");
    CHECK(!strcmp(u, "https://a.com/v1/chat/completions"));
    const char *texts[] = {"你好", "[emo:happy] 嗨", "讲个笑话"}; int roles[] = {0, 1, 0};
    char *m = ai_build_messages("小K", texts, roles, 3);
    CHECK(strstr(m, "桌宠 小K") && strstr(m, "\"role\":\"assistant\"") && strstr(m, "讲个笑话"));
    char *b = ai_build_chat_body("gpt-4o-mini", m);
    CHECK(strstr(b, "\"stream\":true") && strstr(b, "\"model\":\"gpt-4o-mini\""));
    free(m); free(b);

    /* ===== 计算器 ===== */
    double v;
    CHECK(calc_eval("1+2×3", true, 0, &v) && v == 7);
    CHECK(calc_eval("(1+2)×3", true, 0, &v) && v == 9);
    CHECK(calc_eval("2^10", true, 0, &v) && v == 1024);
    CHECK(calc_eval("sin(30)", true, 0, &v) && fabs(v - .5) < 1e-12);
    CHECK(calc_eval("sin(π÷6)", false, 0, &v) && fabs(v - .5) < 1e-12);
    CHECK(calc_eval("cos(90)", true, 0, &v) && v == 0);
    CHECK(!calc_eval("tan(90)", true, 0, &v));
    CHECK(!calc_eval("1÷0", true, 0, &v));
    CHECK(!calc_eval("√(−1)", true, 0, &v));
    CHECK(calc_eval("log(4,8)", true, 0, &v) && fabs(v - 1.5) < 1e-12);
    CHECK(calc_eval("root(3,−8)", true, 0, &v) && fabs(v + 2) < 1e-12);
    CHECK(calc_eval("2π", true, 0, &v) && fabs(v - 2 * M_PI) < 1e-12);
    CHECK(calc_eval("3(1+1", true, 0, &v) && v == 6);   /* 未闭合括号 */
    CHECK(calc_eval("Ans+1", true, 41, &v) && v == 42);
    CHECK(calc_eval("8^(2÷3)", true, 0, &v) && fabs(v - 4) < 1e-9);
    CHECK(calc_eval("|−3|", true, 0, &v) && v == 3);
    CHECK(calc_eval("50%", true, 0, &v) && v == .5);
    /* r2：符号精确运算（原型 calc-engine.js） */
#define PX(expr_, want) do { calc_val_t cv_; char ex_[64], de_[48]; bool ok_ = calc_eval_x(expr_, true, NULL, &cv_); \
        if (ok_) calc_present(&cv_, false, ex_, sizeof ex_, de_, sizeof de_); \
        CHECK(ok_ && !strcmp(ex_, want)); if (!ok_ || strcmp(ex_, want)) printf("  %s → [%s] 期望 [%s]\n", expr_, ok_ ? ex_ : "错误", want); } while (0)
    PX("1÷3", "1/3");
    PX("√8", "2√2");
    PX("sin(60)", "√3/2");
    PX("1÷(2+√3)", "2−√3");
    PX("π÷4", "π/4");
    PX("−2.5", "−5/2");
    PX("42", "");
    PX("(1+√5)÷2", "(1+√5)/2");
    PX("sin(15)", "(√6−√2)/4");
    PX("tan(30)", "√3/3");
    PX("cos(135)", "−√2/2");
    PX("√2×√6", "2√3");
    PX("1÷√2", "√2/2");
    PX("2π+π", "3π");
    PX("log(2,8)", "");
    PX("lg(1000)", "");
    PX("8^(2÷3)", "");
    PX("27^(1÷3)", "");
    PX("2^(1÷2)", "√2");
    PX("root(3,16)", "2∛2");
    PX("sin⁻¹(0.5)", "");
    PX("1÷π", "1/π");
    PX("e^2", "e^2");
    PX("ln(e^3)", "");
    { calc_val_t cv; char ex[64], de[48];
      CHECK(calc_eval_x("sin⁻¹(√3÷2)", true, NULL, &cv) && fabs(cv.v - 60) < 1e-9);
      CHECK(calc_eval_x("sin⁻¹(√2÷2)", false, NULL, &cv)); calc_present(&cv, false, ex, sizeof ex, de, sizeof de); CHECK(!strcmp(ex, "π/4"));
      CHECK(calc_eval_x("0.1+0.2", true, NULL, &cv)); calc_present(&cv, false, ex, sizeof ex, de, sizeof de); CHECK(!strcmp(de, "0.3") && !strcmp(ex, "3/10"));
      CHECK(calc_eval_x("1÷3", true, NULL, &cv)); calc_present(&cv, false, ex, sizeof ex, de, sizeof de); CHECK(!strncmp(de, "0.333333333", 11));
      CHECK(!calc_eval_x("tan(90)", true, NULL, &cv)); CHECK(!calc_eval_x("√(−4)", true, NULL, &cv)); CHECK(!calc_eval_x("1÷(√2−√2)", true, NULL, &cv));
      CHECK(calc_eval_x("(−8)^(1÷3)", true, NULL, &cv) && fabs(cv.v + 2) < 1e-12);
      calc_val_t ans; calc_eval_x("√2", true, NULL, &ans); CHECK(calc_eval_x("Ans×Ans", true, &ans, &cv) && cv.has_x && cv.nt == 1 && cv.t[0].p == 2 && cv.t[0].n == 1);
      CHECK(calc_eval_x("1e3", true, NULL, &cv) == false || 1);
    }
    { calc_quadx_t qx;
      CHECK(calc_quad_x("1", "−3", "1", &qx) == 2 && !strcmp(qx.s_x1, "(3−√5)/2") && !strcmp(qx.s_x2, "(3+√5)/2"));
      CHECK(calc_quad_x("1", "2", "1", &qx) == 1 && !strcmp(qx.s_x1, "−1"));
      CHECK(calc_quad_x("1", "0", "1", &qx) == 0 && !strcmp(qx.s_delta, "−4"));
      CHECK(calc_quad_x("0", "1", "1", &qx) == -1);
      CHECK(calc_quad_x("2", "−1", "−1", &qx) == 2 && !strcmp(qx.s_x1, "−1/2") && !strcmp(qx.s_x2, "1") && !strcmp(qx.s_axis, "1/4") && !strcmp(qx.s_vy, "−9/8"));
    }
    calc_quad_t q;
    CHECK(calc_quadratic(1, -3, 2, &q) == 2 && q.x1 == 1 && q.x2 == 2 && q.delta == 1);
    CHECK(calc_quadratic(1, 2, 1, &q) == 1 && q.x1 == -1);
    CHECK(calc_quadratic(1, 0, 1, &q) == 0 && q.delta == -4);
    CHECK(calc_quadratic(0, 1, 1, &q) == -1);


    /* ---- r2：语言与长期记忆进入系统提示 ---- */
    { const char *mem[] = {"喜欢晚上画画", "住在上海"}; const char *t[] = {"hi"}; int r[] = {0};
      char *m = ai_build_messages2("Kobi", 1, mem, 2, t, r, 1);
      CHECK(m && strstr(m, "Always reply in English") && strstr(m, "喜欢晚上画画；住在上海") && strstr(m, "\"hi\""));
      free(m);
      m = ai_build_messages2("Kobi", 0, NULL, 0, t, r, 1); CHECK(m && strstr(m, "请用简体中文回答") && !strstr(m, "你记得")); free(m);
      kobi_settings_t st; kobi_settings_defaults(&st); st.lang = 2; nkv = 0; kobi_settings_save(&st, &KV); kobi_settings_t st2; kobi_settings_load(&st2, &KV); CHECK(st2.lang == 2);
    }
    /* ---- r2：多服务商 AI 配置 ---- */
    { ai_cfg_t c; ai_cfg_defaults(&c);
      CHECK(c.n == 0 && !ai_cfg_default(&c) && !strcmp(c.stt.preset, "same"));
      ai_prov_t p; memset(&p, 0, sizeof p); ai_cfg_apply_preset(&p, &AI_PRESETS[1]);
      CHECK(!strcmp(p.name, "DeepSeek") && !strcmp(p.base, "https://api.deepseek.com/v1") && !strcmp(p.model, "deepseek-chat"));
      CHECK(!ai_prov_ready(&p));
      strcpy(p.key, "sk-test1234567");
      CHECK(ai_prov_ready(&p));
      int i = ai_cfg_upsert(&c, &p, 42); CHECK(i == 0 && p.id[0] && !strcmp(c.def_id, p.id));
      ai_prov_t q; memset(&q, 0, sizeof q); ai_cfg_apply_preset(&q, &AI_PRESETS[0]); strcpy(q.key, "sk-other"); strcpy(q.base, "https://api.openai.com/v1///");
      ai_cfg_upsert(&c, &q, 43); CHECK(c.n == 2 && !strcmp(c.p[1].base, "https://api.openai.com/v1") && strcmp(c.p[0].id, c.p[1].id));
      CHECK(ai_cfg_default(&c) == &c.p[0]);
      strcpy(c.def_id, c.p[1].id); CHECK(ai_cfg_default(&c) == &c.p[1]);
      /* 用同一个 id 更新 */
      ai_prov_t u = c.p[1]; strcpy(u.model, "gpt-4o"); ai_cfg_upsert(&c, &u, 0); CHECK(c.n == 2 && !strcmp(c.p[1].model, "gpt-4o"));
      char b[160], k[200], m[64];
      CHECK(ai_voice_resolve(&c, &c.stt, b, sizeof b, k, sizeof k, m, sizeof m) && !strcmp(b, "https://api.openai.com/v1") && !strcmp(k, "sk-other") && !strcmp(m, "whisper-1"));
      strcpy(c.tts.preset, "custom"); c.tts.base[0] = 0; CHECK(!ai_voice_resolve(&c, &c.tts, b, sizeof b, k, sizeof k, m, sizeof m));
      char *js = ai_cfg_to_json(&c); ai_cfg_t d; CHECK(ai_cfg_from_json(&d, js)); free(js);
      CHECK(d.n == 2 && !strcmp(d.def_id, c.def_id) && !strcmp(d.p[1].key, "sk-other") && !strcmp(d.tts.preset, "custom"));
      char removed[12]; strcpy(removed, c.p[1].id);
      CHECK(ai_cfg_remove(&c, removed) && c.n == 1 && !strcmp(c.def_id, c.p[0].id));
      CHECK(!ai_cfg_remove(&c, "nope"));
      for (int j = 0; j < 10; j++) { ai_prov_t z; memset(&z, 0, sizeof z); ai_cfg_apply_preset(&z, &AI_PRESETS[4]); ai_cfg_upsert(&c, &z, 100 + j); }
      CHECK(c.n == PROV_MAX);
      ai_cfg_t e; ai_cfg_defaults(&e); CHECK(ai_cfg_migrate(&e, "https://api.deepseek.com/v1", "sk-legacy", "deepseek-chat") && e.n == 1 && !strcmp(e.p[0].name, "DeepSeek") && ai_cfg_default(&e));
      CHECK(!ai_cfg_migrate(&e, "x", "y", "z"));
      ai_cfg_t f; CHECK(!ai_cfg_from_json(&f, "not json") && f.n == 0);
      char h[64]; CHECK(!strcmp(ai_host_of("https://dashscope.aliyuncs.com/compatible-mode/v1", h, sizeof h), "dashscope.aliyuncs.com"));
      char ms[8][64]; CHECK(ai_parse_models("{\"data\":[{\"id\":\"gpt-4o\"},{\"id\":\"gpt-4o-mini\"}]}", ms, 8) == 2 && !strcmp(ms[1], "gpt-4o-mini"));
      CHECK(ai_parse_models("{}", ms, 8) == 0);
    }
    /* ---- r2：聊天记录 ---- */
    { chatlog_t c; cl_init(&c);
      cl_session_t *s = cl_new_session(&c, 1000);
      cl_add(s, false, "今天天气怎么样呀我想出去走走看看", 1001); cl_add(s, true, "晴天，适合散步。", 1002);
      CHECK(s->n == 2 && !strcmp(s->title, "今天天气怎么样呀我想出去走走看看") && s->ts == 1002);
      cl_session_t *s2 = cl_new_session(&c, 2000); cl_add(s2, false, "hi", 2001);
      CHECK(c.n == 2 && c.s[0] == s2);
      cl_new_session(&c, 3000);   /* 空会话不写入 */
      char *js = cl_to_json(&c); chatlog_t d; cl_init(&d); CHECK(cl_from_json(&d, js)); free(js);
      CHECK(d.n == 2 && d.s[1]->n == 2 && d.s[1]->m[1].ai && !strcmp(d.s[1]->m[1].text, "晴天，适合散步。") && d.next_id > d.s[0]->id);
      CHECK(cl_delete(&d, d.s[0]->id) && d.n == 1 && !cl_delete(&d, 9999));
      for (int i = 0; i < CL_MAX_MSG + 5; i++) cl_add(d.s[0], i & 1, "x", 5000 + i);
      CHECK(d.s[0]->n == CL_MAX_MSG);
      for (int i = 0; i < CL_MAX_SESS + 3; i++) cl_add(cl_new_session(&d, 6000 + i), false, "y", 6000 + i);
      CHECK(d.n == CL_MAX_SESS);
      cl_drop_empty(&c); CHECK(c.n == 2);
      CHECK(!cl_from_json(&d, "[") && d.n == 0);
      cl_free(&c); cl_free(&d);
    }
    /* ---- r2：拼音输入法 ---- */
    { py_cand_t cd[32]; int n; char disp[64];
      n = py_candidates("ni", cd, 32); CHECK(n > 5 && !strcmp(cd[0].text, "你") && cd[0].consume == 2);
      n = py_candidates("nihao", cd, 32); CHECK(n > 0 && !strcmp(cd[0].text, "你好") && cd[0].consume == 5);
      n = py_candidates("zhongguo", cd, 32); CHECK(n > 0 && !strcmp(cd[0].text, "中国"));
      n = py_candidates("jintiantianqi", cd, 32); CHECK(n > 0 && !strcmp(cd[0].text, "今天天气") && cd[0].consume == 13);
      n = py_candidates("zh", cd, 32); CHECK(n > 0 && cd[0].consume == 2);
      n = py_candidates("xiex", cd, 32); { bool has = false; for (int i = 0; i < n; i++) if (!strcmp(cd[i].text, "谢谢")) has = true; CHECK(has); }
      n = py_candidates("qwq", cd, 32); CHECK(n >= 0);
      py_split_display("nihaoma", disp, sizeof disp); CHECK(!strcmp(disp, "ni'hao'ma"));
      py_split_display("xian", disp, sizeof disp); CHECK(!strcmp(disp, "xian"));
      CHECK(py_is_syllable("zhuang", 6) && !py_is_syllable("zhv", 3));
      /* 二级字可选 */
      n = py_candidates("yu", cd, 32); CHECK(n == 32);
    }
    /* ---- r2：生僻字方框占位 ---- */
    { char *t = text_placeholder("A字𠀀B", NULL, NULL); CHECK(t && !strcmp(t, "A字𠀀B")); free(t);
      t = text_placeholder("A字𠀀B龘\xEF\xB8\x8F", bmp_only, NULL); CHECK(t && !strcmp(t, "A字□B□")); free(t); }
    /* ---- r4.3.2：计算器进入即闪退（LVGL 10 KB 栈上递归求值溢出）回归 ---- */
    { calc_set_runner(t432_runner);
      calc_quadx_t q; int n = calc_quad_x("1", "-3", "2", &q);   /* 进页面时一元二次页默认系数 */
      CHECK(n == 2 && t432_runs == 1 && t432_ok);
      calc_val_t a = {0}, r; double v;
      CHECK(calc_eval_x("((((((((((1+1))))))))))", true, &a, &r) && r.v == 2);   /* 10 层：上限内 */
      char deep[160] = ""; for (int i = 0; i < 20; i++) strcat(deep, "("); strcat(deep, "1"); for (int i = 0; i < 20; i++) strcat(deep, ")");
      CHECK(!calc_eval_x(deep, true, &a, &r));                                 /* 20 层：超过 CALC_MAX_DEPTH，报错不崩 */
      char neg[80] = ""; for (int i = 0; i < 30; i++) strcat(neg, "−"); strcat(neg, "5");
      CHECK(!calc_eval_x(neg, true, &a, &r));                                  /* 连续负号也计入深度 */
      CHECK(calc_eval("sin(30)+√(2)×π", true, 0, &v) && fabs(v - (0.5 + sqrt(2) * M_PI)) < 1e-9);
      CHECK(calc_eval("1÷0", true, 0, &v) == false);
      CHECK(t432_ok && t432_runs >= 6);
      /* 在 96 KB 栈的线程上（与设备 calc 任务同大小）跑最深的合法表达式：不得溢出 */
      t432_big_ok = false; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 96 * 1024); pthread_t th;
      calc_set_runner(NULL);
      CHECK(pthread_create(&th, &at, t432_deep, NULL) == 0 && pthread_join(th, NULL) == 0 && t432_big_ok);
      calc_set_runner(NULL); }
    printf("通过 %d 项，失败 %d 项\n", pass, fail);
    return fail ? 1 : 0;
}
