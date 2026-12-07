#!/usr/bin/env python3
# 原型元素量尺：python3 sim/proto_rects.py <page> [light|dark] [hh:mm]
# 冻结原型时钟（默认 2026-12-06 14:36，与原型参考截图一致），列出可见元素的位置/尺寸/字号/字重/颜色/圆角，用于逐页对齐固件布局。只读原型，不改原型。
import sys, asyncio, json
from playwright.async_api import async_playwright
page_id = sys.argv[1]; theme = sys.argv[2] if len(sys.argv) > 2 else 'light'
hm = sys.argv[3] if len(sys.argv) > 3 else '14:36'
H, M = map(int, hm.split(':'))
FREEZE = """(()=>{const R=Date;const T=new R(2026,11,6,%d,%d,0).getTime();const t0=R.now();
class D extends R{constructor(...a){if(a.length)super(...a);else super(T+(R.now()-t0))} static now(){return T+(R.now()-t0)}}
window.Date=D})();""" % (H, M)
JS = r"""()=>{const out=[];const sc=document.querySelector('#screen')||document.body;
for(const e of document.querySelectorAll('#screen *, .page *')){const r=e.getBoundingClientRect();if(r.width<1||r.height<1)continue;
 const cs=getComputedStyle(e);if(cs.visibility==='hidden'||+cs.opacity===0)continue;
 let txt='';for(const n of e.childNodes)if(n.nodeType===3)txt+=n.textContent.trim();
 const bg=cs.backgroundColor!=='rgba(0, 0, 0, 0)'?cs.backgroundColor:'';
 if(!txt&&!bg&&e.tagName!=='svg'&&!(cs.borderTopWidth!=='0px'))continue;
 out.push([e.tagName.toLowerCase()+(e.className&&typeof e.className==='string'?'.'+e.className.trim().replace(/\s+/g,'.'):''),Math.round(r.x*10)/10,Math.round(r.y*10)/10,Math.round(r.width*10)/10,Math.round(r.height*10)/10,txt.slice(0,30),cs.fontSize,cs.fontWeight,cs.color,bg,cs.borderRadius,cs.borderTopWidth!=='0px'?cs.borderTopWidth+' '+cs.borderTopColor:''])}
return out}"""
async def main():
    async with async_playwright() as p:
        b = await p.chromium.launch()
        ctx = await b.new_context(viewport={'width': 320, 'height': 240}, device_scale_factor=2)
        await ctx.add_init_script(FREEZE)
        pg = await ctx.new_page()
        await pg.goto(f'file:///workspace/work/kobi-os/kobi-os-m3e.html?bare=1&k=1&noboot=1&shoot=1&theme={theme}&page={page_id}')
        await pg.wait_for_timeout(1200)
        for row in await pg.evaluate(JS):
            if row[1] > 330 or row[2] > 250: continue
            print(' | '.join(str(x) for x in row if x != ''))
        await b.close()
asyncio.run(main())
