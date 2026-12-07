# 从原型 HTML 中直接取出线性图标（IC）与天气彩色图标（wIcon），用 Chromium 栅格化，生成 LVGL 9 图像 C 数组。
# 线性图标 -> A8（运行时按主题重新着色）；天气图标 -> ARGB8888。
import asyncio, json, sys, os
from playwright.async_api import async_playwright
from PIL import Image
import io
HTML='file:///workspace/work/kobi-os/kobi-os-m3e.html?bare=1&k=1&noboot=1&shoot=1&page=desktop'
OUT=sys.argv[1]
LINE_SIZES=[11,12,14,16,18,20,22,24,26]
W_KINDS=['sun','part','cloud','rain','night','snow']
W_SIZES=[20,24,46]
async def main():
    async with async_playwright() as p:
        b=await p.chromium.launch()
        pg=await b.new_page(viewport={'width':800,'height':800},device_scale_factor=1)
        await pg.goto(HTML); await pg.wait_for_timeout(600)
        names=await pg.evaluate('Object.keys(IC)')
        res={'line':{},'wx':{}}
        for s in LINE_SIZES:
            for n in names:
                svg=await pg.evaluate(f'ic({json.dumps(n)},{s})')
                svg=svg.replace('currentColor','#000')
                await pg.set_content(f'<html><body style="margin:0;background:transparent"><div id=a style="width:{s}px;height:{s}px;color:#000">{svg}</div></body></html>')
                png=await pg.locator('#a').screenshot(omit_background=True)
                im=Image.open(io.BytesIO(png)).convert('RGBA')
                res['line'][(n,s)]=bytes(im.split()[3].tobytes())
        await pg.goto(HTML); await pg.wait_for_timeout(600)
        for s in W_SIZES:
            for k in W_KINDS:
                svg=await pg.evaluate(f'wIcon({json.dumps(k)},{s})')
                for theme,cl in (('l','#B9C4DA'),('d','#B9C4DA')):   # r3.2：原型深色也用默认 --wcl #B9C4DA（style.css 未覆盖）
                    sv=svg.replace('var(--wcl,#B9C4DA)',cl)
                    await pg.set_content(f'<html><body style="margin:0;background:transparent"><div id=a style="width:{s}px;height:{s}px">{sv}</div></body></html>')
                    png=await pg.locator('#a').screenshot(omit_background=True)
                    im=Image.open(io.BytesIO(png)).convert('RGBA')
                    res['wx'][(k,s,theme)]=im
        await b.close()
    # 写 C
    def ident(s): return s.replace('-','_')
    with open(os.path.join(OUT,'icons_gen.c'),'w') as f:
        f.write('/* 自动生成：tools/gen_icons.py（来源：原型 core.js 的 IC / wIcon） */\n#include "kobi_assets.h"\n#include <string.h>\n\n')
        entries=[]
        for (n,s),a in res['line'].items():
            nm=f'ic_{ident(n)}_{s}'
            f.write(f'static const uint8_t {nm}_map[]={{'+','.join(str(x) for x in a)+'};\n')
            entries.append((n,s,nm))
        f.write('typedef struct{const char*n;uint8_t s;const uint8_t*map;}icon_ent_t;\nstatic const icon_ent_t ICONS[]={\n')
        for n,s,nm in entries: f.write(f' {{"{n}",{s},{nm}_map}},\n')
        f.write('};\n')
        f.write('''const uint8_t *kobi_icon_a8(const char *name, int size){
    for(unsigned i=0;i<sizeof(ICONS)/sizeof(ICONS[0]);i++) if(ICONS[i].s==size && strcmp(ICONS[i].n,name)==0) return ICONS[i].map;
    return NULL;
}
''')
        wents=[]
        for (k,s,t),im in res['wx'].items():
            nm=f'wx_{k}_{s}_{t}'
            px=im.tobytes()  # RGBA
            bgra=bytearray()
            for i in range(0,len(px),4): bgra+=bytes((px[i+2],px[i+1],px[i],px[i+3]))
            f.write(f'static const uint8_t {nm}_map[]={{'+','.join(str(x) for x in bgra)+'};\n')
            wents.append((k,s,t,nm))
        f.write('typedef struct{const char*k;uint8_t s;char t;const uint8_t*map;}wx_ent_t;\nstatic const wx_ent_t WX[]={\n')
        for k,s,t,nm in wents: f.write(f' {{"{k}",{s},\'{t}\',{nm}_map}},\n')
        f.write('};\nconst uint8_t *kobi_wx_argb(const char *kind,int size,bool dark){\n char t=dark?\'d\':\'l\';\n for(unsigned i=0;i<sizeof(WX)/sizeof(WX[0]);i++) if(WX[i].s==size&&WX[i].t==t&&strcmp(WX[i].k,kind)==0) return WX[i].map;\n return NULL;\n}\n')
    print('icons',len(entries),'wx',len(wents))
asyncio.run(main())
