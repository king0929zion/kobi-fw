/* Kobi OS 平台层（真机，r3）网络部分：Wi-Fi（退避重连、多网络、连通后才替换）、HTTP GET（响应预算）、
 * OpenAI 兼容流式对话（独立序号与取消、错误分类、中断判定）、STT/TTS（JSON 库）、OTA（签名校验、回滚）、配网/网页管理 HTTP 服务。 */
#include "hal_priv.h"
#include "kapi.h"
#include "kv_core.h"
#include "kwardrobe.h"
#include "bsp/esp-bsp.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_http_server.h"
#include "esp_random.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#define TAG TAG_HAL
static void api_up(void *a);

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* ================= Wi-Fi ================= */
static SemaphoreHandle_t s_wmx;
static wr_t s_wr; static wl_list_t s_wl; static int s_try;
static bool s_wifi_on = true, s_wifi_started;
static _Atomic bool s_manual;
static volatile hal_wifi_state_t s_wst = HAL_WIFI_IDLE;
static char s_wssid[33];
static EventGroupHandle_t s_wev;
#define EV_IP BIT0
#define EV_FAIL BIT1
static volatile bool s_kick;   /* 事件回调里只置位，由管理任务发起连接 */
static void wl_path(char *o, size_t c) { snprintf(o, c, "%s/wifi.json", hal_data_dir()); }
static bool wl_save(void)
{
    char p[64]; wl_path(p,sizeof p);
    char *j=wl_to_json(&s_wl);
    bool ok=j && kfs_write_str(p,j)==KFS_OK;
    free(j);return ok;
}
static void wl_load(void)
{
    char p[64]; wl_path(p, sizeof p); kfs_recover(p);
    char *j = kfs_read_valid(p, 8192, kfs_json_valid, NULL, NULL, NULL);
    if (!j || !wl_from_json(&s_wl, j)) wl_init(&s_wl);
    free(j);
}
static void set_sta(const char *ssid, const char *pass)
{
    wifi_config_t c = {0};
    memcpy(c.sta.ssid, ssid, strnlen(ssid, sizeof c.sta.ssid));
    memcpy(c.sta.password, pass, strnlen(pass, sizeof c.sta.password));
    c.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    esp_wifi_set_config(WIFI_IF_STA, &c);
    snprintf(s_wssid, sizeof s_wssid, "%s", ssid);
}
static void connect_next(void)
{
    if (!s_wl.cnt) return;
    const wl_net_t *n = &s_wl.n[s_try % s_wl.cnt];
    set_sta(n->ssid, n->pass);
    s_wst = HAL_WIFI_CONNECTING;
    esp_wifi_connect();
}
static void wifi_ev(void *a, esp_event_base_t base, int32_t id, void *data)
{
    (void)a; (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (data) ESP_LOGW(TAG,"STA disconnect reason=%d", ((wifi_event_sta_disconnected_t *)data)->reason);
        if (s_manual) { xEventGroupSetBits(s_wev, EV_FAIL); return; }
        xSemaphoreTake(s_wmx, portMAX_DELAY);
        bool was = s_wr.st == WR_CONNECTED;
        if (!was) s_try++;   /* 轮换已存网络 */
        if (wr_disconnected(&s_wr, now_ms())) s_kick = true;
        s_wst = s_wr.want ? (s_wr.st == WR_CONNECTING ? HAL_WIFI_CONNECTING : HAL_WIFI_IDLE) : HAL_WIFI_IDLE;
        xSemaphoreGive(s_wmx);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        hal_ui_post(api_up, NULL);
        xSemaphoreTake(s_wmx, portMAX_DELAY);
        wr_got_ip(&s_wr);
        xSemaphoreGive(s_wmx);
        s_wst = HAL_WIFI_CONNECTED;
        wifi_config_t c; if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK) snprintf(s_wssid, sizeof s_wssid, "%.*s", (int)sizeof c.sta.ssid, (char *)c.sta.ssid);
        xEventGroupSetBits(s_wev, EV_IP);
    }
}
static volatile bool s_prov_hold;   /* r4.3.1：配网热点开着时暂停「已存网络」的自动重连轮换（STA 换信道会把连着热点的手机踢掉） */
static void wifi_mgr(void *p)
{
    (void)p;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        if (!s_wifi_started || s_manual || s_prov_hold) continue;
        xSemaphoreTake(s_wmx, portMAX_DELAY);
        bool go = s_kick || wr_tick(&s_wr, now_ms()); s_kick = false;
        if (go && s_wr.want) connect_next();
        xSemaphoreGive(s_wmx);
    }
}
static void wifi_start(void)
{
    if (s_wifi_started) return;
    if (bsp_wifi_start() != ESP_OK) return;
    s_wifi_started = true;
    /* Keep the LAN control socket responsive even when the display clock drops. */
    esp_err_t ps = esp_wifi_set_ps(WIFI_PS_NONE);
    if (ps != ESP_OK) ESP_LOGW(TAG,"WiFi PS: %s", esp_err_to_name(ps));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);   /* r3：凭据只存 /data/wifi.json，驱动不再另存 */
    xSemaphoreTake(s_wmx, portMAX_DELAY);
    s_try = 0;
    if (wr_start(&s_wr, s_wl.cnt > 0, now_ms())) connect_next();   /* 开机连接失败也会按退避重试 */
    xSemaphoreGive(s_wmx);
}
void hal_wifi_enable(bool on)
{
    s_wifi_on = on;
    if (on) wifi_start();
    else if (s_wifi_started) {
        xSemaphoreTake(s_wmx, portMAX_DELAY); wr_stop(&s_wr); xSemaphoreGive(s_wmx);
        esp_wifi_disconnect(); esp_wifi_stop(); s_wifi_started = false; s_wst = HAL_WIFI_OFF;
    }
}
bool hal_wifi_enabled(void) { return s_wifi_on; }
bool hal_wifi_is_connected(void) { return s_wst == HAL_WIFI_CONNECTED; }
hal_wifi_state_t hal_wifi_state(char *ssid, size_t cap)
{
    if (ssid && cap) snprintf(ssid, cap, "%s", s_wssid);
    return s_wifi_on ? s_wst : HAL_WIFI_OFF;
}
int hal_wifi_saved(char (*ssids)[33], int max)
{
    xSemaphoreTake(s_wmx, portMAX_DELAY);
    int n = 0; for (int i = 0; i < s_wl.cnt && n < max; i++) snprintf(ssids[n++], 33, "%s", s_wl.n[i].ssid);
    xSemaphoreGive(s_wmx);
    return n;
}
typedef struct { hal_scan_cb_t cb; void *ud; hal_ap_t *aps; int n; } scan_job_t;
static void scan_done_ui(void *p) { scan_job_t *j = (scan_job_t *)p; j->cb(j->aps, j->n, j->ud); free(j->aps); free(j); }
static void scan_task(void *p)
{
    scan_job_t *j = (scan_job_t *)p;
    j->n = 0; j->aps = (hal_ap_t *)calloc(24, sizeof(hal_ap_t));
    if (j->aps && s_wifi_started && esp_wifi_scan_start(NULL, true) == ESP_OK) {
        uint16_t n = 24; wifi_ap_record_t *rec = (wifi_ap_record_t *)calloc(n, sizeof(wifi_ap_record_t));
        if (rec && esp_wifi_scan_get_ap_records(&n, rec) == ESP_OK) {
            for (int i = 0; i < n; i++) {
                if (!rec[i].ssid[0]) continue;
                bool dup = false;
                for (int k = 0; k < j->n; k++) if (!strcmp(j->aps[k].ssid, (char *)rec[i].ssid)) { dup = true; break; }
                if (dup) continue;
                hal_ap_t *a = &j->aps[j->n++];
                snprintf(a->ssid, sizeof a->ssid, "%s", (char *)rec[i].ssid);
                a->rssi = rec[i].rssi; a->secure = rec[i].authmode != WIFI_AUTH_OPEN; a->band5g = rec[i].primary > 14;
            }
        } else esp_wifi_clear_ap_list();
        free(rec);
    }
    if (!hal_ui_post_result(scan_done_ui, j)) { free(j->aps); free(j); }
    vTaskDelete(NULL);
}
void hal_wifi_scan_async(hal_scan_cb_t cb, void *ud)
{
    wifi_start();
    if (!cb) return;
    scan_job_t *j = calloc(1, sizeof *j);
    if (!j) { cb(NULL, 0, ud); return; }
    j->cb = cb; j->ud = ud;
    if (xTaskCreate(scan_task, "wscan", 4096, j, 5, NULL) != pdPASS) scan_done_ui(j);
}
typedef struct { char ssid[33], pass[65]; hal_result_cb_t cb; void *ud; bool ok; char msg[48]; } conn_job_t;
static void conn_ui(void *p) { conn_job_t *j = (conn_job_t *)p; if (j->cb) j->cb(j->ok, j->msg, j->ud); free(j); }
/* 15：新网络连通后才写入已存列表；失败时回到原来的网络 */
static void conn_task(void *p)
{
    conn_job_t *j = (conn_job_t *)p;
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(200));
    xEventGroupClearBits(s_wev, EV_IP | EV_FAIL);
    set_sta(j->ssid, j->pass);
    s_wst = HAL_WIFI_CONNECTING;
    esp_wifi_connect();
    EventBits_t b = xEventGroupWaitBits(s_wev, EV_IP | EV_FAIL, pdTRUE, pdFALSE, pdMS_TO_TICKS(15000));
    j->ok = (b & EV_IP) != 0;
    xSemaphoreTake(s_wmx, portMAX_DELAY);
    if (j->ok) { wl_commit(&s_wl, j->ssid, j->pass); wl_save(); s_try = 0; s_wr.want = true; wr_got_ip(&s_wr); }
    else {
        s_wst = HAL_WIFI_FAILED;
        snprintf(j->msg, sizeof j->msg, (b & EV_FAIL) ? "密码错误或无法连接" : "连接超时");
        esp_wifi_disconnect();
        s_try = 0;
        if (wr_start(&s_wr, s_wl.cnt > 0, now_ms())) connect_next();   /* 回到可用的旧网络 */
    }
    xSemaphoreGive(s_wmx);
    s_manual = false;
    if (!hal_ui_post_result(conn_ui, j)) free(j);
    vTaskDelete(NULL);
}
void hal_wifi_connect_async(const char *ssid, const char *pass, hal_result_cb_t cb, void *ud)
{
    wifi_start();
    if (!ssid || !*ssid || strlen(ssid) > 32 || (pass && strlen(pass) > 64)) {
        if (cb) cb(false, "网络名称或密码长度不正确", ud);
        return;
    }
    if (!s_wifi_started || !s_wev || !s_wmx) { if (cb) cb(false, "无线网络未启动", ud); return; }
    conn_job_t *j = calloc(1, sizeof *j);
    if (!j) { if (cb) cb(false, "内存不足", ud); return; }
    if (atomic_exchange(&s_manual, true)) {
        free(j);
        if (cb) cb(false, "正在连接网络", ud);
        return;
    }
    snprintf(j->ssid, sizeof j->ssid, "%s", ssid); snprintf(j->pass, sizeof j->pass, "%s", pass ? pass : "");
    j->cb = cb; j->ud = ud;
    if (xTaskCreate(conn_task, "wconn", 4096, j, 5, NULL) != pdPASS) {
        s_manual = false;
        free(j);
        if (cb) cb(false, "无法启动连接任务", ud);
    }
}
void hal_wifi_forget(const char *ssid)
{
    xSemaphoreTake(s_wmx, portMAX_DELAY);
    bool cur = ssid && !strcmp(ssid, s_wssid);
    if (ssid) wl_forget(&s_wl, ssid);
    wl_save();
    if (cur) { wr_stop(&s_wr); esp_wifi_disconnect(); wifi_config_t c = {0}; esp_wifi_set_config(WIFI_IF_STA, &c); s_wst = HAL_WIFI_IDLE; s_wssid[0] = 0; }
    xSemaphoreGive(s_wmx);
}

