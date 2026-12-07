#!/usr/bin/env python3
# 快速对照：python3 sim/pair.py light 42-storage 27-persona … → /tmp/pair.png（左原型 右固件，2× 放大）
import sys,os
from PIL import Image
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
t=sys.argv[1]; names=sys.argv[2:]
img=Image.new('RGB',(1290,len(names)*490),'#888')
for i,n in enumerate(names):
    p=f'/workspace/work/kobi-os/shots/{t}/{n}.png'
    if os.path.exists(p): img.paste(Image.open(p).convert('RGB').resize((640,480)),(0,i*490))
    img.paste(Image.open(f'{ROOT}/sim/shots/{t}-{n}.png').convert('RGB').resize((640,480),Image.NEAREST),(650,i*490))
img.save('/tmp/pair.png')
