#!/usr/bin/env python3
# 生成 r3.x 发布产物（目录 dist/r3，文件名与版本用 V）：分开 bin、合并镜像（从 0x0 烧）、偏移一致性校验、SHA256SUMS
# 用法：. kobi-sdk/env.sh 后  python tools/make_dist.py [构建目录]
import os, sys, shutil, hashlib, subprocess, json
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B=sys.argv[1] if len(sys.argv)>1 else '/home/sandbox/kobi-build'
R='r4'; V=os.environ.get('KOBI_V','r4.3.1')   # r4.3.1 热修：res 分区移到 16 MiB 以下（分区表变化，必须 USB 全新安装）、Wi-Fi 驱动初始化、卡顿
D=os.environ.get('KOBI_DIST') or os.path.join(ROOT,'dist',R); shutil.rmtree(D,ignore_errors=True); os.makedirs(D)   # 整目录重新生成，不留旧版本文件
APP_PART=0x520000; RES_OFF=0xA60000; RES_PART=0x5A0000; PTAB='kobi-pt-r431'   # r4.3.1 分区表（与 partitions.csv / kota.c 一致）
parts=[(0x2000,'bootloader/bootloader.bin','bootloader.bin'),(0x8000,'partition_table/partition-table.bin','partition-table.bin'),
       (0xf000,'ota_data_initial.bin','ota_data_initial.bin'),(0x20000,'kobi_os_fw.bin',f'kobi-os-fw-{V}-app.bin'),
       (RES_OFF,'kobi-res.bin','kobi-res.bin')]   # 资源分区 res（字库包 KRES v1）；r4.3.1 起 @0xA60000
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
# r4.3.1：Windows 一键全新安装 + 抓串口日志脚本（flash-and-log.bat + flash_and_log.py，随烧录包）
FLASH_TOOLS=['flash-and-log.bat','flash_and_log.py']
for n in FLASH_TOOLS: shutil.copy(os.path.join(ROOT,'tools','flash',n),os.path.join(D,n))
CV=os.environ.get('KOBI_CMP_V',V)   # r4.0.1：界面与 r4.0 相同，沿用 compare-r4.0 对照图
for cp in (f'compare-{CV}.png',f'compare-{CV}-dark.png'):   # r4.2：对照图可选（分数见 sim/scores）
    if os.path.exists(os.path.join(ROOT,cp)): shutil.copy(os.path.join(ROOT,cp),os.path.join(D,cp))
shutil.copy(os.path.join(ROOT,'protocol','API.md'),os.path.join(D,'API.md'))   # r4.0：设备管理协议（App 对接）随包
for extra in (('protocol',f'CHANGES-{V}.md'),('docs','SECURITY-ROADMAP.md'),('docs','OTA.md'),('docs',f'INTERACTION-PARITY-{V}.md'),('docs','COREDUMP.md'),('.','NOTES.md'),('.','FLASHING.md')):   # r4.1：协议与安全路线图随包；r4.3：COREDUMP.md

    if os.path.exists(os.path.join(ROOT,*extra)): shutil.copy(os.path.join(ROOT,*extra),os.path.join(D,extra[1]))
# r4.3：随包 ELF（解析崩溃转储用，与 app 同一次构建）与 OTA 包（kobi_os_fw.bin = app 同字节 + 清单 kobi-ota.json，由 make_ota_release.py 预先生成）
shutil.copy(os.path.join(B,'kobi_os_fw.elf'),os.path.join(D,'kobi_os_fw.elf'))
_om=os.environ.get('KOBI_OTA_MANIFEST')
if _om:
    _mj=json.loads(open(_om,encoding='utf8').read()); _app=open(os.path.join(D,f'kobi-os-fw-{V}-app.bin'),'rb').read()
    if _mj.get('version')!=V or _mj.get('size')!=len(_app) or _mj.get('sha256')!=hashlib.sha256(_app).hexdigest(): sys.exit('OTA 清单与本次 app 不一致，拒绝出包')
    if b'PRIVATE KEY' in open(_om,'rb').read(): sys.exit('OTA 清单里出现私钥字样，拒绝出包')
    shutil.copy(_om,os.path.join(D,'kobi-ota.json')); shutil.copy(os.path.join(D,f'kobi-os-fw-{V}-app.bin'),os.path.join(D,'kobi_os_fw.bin'))
_sr=os.environ.get('KOBI_SIZE_REPORT')   # r4.1：体积与 map 对比报告（esp_idf_size --diff 的输出）
if _sr and os.path.exists(_sr): shutil.copy(_sr,os.path.join(D,os.path.basename(_sr)))
with open(os.path.join(D,'SHA256SUMS.txt'),'w') as f:
    for n in names: f.write(hashlib.sha256(open(os.path.join(D,n),'rb').read()).hexdigest()+'  '+n+'\n')