/* ================= HTTP GET（20：按接口设响应预算） ================= */
typedef struct { char url[420]; char auth[230]; hal_http_cb_t cb; void *ud; int status; rbuf_t rb; } get_job_t;
static esp_err_t get_ev(esp_http_client_event_t *e)
{
    get_job_t *j = (get_job_t *)e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0) {
        int sc = esp_http_client_get_status_code(e->client);
        if (sc >= 300 && sc < 400) return ESP_OK;   /* r4.2：自动跟随跳转时不收跳转响应自己的正文（GitHub 发布附件 302 → 对象存储） */
        if (!rb_append(&j->rb, e->data, e->data_len)) return ESP_FAIL;
    }
    return ESP_OK;
}
static void ota_meta_got(int, const char *, size_t, void *);
static void get_ui(void *p) { get_job_t *j = (get_job_t *)p; j->cb(j->status, j->rb.buf, j->rb.len, j->ud); rb_free(&j->rb); free(j); }
static void get_task(void *p)
{
    get_job_t *j = (get_job_t *)p;
    esp_http_client_config_t c = {.url = j->url, .event_handler = get_ev, .user_data = j, .timeout_ms = 12000, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 2048};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    j->status = -1;
    if (h && j->auth[0]) esp_http_client_set_header(h, "Authorization", j->auth);
    esp_err_t result = h ? esp_http_client_perform(h) : ESP_ERR_NO_MEM;
    if (result == ESP_OK) j->status = esp_http_client_get_status_code(h);
    else {
        ESP_LOGW(TAG,"GET failure %s",esp_err_to_name(result));
        if (result==ESP_ERR_NO_MEM) j->status=-3;
        else if (result==ESP_ERR_TIMEOUT) j->status=-4;
    }
    if (j->rb.over) j->status = -2;
    if (h) esp_http_client_cleanup(h);
    if (!hal_ui_post_result(get_ui, j)) {
        rb_free(&j->rb);
        if (j->cb == ota_meta_got) free(j->ud);
        free(j);
    }
    vTaskDelete(NULL);
}
static void get_start(const char *url, const char *bearer, hal_http_cb_t cb, void *ud)
{
    get_job_t *j = (get_job_t *)calloc(1, sizeof(get_job_t));
    if (!j) { cb(-3,NULL,0,ud); return; }
    snprintf(j->url, sizeof j->url, "%s", url); j->cb = cb; j->ud = ud;
    rb_init(&j->rb, rb_budget_for(url));
    if (bearer && *bearer) snprintf(j->auth, sizeof j->auth, "Bearer %s", bearer);
    if (xTaskCreate(get_task, "hget", 8192, j, 5, NULL) != pdPASS) { rb_free(&j->rb); free(j); cb(-3,NULL,0,ud); }
}
void hal_http_get_async(const char *url, hal_http_cb_t cb, void *ud) { get_start(url, NULL, cb, ud); }
void hal_http_get_auth_async(const char *url, const char *bearer, hal_http_cb_t cb, void *ud) { get_start(url, bearer, cb, ud); }

/* ================= AI：流式 chat（08：每个请求独立序号与取消） ================= */
static rq_reg_t s_rq; static SemaphoreHandle_t s_rqmx;
static bool rq_is_cancelled(uint32_t id) { xSemaphoreTake(s_rqmx, portMAX_DELAY); bool c = rq_cancelled(&s_rq, id); xSemaphoreGive(s_rqmx); return c; }
typedef struct { uint32_t id; bool think_sent, dropped; hal_chat_cb_t cb; void *ud; } chat_job_t;
typedef struct { uint32_t id; char *delta; bool done; int err; hal_chat_cb_t cb; void *ud; } chat_post_t;
/* Keep completion independent of heap allocation, including early launch errors. */
static chat_post_t final_pool[RQ_SLOTS];
static _Atomic bool final_used[RQ_SLOTS];
static void chat_ui(void *p)
{
    chat_post_t *c = (chat_post_t *)p;
    if (!rq_is_cancelled(c->id)) c->cb(c->delta, c->done, c->err, c->ud);   /* 已取消 / 已结束的旧请求：一律丢弃 */
    if (c->done) { xSemaphoreTake(s_rqmx, portMAX_DELAY); rq_end(&s_rq, c->id); xSemaphoreGive(s_rqmx); }
    if (c->done) final_used[c-final_pool]=false;
    else free(c);
}
static void chat_post(chat_job_t *j, const char *delta, bool done, int err)
{
    chat_post_t *c=NULL;
    if (done) {
        for (int i=0;i<RQ_SLOTS;i++) if (!atomic_exchange(&final_used[i],true)) {c=&final_pool[i];break;}
        if (!c) goto failed;
    } else {
        if (j->dropped) return;
        c=malloc(sizeof *c+(delta?strlen(delta)+1:0));
        if (!c) {j->dropped=true;return;}
    }
    *c=(chat_post_t){.id=j->id,.done=done,.err=err,.cb=j->cb,.ud=j->ud};
    if (!done && delta) {c->delta=(char*)(c+1);strcpy(c->delta,delta);}
    if (done) {
        if (hal_ui_post_chat_ordered(chat_ui,c)) return;
        final_used[c-final_pool]=false;
    } else {
        if (!hal_ui_post_fragment(chat_ui,c)) {free(c);j->dropped=true;}
        return;
    }
failed:
    xSemaphoreTake(s_rqmx,portMAX_DELAY);
    bool active=!rq_cancelled(&s_rq,j->id);
    rq_end(&s_rq,j->id);
    xSemaphoreGive(s_rqmx);
    if (active && bsp_display_lock(UINT32_MAX)) {
        j->cb(NULL,true,AE_OTHER,j->ud);
        bsp_display_unlock();
    }
}
esp_http_client_handle_t hal_open_post(const hal_ai_cfg_t *cfg, const char *path, const char *ctype, int len, int timeout, esp_err_t *err)
{
    char url[256]; ai_join_url(url, sizeof url, cfg->base, path);
    esp_http_client_config_t c = {.url = url, .method = HTTP_METHOD_POST, .timeout_ms = timeout, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 4096, .buffer_size_tx = 2048};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (err) *err = ESP_FAIL;
    if (!h) return NULL;
    char auth[230]; snprintf(auth, sizeof auth, "Bearer %s", cfg->key);
    esp_http_client_set_header(h, "Authorization", auth);
    esp_http_client_set_header(h, "Content-Type", ctype);
    esp_err_t r = esp_http_client_open(h, len);
    if (err) *err = r;
    if (r != ESP_OK) { esp_http_client_cleanup(h); return NULL; }
    return h;
}
static int err_of_open(esp_err_t r)
{
    if (!hal_wifi_is_connected()) return AE_NET;
    if (r == ESP_ERR_HTTP_EAGAIN || r == ESP_ERR_TIMEOUT) return AE_TIMEOUT;
    return AE_NET;
}
/* r4.2：所有 LLM 请求经 kprov（请求构造 + 统一流解析 + 错误分类 + 重试）；本函数只负责 HTTPS 收发 */
typedef struct { uint32_t id; ai_prov_t p; char *msgs, *tools; int max_tok; bool low; hal_chat_cb_t cb; hal_tools_cb_t tcb; void *ud; } llm_job_t;
typedef struct { kp_stream_t *s; int st, err; char *eb; hal_tools_cb_t tcb; hal_chat_cb_t cb; void *ud; uint32_t id; } llm_tc_t;
static void llm_tc_ui(void *p)
{
    llm_tc_t *t = (llm_tc_t *)p;
    /* LVGL async timers are not a FIFO. Deliver tools and completion in
     * the same UI callback so done cannot finish the turn before tools_cb. */
    if (!rq_is_cancelled(t->id)) {
        t->tcb(t->s, t->st, t->eb, t->ud);
        if (!rq_is_cancelled(t->id)) t->cb(NULL, true, t->err, t->ud);
    } else if (t->s) { kp_stream_free(t->s); free(t->s); }
    xSemaphoreTake(s_rqmx, portMAX_DELAY); rq_end(&s_rq, t->id); xSemaphoreGive(s_rqmx);
    free(t->eb); free(t);
}
static void llm_delta(const char *d, void *ud) { chat_post((chat_job_t *)ud, d, false, 0); }
static void llm_reason(void *ud)
{
    chat_job_t *j=ud;
    if (!j->think_sent) {j->think_sent=true;chat_post(j,NULL,false,HAL_CHAT_THINKING);}
}
static void set_headers(esp_http_client_handle_t h, const char *hs)
{
    while (hs && *hs) {
        const char *e = strstr(hs, "\r\n"); if (!e) break;
        const char *c = memchr(hs, ':', e - hs);
        if (c) { char k[64], v[260]; size_t kl = c - hs, vl = e - c - 2; if (kl < sizeof k && vl < sizeof v) { memcpy(k, hs, kl); k[kl] = 0; memcpy(v, c + 2, vl); v[vl] = 0; esp_http_client_set_header(h, k, v); memset(v, 0, sizeof v); } }
        hs = e + 2;
    }
}
static void llm_task(void *p)
{
    llm_job_t *j = (llm_job_t *)p;
    chat_job_t cj = {.id = j->id, .cb = j->cb, .ud = j->ud};   /* chat_post 只用 id / cb / ud */
    int err = AE_NONE, st = 0; char *eb = NULL; kp_stream_t *ks = NULL;
    for (int attempt = 0; ; attempt++) {
        kp_req_t r; err = AE_NONE; st = 0; free(eb); eb = NULL;
        if (!kp_llm_request(&j->p, j->msgs, j->tools, j->max_tok, j->low, &r)) { err = AE_AUTH; break; }
        esp_http_client_config_t c = {.url = r.url, .method = HTTP_METHOD_POST, .timeout_ms = r.first_ms, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 4096, .buffer_size_tx = 2048};
        esp_http_client_handle_t h = esp_http_client_init(&c);
        bool started = false;
        if (!h) err = AE_OTHER;
        else {
            set_headers(h, r.headers);
            esp_err_t oe = esp_http_client_open(h, (int)r.body_len);
            if (oe != ESP_OK) err = err_of_open(oe);
            else {
                if (esp_http_client_write(h,r.body,(int)r.body_len)!=(int)r.body_len) {
                    err=AE_NET;goto http_done;
                }
                int64_t hl = esp_http_client_fetch_headers(h);
                st = esp_http_client_get_status_code(h);
                if (hl < 0 && st <= 0) err = AE_TIMEOUT;
                else if (st != 200) {
                    rbuf_t rb; rb_init(&rb, 2048); char buf[256]; int n;
                    while ((n = esp_http_client_read(h, buf, sizeof buf)) > 0) if (!rb_append(&rb, buf, n)) break;
                    err = kp_classify(st, rb.buf, NULL, 0); eb = rb.buf ? strdup(rb.buf) : NULL; rb_free(&rb);
                } else {
                    ks=calloc(1,sizeof *ks); cj.think_sent=false;
                    if (!ks) {err=AE_OTHER;goto http_done;}
                    kp_stream_init(ks, r.api, llm_delta, llm_reason, &cj);
                    ks->capture_tool_reasoning = j->tools && kp_llm_needs_tool_reasoning(j->p.base);
                    esp_http_client_set_timeout_ms(h, r.idle_ms);
                    char buf[512]; bool rd_err = false; int64_t t0 = esp_timer_get_time();
                    while (!rq_is_cancelled(j->id) && !ks->done) {
                        int n = esp_http_client_read(h, buf, sizeof buf);
                        if (n < 0) { rd_err = true; break; }
                        if (n == 0) break;
                        kp_stream_feed(ks, buf, n);
                        if ((esp_timer_get_time() - t0) / 1000 > r.total_ms) { rd_err = true; break; }
                    }
                    kp_stream_end(ks);
                    started = ks->n_text > 0 || ks->n_tc > 0;
                    if (rq_is_cancelled(j->id)) err = AE_NONE;
                    else { err = kp_stream_status(ks); if (err == AE_CUT && (rd_err || !started)) err = started ? AE_CUT : (hal_wifi_is_connected() ? AE_TIMEOUT : AE_NET); }
                }
            }
http_done:
            esp_http_client_close(h); esp_http_client_cleanup(h);
        }
        kp_req_free(&r);
        if (cj.dropped) {err=AE_CUT;break;}
        int d = kp_retry_delay((ai_err_t)err, attempt, started);
        if (d < 0 || rq_is_cancelled(j->id) || (eb && kp_tools_unsupported(st, eb))) break;
        if (ks) { kp_stream_free(ks); free(ks); ks = NULL; }
        vTaskDelay(pdMS_TO_TICKS(d));
    }
    bool posted = false;
    if (j->tcb && !rq_is_cancelled(j->id)) {
        llm_tc_t *t = (llm_tc_t *)calloc(1, sizeof *t);
        if (t) {
            t->s = err == AE_NONE ? ks : NULL;
            t->st = st; t->err = err; t->eb = eb; t->tcb = j->tcb;
            t->cb = j->cb; t->ud = j->ud; t->id = j->id;
            bool handed_stream = t->s != NULL;
            posted = hal_ui_post_chat_ordered(llm_tc_ui, t);
            if (posted) { if (handed_stream) ks = NULL; eb = NULL; }
            else free(t);
        }
        if (!posted && err == AE_NONE) err = AE_OTHER;
    }
    if (ks) { kp_stream_free(ks); free(ks); }
    free(eb);
    if (!posted) chat_post(&cj, NULL, true, err);
    memset(&j->p, 0, sizeof j->p); free(j->msgs); free(j->tools); free(j);
    vTaskDeleteWithCaps(NULL);   /* xTaskCreateWithCaps 建的任务必须用 WithCaps 删除，否则 TCB/栈泄漏 */
}
uint32_t hal_llm_async(const ai_prov_t *p, const char *msgs, const char *tools, int max_tokens, bool low, hal_chat_cb_t cb, hal_tools_cb_t tcb, void *ud)
{
    xSemaphoreTake(s_rqmx, portMAX_DELAY); uint32_t id = rq_begin(&s_rq); xSemaphoreGive(s_rqmx);
    llm_job_t *j = (llm_job_t *)calloc(1, sizeof(llm_job_t));
    if (!j) { chat_job_t cj = {.id = id, .cb = cb, .ud = ud}; chat_post(&cj, NULL, true, AE_OTHER); return id; }
    j->id = id;
    j->p = *p; j->msgs = strdup(msgs); j->tools = tools ? strdup(tools) : NULL; j->max_tok = max_tokens; j->low = low; j->cb = cb; j->tcb = tcb; j->ud = ud;
    /* 栈 12 KB：TLS 在 PSRAM（MBEDTLS_EXTERNAL_MEM_ALLOC），任务栈也允许放 PSRAM（FREERTOS_TASK_CREATE_ALLOW_EXT_MEM） */
    if (!j->msgs || (tools && !j->tools) || xTaskCreateWithCaps(llm_task, "llm", 12288, j, 5, NULL, MALLOC_CAP_SPIRAM) != pdPASS) { chat_job_t cj = {.id = id, .cb = cb, .ud = ud}; chat_post(&cj, NULL, true, AE_OTHER); memset(&j->p, 0, sizeof j->p); free(j->msgs); free(j->tools); free(j); }
    return id;
}
uint32_t hal_ai_chat_async(const hal_ai_cfg_t *cfg, const char *msgs, int max_tokens, hal_chat_cb_t cb, void *ud)
{
    ai_prov_t p; memset(&p, 0, sizeof p);
    snprintf(p.preset, sizeof p.preset, "%s", cfg->preset[0] ? cfg->preset : "custom");
    snprintf(p.base, sizeof p.base, "%s", cfg->base); snprintf(p.key, sizeof p.key, "%s", cfg->key); snprintf(p.model, sizeof p.model, "%s", cfg->model);
    uint32_t id = hal_llm_async(&p, msgs, NULL, max_tokens, false, cb, NULL, ud);
    memset(&p, 0, sizeof p); return id;
}
void hal_ai_cancel(uint32_t h) { xSemaphoreTake(s_rqmx, portMAX_DELAY); rq_cancel(&s_rq, h); xSemaphoreGive(s_rqmx); }

