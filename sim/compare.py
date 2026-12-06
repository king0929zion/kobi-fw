#!/usr/bin/env python3
# 对比图：每组「原型 HTML 截图 | 固件模拟器截图」，同尺寸 320×240
import os, sys
from PIL import Image, ImageDraw, ImageFont
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROTO='/workspace/work/kobi-os/shots'
SIM=os.path.join(ROOT,'sim/shots')
font=ImageFont.truetype('/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc',14)
def sheet(theme,out,only=None,cols=3):
    names=sorted(f[len(theme)+1:-4] for f in os.listdir(SIM) if f.startswith(theme+'-') and f.endswith('.png'))
    if only: names=[n for n in names if any(n.startswith(o) for o in only)]
    W,H=320,240; pw=W*2+10; ph=H+24
    rows=(len(names)+cols-1)//cols
    img=Image.new('RGB',(cols*(pw+20)+20,rows*(ph+14)+50),'#E9E6EF' if theme=='light' else '#1A1820')
    d=ImageDraw.Draw(img)
    d.text((20,12),f'Kobi OS 固件 r1 对比（{"浅色" if theme=="light" else "深色"}）· 每组左：原型 HTML，右：固件模拟器',fill='#333' if theme=='light' else '#ddd',font=font)
    for i,n in enumerate(names):
        x=20+(i%cols)*(pw+20); y=44+(i//cols)*(ph+14)
        d.text((x,y),n,fill='#333' if theme=='light' else '#ddd',font=font)
        p=os.path.join(PROTO,theme,n+'.png')
        if os.path.exists(p): img.paste(Image.open(p).convert('RGB').resize((W,H),Image.LANCZOS),(x,y+20))
        else: d.rectangle([x,y+20,x+W,y+20+H],outline='#999'); d.text((x+90,y+120),'原型无此页',fill='#999',font=font)
        img.paste(Image.open(os.path.join(SIM,f'{theme}-{n}.png')).convert('RGB'),(x+W+10,y+20))
    img.save(out)
    print(out,img.size)
if __name__=='__main__':
    sheet('light',os.path.join(ROOT,'compare-r1.png'))
    sheet('dark',os.path.join(ROOT,'compare-r1-dark.png'))
