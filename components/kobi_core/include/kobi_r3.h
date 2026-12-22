/* Kobi OS r3 纯逻辑层（无 LVGL / ESP-IDF 依赖，主机测试覆盖：tests/test_r3.c）
 * 包含：原子文件、Wi-Fi 退避重连与多网络、请求序号、录音会话、BLE 配对终态、日程、通知策略、朗读队列、
 * 计时持久化、记忆规则、GET 响应预算、FAT 挂载策略、启动记录、OTA 元数据、备份、配网表单、自检报告等。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif

#define KOBI_FW_VERSION "r4.3.15"
#define KOBI_BOARD_ID   "esp32c5-touch-lcd-2.8"
#define KOBI_PTAB_ID    "kobi-pt-r431"    /* r4.3.1 分区表（0x520000×2 应用 + 0x5A0000 res @0xA60000，cache 映射全部 < 16 MiB）；OTA 清单的 ptab 必须与之相同。r4.2–r4.3 为 kobi-pt-r42 */
#define KOBI_SECURE_VERSION 1             /* r4.2 起：OTA 清单 secureVersion 低于它的包一律拒绝（防降级） */

/* ===================== 原子文件（01） =====================
 * 写：path.tmp 写入 → fflush+fsync → close → 旧档改名 path.bak（保留上一版）→ tmp 改名为 path。
 * 读：path 不可用（缺失 / 校验失败）时回退 path.bak；启动恢复 kfs_recover() 处理任一步中断。 */
typedef enum { KFS_OK = 0, KFS_NOTFOUND, KFS_TOOBIG, KFS_IOERR, KFS_INVALID, KFS_READONLY } kfs_err_t;
/* 故障注入（仅测试）：在第 n 个阶段“掉电”（-1 关闭）。阶段：1 打开 2 写入 3 fsync 4 关闭 5 旧档改名 6 新档改名 */
extern int kfs_fault_stage;
extern bool kfs_readonly;          /* 数据分区异常时停写（第 3 节 FAT） */
kfs_err_t kfs_write(const char *path, const void *data, size_t len);
kfs_err_t kfs_write_str(const char *path, const char *s);
/* 读取完整文件（上限 max 字节）。返回 malloc 的缓冲（以 0 结尾），err 给出原因 */
char *kfs_read(const char *path, size_t max, size_t *len, kfs_err_t *err);
/* 带校验读取：valid 为空时只要求非空；主档无效时读 .bak（from_bak=true） */
char *kfs_read_valid(const char *path, size_t max, bool (*valid)(const char *, size_t), size_t *len, kfs_err_t *err, bool *from_bak);
bool kfs_json_valid(const char *s, size_t n);
/* 启动恢复：主档缺失而 .bak 存在 → 恢复；残留 .tmp → 删除。返回是否做了恢复 */
bool kfs_recover(const char *path);
bool kfs_exists(const char *path);
long kfs_size(const char *path);
const char *kfs_err_text(kfs_err_t e);
/* r4.1：测试钩子（路径含该子串的写入 / 改名失败）与受它约束的改名 */
extern const char *kfs_fail_match;
int kfs_rename(const char *from, const char *to);
/* r4.1：流式 JSON 语法校验（不建树，内存 O(深度)）。jv_finish 返回顶层类型 0 无效 1 对象 2 数组 3 其他 */
typedef struct { uint8_t stk[64]; int dep, st, top, li; const char *lit; bool key, done, bad; } jv_t;
void jv_init(jv_t *v);
bool jv_feed(jv_t *v, const void *d, size_t n);
int  jv_finish(jv_t *v);
/* 整个文件流式校验并算 CRC32 / 长度；返回同 jv_finish，打不开或读错 -1 */
int  kfs_json_check_file(const char *path, size_t *len, uint32_t *crc);