/* ================= r4.2 通用 HTTPS 请求（kp_req_t） ================= */
typedef struct { char url[400]; char hdrs[KP_HDR_MAX]; char *body; size_t blen, cap; char want[40]; int timeout, total; bool raw_pcm; hal_req_cb_t cb; void *ud;
                 int st; char *resp; size_t rlen; char hv[48]; } req_job_t;
static void req_ui(void *p) { req_job_t *j = (req_job_t *)p; j->cb(j->st, j->resp, j->rlen, j->hv[0] ? j->hv : NULL, j->ud); free(j->resp); free(j); }
static esp_err_t req_evt(esp_http_client_event_t *e)   /* 响应头只能在事件里拿（get_header 读的是请求头） */
{
    req_job_t *j = (req_job_t *)e->user_data;
    if (e->event_id == HTTP_EVENT_ON_HEADER && j && j->want[0] && e->header_key && !strcasecmp(e->header_key, j->want))
        snprintf(j->hv, sizeof j->hv, "%s", e->header_value ? e->header_value : "");
    return ESP_OK;
}
static void req_task(void *p)
{
    req_job_t *j = (req_job_t *)p;
    if (j->raw_pcm) {
        kv_http_audio_t info;
        j->st = kv_http_probe_pcm(j->url, j->hdrs, j->body, j->blen, j->timeout, j->total, &info, &j->rlen);
        snprintf(j->hv, sizeof j->hv, "%.47s", info.content_type);
        goto finish;
    }
    esp_http_client_config_t c = {.url = j->url, .method = HTTP_METHOD_POST, .timeout_ms = j->timeout, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 4096, .buffer_size_tx = 2048,
                                  .event_handler = req_evt, .user_data = j};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    j->st = -1;
    if (h) {
        set_headers(h, j->hdrs);
        esp_err_t oe = esp_http_client_open(h, (int)j->blen);
        if (oe != ESP_OK) j->st = (oe == ESP_ERR_HTTP_EAGAIN || oe == ESP_ERR_TIMEOUT) ? -2 : -1;
        else {
            if (j->blen) esp_http_client_write(h, j->body, (int)j->blen);
            int64_t hl = esp_http_client_fetch_headers(h);
            j->st = esp_http_client_get_status_code(h);
            if (hl < 0 && j->st <= 0) j->st = -2;
            /* 语音合成诊断请求 Content-Type：仅成功响应需要收音频，且不能把半包当成功。 */
            bool tts = !strcmp(j->want, "Content-Type");
            j->resp = !tts || j->st == 200 ? (char *)malloc(j->cap + 1) : NULL; int n = 0;
            while (j->resp && j->rlen < j->cap && (n = esp_http_client_read(h, j->resp + j->rlen, (int)(j->cap - j->rlen))) > 0) j->rlen += (size_t)n;
            if (tts && j->resp) {
                if (hl > (int64_t)j->cap || (j->rlen == j->cap && !esp_http_client_is_complete_data_received(h)))
                    j->st = KV_HTTP_LIMIT;
                else if (n == -ESP_ERR_HTTP_EAGAIN) j->st = -2;
                else if ((n < 0 || hl > 0 || esp_http_client_is_chunked_response(h)) &&
                         !esp_http_client_is_complete_data_received(h)) j->st = KV_HTTP_INCOMPLETE;
            }
            if (j->resp) j->resp[j->rlen] = 0;
        }
        esp_http_client_close(h); esp_http_client_cleanup(h);
    }
finish:
    memset(j->hdrs, 0, sizeof j->hdrs); if (j->body) { memset(j->body, 0, j->blen); free(j->body); j->body = NULL; }
    if (!hal_ui_post_result(req_ui, j)) { free(j->resp); free(j); }
    vTaskDelete(NULL);
}
void hal_http_req_async(const kp_req_t *r, size_t cap, const char *want, hal_req_cb_t cb, void *ud)
{
    req_job_t *j = (req_job_t *)calloc(1, sizeof *j);
    if (!j) { cb(-1, NULL, 0, NULL, ud); return; }
    snprintf(j->url, sizeof j->url, "%s", r->url); memcpy(j->hdrs, r->headers, sizeof j->hdrs);
    if (r->body_len) { j->body = (char *)malloc(r->body_len); if (j->body) memcpy(j->body, r->body, r->body_len); j->blen = j->body ? r->body_len : 0; }
    snprintf(j->want, sizeof j->want, "%s", want ? want : ""); j->cap = cap ? cap : 2048; j->timeout = r->first_ms > 0 ? r->first_ms : 20000; j->cb = cb; j->ud = ud;
    j->raw_pcm = want && !strcmp(want, "Content-Type") && (r->api == KPA_OPENAI || r->api == KPA_DEEPSEEK);
    j->total = r->total_ms > 0 ? r->total_ms : 60000;
    if ((r->body_len && !j->body) || xTaskCreate(req_task, "hreq", 6144, j, 5, NULL) != pdPASS) {
        memset(j->hdrs, 0, sizeof j->hdrs);
        if (j->body) { memset(j->body, 0, j->blen); free(j->body); }
        free(j); cb(-1, NULL, 0, NULL, ud);
    }
}

