#!/usr/bin/env python3
# 生成 r2 发布产物：分开 bin、合并镜像（从 0x0 烧）、偏移一致性校验、SHA256SUMS
# 用法：. kobi-sdk/env.sh 后  python tools/make_dist.py [构建目录]
import os, sys, shutil, hashlib, subprocess
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B=sys.argv[1] if len(sys.argv)>1 else '/home/sandbox/kobi-build'
D=os.path.join(ROOT,'dist'); os.makedirs(D,exist_ok=True)
R='r2'
parts=[(0x2000,'bootloader/bootloader.bin','bootloader.bin'),(0x8000,'partition_table/partition-table.bin','partition-table.bin'),
       (0xf000,'ota_data_initial.bin','ota_data_initial.bin'),(0x20000,'kobi_os_fw.bin',f'kobi-os-fw-{R}-app.bin')]
for off,src,dst in parts: shutil.copy(os.path.join(B,src),os.path.join(D,dst))
merged=os.path.join(D,f'kobi-os-fw-{R}-merged.bin')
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
with open(os.path.join(D,'SHA256SUMS.txt'),'w') as f:
    for n in names: f.write(hashlib.sha256(open(os.path.join(D,n),'rb').read()).hexdigest()+'  '+n+'\n')
sys.exit(0 if ok else 1)