/* ===================== Wi-Fi 退避重连（03） ===================== */
typedef enum { WR_OFF, WR_IDLE, WR_CONNECTING, WR_WAIT, WR_CONNECTED } wr_state_t;
typedef struct { wr_state_t st; int attempt; uint32_t next_at; bool want; int connects; } wr_t;
void wr_init(wr_t *w);
/* 事件：返回 true 表示调用方应立即发起一次连接 */
bool wr_start(wr_t *w, bool has_cfg, uint32_t now);       /* 开机 / 打开 Wi-Fi */
bool wr_disconnected(wr_t *w, uint32_t now);              /* 断开或连接失败：进入退避 */
void wr_got_ip(wr_t *w);
void wr_stop(wr_t *w);                                    /* 手动关闭或忘记网络：停止重连 */
bool wr_tick(wr_t *w, uint32_t now);                      /* 周期调用：到时间返回 true */
uint32_t wr_backoff_ms(int attempt);                      /* 1,2,4,8,16,32,60,60… 秒 */

/* ===================== 已存网络（15）：连通后才替换，按 SSID 删除 ===================== */
#define WL_MAX 5
typedef struct { char ssid[33]; char pass[65]; } wl_net_t;
typedef struct { wl_net_t n[WL_MAX]; int cnt; } wl_list_t;
void wl_init(wl_list_t *l);
void wl_commit(wl_list_t *l, const char *ssid, const char *pass);   /* 连接成功后调用：放到最前 */
bool wl_forget(wl_list_t *l, const char *ssid);
const wl_net_t *wl_find(const wl_list_t *l, const char *ssid);
char *wl_to_json(const wl_list_t *l);
bool wl_from_json(wl_list_t *l, const char *json);

/* ===================== 请求序号与取消（08） ===================== */
#define RQ_SLOTS 8
typedef struct { uint32_t id[RQ_SLOTS]; bool cancel[RQ_SLOTS]; uint32_t next; } rq_reg_t;
void rq_init(rq_reg_t *r);
uint32_t rq_begin(rq_reg_t *r);                /* 返回不为 0 且不与在途请求重复的序号 */
void rq_cancel(rq_reg_t *r, uint32_t id);
bool rq_cancelled(const rq_reg_t *r, uint32_t id);   /* 未登记（已结束 / 被挤出）视为已取消 */
void rq_end(rq_reg_t *r, uint32_t id);

/* ===================== 按住说话（09 + 第 3 节语音） ===================== */
typedef enum { VP_IDLE, VP_RECORDING, VP_FAILED } vp_state_t;
typedef enum { VP_ACT_NONE, VP_ACT_CANCEL, VP_ACT_UPLOAD } vp_act_t;
typedef struct { vp_state_t st; uint32_t t0; bool limit_hit; } vp_t;
#define VP_MIN_MS 350
#define VP_MAX_MS 15000
void vp_press(vp_t *v, bool start_ok, uint32_t now);
bool vp_tick(vp_t *v, uint32_t now);           /* 到 15 秒上限返回 true（应立即结束并提示） */
vp_act_t vp_release(vp_t *v, bool cancel, uint32_t now);
/* 独立音频块：上传任务持有自己的副本，不再读共享录音缓存 */
typedef struct { int16_t *pcm; size_t n; } audio_clip_t;
bool clip_take(audio_clip_t *c, const int16_t *src, size_t n);
void clip_free(audio_clip_t *c);
/* 识别语言：设置 lang 0 中文 1 English 2 自动（返回 NULL = 不传，交给服务自动识别） */
const char *stt_lang_code(int lang);