/* ================= STT：multipart 上传（09：任务持有独立音频块；16：JSON 库解析） ================= */
typedef struct { hal_ai_cfg_t cfg; hal_text_cb_t cb; void *ud; char *text; char err[64]; char lang[8]; uint8_t *wav; uint32_t wav_len; } stt_job_t;
static void stt_ui(void *p) { stt_job_t *j = (stt_job_t *)p; j->cb(j->text, j->err[0] ? j->err : NULL, j->ud); free(j->text); free(j->wav); free(j); }
static void stt_task(void *p)
{
    stt_job_t *j = (stt_job_t *)p;
    const char *B = "----kobiboundary7d1f";
    char pre[600], post[64]; int pl;
    pl = snprintf(pre, sizeof pre, "--%s\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n%s\r\n", B, j->cfg.model);
    if (j->lang[0]) pl += snprintf(pre + pl, sizeof pre - pl, "--%s\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\n%s\r\n", B, j->lang);
    pl += snprintf(pre + pl, sizeof pre - pl, "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"rec.wav\"\r\nContent-Type: audio/wav\r\n\r\n", B);
    int ql = snprintf(post, sizeof post, "\r\n--%s--\r\n", B);
    char ct[80]; snprintf(ct, sizeof ct, "multipart/form-data; boundary=%s", B);
    esp_err_t oe;
    esp_http_client_handle_t h = hal_open_post(&j->cfg, "/audio/transcriptions", ct, pl + j->wav_len + ql, 30000, &oe);
    if (!h) snprintf(j->err, sizeof j->err, "%s", ai_err_text(err_of_open(oe)));
    else {
        esp_http_client_write(h, pre, pl);
        for (uint32_t o = 0; o < j->wav_len; o += 4096) esp_http_client_write(h, (char *)j->wav + o, (j->wav_len - o) < 4096 ? (j->wav_len - o) : 4096);
        esp_http_client_write(h, post, ql);
        esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h);
        rbuf_t rb; rb_init(&rb, 16384); char buf[512]; int r;
        while ((r = esp_http_client_read(h, buf, sizeof buf)) > 0) if (!rb_append(&rb, buf, r)) break;
        if (st == 200) {
            j->text = rb.buf ? ai_parse_stt_text(rb.buf) : NULL;
            if (!j->text || !j->text[0]) snprintf(j->err, sizeof j->err, "没有听清，请再说一次");
        } else snprintf(j->err, sizeof j->err, "语音识别失败：%s", ai_err_text(ai_classify(st, false, false)));
        rb_free(&rb);
        esp_http_client_close(h); esp_http_client_cleanup(h);
    }
    if (!hal_ui_post_result(stt_ui, j)) { free(j->text); free(j->wav); free(j); }
    vTaskDelete(NULL);
}
static void stt_go(stt_job_t *j) { if (xTaskCreate(stt_task, "stt", 8192, j, 5, NULL) != pdPASS) { snprintf(j->err, sizeof j->err, "内存不足"); stt_ui(j); } }
void hal_stt_async(const hal_ai_cfg_t *cfg, const char *lang, hal_text_cb_t cb, void *ud)
{
    stt_job_t *j = calloc(1, sizeof *j);
    if (!j) { hal_rec_cancel(); cb(NULL, "内存不足", ud); return; }
    j->cfg = *cfg; j->cb = cb; j->ud = ud;
    if (lang) snprintf(j->lang, sizeof j->lang, "%s", lang);
    j->wav = hal_rec_take_wav(&j->wav_len);
    if (!j->wav) { snprintf(j->err, sizeof j->err, "没有录到声音"); stt_ui(j); return; }
    uint8_t *small = heap_caps_realloc(j->wav, j->wav_len, MALLOC_CAP_SPIRAM);
    if (small) j->wav = small;
    stt_go(j);
}
void hal_stt_file_async(const hal_ai_cfg_t *cfg, const char *path, const char *lang, hal_text_cb_t cb, void *ud)
{
    stt_job_t *j = calloc(1, sizeof *j);
    if (!j) { cb(NULL, "内存不足", ud); return; }
    j->cfg = *cfg; j->cb = cb; j->ud = ud;
    if (lang) snprintf(j->lang, sizeof j->lang, "%s", lang);
    size_t n = 0; kfs_err_t e; char *b = kfs_read(path, 2 * 1024 * 1024, &n, &e);
    if (!b || n < 44) { free(b); snprintf(j->err, sizeof j->err, "录音文件不可读"); stt_ui(j); return; }
    j->wav = (uint8_t *)b; j->wav_len = n;
    stt_go(j);
}

/* ================= TTS ================= */
static _Atomic bool s_tts_stop, s_tts_playing;
typedef struct { hal_ai_cfg_t cfg; char voice[32]; char *text; float speed; hal_result_cb_t cb; void *ud; bool ok; char msg[48]; } tts_job_t;
static void tts_ui(void *p) { tts_job_t *j = (tts_job_t *)p; if (j->cb) j->cb(j->ok, j->msg, j->ud); free(j->text); free(j); }
static void tts_task(void *p)
{
    tts_job_t *j = (tts_job_t *)p;

    char *body = ai_build_tts_body(j->cfg.model, j->voice, j->text, j->speed);   /* 16：cJSON 转义（制表符、回车、引号、反斜杠） */
    esp_err_t oe;
    esp_http_client_handle_t h = body ? hal_open_post(&j->cfg, "/audio/speech", "application/json", strlen(body), 30000, &oe) : NULL;
    if (!h) snprintf(j->msg, sizeof j->msg, "无法连接语音合成服务");
    else {
        esp_http_client_write(h, body, strlen(body));
        esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h);
        if (st != 200) snprintf(j->msg, sizeof j->msg, "语音合成失败：%s", ai_err_text(ai_classify(st, false, false)));
        else if (xSemaphoreTake(g_audio_mx, pdMS_TO_TICKS(2000)) == pdTRUE) {
            if (hal_audio_open()) {
                bsp_board_pa_set(true);
                int16_t samples[1024];
                char *buf = (char *)samples;
                int n = 0, carry = 0;
                bool first = true, wrote = false;
                while (!s_tts_stop &&
                       (n = esp_http_client_read(h, buf + carry, sizeof samples - carry)) > 0) {
                    n += carry;
                    if (first && (n < 4 || (!memcmp(buf, "RIFF", 4) && n < 44))) {
                        carry = n;
                        continue;
                    }
                    int off = first && !memcmp(buf, "RIFF", 4) ? 44 : 0;
                    first = false;
                    int even = (n - off) & ~1;
                    if (even) { hal_play_pcm(samples + off / 2, even / 2); wrote = true; }
                    carry = n - off - even;
                    if (carry) buf[0] = buf[off + even];
                }
                vTaskDelay(pdMS_TO_TICKS(80));
                bsp_board_pa_set(false);
                j->ok = !s_tts_stop && wrote && n == 0 && !carry &&
                        esp_http_client_is_complete_data_received(h);
                if (!j->ok) snprintf(j->msg, sizeof j->msg, "%s", s_tts_stop ? "已停止" : "音频接收不完整");
            }
            xSemaphoreGive(g_audio_mx);
        }
        esp_http_client_close(h); esp_http_client_cleanup(h);
    }
    free(body);
    s_tts_playing = false;
    if (!hal_ui_post_result(tts_ui, j)) { free(j->text); free(j); }
    vTaskDelete(NULL);
}
void hal_tts_async(const hal_ai_cfg_t *cfg, const char *voice, const char *text, float speed, hal_result_cb_t cb, void *ud)
{
    tts_job_t *j = (tts_job_t *)calloc(1, sizeof(tts_job_t));
    if (!j) { if (cb) cb(false, "内存不足", ud); return; }
    j->speed = speed;
    j->cfg = *cfg; snprintf(j->voice, sizeof j->voice, "%s", voice && *voice ? voice : "nova");
    if (atomic_exchange(&s_tts_playing, true)) {
        free(j);
        if (cb) cb(false, "正在朗读", ud);
        return;
    }
    s_tts_stop = false;
    j->text = text ? strdup(text) : NULL; j->cb = cb; j->ud = ud;
    if (!j->text || xTaskCreate(tts_task, "tts", 8192, j, 5, NULL) != pdPASS) {
        s_tts_playing = false;
        snprintf(j->msg, sizeof j->msg, "内存不足");
        tts_ui(j);
    }
}
void hal_tts_stop(void) { s_tts_stop = true; }
bool hal_tts_playing(void) { return s_tts_playing; }

/* ================= OTA（元数据：板型、版本、大小、SHA256、ECDSA 签名；回滚已开启） ================= */
extern const char ota_pub_pem_start[] asm("_binary_ota_pub_pem_start");
extern const char ota_pub_pem_end[] asm("_binary_ota_pub_pem_end");
static bool ota_sig_ok(const ota_meta_t *m)
{
    char msg[200]; snprintf(msg, sizeof msg, "%s|%s|%u|%s", m->board, m->version, (unsigned)m->size, m->sha256);
    uint8_t hash[32]; mbedtls_sha256((const unsigned char *)msg, strlen(msg), hash, 0);
    uint8_t sig[160]; int sl = b64_decode(m->sig, sig, sizeof sig);
    if (sl <= 0) return false;
    mbedtls_pk_context pk; mbedtls_pk_init(&pk);
    bool ok = mbedtls_pk_parse_public_key(&pk, (const unsigned char *)ota_pub_pem_start, ota_pub_pem_end - ota_pub_pem_start) == 0 &&
              mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, 32, sig, sl) == 0;
    mbedtls_pk_free(&pk);
    return ok;
}
typedef struct { hal_ota_cb_t cb; void *ud; int stage, pct; char msg[96]; } ota_post_t;
static void ota_ui(void *p) { ota_post_t *o = (ota_post_t *)p; if (o->cb) o->cb(o->stage, o->pct, o->msg, o->ud); free(o); }
static void ota_post(hal_ota_cb_t cb, void *ud, int st, int pct, const char *msg)
{
    ota_post_t *o=calloc(1,sizeof *o);
    if (!o) {
        if (st!=1 && cb && bsp_display_lock(UINT32_MAX)) {
            cb(st,pct,msg,ud);
            bsp_display_unlock();
        }
        return;
    }
    o->cb = cb; o->ud = ud; o->stage = st; o->pct = pct; snprintf(o->msg, sizeof o->msg, "%s", msg ? msg : ""); if (!hal_ui_post_result(ota_ui,o)) free(o);
}
/* ---- r4.2 设备拉取（正式 OTA，docs/OTA.md）：清单 v2 → 板型 / 分区表 / 防降级 / 仅 HTTPS → 正式 RSA-3072 或开发 ECDSA 验签
 *      → 下载边写边算 SHA-256（超长立即停）→ 长度与哈希核对 → esp_ota_end 镜像校验 → 切换启动分区 → 重启；新版本健康确认失败自动回滚 ---- */
