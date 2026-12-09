#!/usr/bin/env python3
# 生成 r3.x 发布产物（目录 dist/r3，文件名与版本用 V）：分开 bin、合并镜像（从 0x0 烧）、偏移一致性校验、SHA256SUMS
# 用法：. kobi-sdk/env.sh 后  python tools/make_dist.py [构建目录]
import os, sys, shutil, hashlib, subprocess
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B=sys.argv[1] if len(sys.argv)>1 else '/home/sandbox/kobi-build'
R='r4'; V=os.environ.get('KOBI_V','r4.1')   # r4.0：合并 r3.2 对照修复 + r4 语音 + 设备管理协议 v1（App 对接）
D=os.environ.get('KOBI_DIST') or os.path.join(ROOT,'dist',R); shutil.rmtree(D,ignore_errors=True); os.makedirs(D)   # 整目录重新生成，不留旧版本文件
parts=[(0x2000,'bootloader/bootloader.bin','bootloader.bin'),(0x8000,'partition_table/partition-table.bin','partition-table.bin'),
       (0xf000,'ota_data_initial.bin','ota_data_initial.bin'),(0x20000,'kobi_os_fw.bin',f'kobi-os-fw-{V}-app.bin')]
# r4.0.1：先核 PSRAM XIP（开着且放不下即拒绝出包）
_xc=subprocess.run([sys.executable,os.path.join(ROOT,'tools','check_xip.py'),B],capture_output=True,text=True); print(_xc.stdout,end='')
if _xc.returncode!=0: sys.exit('check_xip 失败：PSRAM XIP 放不下，拒绝出包')
for off,src,dst in parts: shutil.copy(os.path.join(B,src),os.path.join(D,dst))
merged=os.path.join(D,f'kobi-os-fw-{V}-merged.bin')
args=[sys.executable,'-m','esptool','--chip','esp32c5','merge_bin','-o',merged,'--flash_mode','dio','--flash_freq','80m','--flash_size','32MB']
for off,_,dst in parts: args+=[hex(off),os.path.join(D,dst)]
subprocess.run(args,check=True,stdout=subprocess.DEVNULL)
m=open(merged,'rb').read(); ok=True
for off,_,dst in parts:
    b=open(os.path.join(D,dst),'rb').read(); same=m[off:off+len(b)]==b
    print(f'{off:#08x} {dst:28s} {len(b):>9d} B  {"一致" if same else "不一致"}'); ok&=same
gaps=[(0,0x2000)]+[(parts[i][0]+os.path.getsize(os.path.join(D,parts[i][2])),parts[i+1][0]) for i in range(len(parts)-1)]
for a,b in gaps:
    if any(x!=0xFF for x in m[a:b]): print('间隙非 0xFF',hex(a),hex(b)); ok=False
print('合并镜像',len(m),'B；全部一致' if ok else '存在不一致'); 
names=[dst for _,_,dst in parts]+[os.path.basename(merged)]
CV=os.environ.get('KOBI_CMP_V',V)   # r4.0.1：界面与 r4.0 相同，沿用 compare-r4.0 对照图
for cp in (f'compare-{CV}.png',f'compare-{CV}-dark.png'):
    if os.path.exists(os.path.join(ROOT,cp)): shutil.copy(os.path.join(ROOT,cp),os.path.join(D,cp))
    else: print('缺对照图',cp); ok=False
shutil.copy(os.path.join(ROOT,'protocol','API.md'),os.path.join(D,'API.md'))   # r4.0：设备管理协议（App 对接）随包
for extra in (('protocol','CHANGES-r4.1.md'),('docs','SECURITY-ROADMAP.md')):   # r4.1：协议 v1.1（D3）与安全路线图随包
    if os.path.exists(os.path.join(ROOT,*extra)): shutil.copy(os.path.join(ROOT,*extra),os.path.join(D,extra[1]))
_sr=os.environ.get('KOBI_SIZE_REPORT')   # r4.1：体积与 map 对比报告（esp_idf_size --diff 的输出）
if _sr and os.path.exists(_sr): shutil.copy(_sr,os.path.join(D,os.path.basename(_sr)))
with open(os.path.join(D,'SHA256SUMS.txt'),'w') as f:
    for n in names: f.write(hashlib.sha256(open(os.path.join(D,n),'rb').read()).hexdigest()+'  '+n+'\n')