/* ===================== BLE 配对单一终态（10） ===================== */
typedef enum { BP_EV_ENC_OK, BP_EV_ENC_FAIL, BP_EV_DISCONNECT, BP_EV_TIMEOUT, BP_EV_REJECT, BP_EV_CONN_FAIL } bp_ev_t;
typedef struct { bool active, final; bool ok; char msg[48]; uint32_t seq; } bp_t;
void bp_begin(bp_t *p, uint32_t seq);
/* 返回 true 表示这是本次配对的终态（只会返回一次），结果写入 p->ok / p->msg */
bool bp_event(bp_t *p, bp_ev_t ev);
typedef struct { char name[32]; char addr[18]; uint8_t type; } bt_entry_t;
/* 按真实绑定恢复列表：保留有绑定的条目，补上列表里没有的绑定（名称“未知设备”）；返回新数量 */
int bt_reconcile(bt_entry_t *list, int n, int max, const char (*bonds)[18], int nb);

/* ===================== 日程（17、18、第 3 节日历） ===================== */
typedef struct { int id; char title[124]; int y, m, d, hh, mm; int remind; int repeat; int64_t fired; int fk; } sch_ev_t;   /* repeat 0 不重复 1 每天 2 每周 3 每月；fired=已处理的发生时刻（本地分钟；新建/改时间时 = 当时分钟，之前的发生不再提醒）；fk=那次的结果 SCH_FK_* */
#define SCH_MAX 64
int  sch_dim(int y, int m);
int  sch_wday(int y, int m, int d);
int64_t sch_days(int y, int m, int d);                       /* 公历日序 */
int64_t sch_min(int y, int m, int d, int hh, int mm);        /* 本地分钟序 */
void sch_from_min(int64_t mins, int *y, int *m, int *d, int *hh, int *mm);
bool sch_valid(const sch_ev_t *e);
/* 解析：坏条目不进入 out，原 JSON 片段写入 bad（cJSON 数组文本，调用方 free）；返回有效条数 */
int  sch_parse(const char *json, sch_ev_t *out, int max, char **bad, int *nbad);
char *sch_to_json(const sch_ev_t *e, int n, const char *bad_json);
bool sch_on_day(const sch_ev_t *e, int y, int m, int d);
/* 下一次（含 now 所在发生）提醒：返回发生时刻（本地分钟），*fire_at = 发生 - 提前；找不到返回 -1 */
int64_t sch_next_occ(const sch_ev_t *e, int64_t now_min, int64_t *fire_at);
/* 检查是否该提醒：到时间且该发生未提醒 → 返回发生时刻（并由调用方写 e->fired），否则 -1 */
int64_t sch_due(const sch_ev_t *e, int64_t now_min);
/* r4.1（评审 §4「日程与时间」）：错过的提醒。关机 / 睡死跨过提醒窗口时：
 *   发生后 SCH_LATE_WIN 分钟内 → 补报（SCH_FK_LATE，横幅写「已过 N 分钟」）；
 *   更晚（SCH_MISS_LOOKBACK 分钟内）→ 只记一条「错过」（SCH_FK_MISSED，进通知列表，不响不弹）；再早的不追溯。
 * 只看比 fired 更晚的发生，补报 / 记错过后由调用方写 fired=返回值、fk=*kind。正常窗口（sch_due）优先，*kind = SCH_FK_ON_TIME。 */
enum { SCH_FK_NONE = 0, SCH_FK_ON_TIME = 1, SCH_FK_LATE = 2, SCH_FK_MISSED = 3 };
#define SCH_LATE_WIN 60
#define SCH_MISS_LOOKBACK (24 * 60)
int64_t sch_check(const sch_ev_t *e, int64_t now_min, int *kind);
/* 编辑后：时间/日期/重复/提醒变化时清除已提醒标记；只改标题保留 */
void sch_edit_apply(sch_ev_t *old_ev, const sch_ev_t *new_ev);
void sch_year_range(int cur_year, int *lo, int *hi);          /* 当前年 -1 … +8 */