#include "kota.h"
extern const char ota_rel_pem_start[] asm("_binary_ota_pub_release_pem_start");
extern const char ota_rel_pem_end[] asm("_binary_ota_pub_release_pem_end");
static kota_manifest_t *s_km; static bool s_km_ok; static int s_km_key;
const char *hal_ptab_id(void)
{
    kota_part_t P[12]; int n = 0;
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
    for (; it && n < 12; it = esp_partition_next(it)) { const esp_partition_t *p = esp_partition_get(it); P[n++] = (kota_part_t){p->label, p->address, p->size}; }
    if (it) esp_partition_iterator_release(it);
    return kota_ptab_id(P, n);
}
typedef struct {hal_ota_cb_t cb; void *ud; uint32_t seq; char url[160];} ota_check_t;
static uint32_t check_seq;
static char checked_url[160];
void hal_ota_invalidate(void)
{
    if (++check_seq==0) check_seq=1;
    s_km_ok=false; s_km_key=0; checked_url[0]=0;
}
uint32_t hal_ota_ticket(void)
{
    return s_km_ok && s_km && !strcmp(checked_url,kapi_ota_url()) ? check_seq : 0;
}
static void ota_meta_got(int st, const char *body, size_t len, void *ud)
{
    ota_check_t *x=ud;
    hal_ota_cb_t cb=x->cb;
    void *uud=x->ud;
    (void)len;
    if (x->seq!=check_seq || strcmp(x->url,kapi_ota_url())) {
        free(x); cb(-1,0,"旧检查已取消",uud); return;
    }
    memcpy(checked_url,x->url,sizeof checked_url);
    free(x);
    if (st != 200 || !body) {
        char m[96];
        if (st == 404 || st == 401 || st == 403) snprintf(m, sizeof m, "更新源不可读（HTTP %d）：私有仓库设备无法匿名读取", st);
        else if (st==-3 || st==-4) snprintf(m,sizeof m,"%s",st==-3?"可用内存不足":"更新源访问超时");
        else snprintf(m, sizeof m, "%s", st == -2 ? "更新信息过大" : "无法获取更新信息（网络）");
        cb(-1, 0, m, uud); return;
    }
    if (!s_km) s_km = (kota_manifest_t *)calloc(1, sizeof *s_km);
    if (!s_km || !kota_parse(body, s_km)) { cb(-1, 0, "更新信息格式错误", uud); return; }
    const esp_partition_t *nx = esp_ota_get_next_update_partition(NULL);
    bool none = false;
    const char *e = kota_check(s_km, KOBI_BOARD_ID, KOBI_FW_VERSION, KOBI_SECURE_VERSION, hal_ptab_id(), nx ? nx->size : 0, false, &none);
    if (e) { cb(none ? 0 : -1, 0, e, uud); return; }   /* stage 0 + pct 0 = 无更新；pct 100 = 发现新版本 */
    int k = kota_verify(s_km, ota_rel_pem_start, ota_rel_pem_end - ota_rel_pem_start, ota_pub_pem_start, ota_pub_pem_end - ota_pub_pem_start);
#ifdef CONFIG_KOBI_OTA_PULL_RELEASE_ONLY
    const char *pe = kota_key_policy(k, true);
#else
    const char *pe = kota_key_policy(k, false);   /* r4.3 默认仍双认（开发板测试需要），见 docs/OTA.md §5 */
#endif
    if (pe) { cb(-1, 0, pe, uud); return; }
    s_km_ok = true; s_km_key = k;
    char m[96]; snprintf(m, sizeof m, "发现新版本 %s（%.1f MB）%s", s_km->version, s_km->size / 1048576.0, k == KOTA_KEY_DEV ? " · 开发签名" : "");
    cb(0, 100, m, uud);
}
void hal_ota_check_async(const char *url, hal_ota_cb_t cb, void *ud)
{
    hal_ota_invalidate();
    if (!url || !*url) { cb(-1, 0, "未设置更新地址", ud); return; }
    if (strncmp(url, "https://", 8)) { cb(-1, 0, "更新地址必须是 https://", ud); return; }
    ota_check_t *x=calloc(1,sizeof *x);
    if (!x) {cb(-1,0,"内存不足",ud);return;}
    x->seq=check_seq; x->cb=cb; x->ud=ud;
    snprintf(x->url,sizeof x->url,"%s",url);
    hal_http_get_async(url, ota_meta_got, x);
}
int hal_ota_checked(char *ver, size_t vn, uint32_t *size, int *key)
{
    if (!hal_ota_ticket()) return 0;
    if (ver) snprintf(ver, vn, "%s", s_km->version); if (size) *size = s_km->size; if (key) *key = s_km_key;
    return 1;
}
/* A new check can replace the UI's manifest while a download is in flight. */
typedef struct { hal_ota_cb_t cb; void *ud; kota_manifest_t manifest; } ota_job_t;
static _Atomic bool s_ota_busy;
static bool s_push_on;
static void ota_task(void *p)
{
    ota_job_t *j = (ota_job_t *)p;
    const char *err = NULL; char detail[96] = "";
    const esp_partition_t *nx = esp_ota_get_next_update_partition(NULL);
    esp_ota_handle_t oh = 0; bool begun = false; kota_dl_t dl = {0};
    esp_http_client_config_t c = {.url = j->manifest.url, .timeout_ms = 15000, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 4096, .disable_auto_redirect = true};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    int code = 0;
    if (!nx) err = "没有可用的更新分区";
    else if (!h) err = "无法下载固件";
    else for (int hop = 0; hop < 5; hop++) {   /* 手动跟随跳转：每一跳都必须仍是 https:// */
        if (esp_http_client_open(h, 0) != ESP_OK) { err = "无法连接固件下载源；联网后可重试"; break; }
        if (esp_http_client_fetch_headers(h) < 0) { err = "下载地址无响应"; break; }
        code = esp_http_client_get_status_code(h);
        if (code != 301 && code != 302 && code != 303 && code != 307 && code != 308) break;
        if (esp_http_client_set_redirection(h) != ESP_OK) { err = "跳转地址无效"; break; }
        char u[16] = ""; esp_http_client_get_url(h, u, sizeof u);
        esp_http_client_close(h);
        if (strncmp(u, "https://", 8)) { err = "下载被跳转到非 HTTPS 地址，已拒绝"; break; }
        code = 0;
    }
    if (!err && code != 200) { snprintf(detail, sizeof detail, "固件下载源返回 HTTP %d；未切换启动分区", code); err = detail; }
    if (!err && (err = kota_dl_begin(&dl, &j->manifest)) == NULL) {
        if (esp_ota_begin(nx, OTA_WITH_SEQUENTIAL_WRITES, &oh) != ESP_OK) err = "无法写入更新分区";
        else {
            begun = true;
            char *buf = (char *)malloc(4096); int last = -1, n = 0;
            if (!buf) err = "内存不足";
            while (!err && (n = esp_http_client_read(h, buf, 4096)) > 0) {
                if ((err = kota_dl_feed(&dl, buf, (size_t)n)) != NULL) break;
                if (esp_ota_write(oh, buf, n) != ESP_OK) { err = "写入失败"; break; }
                int pct = (int)((uint64_t)dl.got * 100 / dl.want);
                if (pct != last && pct % 2 == 0) { last = pct; ota_post(j->cb, j->ud, 1, pct, "下载中"); }
            }
            free(buf);
            if (!err && (n < 0 || dl.got < dl.want)) err = "下载中断，旧固件未更改；恢复网络后可重试";
            const char *e2 = kota_dl_end(&dl);   /* 长度 + SHA-256 */
            if (!err) err = e2;
            if (!err) { begun = false; if (esp_ota_end(oh) != ESP_OK) err = "镜像校验失败"; }
            if (!err) {   /* 新镜像的应用描述必须与清单版本一致 */
                esp_app_desc_t ad;
                if (esp_ota_get_partition_description(nx, &ad) != ESP_OK || strcmp(ad.version, j->manifest.version)) err = "镜像版本与清单不符";
            }
            if (!err && esp_ota_set_boot_partition(nx) != ESP_OK) err = "无法切换启动分区";
        }
    }
    kota_dl_abort(&dl);
    if (begun) esp_ota_abort(oh);
    if (h) { esp_http_client_close(h); esp_http_client_cleanup(h); }
    if (err) { s_ota_busy = false; ota_post(j->cb, j->ud, -1, 0, err); }
    else { ota_post(j->cb, j->ud, 2, 100, "安装完成，即将重启；新版本运行正常后才会确认"); vTaskDelay(pdMS_TO_TICKS(2500)); esp_restart(); }
    free(j);
    vTaskDelete(NULL);
}
void hal_ota_install_async(hal_ota_cb_t cb, void *ud)
{
    if (!hal_ota_ticket()) { cb(-1, 0, "请先检查更新", ud); return; }
    if (s_ota_busy || s_push_on) { cb(-1, 0, "正在升级", ud); return; }
    ota_job_t *j = (ota_job_t *)calloc(1, sizeof *j); if (!j) { cb(-1, 0, "内存不足", ud); return; }
    j->manifest = *s_km;
    j->cb = cb; j->ud = ud; s_ota_busy = true;
    if (xTaskCreate(ota_task, "ota", 8192, j, 5, NULL) != pdPASS) { s_ota_busy = false; free(j); cb(-1, 0, "无法启动升级任务", ud); }
}
int hal_ota_state(void)
{
    esp_ota_img_states_t st;
    const esp_partition_t *r=esp_ota_get_running_partition();
    if (!r) return -1;
    if (r->subtype==ESP_PARTITION_SUBTYPE_APP_FACTORY) return 0;
    esp_err_t err=esp_ota_get_state_partition(r,&st);
    if (err==ESP_OK) {
        if (st==ESP_OTA_IMG_PENDING_VERIFY || st==ESP_OTA_IMG_NEW) return 1;
        if (st==ESP_OTA_IMG_VALID || st==ESP_OTA_IMG_UNDEFINED) return 0;
        return -1;
    }
    /* USB bootstrap has no selected OTA record. Only accept a positively blank pair. */
    const esp_partition_t *p=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_OTA,NULL);
    if (err!=ESP_ERR_NOT_FOUND || !p || p->size<8192 || r->subtype!=ESP_PARTITION_SUBTYPE_APP_OTA_0) return -1;
    for (int slot=0;slot<2;slot++) {
        uint32_t record[8];
        if (esp_partition_read(p,slot*4096,record,sizeof record)!=ESP_OK) return -1;
        for (int j=0;j<8;j++) if (record[j]!=UINT32_MAX) return -1;
    }
    return 0;
}
bool hal_ota_mark_valid(void)
{
    esp_ota_img_states_t st;
    const esp_partition_t *r=esp_ota_get_running_partition();
    return r && esp_ota_mark_app_valid_cancel_rollback()==ESP_OK &&
        esp_ota_get_state_partition(r,&st)==ESP_OK && st==ESP_OTA_IMG_VALID;
}
bool hal_ota_pending_verify(void) {return hal_ota_state()==1;}

/* ================= HTTP 服务：设备管理协议 v1（/api/v1，常开，令牌鉴权）+ r3 配网/网页管理（限时 + 配对码） ================= */
#include "kapi.h"
#include "mdns.h"
static httpd_handle_t s_httpd; static hal_web_req_t s_web_handler; static char s_code[8]; static bool s_softap;
static esp_timer_handle_t s_web_tmr; static esp_netif_t *s_ap_netif; static char s_ap_pass[12];
/* ---- r4.1：跨线程调用的生命周期（评审 §1「网络任务超时后界面任务继续使用已失效数据」、§4「read_body / api_any 总时限」）----
 * 一次调用 = 一个 kjob（输入、输出、信号量都归它），用 kobi_r41 的 kcall 引用计数包起来：HTTP 任务一份、UI 线程一份，谁最后放手谁释放。
 * HTTP 侧等超时 → kcall_cancel：还在排队的任务 UI 线程直接跳过（不会在 App 已收到 504 之后又悄悄改数据）；
 * 已经在做的让它做完，负载由引用计数保活，不会写到 HTTP 任务已经退出的栈上。投递失败、正常完成、超时晚完成都只释放一次（tests/test_r41.c 覆盖）。 */
