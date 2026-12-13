# Kobi seasonal decoration source
These six original flat vector stickers augment the existing nine decorations. The
original Kobi body, eyes, animation and existing decoration IDs are not replaced.
On the board: Settings → Personalization → Decorations, or Appearance → Decor.
Choose Daily, Xmas, or Spooky. The active style persists until changed or
explicitly removed; switching shelves, dates, or theme does not change the choice.

| ID | Key | Chinese | English |
| -- | --- | --- | --- |
| 10 | santa | 圣诞帽 | Santa hat |
| 11 | holly | 冬青夹 | Holly clip |
| 12 | bell_scarf | 铃铛围巾 | Bell scarf |
| 13 | witch | 小巫帽 | Witch hat |
| 14 | pumpkin | 南瓜胸针 | Pumpkin pin |
| 15 | bat | 蝙蝠发夹 | Bat clip |

The catalog JSON describes the nominal placements for Blob/Bloub. Firmware
anchors seasonal headwear to the top intersection of the current 64-point body
outline (body-local X), moving side clips slightly towards the crown for pointed
shapes. The scarf and pin follow a lower-body cross section. Existing body
transforms are then applied to the sticker as a unit. Stickers render above the
body but below the original eye layer. Nothing automatically changes on a holiday.

## Generate or reuse
Run `python3 tools/gen_seasonal_deco.py --png-dir build-deco/seasonal` from
the repository root (Pillow and Inkscape). The firmware uses generated RGB565A8
assets embedded in flash; the build itself does not require these graphics tools.
The optional full-resolution PNGs retain the SVG viewport and can be added to a
future Android App as drawable-nodpi resources. A future App should render only
decoration IDs the device exposes and should preserve unknown valid IDs in normal
settings sync. Legacy 0–9 IDs remain stable. Android 1.1.4 needs no change to
sync the numeric values but has neither the six images nor their picker entries.
Do not infer air-date or availability limits from the sticker categories.
