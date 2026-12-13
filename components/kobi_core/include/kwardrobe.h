/* User-owned wardrobe on the data partition. All operations are serialized by Kobi's UI task. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define KW_SLOTS 6
#define KW_SIDE 64
#define KW_BMP_BYTES (KW_SIDE * KW_SIDE * 3) /* little-endian RGB565 plane, then A8 plane */
#define KW_B64_CHARS (KW_BMP_BYTES / 3 * 4)
#define KW_BODY_MAX (KW_B64_CHARS + 2048)
#define KW_NAME_BYTES 96
#define KW_NAME_CHARS 24
#define KW_NONE (-1)
#define KW_REV_MAX INT32_MAX
#define KW_REV_ANY UINT32_C(0)

typedef struct {
    char name[KW_NAME_BYTES + 1];
    int16_t x, y, width, rotation;
} kw_item_t;

typedef enum { KW_OK, KW_MISSING, KW_INVALID, KW_STORAGE, KW_NOMEM, KW_CONFLICT } kw_err_t;

void kw_init(const char *data_dir);
bool kw_ready(void);
bool kw_name_valid(const char *name);
bool kw_item_valid(const kw_item_t *item);
int kw_selected(void);
uint32_t kw_rev(void);
const kw_item_t *kw_item(int slot);
/* The bitmap view is valid until the next mutation (renderer shares the UI task). */
const uint8_t *kw_active(const kw_item_t **item);
kw_err_t kw_read_bitmap(int slot, uint8_t **bitmap);
/* Compare and commit are serialized by the UI task. KW_REV_ANY preserves the legacy API. */
kw_err_t kw_put_if(int slot, const kw_item_t *item, uint8_t *bitmap, uint32_t expected);
kw_err_t kw_select_if(int slot, uint32_t expected);
kw_err_t kw_delete_if(int slot, uint32_t expected);
static inline kw_err_t kw_put(int slot, const kw_item_t *item, uint8_t *bitmap)
{ return kw_put_if(slot, item, bitmap, KW_REV_ANY); } /* Takes ownership only on success. */
static inline kw_err_t kw_select(int slot) { return kw_select_if(slot, KW_REV_ANY); }
static inline kw_err_t kw_delete(int slot) { return kw_delete_if(slot, KW_REV_ANY); }