#include "kobi_r41.h"
typedef struct kjob {
    SemaphoreHandle_t done;
    void (*run)(struct kjob *);                /* 在 UI 线程执行 */
    /* /api/v1 */
    kapi_req_t rq; kapi_resp_t rs;
    char path[160], query[160], auth[96], conf[24], proto[8];
    char *body; size_t blen;
    /* r3 网页管理 */
    const char *method; char *resp; const char *ctype; int status;
    /* WebSocket 事件收集 */
    char *ev[16]; int nev; uint32_t from, upto, revoked;
} kjob_t;
static void kjob_free(void *p)
{
    kjob_t *j = (kjob_t *)p;
    free(j->body); free(j->rs.body); free(j->resp);
    for (int i = 0; i < j->nev; i++) free(j->ev[i]);
    if (j->done) vSemaphoreDelete(j->done);
    free(j);
}
static kcall_t *kjob_new(kjob_t **out)
{
    kjob_t *j = (kjob_t *)calloc(1, sizeof *j); if (!j) return NULL;
    j->done = xSemaphoreCreateBinary(); if (!j->done) { free(j); return NULL; }
    kcall_t *c = kcall_new(j, kjob_free); if (!c) { kjob_free(j); return NULL; }
    *out = j; return c;
}
static void kjob_ui(void *p)
{
    kcall_t *c = (kcall_t *)p; kjob_t *j = (kjob_t *)kcall_payload(c);
    if (kcall_begin(c)) { j->run(j); kcall_finish(c); xSemaphoreGive(j->done); }   /* 已取消（HTTP 侧超时放弃）就不做 */
    kcall_release(c);
}
/* 投递并等待。true = UI 已完成、结果可读；false = 投递失败或超时（已取消）。之后调用方都要 kcall_release 一次 */
static bool kjob_post_wait(kcall_t *c, int ms)
{
    kjob_t *j = (kjob_t *)kcall_payload(c);
    if (!hal_ui_post(kjob_ui, c)) { kcall_release(c); return false; }   /* UI 那份引用随投递失败放掉 */
    if (xSemaphoreTake(j->done, pdMS_TO_TICKS(ms)) == pdTRUE) return true;
    kcall_cancel(c);
    return kcall_done(c);                       /* 取消与完成恰好同时：以完成为准 */
}
static const char *mname(int m) { return m == HTTP_POST ? "POST" : m == HTTP_DELETE ? "DELETE" : m == HTTP_PUT ? "PUT" : m == HTTP_PATCH ? "PATCH" : "GET"; }
/* 读请求体：总时限 15 秒、连续读超时最多 3 次（httpd recv_wait_timeout = 5 秒）—— kr_read_body（tests/test_r41.c 覆盖）。
 * 超时 / 断开返回 NULL，调用方返回 ESP_FAIL 让 httpd 关闭连接（408 不保证送达）。正文放 PSRAM。 */
#define BODY_DEADLINE_MS 15000
static int body_recv(void *ctx, char *b, size_t n) { int k = httpd_req_recv((httpd_req_t *)ctx, b, n); return k == HTTPD_SOCK_ERR_TIMEOUT ? KR_TIMEOUT : k; }
static uint32_t body_now(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static char *read_body(httpd_req_t *r, size_t *len)
{
    *len = 0; if (r->content_len <= 0) return NULL;
    char *body = (char *)heap_caps_malloc(r->content_len + 1, MALLOC_CAP_SPIRAM); if (!body) body = (char *)malloc(r->content_len + 1);
    if (!body) return NULL;
    int got = kr_read_body(body_recv, r, body_now, body, r->content_len, BODY_DEADLINE_MS, 3);
    if (got < 0) { if (got == -2) ESP_LOGW(TAG, "请求体读取超时（总 15 秒），关闭连接"); free(body); return NULL; }
    body[got] = 0; *len = (size_t)got; return body;
}
static const char *st_text(int st)
{
    switch (st) { case 200: return "200 OK"; case 201: return "201 Created"; case 202: return "202 Accepted"; case 400: return "400 Bad Request"; case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden"; case 404: return "404 Not Found"; case 405: return "405 Method Not Allowed"; case 408: return "408 Request Timeout"; case 409: return "409 Conflict";
    case 410: return "410 Gone"; case 413: return "413 Payload Too Large"; case 423: return "423 Locked"; case 428: return "428 Precondition Required"; case 429: return "429 Too Many Requests";
    case 503: return "503 Service Unavailable"; case 504: return "504 Gateway Timeout"; case 507: return "507 Insufficient Storage"; default: return "500 Internal Server Error"; }
}
static void api_run(kjob_t *j) { kapi_handle(&j->rq, &j->rs); }
static esp_err_t api_any(httpd_req_t *r)
{
    if (r->content_len > KAPI_BODY_MAX) { httpd_resp_set_status(r, "413 Payload Too Large"); httpd_resp_set_type(r, "application/json"); httpd_resp_sendstr(r, "{\"error\":{\"code\":\"too_large\",\"message\":\"请求体超过 512 KiB\"}}"); return ESP_OK; }
    static const char wardrobe[] = "/api/v1/wardrobe";
    size_t pre = sizeof wardrobe - 1;
    if (r->content_len > KW_BODY_MAX && !strncmp(r->uri, wardrobe, pre)
        && (r->uri[pre] == 0 || r->uri[pre] == '/' || r->uri[pre] == '?')) {
        httpd_resp_set_status(r, "413 Payload Too Large"); httpd_resp_set_type(r, "application/json");
        httpd_resp_sendstr(r, "{\"error\":{\"code\":\"too_large\",\"message\":\"Wardrobe request too large\"}}"); return ESP_OK;
    }
    kjob_t *j; kcall_t *c = kjob_new(&j);
    if (!c) { httpd_resp_set_status(r, "503 Service Unavailable"); httpd_resp_set_type(r, "application/json"); httpd_resp_sendstr(r, "{\"error\":{\"code\":\"busy\",\"message\":\"设备内存不足\"}}"); return ESP_OK; }
    snprintf(j->path, sizeof j->path, "%s", r->uri); char *qm = strchr(j->path, '?');
    if (qm) { *qm = 0; snprintf(j->query, sizeof j->query, "%s", qm + 1); }
    httpd_req_get_hdr_value_str(r, "Authorization", j->auth, sizeof j->auth); httpd_req_get_hdr_value_str(r, "X-Kobi-Confirm", j->conf, sizeof j->conf);
    httpd_req_get_hdr_value_str(r, "X-Kobi-Proto", j->proto, sizeof j->proto);
    j->body = read_body(r, &j->blen);
    if (r->content_len > 0 && !j->body) { kcall_release(c); kcall_release(c); return ESP_FAIL; }   /* 读超时 / 断开：关连接（两份引用都放掉） */
    j->rq = (kapi_req_t){mname(r->method), j->path, qm ? j->query : NULL, j->body, j->blen, j->auth[0] ? j->auth : NULL, j->conf[0] ? j->conf : NULL, j->proto[0] ? j->proto : NULL};
    j->run = api_run;
    bool ok;
    if (kapi_path_offthread(j->path)) { api_run(j); kcall_release(c); ok = true; }   /* 天气搜索：要联网，在 HTTP 任务里做，不卡 UI */
    else ok = kjob_post_wait(c, 10000);
    if (!ok) {
        httpd_resp_set_status(r, "504 Gateway Timeout"); httpd_resp_set_type(r, "application/json");
        httpd_resp_sendstr(r, "{\"error\":{\"code\":\"timeout\",\"message\":\"设备没有响应，本次请求未执行\"}}");
        kcall_release(c); return ESP_OK;
    }
    httpd_resp_set_status(r, st_text(j->rs.status));
    httpd_resp_set_type(r, j->rs.ctype ? j->rs.ctype : "application/json");
    if (j->rs.xsize[0]) httpd_resp_set_hdr(r, "X-Kobi-Size", j->rs.xsize);
    /* r4.3：额外响应头（每行 "Name: value\n"），原地切开；j->rs 在发送完之前一直有效 */
    for (char *ln = j->rs.xh, *nl; *ln; ln = nl + 1) {
        nl = strchr(ln, '\n'); if (!nl) break; *nl = 0;
        char *c = strstr(ln, ": "); if (c) { *c = 0; httpd_resp_set_hdr(r, ln, c + 2); }
    }
    httpd_resp_send(r, j->rs.body ? j->rs.body : "", j->rs.len);
    kcall_release(c);
    return ESP_OK;
}
/* ---- WebSocket 事件通道（最多 2 条）----
 * r4.1：hello 带 boot 与 pairWindow；每 20 秒 ping；发送超时 3 秒（httpd send_wait_timeout）即关闭该连接；
 * 每条连接记下握手用的令牌，撤销（DELETE /pair、/clients/{id}）后 1 秒内由设备关闭。 */
#define WSN 2
static int s_ws_fd[WSN] = {-1, -1}; static char s_ws_tok[WSN][96]; static uint32_t s_ws_seq;
static void ws_close_slot(int i) { if (s_ws_fd[i] >= 0 && s_httpd) httpd_sess_trigger_close(s_httpd, s_ws_fd[i]); s_ws_fd[i] = -1; memset(s_ws_tok[i], 0, sizeof s_ws_tok[i]); }
static esp_err_t ws_handler(httpd_req_t *r)
{
    if (r->method == HTTP_GET) {
        char q[160] = "", tok[80] = "", auth[96] = "";
        httpd_req_get_url_query_str(r, q, sizeof q); httpd_query_key_value(q, "token", tok, sizeof tok);   /* ?token= 只在 /ws 接受（旧 App） */
        httpd_req_get_hdr_value_str(r, "Authorization", auth, sizeof auth);
        const char *cred = auth[0] ? auth : tok;
        if (!kapi_token_ok(cred)) { httpd_sess_trigger_close(r->handle, httpd_req_to_sockfd(r)); return ESP_FAIL; }
        int fd = httpd_req_to_sockfd(r), slot = -1;
        for (int i = 0; i < WSN; i++) if (s_ws_fd[i] < 0 || httpd_ws_get_fd_info(r->handle, s_ws_fd[i]) != HTTPD_WS_CLIENT_WEBSOCKET) { slot = i; break; }
        if (slot < 0) { httpd_sess_trigger_close(r->handle, fd); return ESP_FAIL; }
        s_ws_fd[slot] = fd; snprintf(s_ws_tok[slot], sizeof s_ws_tok[slot], "%s", cred);
        char hello[160]; int left = kapi_pair_window_left();
        char exp[12]; if (left < 0) snprintf(exp, sizeof exp, "null"); else snprintf(exp, sizeof exp, "%d", left);
        snprintf(hello, sizeof hello, "{\"type\":\"hello\",\"seq\":%u,\"boot\":\"%s\",\"pairWindow\":{\"open\":%s,\"expiresIn\":%s}}",
                 (unsigned)kapi_seq(), kapi_boot_id(), kapi_pair_window_is_open() ? "true" : "false", exp);
        httpd_ws_frame_t f = {.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)hello, .len = strlen(hello), .final = true};
        httpd_ws_send_frame(r, &f);
        if (!s_ws_seq) s_ws_seq = kapi_seq();
        return ESP_OK;
    }
    httpd_ws_frame_t f = {0}; if (httpd_ws_recv_frame(r, &f, 0) != ESP_OK) return ESP_FAIL;
    if (f.len && f.len < 512) { uint8_t buf[512]; f.payload = buf; httpd_ws_recv_frame(r, &f, f.len); }
    return ESP_OK;
}
/* UI 线程：取新事件、核对每条连接的令牌是否仍有效（kapi 状态只在 UI 线程读） */
static void ws_collect_run(kjob_t *c)
{
    uint32_t cur = kapi_seq(), from = c->from;
    if (cur < from) from = 0;                              /* 不会发生（同一次开机序号只增），保险 */
    if (cur > from + 16) from = cur - 16;
    for (uint32_t q = from + 1; q <= cur && c->nev < 16; q++) { const char *e = kapi_event_at(q); if (e) { char *d = strdup(e); if (d) c->ev[c->nev++] = d; } }
    c->upto = cur;
    for (int i = 0; i < WSN; i++) if (s_ws_fd[i] >= 0 && !kapi_token_ok(s_ws_tok[i])) c->revoked |= 1u << i;   /* 已撤销 */
}
static void ws_send_all(const char *txt)
{
    for (int i = 0; i < WSN; i++) {
        if (s_ws_fd[i] < 0) continue;
        if (httpd_ws_get_fd_info(s_httpd, s_ws_fd[i]) != HTTPD_WS_CLIENT_WEBSOCKET) { s_ws_fd[i] = -1; continue; }
        httpd_ws_frame_t f = {.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)txt, .len = strlen(txt), .final = true};
        if (httpd_ws_send_frame_async(s_httpd, s_ws_fd[i], &f) != ESP_OK) ws_close_slot(i);   /* 发送失败 / 超时 3 秒：关闭，不拖累其他连接 */
    }
}
static void ws_task(void *a)
{
    (void)a; int64_t last_ping = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        bool any = false; for (int i = 0; i < WSN; i++) if (s_ws_fd[i] >= 0) any = true;
        if (!any || !s_httpd) { s_ws_seq = 0; continue; }
        kjob_t *j; kcall_t *c = kjob_new(&j); if (!c) continue;
        j->from = s_ws_seq; j->run = ws_collect_run;
        if (!kjob_post_wait(c, 2000)) { kcall_release(c); vTaskDelay(pdMS_TO_TICKS(1000)); continue; }   /* UI 忙：下一轮再取 */
        s_ws_seq = j->upto;
        for (int i = 0; i < WSN; i++) if (j->revoked & (1u << i)) { ESP_LOGW(TAG, "WebSocket 令牌已撤销，关闭连接"); ws_close_slot(i); }
        for (int k = 0; k < j->nev; k++) ws_send_all(j->ev[k]);
        int64_t now = esp_timer_get_time();
        if (now - last_ping > 20 * 1000000LL) { last_ping = now; char pg[48]; snprintf(pg, sizeof pg, "{\"type\":\"ping\",\"seq\":%u}", (unsigned)j->upto); ws_send_all(pg); }
        kcall_release(c);
    }
}
/* ---- r3 配网/网页管理：非 /api/v1 路径，只在窗口期内、带 X-Kobi-Code ----
 * r4.1：管理码错 5 次即关闭窗口（需在机身重新打开）；窗口到期后码失效（hal_web_stop 清空）。 */
