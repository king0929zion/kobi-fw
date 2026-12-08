/* r4.0 闹钟（最小入口）：与 App 共用设备上的 alarms.json（kapi）。列表 + 开关；点一行可删除；右上 + 新建（键盘输入 HH:MM，再选重复）。无阴影。 */
#include "kui.h"
#include "kapi.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static lv_obj_t *s_body;
static char s_new_time[8];
static char s_sel[16];
static void draw(void);
static const char *rep_text(const cJSON *a)
{
    static char b[32]; const char *r = cJSON_GetObjectItem(a, "repeat")->valuestring;
    if (!strcmp(r, "once")) return "不重复"; if (!strcmp(r, "daily")) return "每天"; if (!strcmp(r, "wd")) return "工作日"; if (!strcmp(r, "we")) return "周末";
    static const char *W = "日一二三四五六"; b[0] = 0; const cJSON *d; int n = 0;
    cJSON_ArrayForEach(d, cJSON_GetObjectItem(a, "days")) { if (n++) strcat(b, " "); char w[8]; snprintf(w, sizeof w, "%.3s", W + 3 * d->valueint); strcat(b, w); }
    return b;
}
static void sw_cb(lv_event_t *e)
{
    const char *id = (const char *)lv_event_get_user_data(e);
    kapi_alarm_set_enabled(id, lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void del_pick(int k, void *ud) { (void)ud; if (k == 0) { kapi_alarm_delete(s_sel); draw(); } }
static void row_cb(lv_event_t *e)
{
    snprintf(s_sel, sizeof s_sel, "%s", (const char *)lv_event_get_user_data(e));
    static const char *L[] = {"删除"}; int x, y; kui_tap_point(&x, &y); kui_menu(x, y, L, NULL, 1, 0, del_pick, NULL);
}
static void rep_pick(int k, void *ud)
{
    (void)ud; static const char *R[] = {"once", "daily", "wd", "we"};
    if (k < 0 || k > 3) return;
    if (!kapi_alarm_add(s_new_time, "", R[k])) kui_toast("闹钟已满");
    draw();
}
static void time_in(const char *t, void *ud)
{
    (void)ud; if (!t) return;
    char b[8]; int h, m;
    if (sscanf(t, "%d:%d", &h, &m) != 2 && !(strlen(t) == 4 && sscanf(t, "%2d%2d", &h, &m) == 2)) { kui_toast("格式 HH:MM"); return; }
    if (h < 0 || h > 23 || m < 0 || m > 59) { kui_toast("格式 HH:MM"); return; }
    snprintf(b, sizeof b, "%02d:%02d", h, m); snprintf(s_new_time, sizeof s_new_time, "%s", b);
    static const char *L[] = {"不重复", "每天", "工作日", "周末"};
    kui_menu(170, 60, L, NULL, 4, -1, rep_pick, NULL);
}
static void add_cb(lv_event_t *e) { (void)e; kui_keyboard_open_ex("闹钟时间 HH:MM", "07:30", KB_TEXT, 5, time_in, NULL); }
static char s_ids[16][16];
static void draw(void)
{
    if (!s_body) return;
    lv_obj_clean(s_body);
    cJSON *a = kapi_alarms_list(), *it; int i = 0;
    if (!cJSON_GetArraySize(a)) { lv_obj_t *l = kui_label(s_body, "还没有闹钟", F_BODY_M, T.on_surface_var); lv_obj_set_width(l, lv_pct(100)); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); }
    lv_obj_t *list = kui_list(s_body);
    cJSON_ArrayForEach(it, a) {
        if (i >= 16) break;
        snprintf(s_ids[i], 16, "%s", cJSON_GetObjectItem(it, "id")->valuestring);
        const cJSON *lb = cJSON_GetObjectItem(it, "label"); char sub[96];
        snprintf(sub, sizeof sub, "%s   %s%s%s", cJSON_GetObjectItem(it, "time")->valuestring, lb && *lb->valuestring ? lb->valuestring : "", lb && *lb->valuestring ? " · " : "", rep_text(it));
        lv_obj_t *r = kui_row(list, NULL, sub, NULL, false, row_cb, s_ids[i]);
        lv_obj_t *sw = kui_switch(r, cJSON_IsTrue(cJSON_GetObjectItem(it, "enabled")), sw_cb, s_ids[i]); lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -8, 0);
        i++;
    }
    kui_list_done(list);
    cJSON_Delete(a);
}
static void create(lv_obj_t *root, void *p)
{
    (void)p; lv_obj_t *right = NULL;
    kui_bar(root, "闹钟", &right);
    if (right) kui_ibtn(right, "add", 20, IB_PLAIN, add_cb, NULL);
    s_body = kui_scroll_body(root, 40); lv_obj_set_style_pad_row(s_body, 8, 0);
    draw();
}
static void destroy(void) { s_body = NULL; }
const kui_page_def_t PAGE_ALARMS = {"alarms", create, destroy, false};
