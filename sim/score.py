#!/usr/bin/env python3
# 每页差异分数：原型（640×480 → 320×240 LANCZOS）对比固件模拟器截图
# MAE = RGB 平均绝对差（0–255），SSIM = 灰度结构相似度（高斯窗 σ=1.5），score = MAE + 100×(1−SSIM)
import os, sys, json, numpy as np
from PIL import Image
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROTO='/workspace/work/kobi-os/shots'; SIM=os.path.join(ROOT,'sim/shots')
def gauss(img,s=1.5):
    r=int(3*s); k=np.exp(-np.arange(-r,r+1)**2/(2*s*s)); k/=k.sum()
    p=np.pad(img,r,mode='reflect')
    t=np.apply_along_axis(lambda v:np.convolve(v,k,'valid'),1,p)
    return np.apply_along_axis(lambda v:np.convolve(v,k,'valid'),0,t)
def ssim(a,b):
    C1=(0.01*255)**2; C2=(0.03*255)**2
    ma,mb=gauss(a),gauss(b); saa=gauss(a*a)-ma*ma; sbb=gauss(b*b)-mb*mb; sab=gauss(a*b)-ma*mb
    return float((((2*ma*mb+C1)*(2*sab+C2))/((ma*ma+mb*mb+C1)*(saa+sbb+C2))).mean())
def score(theme,name):
    p=os.path.join(PROTO,theme,name+'.png'); s=os.path.join(SIM,f'{theme}-{name}.png')
    if not os.path.exists(p) or not os.path.exists(s): return None
    A=np.asarray(Image.open(p).convert('RGB').resize((320,240),Image.LANCZOS),dtype=np.float64)
    B=np.asarray(Image.open(s).convert('RGB'),dtype=np.float64)
    mae=float(np.abs(A-B).mean())
    g=lambda X:X@np.array([0.299,0.587,0.114])
    ss=ssim(g(A),g(B))
    return {'mae':round(mae,2),'ssim':round(ss,4),'score':round(mae+100*(1-ss),2)}
def all_scores(themes=('light','dark')):
    out={}
    for t in themes:
        names=sorted(f[len(t)+1:-4] for f in os.listdir(SIM) if f.startswith(t+'-') and f.endswith('.png'))
        out[t]={n:score(t,n) for n in names}
    return out
if __name__=='__main__':
    tag=sys.argv[1] if len(sys.argv)>1 else 'now'
    only=sys.argv[2].split(',') if len(sys.argv)>2 else None
    res=all_scores()
    if only: res={t:{n:v for n,v in d.items() if any(n.startswith(o) for o in only)} for t,d in res.items()}
    path=os.path.join(ROOT,f'sim/scores/{tag}.json')
    if not only: json.dump(res,open(path,'w'),ensure_ascii=False,indent=1)
    for t,d in res.items():
        items=sorted([(v['score'],n,v) for n,v in d.items() if v],reverse=True)
        print(t,'avg score %.2f'%(sum(x[0] for x in items)/max(1,len(items))))
        for sc,n,v in items[: (len(items) if only else 15)]: print(f'  {n:16s} score {sc:6.2f}  mae {v["mae"]:5.2f}  ssim {v["ssim"]:.3f}')