static int s_code_fail;
static void web_run(kjob_t *c)
{
    if (s_web_handler) s_web_handler(c->method, c->path, c->body, &c->resp, &c->ctype, &c->status);
    else { c->status = 404; c->resp = strdup("{\"err\":\"网页管理未开启\"}"); }
}
static void web_lock_ui(void *a) { (void)a; hal_web_stop(); extern void kui_toast(const char *); kui_toast("管理码错误次数过多，网页管理已关闭"); }
static esp_err_t web_any(httpd_req_t *r)
{
    if (!strncmp(r->uri, "/api/v1/", 8)) return api_any(r);
    if (!s_web_handler) { httpd_resp_set_status(r, "404 Not Found"); httpd_resp_sendstr(r, "{\"err\":\"网页管理未开启\"}"); return ESP_OK; }
    char code[16] = "";
    bool open_path = !strcmp(r->uri, "/") || !strncmp(r->uri, "/?", 2) || !strcmp(r->uri, "/favicon.ico");
    if (!open_path && (httpd_req_get_hdr_value_str(r, "X-Kobi-Code", code, sizeof code) != ESP_OK || !s_code[0] || strcmp(code, s_code))) {
        if (++s_code_fail >= 5) { s_code_fail = 0; s_code[0] = 0; hal_ui_post(web_lock_ui, NULL);
            httpd_resp_set_status(r, "423 Locked"); httpd_resp_sendstr(r, "{\"err\":\"错误次数过多，网页管理已关闭，请在设备上重新打开\"}"); return ESP_OK; }
        httpd_resp_set_status(r, "403 Forbidden"); httpd_resp_sendstr(r, "{\"err\":\"配对码不正确\"}"); return ESP_OK;
    }
    if (!open_path) s_code_fail = 0;
    if (r->content_len > 512 * 1024) { httpd_resp_set_status(r, "413 Payload Too Large"); httpd_resp_sendstr(r, "{\"err\":\"内容过大\"}"); return ESP_OK; }
    kjob_t *j; kcall_t *c = kjob_new(&j); if (!c) { httpd_resp_set_status(r, "503 Service Unavailable"); httpd_resp_sendstr(r, "{\"err\":\"设备内存不足\"}"); return ESP_OK; }
    snprintf(j->path, sizeof j->path, "%s", r->uri); j->method = mname(r->method); j->ctype = "application/json"; j->status = 200; j->run = web_run;
    j->body = read_body(r, &j->blen);
    if (r->content_len > 0 && !j->body) { kcall_release(c); kcall_release(c); return ESP_FAIL; }
    bool ok = kjob_post_wait(c, 60000);   /* 需要在设备上确认的请求最多等 60 秒 */
    if (!ok) { httpd_resp_set_status(r, "504 Gateway Timeout"); httpd_resp_sendstr(r, "{\"err\":\"设备没有响应\"}"); kcall_release(c); return ESP_OK; }
    char st[24]; snprintf(st, sizeof st, "%d %s", j->status, j->status == 200 ? "OK" : "Error");
    httpd_resp_set_status(r, st);
    httpd_resp_set_type(r, j->ctype ? j->ctype : "application/json");
    httpd_resp_send(r, j->resp ? j->resp : "", j->resp ? HTTPD_RESP_USE_STRLEN : 0);
    kcall_release(c);
    return ESP_OK;
}
static bool srv_ensure(void)
{
    if (s_httpd) return true;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.uri_match_fn = httpd_uri_match_wildcard; cfg.stack_size = 10240; cfg.max_uri_handlers = 8; cfg.max_open_sockets = 5; cfg.lru_purge_enable = true;
    cfg.send_wait_timeout = 3; cfg.recv_wait_timeout = 5;   /* r4.1：WebSocket 发送 3 秒超时即关闭；单次读 5 秒（总时限见 read_body） */
    if (httpd_start(&s_httpd, &cfg) != ESP_OK) { s_httpd = NULL; return false; }
    httpd_uri_t ws = {.uri = "/api/v1/ws", .method = HTTP_GET, .handler = ws_handler, .is_websocket = true};
    httpd_register_uri_handler(s_httpd, &ws);
    static const httpd_method_t MS[] = {HTTP_GET, HTTP_POST, HTTP_DELETE, HTTP_PUT, HTTP_PATCH};
    for (int i = 0; i < 5; i++) { httpd_uri_t u = {.uri = "/*", .method = MS[i], .handler = web_any}; httpd_register_uri_handler(s_httpd, &u); }
    static bool task; if (!task) { task = true; xTaskCreate(ws_task, "kapi_ws", 4096, NULL, 4, NULL); }
    return true;
}
static bool s_mdns_on, s_mdns_paired, s_mdns_pw;
void hal_mdns_set_paired(bool paired)
{
    if (paired == s_mdns_paired) return;
    s_mdns_paired = paired;
    if (s_mdns_on) mdns_service_txt_item_set("_kobi", "_tcp", "paired", paired ? "1" : "0");
}
/* r4.1：TXT pw=0|1（配对窗口），App 据此提示「去机身打开配对新手机」 */
void hal_mdns_set_pair_window(bool open)
{
    if (open == s_mdns_pw) return;
    s_mdns_pw = open;
    if (s_mdns_on) mdns_service_txt_item_set("_kobi", "_tcp", "pw", open ? "1" : "0");
}
static void mdns_up(void)
{
    if (s_mdns_on) return;
    if (mdns_init() != ESP_OK) return;
    s_mdns_on = true;
    uint8_t mac[6]; esp_wifi_get_mac(WIFI_IF_STA, mac);
    char host[24], inst[40]; snprintf(host, sizeof host, "kobi-%02x%02x", mac[4], mac[5]);
    extern kobi_settings_t g_set; snprintf(inst, sizeof inst, "%s-%02X%02X", g_set.kobi_name, mac[4], mac[5]);
    mdns_hostname_set(host); mdns_instance_name_set(inst);
    char sn[8]; snprintf(sn, sizeof sn, "%02X%02X%02X", mac[3], mac[4], mac[5]);
    char id[12]; snprintf(id, sizeof id, "KB-%s", sn);   /* r4.1：= hello.deviceId（kapi_dev info() 同样取 MAC 后三字节），App 按 ID 重新发现 */
    mdns_txt_item_t txt[] = {{"proto", "1"}, {"fw", KOBI_FW_VERSION}, {"sn", sn}, {"paired", s_mdns_paired ? "1" : "0"},
                             {"id", id}, {"pm", "1"}, {"pw", s_mdns_pw ? "1" : "0"}};
    mdns_service_add(inst, "_kobi", "_tcp", 80, txt, sizeof txt / sizeof txt[0]);
}
/* 连上 Wi-Fi 后：管理接口常开 */
static void api_up(void *a) { (void)a; srv_ensure(); mdns_up(); }
bool hal_api_running(void) { return s_httpd != NULL; }
/* r4.1：esp_random() 只有在 Wi-Fi / BT 射频开着（或 bootloader_random_enable）时才是真随机。配对只在联网时发生，
 * 这里核实 Wi-Fi 已启动（STA / AP 任一模式），否则拒绝配对（503 no_entropy）。 */
bool hal_rng_ok(void) { wifi_mode_t m = WIFI_MODE_NULL; return esp_wifi_get_mode(&m) == ESP_OK && m != WIFI_MODE_NULL; }
const char *hal_softap_pass(void) { return s_softap ? s_ap_pass : ""; }
static void web_expire(void *a) { (void)a; hal_web_stop(); }
bool hal_web_start(bool softap, int minutes, const char *pair_code, hal_web_req_t handler)
{
    hal_web_stop();
    s_web_handler = handler; snprintf(s_code, sizeof s_code, "%s", pair_code); s_code_fail = 0;
    s_softap = softap;
    if (softap) {
        wifi_start();
        if (!s_wifi_started) { ESP_LOGE(TAG, "配网热点：Wi-Fi 驱动未就绪"); s_softap = false; return false; }
        s_prov_hold = true;
        if (!s_ap_netif) s_ap_netif = esp_netif_create_default_wifi_ap();
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        uint8_t mac[6]; esp_wifi_get_mac(WIFI_IF_STA, mac);
        wifi_config_t ac = {0};
        snprintf((char *)ac.ap.ssid, sizeof ac.ap.ssid, "Kobi-%02X%02X", mac[4], mac[5]);
        /* r4.0：热点改为 WPA2-PSK，8 位数字密码每次重新生成，只显示在屏幕上 */
        snprintf(s_ap_pass, sizeof s_ap_pass, "%08lu", (unsigned long)(esp_random() % 100000000UL));
        snprintf((char *)ac.ap.password, sizeof ac.ap.password, "%s", s_ap_pass);
        ac.ap.ssid_len = strlen((char *)ac.ap.ssid); ac.ap.channel = 6; ac.ap.max_connection = 2; ac.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ac.ap.pmf_cfg.capable = true;
        if (esp_wifi_set_config(WIFI_IF_AP, &ac) != ESP_OK) return false;
    }
    if (!srv_ensure()) return false;
    if (!s_web_tmr) { esp_timer_create_args_t ta = {.callback = web_expire, .name = "web"}; esp_timer_create(&ta, &s_web_tmr); }
    esp_timer_stop(s_web_tmr); esp_timer_start_once(s_web_tmr, (uint64_t)minutes * 60 * 1000000ULL);
    return true;
}
void hal_web_stop(void)
{
    s_web_handler = NULL;   /* 管理接口服务器常开，只关网页管理窗口 */
    if (s_web_tmr) esp_timer_stop(s_web_tmr);
    if (s_softap) { esp_wifi_set_mode(WIFI_MODE_STA); s_softap = false; }
    s_prov_hold = false;
    s_code[0] = 0; memset(s_ap_pass, 0, sizeof s_ap_pass);
}
bool hal_web_running(char *addr, size_t cap)
{
    if (!s_httpd || !s_web_handler) return false;
    esp_netif_ip_info_t ip = {0};
    esp_netif_t *n = s_softap ? s_ap_netif : esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (n) esp_netif_get_ip_info(n, &ip);
    if (addr) snprintf(addr, cap, IPSTR, IP2STR(&ip.ip));
    return true;
}
void hal_ip_str(char *out, size_t cap)
{
    esp_netif_ip_info_t ip = {0}; esp_netif_t *n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (n) esp_netif_get_ip_info(n, &ip);
    snprintf(out, cap, IPSTR, IP2STR(&ip.ip));
}
int hal_wifi_rssi(void) { wifi_ap_record_t ap; return esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0; }

