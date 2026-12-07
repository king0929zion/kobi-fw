# 生成 LVGL 字体：GB2312 全部 6763 字（一级 3755 + 二级 3008）+ 原型中出现的全部字符 + ASCII；□ 作为生僻字占位
# 字体：Noto Sans SC（Regular/Bold/Light，SIL OFL），4bpp，RLE 压缩
import os, re, subprocess, glob, sys
SRC='/workspace/work/kobi-os/src'
FONTS='/workspace/work/kobi-sdk/fonts'
CONV='/workspace/work/kobi-sdk/node/node_modules/.bin/lv_font_conv'
OUT=sys.argv[1]
os.makedirs(OUT,exist_ok=True)
proto=set()
for f in glob.glob(SRC+'/*.js')+glob.glob(SRC+'/*.css'):
    for ch in open(f,encoding='utf8').read():
        if ord(ch)>=0x80: proto.add(ch)
# 固件自己 UI 里出现的字
for f in glob.glob('/workspace/work/kobi-fw/components/kobi_ui/src/*.c')+glob.glob('/workspace/work/kobi-fw/components/kobi_ui/src/*.inc')+glob.glob('/workspace/work/kobi-fw/main/*.c'):
    for ch in open(f,encoding='utf8').read():
        if ord(ch)>=0x80: proto.add(ch)
gb=set()
for hi in range(0xB0,0xF8):
    for lo in range(0xA1,0xFF):
        try: gb.add(bytes([hi,lo]).decode('gb2312'))
        except: pass
extra=set('□，。、；：？！“”‘’（）《》【】—…·～￥％℃°↑↓←→√π±×÷≈≠≤≥∞²³¹⁰ⁿ₀₁₂ₐ⁻')
def write(path,chars):
    open(path,'w',encoding='utf8').write(''.join(sorted(chars)))
full=proto|gb|extra
small=proto|extra
# 过滤掉 emoji 等不在字体里的字符
full={c for c in full if ord(c)<0x10000 and not (0xD800<=ord(c)<0xE000)}
small={c for c in small if ord(c)<0x10000 and not (0xD800<=ord(c)<0xE000)}
jobs=[
 ('kobi_font_r11','Regular',11,full),('kobi_font_r12','Regular',12,full),('kobi_font_r13','Regular',13,full),
 ('kobi_font_r16','Regular',16,small),('kobi_font_r20','Regular',20,small),('kobi_font_b12','Bold',12,full),('kobi_font_b14','Bold',14,full),('kobi_font_b16','Bold',16,small),('kobi_font_b20','Bold',20,small),('kobi_font_b10','Bold',10,small),('kobi_font_b11','Bold',11,small),('kobi_font_b13','Bold',13,small),
]
digits='0123456789:°.-+−% '
calcset='0123456789.+-−×÷=()[]{}√π∠°^²³⁻¹ⁿ/,:;!|eEsincotaglbxyABCDEFMRrSv ±≈≤≥∞_·…%错误'
big=[('kobi_font_r26','Regular',26,calcset+'abcdefghijklmnopqrstuvwxyz'),('kobi_font_r28','Regular',28,calcset+'abcdefghijklmnopqrstuvwxyz'),('kobi_font_d22','Regular',22,'0123456789:.-−+/ MBKG'),('kobi_font_d26','Regular',26,digits),('kobi_font_d42','Regular',42,digits),('kobi_font_d24','Regular',24,'0123456789:.-−+/ MBKG'),('kobi_font_d38','Regular',38,digits),('kobi_font_d46','Regular',46,digits),('kobi_font_d62','Regular',62,digits),('kobi_font_l76','Light',76,digits)]
procs=[]
ONLY=[x for x in os.environ.get('ONLY','').split(',') if x]
jobs=[j for j in jobs if not ONLY or j[0] in ONLY]
big=[j for j in big if not ONLY or j[0] in ONLY]
for name,w,size,chars in jobs:
    sym=''.join(sorted(chars))
    args=[CONV,'--no-prefilter','--bpp','4','--size',str(size),'--format','lvgl','-o',f'{OUT}/{name}.c',
          '--font',f'{FONTS}/NotoSansSC-{w}.otf','-r','0x20-0x7E','--symbols',sym]
    # ☐☑（便签勾选框）Noto Sans SC 没有，从 DejaVu Sans 补
    args+=['--font','/usr/share/fonts/truetype/dejavu/DejaVuSans%s.ttf'%('-Bold' if w=='Bold' else ''),'-r','0x2610-0x2611']
    procs.append(subprocess.Popen(args,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE))
for name,w,size,chars in big:
    args=[CONV,'--bpp','4','--size',str(size),'--format','lvgl','-o',f'{OUT}/{name}.c',
          '--font',f'{FONTS}/NotoSansSC-{w}.otf','--symbols',chars]
    procs.append(subprocess.Popen(args,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE))
for p in procs:
    _,e=p.communicate()
    if p.returncode: print('ERR',e.decode()[:400])
print('full',len(full),'small',len(small))