/* ===================== 通知（11、13、第 4 节多横幅） ===================== */
typedef enum { NK_INFO = 0, NK_TIMER, NK_POMO, NK_CAL, NK_SYS } nk_kind_t;
typedef struct { bool list, banner, wake, sound; } np_t;
/* 勿扰：普通通知只入列表；到点提醒（计时 / 番茄 / 日程）在 dnd_allow_alarm 时仍响 */
np_t notif_policy(bool dnd, bool dnd_allow_alarm, nk_kind_t k, bool screen_off);
#define NQ_MAX 8
typedef struct { char icon[12]; char title[48]; char text[64]; char page[16]; int param; } nq_item_t;
typedef struct { nq_item_t q[NQ_MAX]; int n; } nq_t;
bool nq_push(nq_t *q, const nq_item_t *it);     /* 满时丢最早的（列表里仍有） */
bool nq_pop(nq_t *q, nq_item_t *out);
/* 提示音补播：音频忙时保留，期限内重试 */
typedef struct { bool pending; uint32_t deadline; int tries; } snd_retry_t;
void snd_request(snd_retry_t *s, uint32_t now, uint32_t window_ms);
/* 返回 true 表示现在应尝试播放；played=上次尝试结果 */
bool snd_tick(snd_retry_t *s, uint32_t now);
void snd_result(snd_retry_t *s, bool played);

/* ===================== 朗读队列（12） ===================== */
#define TQ_MAX 8
typedef struct { char *s[TQ_MAX]; int n; uint32_t gen; bool speaking; } tq_t;
void tq_init(tq_t *q);
bool tq_push(tq_t *q, const char *text, int a, int b);   /* 满返回 false，调用方不前移已读位置 */
char *tq_pop(tq_t *q);                                    /* 调用方 free */
void tq_stop(tq_t *q);                                    /* 清空并使旧回调失效（gen++） */
bool tq_done_valid(const tq_t *q, uint32_t gen);
/* 把 text[from..] 中完整的句子尽量入队；返回新的已读位置（入队失败处停下） */
int tq_feed(tq_t *q, const char *text, int from, bool final);

/* ===================== 计时器 / 番茄钟持久化（第 3 节） ===================== */
enum { RTC_FMT_LEGACY_LOCAL = 0, RTC_FMT_UTC = 1, RTC_FMT_PENDING = 2 };
#define KOBI_TRUST_EPOCH INT64_C(1704067200)   /* 2024-01-01 UTC */
/* raw_epoch is the Gregorian RTC fields interpreted as UTC, not local TZ. */
bool rtc_restore_utc(int format, int64_t raw_epoch, bool (*format_write)(int, void *),
                     bool (*rtc_write)(int64_t, void *), void *ctx, int64_t *utc);
typedef struct { int st; int dur_s; int64_t end_epoch; int remain_s; int phase; int done; } tp_state_t;   /* st 0 空闲 1 运行 2 暂停 */
#define TP_MAX_SEC 86399
void tp_to_str(const tp_state_t *t, char *out, size_t cap);
bool tp_from_str(tp_state_t *t, const char *s);
/* now_epoch==0 means untrusted clock. Keep remaining duration paused if
   there is no credible wall-clock deadline. A due countdown becomes idle. */
int  tp_restore(tp_state_t *t, int64_t now_epoch, bool *due);

/* ===================== 长期记忆规则（第 4 节） ===================== */
/* 从一句话提取候选记忆；否定句、“我叫你/他…”、疑问句不提取。返回条数 */
int ltm_rules(const char *q, char (*out)[64], int max);

/* ===================== GET 响应预算（20） ===================== */
typedef struct { char *buf; size_t len, cap, budget; bool over; } rbuf_t;
void rb_init(rbuf_t *r, size_t budget);
bool rb_append(rbuf_t *r, const void *d, size_t n);       /* 超预算返回 false 并释放已收数据 */
void rb_free(rbuf_t *r);
#define RB_WEATHER  (96 * 1024)
#define RB_GEOCODE  (32 * 1024)
#define RB_MODELS   (256 * 1024)
#define RB_DEFAULT  (64 * 1024)
size_t rb_budget_for(const char *url);

