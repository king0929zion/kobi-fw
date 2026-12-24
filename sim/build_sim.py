#!/usr/bin/env python3
# 构建无头模拟器：LVGL（与固件同版本 9.5.0，取自 managed_components）+ kobi_ui + kobi_core + sim
import os, sys, subprocess, glob, concurrent.futures as cf
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CC=os.environ.get('CC','/workspace/kobi-sdk/bin/cc' if os.path.exists('/workspace/kobi-sdk/bin/cc') else '/workspace/work/kobi-sdk/bin/cc')
IDF=os.environ.get('IDF_PATH','/workspace/kobi-sdk/esp-idf' if os.path.isdir('/workspace/kobi-sdk/esp-idf') else '/workspace/work/kobi-sdk/esp-idf')
LV=os.environ.get('LVGL_DIR',os.path.join(ROOT,'managed_components/lvgl__lvgl'))
OUT=os.path.join(ROOT,'build-sim'); os.makedirs(OUT,exist_ok=True)
OPT=os.environ.get('SIM_OPT','-O0')
inc=['-I'+os.path.join(ROOT,'sim'),'-I'+LV,'-I'+os.path.join(ROOT,'components/kobi_ui/include'),'-I'+os.path.join(ROOT,'components/kobi_ui/src'),
     '-I'+os.path.join(ROOT,'components/kobi_core/include'),'-I'+os.path.join(ROOT,'components/kobi_voice/include'),'-I'+IDF+'/components/json/cJSON']
# r4.2：kota（OTA 验签）用 mbedtls —— 与主机测试同一个库（tests/build_mbedtls_host.sh，取自 IDF 5.5.6 源码）
MBED=next((d for d in ('/workspace/kobi-sdk-556/esp-idf','/workspace/kobi-sdk/esp-idf') if os.path.isdir(d)),IDF)+'/components/mbedtls/mbedtls'
MBEDLIB=os.path.join(ROOT,'build-host/libmbedcrypto_host.a')
if not os.path.exists(MBEDLIB): subprocess.run(['sh',os.path.join(ROOT,'tests/build_mbedtls_host.sh')],check=True,env=dict(os.environ,CC=CC))
inc.append('-I'+MBED+'/include')
flags=[OPT,'-g0','-fno-sanitize=undefined','-DLV_CONF_INCLUDE_SIMPLE=1','-DLV_LVGL_H_INCLUDE_SIMPLE=1','-DKOBI_SIM=1','-w']
srcs=[f for f in glob.glob(LV+'/src/**/*.c',recursive=True)]
RES=[l.strip() for l in open(os.path.join(ROOT,'tools/res_fonts.txt'),encoding='utf8') if l.startswith('kobi_font_')]
srcs+=glob.glob(ROOT+'/components/kobi_ui/src/*.c')+[f for f in glob.glob(ROOT+'/components/kobi_ui/fonts/*.c') if os.path.basename(f)[:-2] not in RES]+glob.glob(ROOT+'/components/kobi_ui/assets/*.c')
srcs+=glob.glob(ROOT+'/components/kobi_core/src/*.c')+glob.glob(ROOT+'/components/kobi_voice/src/*.c')+[IDF+'/components/json/cJSON/cJSON.c']+glob.glob(ROOT+'/sim/*.c')+[ROOT+'/tests/kv_port_posix.c']
icons=os.path.join(ROOT,'components/kobi_ui/assets/icons_gen.c')
packed=os.path.join(OUT,'icons_lz.c')
subprocess.run([sys.executable,os.path.join(ROOT,'tools/pack_icons.py'),icons,packed],check=True)
srcs[srcs.index(icons)]=packed
def obj(s): return os.path.join(OUT,s.replace(ROOT,'').replace('/workspace','').strip('/').replace('/','_')+'.o')
def comp(s):
    o=obj(s)
    if os.path.exists(o) and os.path.getmtime(o)>os.path.getmtime(s) and not any(x in s for x in ('/kobi_ui/src/','/sim/','/kobi_core/','/kobi_voice/','/tests/')): return o,None
    if os.path.exists(o) and os.path.getmtime(o)>os.path.getmtime(s) and '/fonts/' in s: return o,None
    r=subprocess.run([CC,'-c']+flags+inc+[s,'-o',o],capture_output=True,text=True)
    return o,(r.stderr if r.returncode else None)
# r4.2：字库在资源包里（与设备同一个 gen_res.py）
subprocess.run([sys.executable,os.path.join(ROOT,'tools/gen_res.py'),os.path.join(ROOT,'components/kobi_ui/fonts'),os.path.join(OUT,'kobi-res.bin'),'--ver','1','--tag','r4.2'],check=True)
errs=[]
with cf.ThreadPoolExecutor(int(os.environ.get('J','3'))) as ex:
    res=list(ex.map(comp,srcs))
for o,e in res:
    if e: errs.append(e)
if errs:
    print('\n'.join(errs)[:6000]); sys.exit(1)
r=subprocess.run([CC]+[o for o,_ in res]+[MBEDLIB,'-lm','-lpthread','-o',os.path.join(OUT,'kobi_sim')],capture_output=True,text=True)
print(r.stderr[:3000]); sys.exit(r.returncode)
