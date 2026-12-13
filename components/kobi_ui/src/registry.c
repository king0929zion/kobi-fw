/* 全部页面注册表（模拟器脚本 / 调试跳转用） */
#include "kui.h"
#include <string.h>
extern const kui_page_def_t PAGE_KNAME, PAGE_PERSONA, PAGE_VOICE;
#define X(p) &p,
static const kui_page_def_t *const ALL[] = {
    &PAGE_DESKTOP, &PAGE_AI, &PAGE_APPS, &PAGE_CONTROL, &PAGE_CLOCK, &PAGE_WEATHER, &PAGE_CITY,
    &PAGE_SETTINGS, &PAGE_PERSONAL, &PAGE_APPEARANCE, &PAGE_KNAME, &PAGE_PERSONA, &PAGE_VOICE, &PAGE_AISVC,
    &PAGE_NETWORK, &PAGE_WIFI, &PAGE_BT, &PAGE_DISPLAY, &PAGE_STORAGE, &PAGE_ABOUT, &PAGE_UPDATE,
    &PAGE_PLACEHOLDER, &PAGE_TIMER, &PAGE_POMO, &PAGE_CALC, &PAGE_MAZE, &PAGE_GAME2048,
#include "registry_extra.inc"
    NULL};
const kui_page_def_t *kui_page_find(const char *id)
{
    for (int i = 0; ALL[i]; i++) if (!strcmp(ALL[i]->id, id)) return ALL[i];
    return NULL;
}