/* ===================== 语音 JSON（16） ===================== */
/* speed：语速倍率（OpenAI /audio/speech 的 speed）；1 或越界时不写这个字段 */
char *ai_build_tts_body(const char *model, const char *voice, const char *text, float speed);
char *ai_parse_stt_text(const char *json);                 /* {"text":...} → malloc；失败 NULL */
/* AI 错误分类（07）：HTTP 状态 / 传输错误 → 用户提示 */
typedef enum { AE_NONE, AE_AUTH, AE_RATE, AE_TIMEOUT, AE_NET, AE_SERVER, AE_MODEL, AE_CUT, AE_TOOLONG, AE_OTHER } ai_err_t;
ai_err_t ai_classify(int http_status, bool timeout, bool no_conn);
const char *ai_err_text(ai_err_t e);    /* 短标题 */
const char *ai_err_hint(ai_err_t e);    /* 可执行操作 */
/* r3 请求：性格（0 温柔 1 活泼 2 平静 3 调皮）影响句长语气；reply_lang 与界面语言分开；上下文预算 */
char *ai_build_messages3(const char *kobi_name, int personality, int reply_lang, const char *const *memories, int nmem,
                         const char *const *texts, const int *roles, int n, size_t ctx_budget);
char *ai_build_chat_body2(const char *model, const char *messages_json, int max_tokens);
/* 字库外字符的可读替代：常见 emoji / 符号 → 文字 */
const char *text_alt_for(uint32_t cp);

/* ===================== 设置差量保存（21） ===================== */
/* 见 kobi_core.h kobi_settings_save_diff */

/* ===================== FAT 挂载策略（第 3 节） ===================== */
typedef enum { FM_MOUNTED, FM_FORMAT_FIRST, FM_READONLY_ERROR } fm_decision_t;
/* ever_mounted：NVS 记录过此分区成功挂载；blank：分区头部全 0xFF（从未写过） */
fm_decision_t fat_mount_decide(bool mount_ok, bool ever_mounted, bool blank);

/* ===================== 启动记录（第 4 节） ===================== */
typedef struct { int stage; int last_stage; int reset_reason; int crash_streak; bool safe_mode; } boot_rec_t;
enum { BS_START = 1, BS_I2C, BS_EXPANDER, BS_NVS, BS_SD, BS_DISPLAY, BS_AUDIO, BS_SENSORS, BS_WIFI, BS_HAL, BS_UI, BS_RUNNING };
const char *boot_stage_name(int s);
/* 上次启动：last_stage 未到 RUNNING 或复位原因异常 → crash_streak++；≥3 次进入安全模式（跳过可选外设与自动联网） */
void boot_rec_update(boot_rec_t *b, int prev_stage, bool prev_abnormal);

/* ===================== OTA 元数据（第 4 节 / 第 5 节） ===================== */
typedef struct { char board[40]; char version[16]; uint32_t size; char sha256[65]; char sig[200]; char url[200]; } ota_meta_t;
bool ota_meta_parse(const char *json, ota_meta_t *m);
int  ota_ver_cmp(const char *a, const char *b);            /* r3 < r10；返回 -1/0/1 */
/* 校验：板型一致、版本更新、大小合理（≤ 分区）、哈希与签名格式完整；返回错误文本或 NULL */
const char *ota_meta_check(const ota_meta_t *m, const char *board, const char *cur_ver, uint32_t part_size);
const char *ota_push_check(const ota_meta_t *m, const char *board, const char *cur_ver, uint32_t part_size);
int hex_decode(const char *hex, uint8_t *out, int max);
int b64_decode(const char *in, uint8_t *out, int max);