/* ---- 局域网 OTA 推送（/api/v1/ota/ 下的接口）：元数据验签 → 分块写入 → 核对哈希 → 切换启动分区 ---- */
static esp_ota_handle_t s_push_h; static const esp_partition_t *s_push_p; static mbedtls_sha256_context s_push_sha; static ota_meta_t s_push_meta;
const char *hal_ota_push_begin(const char *board, const char *ver, uint32_t size, const char *sha, const char *sig)
{
    if (s_ota_busy || s_push_on) return "正在升级";
    memset(&s_push_meta, 0, sizeof s_push_meta);
    snprintf(s_push_meta.board, sizeof s_push_meta.board, "%s", board); snprintf(s_push_meta.version, sizeof s_push_meta.version, "%s", ver);
    s_push_meta.size = size; snprintf(s_push_meta.sha256, sizeof s_push_meta.sha256, "%s", sha); snprintf(s_push_meta.sig, sizeof s_push_meta.sig, "%s", sig);
    s_push_p = esp_ota_get_next_update_partition(NULL);
    if (!s_push_p) return "没有可用的 OTA 分区";
    const char *e = ota_push_check(&s_push_meta, KOBI_BOARD_ID, KOBI_FW_VERSION, s_push_p->size); if (e) return e;
    if (!ota_sig_ok(&s_push_meta)) return "签名校验失败，已拒绝";
    if (esp_ota_begin(s_push_p, OTA_WITH_SEQUENTIAL_WRITES, &s_push_h) != ESP_OK) return "无法开始写入";   /* r4.1：边写边擦（原来先擦 9.5 MB，要在 UI 线程卡十几秒） */
    mbedtls_sha256_init(&s_push_sha); mbedtls_sha256_starts(&s_push_sha, 0); s_push_on = true;
    return NULL;
}
const char *hal_ota_push_write(const void *d, size_t n)
{
    if (!s_push_on) return "没有进行中的 OTA";
    if (esp_ota_write(s_push_h, d, n) != ESP_OK) { hal_ota_push_abort(); return "写入失败"; }
    mbedtls_sha256_update(&s_push_sha, d, n); return NULL;
}
static void push_reboot(void *a) { (void)a; vTaskDelay(pdMS_TO_TICKS(1000)); esp_restart(); }
const char *hal_ota_push_commit(void)
{
    if (!s_push_on) return "没有进行中的 OTA";
    s_push_on = false;
    uint8_t h[32], want[32]; mbedtls_sha256_finish(&s_push_sha, h); mbedtls_sha256_free(&s_push_sha);
    if (hex_decode(s_push_meta.sha256, want, 32) != 32 || memcmp(h, want, 32)) { esp_ota_abort(s_push_h); return "固件哈希不符"; }
    if (esp_ota_end(s_push_h) != ESP_OK) return "镜像校验失败";
    if (esp_ota_set_boot_partition(s_push_p) != ESP_OK) return "无法切换启动分区";
    s_ota_busy=true;
    if (xTaskCreate(push_reboot,"otarb",2048,NULL,5,NULL)!=pdPASS)
        ESP_LOGE(TAG,"OTA installed, manual reboot required");
    return NULL;
}
void hal_ota_push_abort(void) { if (s_push_on) { esp_ota_abort(s_push_h); mbedtls_sha256_free(&s_push_sha); s_push_on = false; } }

/* Internal stack: the weather job also accesses the flash-backed filesystem. */
typedef struct { void (*fn)(void *); void *arg; } weather_task_t;
static void weather_task(void *arg)
{
    weather_task_t job = *(weather_task_t *)arg;
    free(arg);
    job.fn(job.arg);
    vTaskDelete(NULL);
}
bool hal_weather_run(void (*work)(void *), void *arg)
{
    weather_task_t *j = malloc(sizeof *j);
    if (!j) return false;
    *j = (weather_task_t){work,arg};
    if (xTaskCreate(weather_task, "wx", 10240, j, 4, NULL) == pdPASS) return true;
    free(j); return false;
}
/* 同步 GET：城市搜索、天气任务 */
char *hal_http_get_sync(const char *url, int *status)
{
    esp_http_client_config_t c = {.url = url, .timeout_ms = 8000, .crt_bundle_attach = esp_crt_bundle_attach};
    esp_http_client_handle_t h = esp_http_client_init(&c); if (!h) return NULL;
    char *buf = NULL;
    if (esp_http_client_open(h, 0) == ESP_OK) {
        esp_http_client_fetch_headers(h); *status = esp_http_client_get_status_code(h);
        size_t cap = 32 * 1024, n = 0; buf = malloc(cap + 1);
        while (buf) { int k = esp_http_client_read(h, buf + n, cap - n); if (k <= 0) break; n += k; if (n >= cap) break; }
        if (buf) buf[n] = 0;
    }
    esp_http_client_close(h); esp_http_client_cleanup(h);
    return buf;
}

/* ================= r4.3.2 城市搜索：独立任务 + PSRAM 栈（HTTP 任务 10 KB 栈上直接做 TLS 有溢出风险） ================= */
#include "freertos/idf_additions.h"
typedef struct { char q[100]; wx_place_t res[8]; int n; hal_geo_cb_t cb; void *ud; SemaphoreHandle_t done; volatile int refs; } geo_job_t;
static char *geo_get(const char *url, int *st, void *ud) { (void)ud; *st = 0; char *b = hal_http_get_sync(url, st); if (*st != 200) ESP_LOGW(TAG, "城市搜索：HTTP %d（%s）", *st, b ? "有响应体" : "无响应"); return b; }
static void geo_ui(void *p) { geo_job_t *j = (geo_job_t *)p; if (j->cb) j->cb(j->n, j->res, j->ud); free(j); }
static void geo_release(geo_job_t *j) { if (__atomic_sub_fetch(&j->refs, 1, __ATOMIC_ACQ_REL) == 0) { if (j->done) vSemaphoreDelete(j->done); free(j); } }
static void geo_task(void *p)
{
    geo_job_t *j = (geo_job_t *)p;
    j->n = wx_city_local(j->q, j->res, 8);
    if (!j->n) j->n = wx_geo_search(j->q, geo_get, NULL, j->res, 8);
    ESP_LOGI(TAG, "城市搜索「%s」→ %d", j->q, j->n);
    if (j->cb) { if (!hal_ui_post_result(geo_ui, j)) free(j); }
    else { xSemaphoreGive(j->done); geo_release(j); }
    vTaskDeleteWithCaps(NULL);
}
static bool geo_spawn(geo_job_t *j) { return xTaskCreateWithCaps(geo_task, "geo", 16 * 1024, j, 4, NULL, MALLOC_CAP_SPIRAM) == pdPASS; }
void hal_geo_search_async(const char *q, hal_geo_cb_t cb, void *ud)
{
    geo_job_t *j = (geo_job_t *)calloc(1, sizeof *j);
    if (!j) { cb(-1, NULL, ud); return; }
    snprintf(j->q, sizeof j->q, "%s", q ? q : ""); j->cb = cb; j->ud = ud;
    if (!geo_spawn(j)) { free(j); cb(-1, NULL, ud); }
}
int hal_geo_search_sync(const char *q, wx_place_t *out, int max, int timeout_ms)
{
    geo_job_t *j = (geo_job_t *)calloc(1, sizeof *j); if (!j) return -1;
    snprintf(j->q, sizeof j->q, "%s", q ? q : ""); j->done = xSemaphoreCreateBinary(); j->refs = 2;
    if (!j->done || !geo_spawn(j)) { if (j->done) vSemaphoreDelete(j->done); free(j); return -1; }
    int n = -1;
    if (xSemaphoreTake(j->done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) { n = j->n; for (int i = 0; i < n && i < max; i++) out[i] = j->res[i]; if (n > max) n = max; }
    geo_release(j);
    return n;
}

/* ================= 初始化 ================= */
void hal_net_init(void)
{
    static StaticSemaphore_t wifi_mem,rq_mem;
    static StaticEventGroup_t events;
    s_wmx=xSemaphoreCreateMutexStatic(&wifi_mem);
    s_rqmx=xSemaphoreCreateMutexStatic(&rq_mem);
    s_wev=xEventGroupCreateStatic(&events);
    rq_init(&s_rq); wr_init(&s_wr);
    wl_load();
    /* r2 → r3 迁移：驱动 NVS 里另存的网络导入 /data/wifi.json，再清掉驱动副本 */
    wifi_config_t c;
    if (!hal_data_readonly() && esp_wifi_get_config(WIFI_IF_STA,&c)==ESP_OK && c.sta.ssid[0]) {
        char ssid[33]={0},pass[65]={0};
        memcpy(ssid,c.sta.ssid,32); memcpy(pass,c.sta.password,64);
        bool saved=wl_find(&s_wl,ssid);
        if (!saved) {wl_commit(&s_wl,ssid,pass); saved=wl_save();}
        memset(pass,0,sizeof pass);
        if (saved) esp_wifi_restore();
    }
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, wifi_ev, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_ev, NULL);
    xTaskCreate(wifi_mgr, "wifimgr", 3072, NULL, 4, NULL);
}
void hal_net_post_ui(bool safe_mode)
{
    extern kobi_settings_t g_set;
    if (safe_mode) { ESP_LOGW(TAG, "安全模式：不自动联网"); s_wifi_on = g_set.wifi_on; return; }
    hal_wifi_enable(g_set.wifi_on);
}

/* r4.3：只给崩溃转储脱敏用（kapi_dev secrets），不进日志、接口 */
bool hal_wifi_sta_pass(char *out, size_t cap)
{
    wifi_config_t c; if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK) return false;
    snprintf(out, cap, "%.*s", (int)sizeof c.sta.password, (char *)c.sta.password); memset(&c, 0, sizeof c);
    return out[0] != 0;
}
