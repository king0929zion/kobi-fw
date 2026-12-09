#!/usr/bin/env python3
# 对比图：每组「原型 HTML 截图 | 固件模拟器截图」，同尺寸 320×240
import os, sys, json
from PIL import Image, ImageDraw, ImageFont
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROTO='/workspace/work/kobi-os/shots'
SIM=os.path.join(ROOT,'sim/shots')
_F=[f for f in ('/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc','/workspace/work/kobi-sdk/fonts/NotoSansSC-Regular.otf',os.path.join(ROOT,'managed_components/lvgl__lvgl/scripts/built_in_font/SourceHanSansSC-Normal.otf')) if os.path.exists(f)][0]
font=ImageFont.truetype(_F,14)
def sheet(theme,out,only=None,cols=3,tag='r2',scores=None,prev=None,ptag='r1'):
    names=sorted(f[len(theme)+1:-4] for f in os.listdir(SIM) if f.startswith(theme+'-') and f.endswith('.png'))
    if only: names=[n for n in names if any(n.startswith(o) for o in only)]
    W,H=320,240; pw=W*2+10; ph=H+24
    rows=(len(names)+cols-1)//cols
    img=Image.new('RGB',(cols*(pw+20)+20,rows*(ph+14)+50),'#E9E6EF' if theme=='light' else '#1A1820')
    d=ImageDraw.Draw(img)
    d.text((20,12),f'Kobi OS 固件 {tag} 对比（{"浅色" if theme=="light" else "深色"}）· 每组左：原型 HTML，右：固件模拟器 · 差异分数越低越接近（MAE+100×(1−SSIM)）'+(f' · 平均 {sum(v["score"] for v in scores[theme].values() if v)/len([v for v in scores[theme].values() if v]):.2f}' if scores else '')+(f'（{ptag} {sum(v["score"] for v in prev[theme].values() if v)/len([v for v in prev[theme].values() if v]):.2f}）' if prev else ''),fill='#333' if theme=='light' else '#ddd',font=font)
    for i,n in enumerate(names):
        x=20+(i%cols)*(pw+20); y=44+(i//cols)*(ph+14)
        d.text((x,y),n,fill='#333' if theme=='light' else '#ddd',font=font)
        if scores and scores[theme].get(n):
            sc=scores[theme][n]['score']; col='#2E7D32' if sc<15 else '#B26A00' if sc<30 else '#C62828'
            lab=f'分数 {sc:.1f}'
            if prev and prev[theme].get(n): lab+=f'（{ptag} {prev[theme][n]["score"]:.1f}）'
            tw=d.textlength(lab,font=font); d.text((x+pw-tw,y),lab,fill=col,font=font)
        p=os.path.join(PROTO,theme,n+'.png')
        if os.path.exists(p): img.paste(Image.open(p).convert('RGB').resize((W,H),Image.LANCZOS),(x,y+20))
        else: d.rectangle([x,y+20,x+W,y+20+H],outline='#999'); d.text((x+90,y+120),'原型无此页',fill='#999',font=font)
        img.paste(Image.open(os.path.join(SIM,f'{theme}-{n}.png')).convert('RGB'),(x+W+10,y+20))
    img.save(out)
    print(out,img.size)
if __name__=='__main__':
    tag=sys.argv[1] if len(sys.argv)>1 else 'r2'
    S=json.load(open(os.path.join(ROOT,f'sim/scores/{tag}.json')))
    PT={'r2':'r1','r3':'r2','r3.2':'base_r31_fair','r4.0':'r3.2','r4.1':'r4.0'}.get(tag); PL={'base_r31_fair':'r3.1'}.get(PT,PT)   # r3.2：与同条件下的 r3.1 基线比较
    P=json.load(open(os.path.join(ROOT,f'sim/scores/{PT}.json'))) if PT else None
    sheet('light',os.path.join(ROOT,f'compare-{tag}.png'),tag=tag,scores=S,prev=P,ptag=PL)
    sheet('dark',os.path.join(ROOT,f'compare-{tag}-dark.png'),tag=tag,scores=S,prev=P,ptag=PL)
