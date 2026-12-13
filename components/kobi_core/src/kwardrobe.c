#include "kwardrobe.h"
#include "kobi_r3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Commit one small checksummed manifest. An overwrite stages pixels in the other
 * bank, so a power cut cannot change the data referenced by the current manifest.
 * Only the selected bitmap resides in RAM; ESP32-C5 malloc uses PSRAM. */
enum { HEAD = 8, REC = 116, MANIFEST = HEAD + REC * KW_SLOTS + 4 };
typedef struct { kw_item_t item; uint32_t crc; uint8_t bank; bool present; } slot_t;
typedef struct { slot_t slot[KW_SLOTS]; int active; } catalog_t;

static catalog_t s_catalog = {.active = KW_NONE};
static char s_dir[108];
static uint8_t *s_active;
static bool s_ok, s_recovering;

static bool in_slot(int n) { return n >= 0 && n < KW_SLOTS; }
static void catalog_path(char path[136]) { snprintf(path, 136, "%s/wardrobe.bin", s_dir); }
static void asset_path(char path[136], int slot, unsigned bank) { snprintf(path, 136, "%s/wd-%d-%u.rgb", s_dir, slot, bank); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { for (unsigned i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static int get16(const uint8_t *p) { unsigned n = p[0] | (unsigned)p[1] << 8; return n < 32768 ? (int)n : (int)n - 65536; }
static void put16(uint8_t *p, int n) { uint16_t v = (uint16_t)n; p[0] = v & 255; p[1] = v >> 8; }

bool kw_name_valid(const char *name)
{
    if (!name) return false;
    const unsigned char *s = (const unsigned char *)name;
    size_t len = strlen(name), off = 0;
    unsigned n = 0;
    bool nonblank = false;
    if (!len || len > KW_NAME_BYTES) return false;
    while (off < len) {
        uint32_t cp = s[off++], minimum = 0;
        unsigned extra = 0;
        if (cp >= 0xc2 && cp <= 0xdf) { cp &= 0x1f; extra = 1; minimum = 0x80; }
        else if (cp >= 0xe0 && cp <= 0xef) { cp &= 0x0f; extra = 2; minimum = 0x800; }
        else if (cp >= 0xf0 && cp <= 0xf4) { cp &= 0x07; extra = 3; minimum = 0x10000; }
        else if (cp > 0x7f) return false;
        if (off + extra > len || ++n > KW_NAME_CHARS) return false;
        while (extra--) { unsigned c = s[off++]; if ((c & 0xc0) != 0x80) return false; cp = cp << 6 | (c & 0x3f); }
        if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)
            || cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) || cp == 0xfeff
            || (cp >= 0x2028 && cp <= 0x202e) || (cp >= 0x2060 && cp <= 0x206f)) return false;
        if (cp != ' ' && cp != 0x00a0 && cp != 0x3000 && !(cp >= 0x2000 && cp <= 0x200b)) nonblank = true;
    }
    return nonblank;
}
bool kw_item_valid(const kw_item_t *i)
{
    return i && memchr(i->name, 0, sizeof i->name) && kw_name_valid(i->name)
        && i->x >= -110 && i->x <= 110 && i->y >= -125 && i->y <= 110
        && i->width >= 12 && i->width <= 160 && i->rotation >= -180 && i->rotation <= 180;
}

static void encode(const catalog_t *c, uint8_t *out)
{
    memset(out, 0, MANIFEST);
    memcpy(out, "KWD1", 4);
    out[4] = c->active == KW_NONE ? 255 : (uint8_t)c->active;
    for (int n = 0; n < KW_SLOTS; n++) {
        const slot_t *s = &c->slot[n];
        if (!s->present) continue;
        uint8_t *p = out + HEAD + n * REC;
        p[0] = 1; p[1] = s->bank;
        put16(p + 4, s->item.x); put16(p + 6, s->item.y); put16(p + 8, s->item.width); put16(p + 10, s->item.rotation);
        put32(p + 12, s->crc);
        memcpy(p + 16, s->item.name, strlen(s->item.name));
    }
    put32(out + MANIFEST - 4, crc32_buf(0, out, MANIFEST - 4));
}
static bool decode(const uint8_t *in, size_t n, catalog_t *c)
{
    if (n != MANIFEST || memcmp(in, "KWD1", 4) || get32(in + MANIFEST - 4) != crc32_buf(0, in, MANIFEST - 4)) return false;
    if (in[4] != 255 && !in_slot(in[4])) return false;
    catalog_t next = {.active = in[4] == 255 ? KW_NONE : in[4]};
    for (int k = 0; k < KW_SLOTS; k++) {
        const uint8_t *p = in + HEAD + k * REC;
        if (!p[0]) continue;
        if (p[0] != 1 || p[1] > 1) return false;
        slot_t *s = &next.slot[k];
        s->present = true; s->bank = p[1]; s->crc = get32(p + 12);
        s->item.x = get16(p + 4); s->item.y = get16(p + 6); s->item.width = get16(p + 8); s->item.rotation = get16(p + 10);
        memcpy(s->item.name, p + 16, sizeof s->item.name);
        if (!kw_item_valid(&s->item)) return false;
    }
    if (next.active != KW_NONE && !next.slot[next.active].present) return false;
    if (c) *c = next;
    return true;
}
static bool valid_manifest(const char *b, size_t n) { return decode((const uint8_t *)b, n, NULL); }
static kw_err_t read_asset(int slot, const slot_t *s, uint8_t **bitmap)
{
    char path[136]; asset_path(path, slot, s->bank);
    size_t n = 0;
    char *data = kfs_read(path, KW_BMP_BYTES, &n, NULL);
    if (!data || n != KW_BMP_BYTES || s->crc != crc32_buf(0, data, n)) { free(data); return KW_STORAGE; }
    *bitmap = (uint8_t *)data;
    return KW_OK;
}