# r3：合并镜像覆盖范围核实（从 0x0 到 app 末尾，中间间隙填 0xFF —— NVS 0x9000–0xF000 落在范围内会被抹成空白）
NVS=(0x9000,0xF000); FAT=0x1420000
covers_nvs=len(m)>=NVS[1]; covers_fat=len(m)>FAT
print(f'合并镜像覆盖 0x0–{len(m):#x}；NVS(0x9000) {"被覆盖（写成 0xFF，设置/Wi-Fi/绑定清空）" if covers_nvs else "不覆盖"}；FAT(/data @0x1420000) {"被覆盖" if covers_fat else "不覆盖"}')
# r2→r3 升级：只写 bootloader、分区表、ota_data、app、coredump（空白），保留 NVS 与 FAT
CD=(0x12000,0xE000)
blank=os.path.join(D,'coredump-blank.bin'); open(blank,'wb').write(b'\xff'*CD[1])
up_args=f'0x2000 bootloader.bin 0x8000 partition-table.bin 0xf000 ota_data_initial.bin {CD[0]:#x} coredump-blank.bin 0x20000 kobi-os-fw-{V}-app.bin'
sh=f'''#!/bin/sh
# Kobi OS r2 / r3 / r3.1 / r3.2 / r4.0 / r4.0.1 → {V} 升级（保留设置、Wi-Fi、配对和 /data 里的便签/日程/画作/聊天）
# 用法：sh upgrade-to-{V}.sh /dev/cu.usbmodem1101
# 只写 bootloader(0x2000)、分区表(0x8000)、ota_data(0xF000)、coredump(0x12000，写空白)、app(0x20000)；
# 不碰 NVS(0x9000–0xEFFF) 和 FAT(/data，0x1420000 起)。不要先 erase_flash。
set -e
PORT="${{1:?请给出串口，例如 /dev/cu.usbmodem1101}}"
cd "$(dirname "$0")"
esptool.py --chip esp32c5 -p "$PORT" -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 32MB {up_args}
echo "完成。按 RESET 或重新插拔 USB。"
'''
bat=f'''@echo off
REM Kobi OS r2/r3/r3.1/r3.2/r4.0/r4.0.1 -> {V} 升级（保留设置和 /data 数据）。用法：upgrade-to-{V}.bat COM5
REM 只写 bootloader / 分区表 / ota_data / coredump(空白) / app，不碰 NVS(0x9000) 和 FAT(/data)。不要先 erase_flash。
if "%1"=="" (echo 用法: upgrade-to-{V}.bat COM5 & exit /b 1)
cd /d "%~dp0"
esptool.py --chip esp32c5 -p %1 -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 32MB {up_args}
echo 完成。按 RESET 或重新插拔 USB。
'''
open(os.path.join(D,f'upgrade-to-{V}.sh'),'w').write(sh); open(os.path.join(D,f'upgrade-to-{V}.bat'),'w',newline='\r\n').write(bat)
readme=f'''Kobi OS {V} 烧录包 · 两种用法（详见 FLASHING.md）

A. 全新安装 / 从 r1 或出厂固件安装（清空全部数据）
   esptool.py --chip esp32c5 -p <端口> erase_flash
   esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash 0x0 kobi-os-fw-{V}-merged.bin
   说明：合并镜像从 0x0 写到应用末尾（{len(m):#x}），中间空隙填 0xFF，
         所以会覆盖 NVS(0x9000)：设置、Wi-Fi、蓝牙配对都会清空。/data(FAT) 不在合并镜像范围内，
         但全新安装前的 erase_flash 会把它一并擦掉。

B. 从 r2、r3、r3.1、r3.2、r4.0 或 r4.0.1 升级（r4.0 开不了机的板子也用这个，数据不丢）（保留设置和 /data 里的便签、日程、画作、聊天）
   macOS / Linux：sh upgrade-to-{V}.sh /dev/cu.usbmodem1101
   Windows：      upgrade-to-{V}.bat COM5
   等价命令：
   esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 32MB \\
     {up_args}
   r3 分区表只在原来空着的 0x12000 处加了 56 KiB coredump 分区，NVS / OTA / FAT 偏移与 r2 相同。
   bootloader 必须一起重烧：r3 开了应用回滚（APP_ROLLBACK），r2 的 bootloader 不支持。
   不要只用合并镜像升级 —— 那样会清掉 NVS。

校验：sha256sum -c SHA256SUMS.txt
'''
open(os.path.join(D,'README-flash.txt'),'w').write(readme)
with open(os.path.join(D,'SHA256SUMS.txt'),'a') as f:
    f.write(hashlib.sha256(open(blank,'rb').read()).hexdigest()+'  coredump-blank.bin\n')
