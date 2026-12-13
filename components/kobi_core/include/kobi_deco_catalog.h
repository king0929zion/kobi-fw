/* Stable decoration indices for storage, UI and API. Append new ids without renumbering. */
#pragma once

#define KOBI_DECO_BASE 9
#define KOBI_DECO_XMAS 3
#define KOBI_DECO_HALLOWEEN 3
#define KOBI_DECO_N (KOBI_DECO_BASE + KOBI_DECO_XMAS + KOBI_DECO_HALLOWEEN)
#define KOBI_DECO_MAX_TEXT "0..15"

#define KOBI_DECO_CATALOG(X) \
    X(none,       "无",       "None") \
    X(firehat,    "消防帽",   "Fire hat") \
    X(chili,      "辣椒",     "Chili") \
    X(propeller,  "竹蜻蜓",   "Propeller") \
    X(cowboy,     "牛仔帽",   "Cowboy hat") \
    X(duck,       "小黄鸭",   "Rubber duck") \
    X(splash,     "水花",     "Splash") \
    X(pencil,     "铅笔",     "Pencil") \
    X(cat,        "小白猫",   "White cat") \
    X(scarf,      "围巾",     "Scarf") \
    X(santa,      "圣诞帽",   "Santa hat") \
    X(holly,      "冬青夹",   "Holly clip") \
    X(bell_scarf, "铃铛围巾", "Bell scarf") \
    X(witch,      "小巫帽",   "Witch hat") \
    X(pumpkin,    "南瓜胸针", "Pumpkin pin") \
    X(bat,        "蝙蝠发夹", "Bat clip")
