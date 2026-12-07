/* r3：界面层的数据文件读写统一走原子写（kfs）：临时文件 → fsync → 保留 .bak → 改名；读时主档坏了回退 .bak */
#include "kui.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

void kui_data_path(char *out, size_t cap, const char *name) { snprintf(out, cap, "%s/%s", hal_data_dir(), name); }
bool kui_save_file(const char *name, const char *data)
{
    char p[128]; kui_data_path(p, sizeof p, name);
    kfs_err_t e = kfs_write_str(p, data ? data : "");
    if (e != KFS_OK) { static uint32_t last; uint32_t now = lv_tick_get(); if (now - last > 5000) { last = now; char m[64]; snprintf(m, sizeof m, "保存失败：%s", kfs_err_text(e)); kui_toast(m); } }
    return e == KFS_OK;
}
char *kui_load_file(const char *name, size_t max, bool *corrupt)
{
    char p[128]; kui_data_path(p, sizeof p, name);
    kfs_recover(p);
    kfs_err_t e; bool bak = false;
    char *s = kfs_read_valid(p, max, kfs_json_valid, NULL, &e, &bak);
    if (corrupt) *corrupt = !s && e != KFS_NOTFOUND;
    return s;
}
bool kui_demo_on(void) { return g_set.demo; }