void kw_init(const char *data_dir)
{
    free(s_active); s_active = NULL;
    s_catalog = (catalog_t){.active = KW_NONE};
    s_ok = false; s_recovering = false;
    if (!data_dir || !*data_dir || strlen(data_dir) >= sizeof s_dir) return;
    strcpy(s_dir, data_dir);
    char path[136], old[144];
    catalog_path(path); snprintf(old, sizeof old, "%s.bak", path);
    if (!kfs_readonly) kfs_recover(path);
    size_t n = 0; kfs_err_t e;
    char *data = kfs_read_valid(path, MANIFEST, valid_manifest, &n, &e, &s_recovering);
    if (!data && (e != KFS_NOTFOUND || kfs_exists(old))) return;
    s_ok = !data || decode((const uint8_t *)data, n, &s_catalog);
    free(data);
    if (s_ok && s_catalog.active != KW_NONE
        && read_asset(s_catalog.active, &s_catalog.slot[s_catalog.active], &s_active) != KW_OK) {
        /* A damaged image must never show garbage or prevent the built-in fallback.
           Keep the item visible so the paired owner can remove or replace it. */
        s_catalog.active = KW_NONE;
    }
}

bool kw_ready(void) { return s_ok; }
int kw_selected(void) { return s_catalog.active; }
const kw_item_t *kw_item(int slot) { return s_ok && in_slot(slot) && s_catalog.slot[slot].present ? &s_catalog.slot[slot].item : NULL; }
const uint8_t *kw_active(const kw_item_t **item)
{
    if (item) *item = s_active ? kw_item(s_catalog.active) : NULL;
    return s_active;
}
kw_err_t kw_read_bitmap(int slot, uint8_t **bitmap)
{
    *bitmap = NULL;
    if (!s_ok) return KW_STORAGE;
    if (!kw_item(slot)) return KW_MISSING;
    return read_asset(slot, &s_catalog.slot[slot], bitmap);
}
static bool commit(const catalog_t *next)
{
    if (!s_ok || kfs_readonly) return false;
    char path[136]; catalog_path(path);
    /* If a valid .bak repaired a corrupt manifest, leave that good copy untouched. */
    if (s_recovering && kfs_exists(path) && remove(path) != 0) return false;
    uint8_t data[MANIFEST]; encode(next, data);
    if (kfs_write(path, data, sizeof data) != KFS_OK) return false;
    s_catalog = *next;
    s_recovering = false;
    return true;
}
kw_err_t kw_put(int slot, const kw_item_t *item, uint8_t *bitmap)
{
    if (!s_ok || kfs_readonly) return KW_STORAGE;
    if (!in_slot(slot) || !kw_item_valid(item) || !bitmap) return KW_INVALID;
    catalog_t next = s_catalog;
    slot_t *n = &next.slot[slot];
    unsigned bank = n->present ? n->bank ^ 1u : 0u;
    n->item = *item; n->present = true; n->bank = (uint8_t)bank;
    n->crc = crc32_buf(0, bitmap, KW_BMP_BYTES);
    char path[136]; asset_path(path, slot, bank);
    if (kfs_write(path, bitmap, KW_BMP_BYTES) != KFS_OK || !commit(&next)) return KW_STORAGE;
    if (s_catalog.active == slot) { free(s_active); s_active = bitmap; }
    else free(bitmap);
    return KW_OK;
}
kw_err_t kw_select(int slot)
{
    if (!s_ok) return KW_STORAGE;
    if (slot != KW_NONE && !kw_item(slot)) return KW_MISSING;
    if (s_catalog.active == slot) return KW_OK;
    uint8_t *new_bitmap = NULL;
    if (slot != KW_NONE && read_asset(slot, &s_catalog.slot[slot], &new_bitmap) != KW_OK) return KW_STORAGE;
    catalog_t next = s_catalog; next.active = slot;
    if (!commit(&next)) { free(new_bitmap); return KW_STORAGE; }
    free(s_active); s_active = new_bitmap;
    return KW_OK;
}
static void clean_slot_files(int slot)
{
    for (unsigned bank = 0; bank < 2; ++bank) {
        char path[136], extra[144]; asset_path(path, slot, bank);
        remove(path);
        snprintf(extra, sizeof extra, "%s.bak", path); remove(extra);
        snprintf(extra, sizeof extra, "%s.tmp", path); remove(extra);
    }
}
kw_err_t kw_delete(int slot)
{
    if (!s_ok) return KW_STORAGE;
    if (!kw_item(slot)) return KW_MISSING;
    bool was_active = s_catalog.active == slot;
    catalog_t next = s_catalog; next.slot[slot] = (slot_t){0};
    if (was_active) next.active = KW_NONE;
    if (!commit(&next)) return KW_STORAGE;
    if (was_active) { free(s_active); s_active = NULL; }
    /* The owner no longer sees the entry even if power fails during cleanup. */
    clean_slot_files(slot);
    return KW_OK;
}
