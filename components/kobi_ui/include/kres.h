/* Kobi OS r4.2 资源分区（res）：大字库不在应用镜像里，开机把 res 分区 mmap 进地址空间，按 KRES 包就地建立 LVGL 字体。
 * 包格式见 tools/gen_res.py。缺失 / 损坏 / 版本不符 → 全部中文字库改用内置降级字体 kobi_font_fb12（ASCII + 提示文案），
 * 界面给出「字库资源缺失或损坏」提示，协议 /api/v1/system 与诊断页可读状态。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { KRES_OK = 0, KRES_MISSING, KRES_BAD_HEADER, KRES_BAD_SHA, KRES_INCOMPLETE, KRES_NOMEM } kres_status_t;
#define KRES_FMT 1
#define KRES_MIN_VER 1          /* 本固件要求的最低资源版本 */
/* 用资源包（base/len 为 mmap 或内存里的整包）建立全部字库；失败时装降级字体。返回状态。可重复调用（先释放旧的） */
kres_status_t kres_load(const uint8_t *base, size_t len);
kres_status_t kres_status(void);
const char *kres_status_name(kres_status_t s);   /* ok / missing / bad_header / bad_sha / incomplete / nomem */
uint32_t kres_version(void);
const char *kres_tag(void);
void kres_sha_hex(char out[65]);                  /* 资源包头里的 SHA-256（成功校验后才有意义） */
size_t kres_size(void);
int kres_font_count(void);
#ifdef __cplusplus
}
#endif