# r3：合并镜像覆盖范围核实（从 0x0 到 app 末尾，中间间隙填 0xFF —— NVS 0x9000–0xF000 落在范围内会被抹成空白）
NVS=(0x9000,0xF000); FAT=0x1420000
assert parts[-1][0]+os.path.getsize(os.path.join(D,'kobi-res.bin'))<=0x1000000, 'res 末尾超过 16 MiB'
covers_nvs=len(m)>=NVS[1]; covers_fat=len(m)>FAT
print(f'合并镜像覆盖 0x0–{len(m):#x}；NVS(0x9000) {"被覆盖（写成 0xFF，设置/Wi-Fi/绑定清空）" if covers_nvs else "不覆盖"}；FAT(/data @0x1420000) {"被覆盖" if covers_fat else "不覆盖"}')
# r2→r3 升级：只写 bootloader、分区表、ota_data、app、coredump（空白），保留 NVS 与 FAT
up_args='（r4.3.1 不提供保数据升级脚本：分区表变化，只支持全新安装）'
readme=f'''Kobi OS {V} 烧录包（详见 FLASHING.md）

【必须 USB 全新安装】{V} 改了分区表：r4.2 / r4.3 的资源分区 res 在 0xE20000–0x1420000，跨过 16 MiB，
ESP32-C5 的 Flash cache 只能映射 16 MiB 以内，res 永远映射不上（字库降级）。{V} 把 ota_0 / ota_1 / res 全部放到 16 MiB 以下：
  ota_0 0x20000、ota_1 0x540000（各 0x520000 = 5,373,952 B，app 上限按 92% 计 {int(APP_PART*.92):,} B）
  res   0xA60000（0x5A0000 = 5,898,240 B）
  nvs / otadata / phy_init / coredump / storage(/data @0x1420000) 位置大小不变。
不能 OTA 到 {V}（旧固件会因分区表不符拒绝），也不能只刷 app。

全新安装（清空全部数据）：
   esptool --chip esp32c5 -p <端口> erase-flash
   esptool --chip esp32c5 -p <端口> -b 460800 write-flash --flash-mode dio --flash-freq 80m --flash-size 32MB 0x0 kobi-os-fw-{V}-merged.bin
   （esptool v4 写法：esptool.py ... erase_flash / write_flash，参数相同）
   合并镜像从 0x0 写到资源包末尾（{len(m):#x}），中间空隙填 0xFF。

刷完开机串口应看到：res 分区 0xa60000（5898240 B）已映射、「Kobi OS {V} 已启动 · 字库 ok（16 个）」、启动阶段 Wi-Fi 驱动之后没有 esf_buf_setup_static 报错。

Windows 一键（推荐）：解压后双击或在命令行运行  flash-and-log.bat COM3
   全擦 → 烧 merged.bin → 复位 → 抓 60 秒启动日志 boot-log-日期.txt；
   接着按提示在设备「设置 › 诊断」打开「串口性能日志」再抓一份 perf-log-日期.txt；可选再抓冷启动日志 coldboot-log-日期.txt。
   依赖：Python 3.8+，python -m pip install -U "esptool>=5" pyserial（脚本会检查并提示）。
   macOS / Linux：python3 flash_and_log.py /dev/cu.usbmodemXXXX

校验：sha256sum -c SHA256SUMS.txt
'''
open(os.path.join(D,'README-flash.txt'),'w').write(readme)
# r3：烧录包、源码包、发布记录（版本、板型、配置摘要、测试结果）
import zipfile, json, datetime
fz=os.path.join(D,f'kobi-os-fw-{V}-flash.zip')
with zipfile.ZipFile(fz,'w',zipfile.ZIP_DEFLATED) as z:
    for n in names+FLASH_TOOLS+['SHA256SUMS.txt','README-flash.txt']: z.write(os.path.join(D,n),n)
    z.write(os.path.join(ROOT,'FLASHING.md'),'FLASHING.md')
sz=os.path.join(D,f'kobi-fw-{V}-src.zip')
subprocess.run(['git','-C',ROOT,'archive','--format=zip','-o',sz,'HEAD'],check=True)
# 源码包核查：不含私钥（只允许 main/ota_pub.pem 公钥）、不含构建目录与本地数据
with zipfile.ZipFile(sz) as z: zn=z.namelist()
bad=[n for n in zn if (n.endswith('.pem') and n not in ('main/ota_pub.pem','main/ota_pub_release.pem')) or 'ota_keys/' in n or 'private' in n.lower()
     or n.split('/')[0] in ('build','build-host','build-sim','managed_components') or n.startswith('build-') or (n.startswith('dist/') and not n.endswith('/') and not os.path.basename(n).startswith(('RELEASE-','SHA256SUMS')))]