/* ===================== 备份（第 5 节 SD 备份与恢复） ===================== */
#define BK_NOTES 1
#define BK_EVENTS 2
#define BK_ARTS 4
#define BK_CHATS 8
#define BK_CREDS 16
typedef struct { const char *name; int cat; } bk_file_t;
extern const bk_file_t BK_FILES[];
extern const int BK_FILE_N;
uint32_t crc32_buf(uint32_t crc, const void *d, size_t n);
/* 凭据剥离：ai.json 去掉 key 字段（默认备份不含凭据） */
char *bk_strip_secrets(const char *ai_json);
/* 清单：{"ver":..,"ts":..,"files":[{"n":..,"len":..,"crc":..,"cnt":..}]} */
typedef struct { char name[40]; long len; uint32_t crc; int count; } bk_entry_t;
typedef struct { char ver[16]; int64_t ts; bk_entry_t f[24]; int n; } bk_manifest_t;
char *bk_manifest_json(const bk_manifest_t *m);
bool bk_manifest_parse(const char *json, bk_manifest_t *m);
int  bk_count_items(const char *name, const char *json);     /* 便签 / 日程 / 画作条数，聊天会话数 */
int  bk_create(const char *data_dir, const char *dst_dir, int mask, int64_t ts);   /* 返回文件数，失败 -1 */
bool bk_read_manifest(const char *dir, bk_manifest_t *m);
/* 先全部校验再写；返回恢复的文件数，失败 -1（err 给原因，原数据不动） */
int  bk_restore(const char *src_dir, const char *data_dir, int mask, char *err, size_t ecap);

/* ===================== 配网表单（第 5 节手机配网） ===================== */
typedef struct { char ssid[33], pass[65], base[160], model[64], key[200], stt_model[48]; uint8_t too_long; /* r4.3.1：位 0 ssid、位 1 pass 超长（以前静默截断） */ } prov_form_t;
/* r4.3.1：表单错误的机器可读代码（ssid_length / pass_length / need_input / bad_base / need_model / need_key），无错返回 NULL */
const char *prov_form_code(const prov_form_t *f);
void url_decode(char *s);
bool prov_parse_form(const char *body, prov_form_t *f);       /* application/x-www-form-urlencoded */
const char *prov_form_check(const prov_form_t *f);            /* 缺项返回原因 */
void pair_code_gen(uint32_t seed, char out[7]);               /* 限时配对码 */

/* ===================== 自检报告（第 5 节硬件自检） ===================== */
typedef enum { ST_PENDING, ST_PASS, ST_FAIL, ST_SKIP } st_res_t;
typedef struct { const char *id; const char *name; st_res_t r; char detail[64]; } st_item_t;
char *selftest_report(const st_item_t *it, int n, const char *version, const char *board, const char *when);

/* ===================== 天气降雨窗口（第 5 节） ===================== */
/* 从逐小时降水概率（%）找出未来 n 小时内第一段 ≥ th 的窗口；返回 false 表示无雨 */
bool wx_rain_window(const int *prob, const int *hour, int n, int th, int *h0, int *h1, int *pmax);

/* ===================== IMU 姿态（第 5 节桌宠） ===================== */
typedef enum { IMU_FLAT, IMU_LIFTED, IMU_INVERTED } imu_pose_t;
typedef struct { imu_pose_t pose; float mag_lp; int inv_ms; int lift_ms; int still_ms; bool suggest_flip; } imu_det_t;
void imu_det_init(imu_det_t *d);
/* 每 dt 毫秒输入一次加速度（g）；返回姿态变化事件：0 无 1 拿起 2 放平 3 持续倒置（建议旋转） */
int  imu_det_feed(imu_det_t *d, float ax, float ay, float az, int dt_ms);

/* ===================== 电池 ===================== */
int battery_percent(float volts);

/* ===================== 语音备忘索引（第 5 节离线语音备忘） ===================== */
typedef struct { uint32_t id; int64_t ts; int ms; char text[96]; int state; } vm_item_t;   /* state 0 仅录音 1 已转写 2 转写失败 */
#define VM_MAX 32
char *vm_to_json(const vm_item_t *v, int n);
int  vm_from_json(const char *json, vm_item_t *v, int max);

#ifdef __cplusplus
}
#endif
