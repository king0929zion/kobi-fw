#!/usr/bin/env python3
# 无阴影自检 + 帧率实测：python3 sim/audit.py → sim/scores/audit.txt
import subprocess, os, re, sys
sys.path.insert(0, os.path.dirname(__file__))
from shots import PAGES, ROOT
lines=['wait 300','selftest']
for theme in ('light','dark'):
    lines.append(f'theme {theme}')
    for name,cmd in PAGES:
        lines+=['home','wait 80',cmd,'wait 900',f'audit {theme}-{name}']
    # r4 语音：语音对话设置页（三段式 / 实时、未配置 / 已配置）与 AI 页语音状态（聆听 / 思考 / 说话 / 错误）
    lines+=['home','wait 80','go voicechat','wait 900',f'audit {theme}-voicechat-nocfg','voicecfg',
            'home','wait 80','go voicechat','wait 900',f'audit {theme}-voicechat','vmode 1','home','wait 80','go voicechat','wait 900',f'audit {theme}-voicechat-rt','vmode 0',
            'home','wait 80','go ai','wait 900','vev 1 2','wait 300',f'audit {theme}-ai-voice-listen','vev 1 3','wait 300',f'audit {theme}-ai-voice-think',
            'vev 1 4','wait 300',f'audit {theme}-ai-voice-speak','vev 1 5','vev 8 3','wait 300',f'audit {theme}-ai-voice-error','vev 1 0','wait 300']
    # r4.0：配对码浮层、闹钟响铃、闹钟页、12 小时制+秒的时钟、息屏时钟
    lines+=['home','wait 80','kapi pair','wait 300',f'audit {theme}-api-paircode','kapi unpair',
            'home','wait 80','kapi ring','wait 400',f'audit {theme}-api-alarm-ring','kapi ringstop',
            'home','wait 80','go alarms','wait 900',f'audit {theme}-api-alarms',
            'kapi clockfmt','home','wait 80','go clock','wait 900',f'audit {theme}-api-clock-12h','kapi clockdef',
            'home','wait 80','kapi aod','wait 300',f'audit {theme}-api-aod','kapi aodoff','wait 200']
    # r4.3：人设与称呼、息屏与夜间（开 / 关夜间模式）两页；桌面情绪（无聊气泡、好奇）与夜间睡着 / 唤醒
    lines+=['home','wait 80','r43set {"kobi":{"callUser":"皇上","speechStyle":"classical"}}','go personaCall','wait 900',f'audit {theme}-r43-personaCall',
            'home','wait 80','go power','wait 900',f'audit {theme}-r43-power','r43set {"power":{"nightMode":true}}','home','wait 80','go power','wait 900',f'audit {theme}-r43-power-night',
            'r43set {"power":{"nightMode":false},"display":{"screenOffSec":0}}','home','wait 300','skip 361000',f'audit {theme}-r43-mood-bored',
            'appconn','wait 300',f'audit {theme}-r43-mood-curious','r43set {"display":{"screenOffSec":120},"kobi":{"callUser":"","speechStyle":"natural"}}','home','wait 300']
    for ov in ('confirm','menu','dialog','toast','banner'):
        lines+=['home','wait 80','go settings','wait 600',f'overlay {ov}','wait 600',f'audit {theme}-overlay-{ov}']
    lines+=['home','wait 80','go keyboard','wait 600',f'audit {theme}-keyboard-open','kbtype nihao','wait 100',f'audit {theme}-keyboard-pinyin','home','wait 300',f'audit {theme}-after-home']
# 帧率：典型动画（虚拟时间 1000ms 内的渲染帧数与每帧主机耗时）
lines+=['theme light','home','wait 500','fps 1000 desktop-idle',
 'go apps','fps 600 desk-to-apps','home','wait 200',
 'go settings','fps 600 sub-transition-in','back','fps 600 sub-transition-back',
 'go keyboard','fps 500 keyboard-slide-in','home','wait 200',
 'go settings','wait 500','overlay dialog','fps 500 dialog-pop','home','wait 200',
 'go settings','wait 500','overlay menu','fps 500 menu-pop','home','wait 200',
 'go timer','wait 500','press 245 112','release','fps 1000 timer-running',
 'home','wait 200','go ai','fps 600 desk-to-ai']
sc=os.path.join(ROOT,'build-sim/audit.txt'); open(sc,'w').write('\n'.join(lines)+'\n')
import shutil; shutil.rmtree(os.path.join(ROOT,'build-sim/data'),ignore_errors=True)
r=subprocess.run([os.path.join(ROOT,'build-sim/kobi_sim'),sc,'/tmp'],cwd=ROOT,capture_output=True,text=True,timeout=600)
out=r.stdout
os.makedirs(os.path.join(ROOT,'sim/scores'),exist_ok=True)
open(os.path.join(ROOT,'sim/scores/audit.txt'),'w').write(out)
au=re.findall(r'AUDIT (\S+): 对象 (\d+) 个，阴影/描边违规 (\d+) 处',out)
print('audited states',len(au),'objects total',sum(int(a[1]) for a in au),'violations',sum(int(a[2]) for a in au))
for l in out.splitlines():
    if l.startswith('FPS') or l.startswith('STATS') or l.startswith('SELFTEST'): print(l)
bad=[a for a in au if a[2]!='0']
print('bad:',bad[:10])