import re as _re
with zipfile.ZipFile(sz) as z: bad+=[n for n in zn if not n.endswith('/') and _re.search(rb'-----BEGIN [A-Z ]*PRIVATE KEY-----\r?\n[A-Za-z0-9+/=]{40}', z.read(n))]   # r4.2：内容级扫描真实 PEM 私钥块
print('源码包',len(zn),'个文件；私钥 / 构建目录', '无' if not bad else bad[:5]); ok&=not bad
cfg=open(os.path.join(ROOT,'sdkconfig'),'rb').read(); pt=open(os.path.join(ROOT,'partitions.csv'),'rb').read()
rel={'firmware':V,'board':'esp32c5-touch-lcd-2.8','built':datetime.datetime.now().isoformat(timespec='seconds'),
     'git':subprocess.run(['git','-C',ROOT,'rev-parse','--short','HEAD'],capture_output=True,text=True).stdout.strip(),
     'sdkconfig_sha256':hashlib.sha256(cfg).hexdigest(),'partitions_sha256':hashlib.sha256(pt).hexdigest(),
     'app_size':os.path.getsize(os.path.join(D,f'kobi-os-fw-{V}-app.bin')),
     'app_partition':APP_PART,'app_partition_used_pct':round(os.path.getsize(os.path.join(D,f'kobi-os-fw-{V}-app.bin'))*100/APP_PART,2),'app_limit_92pct':int(APP_PART*.92),
     'res_size':os.path.getsize(os.path.join(D,'kobi-res.bin')),'res_partition':RES_PART,'res_offset':hex(RES_OFF),
     'tests':open(os.path.join(ROOT,'tests/last_run.txt')).read().strip() if os.path.exists(os.path.join(ROOT,'tests/last_run.txt')) else '',
     'hardware_verified':False,'changes':os.environ.get('KOBI_CHANGES','r4.3.1 热修：res 分区移到 16 MiB 以下（ptab kobi-pt-r431，ota 0x520000×2、res 0xA60000/0x5A0000，必须 USB 全新安装）；Wi-Fi 驱动初始化失败（内部 SRAM：组件与 Wi-Fi .bss 进 PSRAM、静态缓冲减半、IRAM_OPT 关、Wi-Fi 提前初始化）；卡顿（Kobi 光栅化定点化、亮屏 CPU 满频锁、绘制缓冲 40 行）；串口性能日志；冷启动 CH32V003 重试；配网收尾（回执带 ssid/ip、POST /api/v1/wifi/prov/done 与内置网页 /api/prov/ack 关热点、密码长度明确错误）；版本号 r4.3.1'),
     'protocol':os.environ.get('KOBI_PROTO','API.md + CHANGES-r4.3.1.md（协议仍 v1.3，protoMinor=3；新增 POST /api/v1/wifi/prov/done，纯增量；App 1.0.2 兼容：0 不兼容 / 3 小差异）'),'known_not_done':json.loads(os.environ.get('KOBI_KNOWN','["未真机验证（r4.3.1 全部修复：Wi-Fi 驱动初始化、res 映射与字库、卡顿与帧率、冷启动亮屏、配网收尾；以及 r4.3 的息屏/情绪/对话摘要/崩溃转储/OTA 拉取与回滚）", "冷启动黑屏的根因是推测（CH32V003 上电时序），只做了重试加固，待冷启动日志确认", "默认 OTA 更新源为私有仓库发布页，设备匿名不可读（docs/OTA.md §1 方案待定）", "拉取通道仍双认（正式 RSA-3072 + 开发 ECDSA），CONFIG_KOBI_OTA_PULL_RELEASE_ONLY 默认关（docs/OTA.md §5）；App 直推仍为开发 ECDSA", "Flash/NVS 加密与 Secure Boot v2 只出路线图", "火山引擎流式 ASR/TTS 未做（整句 HTTP）"]')),
     'merged_covers':f'0x0-{len(m):#x}','merged_overwrites_nvs':covers_nvs,'merged_overwrites_fat':covers_fat,
     'upgrade_usb_required':True,'ota_from_previous':False,'ptab':PTAB,'upgrade':f'任何旧版本 → {V}：USB 全新安装（erase-flash 后 0x0 写 kobi-os-fw-{V}-merged.bin）；分区表变化，不能 OTA、不能只刷 app。{V} 之后同分区表的版本可 OTA',
     'ota_manifest':'kobi-ota.json' if os.environ.get('KOBI_OTA_MANIFEST') else None,
     'psram_xip':False,'memory_check':_xc.stdout.strip().splitlines(),
     'flash_encryption':False,'secure_boot':False,'ota_signing_key':os.environ.get('KOBI_OTA_KEY','正式 RSA-3072（main/ota_pub_release.pem）+ 开发 ECDSA-P256（main/ota_pub.pem）双公钥过渡，见 docs/OTA.md；私钥不进 git、不进任何产物')}
json.dump(rel,open(os.path.join(D,f'RELEASE-{V}.json'),'w'),ensure_ascii=False,indent=1)
# 最终校验文件：目录里除 SHA256SUMS.txt 外的全部产物（含升级脚本、源码包、发布记录、烧录包）
with open(os.path.join(D,'SHA256SUMS.txt'),'w') as f:
    for n in sorted(os.listdir(D)):
        if n!='SHA256SUMS.txt': f.write(hashlib.sha256(open(os.path.join(D,n),'rb').read()).hexdigest()+'  '+n+'\n')
sys.exit(0 if ok else 1)
