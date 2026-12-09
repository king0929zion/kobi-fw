#!/usr/bin/env python3
# 生成全部页面的模拟器截图（浅色 + 深色）并转 PNG
import subprocess, os, sys
from PIL import Image
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT=os.path.join(ROOT,'sim/shots')
PAGES=[('01-desktop','home'),('02-ai','go ai'),('03-apps','go apps'),('04-control','go control'),('05-notif','go notif'),
 ('06-clock','go clock'),('07-weather','go weather'),('08-notes','go notes'),('09-noteEdit','go noteEdit 1'),('10-timer','go timer'),
 ('11-timerSet','go timerSet'),('12-calendar','go calendar'),('13-eventEdit','go eventEdit'),('14-calc','go calc'),('15-pomo','go pomo'),
 ('16-pomoSet','go pomoSet'),('17-draw','go draw'),('18-drawGallery','go drawGallery'),('19-store','go store'),('20-storeDetail','go storeDetail'),
 ('21-storeSearch','go storeSearch'),('22-storeApps','go storeApps'),('23-settings','go settings'),('24-personal','go personal'),
 ('25-appearance','go appearance'),('26-kname','go kname'),('27-persona','go persona'),('28-voice','go voice'),('29-aisvc','go aisvc'),
 ('30-models','go models'),('31-defmodel','go defmodel'),('32-voicesvc','go voicesvc'),('33-stt','go stt'),('34-tts','go tts'),
 ('35-memory','go memory'),('36-chats','go chats'),('37-ltm','go ltm'),('38-network','go network'),('39-wifi','go wifi'),('40-bt','go bt'),
 ('41-display','go display'),('42-storage','go storage'),('43-about','go about'),('44-update','go update'),('45-keyboard','go keyboard'),('46-kbpw','go kbpw'),('47-city','go city')]
SHOT_TIME={('dark','06-clock'):'14:37'}
def run(theme):
    import shutil; shutil.rmtree(os.path.join(ROOT,'build-sim/data'),ignore_errors=True)
    # r3.2 公平对照：与原型参考截图同一输入。shootmode = 原型 ?shoot=1（冻结装饰动画）；
    # 原型截图是按实时钟拍的，深色时钟页拍摄时刻为 14:37，其余为 14:36（见各截图上的时间）
    # r4.1：新建日程的默认提前量改为读设置 sched.remindLead（出厂 10）；原型同一份模拟数据里是「提前 15 分钟」，对照时设成 15
    lines=['shootmode 1','time 14:36','rlead 15','wait 300']
    if theme=='dark': lines.append('theme dark')
    for name,cmd in PAGES:
        tm=SHOT_TIME.get((theme,name))
        if tm: lines.append(f'time {tm}')
        lines+=['home','wait 80',cmd,'wait 900',f'shot {theme}-{name}']
        if tm: lines.append('time 14:36')
        if cmd in ('go keyboard','go kbpw'): lines+=['press 14 13','release','wait 400']
    sc=os.path.join(ROOT,f'build-sim/shots_{theme}.txt'); open(sc,'w').write('\n'.join(lines)+'\n')
    os.makedirs(OUT,exist_ok=True)
    r=subprocess.run([os.path.join(ROOT,'build-sim/kobi_sim'),sc,OUT],cwd=ROOT,capture_output=True,text=True,timeout=600)
    print(r.stdout[-800:],r.stderr[-800:])
if __name__=='__main__':
    for t in sys.argv[1:] or ['light','dark']: run(t)
    for f in os.listdir(OUT):
        if f.endswith('.ppm'):
            Image.open(os.path.join(OUT,f)).save(os.path.join(OUT,f[:-4]+'.png')); os.remove(os.path.join(OUT,f))
