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
int main(void)
{
    char dir[] = "/tmp/kobi-wardrobe-XXXXXX";
    assert(mkdtemp(dir));
    kw_init(dir);
    kw_item_t old = {"小帽", -110, -125, 12, -180}, replacement = {"新的袖扣", 110, 110, 160, 180};
    assert(kw_ready() && !kw_active(NULL) && kw_selected() == KW_NONE);
    assert(kw_name_valid("冬青") && kw_name_valid("A B") && kw_name_valid("𠮷"));
    assert(!kw_name_valid("") && !kw_name_valid(" 　") && !kw_name_valid("a\n") && !kw_name_valid("\xF0\x80\x80\xAF"));
    assert(!kw_name_valid("abcdefghijklmnopqrstuvwxyz") && !kw_name_valid("\xED\xA0\x80"));
    assert(kw_item_valid(&old) && kw_item_valid(&replacement));
    assert(kw_select(0) == KW_MISSING && kw_delete(0) == KW_MISSING);
    assert(kw_put(0, &old, pixels(40)) == KW_OK && kw_select(0) == KW_OK);
    const kw_item_t *m;
    assert(kw_active(&m)[0] == 40 && m->x == -110);
    for (int i = 1; i < KW_SLOTS; i++) assert(kw_put(i, &old, pixels(40+i)) == KW_OK);
    uint8_t *b = pixels(33);
    assert(kw_put(6, &old, b) == KW_INVALID);
    for (int i = 1; i <= 6; i++) {
        kfs_fault_stage = i;
        assert(kw_put(0, &replacement, b) == KW_STORAGE);  /* interruption staging the inactive bank */
        kfs_fault_stage = -1;
        kw_init(dir);
        verify(0, old.name, 40);
        assert(kw_selected() == 0 && kw_active(NULL)[0] == 40);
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
    /* Recover an interrupted manifest rename using its pre-commit backup. */
    char manifest[160], backup[160];
    path(manifest, sizeof manifest, dir, "wardrobe.bin");
    path(backup, sizeof backup, dir, "wardrobe.bin.bak");
    assert(rename(manifest, backup) == 0);
    kw_init(dir); assert(kw_ready() && kw_selected() == 5 && kw_active(NULL)[0] == 45);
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
    kw_init(NULL);
    unlink(manifest); unlink(backup); assert(rmdir(dir) == 0);
    puts("Wardrobe storage PASS: 6-slot cap, CRC, persistence, fallback, 6 write faults plus manifest failure");
}
