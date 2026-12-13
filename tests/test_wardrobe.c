#include "kwardrobe.h"
#include "kobi_r3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint8_t *pixels(unsigned value)
{
    uint8_t *b = malloc(KW_BMP_BYTES);
    assert(b);
    memset(b, value, KW_BMP_BYTES);
    return b;
}
static void verify(int slot, const char *name, unsigned value)
{
    const kw_item_t *item = kw_item(slot);
    assert(item && !strcmp(item->name, name));
    uint8_t *b = NULL;
    assert(kw_read_bitmap(slot, &b) == KW_OK && b);
    for (int i = 0; i < KW_BMP_BYTES; i++) assert(b[i] == value);
    free(b);
}
static void path(char *out, size_t n, const char *dir, const char *file) { snprintf(out, n, "%s/%s", dir, file); }
static void put32(uint8_t *p, uint32_t v) { for (unsigned i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void legacy_dir(char *dir)
{
    assert(mkdtemp(dir));
    char cat[160], asset[160];
    path(cat, sizeof cat, dir, "wardrobe.bin");
    path(asset, sizeof asset, dir, "wd-0-0.rgb");
    uint8_t *b = pixels(112);
    assert(kfs_write(asset, b, KW_BMP_BYTES) == KFS_OK);
    uint8_t legacy[8 + 116 * KW_SLOTS + 4] = {0};
    memcpy(legacy, "KWD1", 4);
    legacy[8] = 1; legacy[16] = 42; /* slot 0, bank 0; width 42 */
    put32(legacy + 20, crc32_buf(0, b, KW_BMP_BYTES));
    memcpy(legacy + 24, "Old slot", 8);
    put32(legacy + sizeof legacy - 4, crc32_buf(0, legacy, sizeof legacy - 4));
    assert(kfs_write(cat, legacy, sizeof legacy) == KFS_OK);
    free(b);
}
static void cleanup_legacy(char *dir)
{
    const char *files[] = {"wardrobe.bin", "wardrobe.bin.bak", "wardrobe.bin.tmp", "wardrobe.guard",
                           "wardrobe.recover", "wardrobe.recover.bak", "wardrobe.recover.tmp", "wd-0-0.rgb"};
    kw_init(NULL);
    for (unsigned i = 0; i < sizeof files / sizeof files[0]; ++i) {
        char f[160]; path(f, sizeof f, dir, files[i]); unlink(f);
    }
    assert(rmdir(dir) == 0);
}
static void migration(void)
{
    for (int step = 1; step <= 6; ++step) {
        char dir[] = "/tmp/kobi-old-wardrobe-XXXXXX";
        legacy_dir(dir);
        kfs_fault_stage = step;
        kw_init(dir);
        assert(!kw_ready());
        kfs_fault_stage = -1;
        kw_init(dir);
        assert(kw_ready() && kw_selected() == 0 && kw_active(NULL)[0] == 112 && kw_rev() >= 1);
        verify(0, "Old slot", 112);
        uint32_t r = kw_rev();
        assert(kw_select_if(KW_NONE, r) == KW_OK && kw_rev() == r + 1);
        kw_init(dir); assert(kw_rev() == r + 1 && kw_selected() == KW_NONE);
        verify(0, "Old slot", 112);
        cleanup_legacy(dir);
    }
}
int main(void)
{
    migration();
    char dir[] = "/tmp/kobi-wardrobe-XXXXXX";
    assert(mkdtemp(dir));
    kw_init(dir);
    kw_item_t old = {"小帽", -110, -125, 12, -180}, replacement = {"新的袖扣", 110, 110, 160, 180};
    assert(kw_ready() && !kw_active(NULL) && kw_selected() == KW_NONE && kw_rev() == 1);
    assert(kw_name_valid("冬青") && kw_name_valid("A B") && kw_name_valid("𠮷"));
    assert(!kw_name_valid("") && !kw_name_valid(" 　") && !kw_name_valid("a\n") && !kw_name_valid("\xF0\x80\x80\xAF"));
    assert(!kw_name_valid("abcdefghijklmnopqrstuvwxyz") && !kw_name_valid("\xED\xA0\x80"));
    assert(kw_item_valid(&old) && kw_item_valid(&replacement));
    assert(kw_select(0) == KW_MISSING && kw_delete(0) == KW_MISSING);
    assert(kw_put_if(0, &old, pixels(40), 1) == KW_OK && kw_rev() == 2);
    assert(kw_select_if(0, 1) == KW_CONFLICT && kw_selected() == KW_NONE);
    assert(kw_select_if(0, 2) == KW_OK && kw_rev() == 3);
    assert(kw_select_if(0, 3) == KW_OK && kw_rev() == 3);  /* no change */
    const kw_item_t *m;
    assert(kw_active(&m)[0] == 40 && m->x == -110);
    for (int i = 1; i < KW_SLOTS; i++) assert(kw_put(i, &old, pixels(40+i)) == KW_OK);
    uint8_t *b = pixels(33);
    uint32_t snapshot = kw_rev();
    assert(kw_put_if(0, &replacement, b, snapshot - 1) == KW_CONFLICT);
    assert(kw_delete_if(0, snapshot - 1) == KW_CONFLICT && kw_rev() == snapshot);
    assert(kw_put(6, &old, b) == KW_INVALID);
    for (int i = 1; i <= 6; i++) {
        kfs_fault_stage = i;
        assert(kw_put(0, &replacement, b) == KW_STORAGE);  /* interruption staging the inactive bank */
        kfs_fault_stage = -1;
        kw_init(dir);
        verify(0, old.name, 40);
        assert(kw_selected() == 0 && kw_active(NULL)[0] == 40 && kw_rev() == snapshot);
    }
    /* Durable data staged but manifest couldn't be committed; memory and restart must agree. */
    kfs_fail_match = "wardrobe.bin";
    assert(kw_put(0, &replacement, b) == KW_STORAGE);
    assert(kw_select(1) == KW_STORAGE && kw_delete(0) == KW_STORAGE);
    assert(kw_active(NULL)[0] == 40); verify(0, old.name, 40);
    kfs_fail_match = NULL;
    kw_init(dir);
    assert(kw_selected() == 0); verify(0, old.name, 40);
    assert(kw_put(0, &replacement, b) == KW_OK && kw_active(NULL)[0] == 33);
    kw_init(dir); verify(0, replacement.name, 33);
    assert(kw_selected() == 0 && kw_active(NULL)[0] == 33);
    assert(kw_select(5) == KW_OK && kw_active(NULL)[0] == 45);
    /* Recovery from a genuinely interrupted atomic rename retains prior contents
       and fences both revision tokens. Those revisions must not match after reboot. */
    uint32_t previous = kw_rev();
    kfs_fault_stage = 6;
    assert(kw_select_if(4, previous) == KW_STORAGE && kw_rev() == previous);
    kfs_fault_stage = -1;
    kw_init(dir); assert(kw_ready() && kw_selected() == 5 && kw_active(NULL)[0] == 45 && kw_rev() == previous + 2);
    assert(kw_select_if(4, previous) == KW_CONFLICT && kw_select_if(4, previous + 1) == KW_CONFLICT);
    char manifest[160], backup[160], guard[160];
    path(manifest, sizeof manifest, dir, "wardrobe.bin");
    path(backup, sizeof backup, dir, "wardrobe.bin.bak");
    path(guard, sizeof guard, dir, "wardrobe.guard");
    assert(kw_delete(5) == KW_OK && kw_selected() == KW_NONE && !kw_active(NULL) && !kw_item(5));
    kw_init(dir); assert(kw_selected() == KW_NONE && !kw_item(5));
    assert(kw_select(0) == KW_OK);
    char img[160]; path(img, sizeof img, dir, "wd-0-1.rgb");
    FILE *f = fopen(img, "r+b"); assert(f); assert(fputc(2, f) == 2 && fclose(f) == 0);
    kw_init(dir);
    assert(kw_selected() == KW_NONE && !kw_active(NULL));
    uint8_t *failed = NULL; assert(kw_read_bitmap(0, &failed) == KW_STORAGE && !failed);
    assert(kw_delete(0) == KW_OK);
    kfs_readonly = true;
    assert(kw_delete(1) == KW_STORAGE && kw_item(1));
    kfs_readonly = false;
    for (int i = 1; i < 5; i++) assert(kw_delete(i) == KW_OK);
    /* Without current metadata, never guess an old revision or restart a previously
       used, now-empty catalog at rev=1. */
    assert(unlink(manifest) == 0);
    kw_init(dir); assert(!kw_ready() && kw_select_if(KW_NONE, 1) == KW_STORAGE);
    assert(unlink(backup) == 0);
    kw_init(dir); assert(!kw_ready() && kw_select_if(KW_NONE, 1) == KW_STORAGE);
    kw_init(NULL);
    unlink(guard); assert(rmdir(dir) == 0);
    puts("Wardrobe storage PASS: six slots, strict CAS, persistent revision, guarded loss, CRC, and interrupted writes");
}