# r3：烧录包、源码包、发布记录（版本、板型、配置摘要、测试结果）
import zipfile, json, datetime
fz=os.path.join(D,f'kobi-os-fw-{V}-flash.zip')
with zipfile.ZipFile(fz,'w',zipfile.ZIP_DEFLATED) as z:
    for n in names+['SHA256SUMS.txt','coredump-blank.bin',f'upgrade-to-{V}.sh',f'upgrade-to-{V}.bat','README-flash.txt']: z.write(os.path.join(D,n),n)
    z.write(os.path.join(ROOT,'FLASHING.md'),'FLASHING.md')
sz=os.path.join(D,f'kobi-fw-{V}-src.zip')
subprocess.run(['git','-C',ROOT,'archive','--format=zip','-o',sz,'HEAD'],check=True)
# 源码包核查：不含私钥（只允许 main/ota_pub.pem 公钥）、不含构建目录与本地数据
with zipfile.ZipFile(sz) as z: zn=z.namelist()
bad=[n for n in zn if (n.endswith('.pem') and n!='main/ota_pub.pem') or 'ota_keys/' in n or 'private' in n.lower()
     or n.split('/')[0] in ('build','build-host','build-sim','managed_components') or n.startswith('build-') or (n.startswith('dist/') and not n.endswith('/') and not os.path.basename(n).startswith(('RELEASE-','SHA256SUMS')))]
print('源码包',len(zn),'个文件；私钥 / 构建目录', '无' if not bad else bad[:5]); ok&=not bad
cfg=open(os.path.join(ROOT,'sdkconfig'),'rb').read(); pt=open(os.path.join(ROOT,'partitions.csv'),'rb').read()
rel={'firmware':V,'board':'esp32c5-touch-lcd-2.8','built':datetime.datetime.now().isoformat(timespec='seconds'),
     'git':subprocess.run(['git','-C',ROOT,'rev-parse','--short','HEAD'],capture_output=True,text=True).stdout.strip(),
     'sdkconfig_sha256':hashlib.sha256(cfg).hexdigest(),'partitions_sha256':hashlib.sha256(pt).hexdigest(),
     'app_size':os.path.getsize(os.path.join(D,f'kobi-os-fw-{V}-app.bin')),
     'app_partition':0xA00000,'app_partition_used_pct':round(os.path.getsize(os.path.join(D,f'kobi-os-fw-{V}-app.bin'))*100/0xA00000,2),
     'tests':open(os.path.join(ROOT,'tests/last_run.txt')).read().strip() if os.path.exists(os.path.join(ROOT,'tests/last_run.txt')) else '',
     'hardware_verified':False,'changes':os.environ.get('KOBI_CHANGES','r4.0：r3.2 对照修复 + r4 语音 + 设备管理协议 v1（App 对接，局域网 HTTP+WebSocket，屏幕 6 位码配对换令牌）+ 五项设置生效（字号、NTP、语速、提醒方式、°F）+ NVS 迁移；修 App 新建日程被设备隔离、mDNS TXT 补 paired；分区表与 r3 相同'),
     'protocol':os.environ.get('KOBI_PROTO','API.md（设备管理协议 v1，proto=1）'),'known_not_done':json.loads(os.environ.get('KOBI_KNOWN','["sched.remindLead（全局提前提醒）未接，设备按每条日程自己的 remind"]')),
     'merged_covers':f'0x0-{len(m):#x}','merged_overwrites_nvs':covers_nvs,'merged_overwrites_fat':covers_fat,
     'upgrade_from_r2_r3_r31_r32_r40_r401':f'upgrade-to-{V}.sh/.bat：写 '+up_args+'，保留 NVS 与 FAT',
     'psram_xip':False,'memory_check':_xc.stdout.strip().splitlines(),
     'flash_encryption':False,'secure_boot':False,'ota_signing_key':'开发密钥：固件内置公钥 main/ota_pub.pem 对应 tools/ota_keys/dev_private.pem（不进 git、不进源码包），正式发布前必须换成自己的密钥对'}
json.dump(rel,open(os.path.join(D,f'RELEASE-{V}.json'),'w'),ensure_ascii=False,indent=1)
# 最终校验文件：目录里除 SHA256SUMS.txt 外的全部产物（含升级脚本、源码包、发布记录、烧录包）
with open(os.path.join(D,'SHA256SUMS.txt'),'w') as f:
    for n in sorted(os.listdir(D)):
        if n!='SHA256SUMS.txt': f.write(hashlib.sha256(open(os.path.join(D,n),'rb').read()).hexdigest()+'  '+n+'\n')
sys.exit(0 if ok else 1)
