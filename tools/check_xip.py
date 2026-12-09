#!/usr/bin/env python3
# r4.0.1：构建后核查 PSRAM XIP 与内存余量（make_dist 调用；也可单独跑）
# 用法：. kobi-sdk/env.sh 后  python tools/check_xip.py <构建目录> [--psram-mib 8]
# 规则：
#  1) 若 sdkconfig 开了 SPIRAM_FETCH_INSTRUCTIONS / SPIRAM_RODATA（XIP_FROM_PSRAM 会 select 它们），
#     启动时 esp_psram.c 的 s_xip_psram_placement 会把 .rodata 再 .text 按 64 KiB 页整段拷进 PSRAM，
#     超出 PSRAM 容量就 abort()。这里按 ELF 符号 _rodata_reserved_* / _instruction_reserved_* 计算，超出即失败。
#  2) 关闭 XIP 时 PSRAM 整块进堆；报告内部 SRAM 静态占用（_heap_start 到内部 RAM 末尾的余量）。
import json, os, subprocess, sys, glob

B = sys.argv[1] if len(sys.argv) > 1 and not sys.argv[1].startswith('--') else 'build'
PSRAM = 8 * 1024 * 1024
if '--psram-mib' in sys.argv: PSRAM = int(sys.argv[sys.argv.index('--psram-mib') + 1]) * 1024 * 1024
cfg = json.load(open(os.path.join(B, 'config', 'sdkconfig.json')))
elf = os.path.join(B, json.load(open(os.path.join(B, 'project_description.json')))['app_elf'])
nm = glob.glob(os.path.join(os.environ.get('IDF_TOOLS_PATH', '/workspace/kobi-sdk/tools'), 'tools', 'riscv32-esp-elf', '*', 'riscv32-esp-elf', 'bin', 'riscv32-esp-elf-nm'))
nm = nm[0] if nm else 'riscv32-esp-elf-nm'
sym = {}
for line in subprocess.run([nm, elf], capture_output=True, text=True, check=True).stdout.splitlines():
    p = line.split()
    if len(p) == 3: sym[p[2]] = int(p[0], 16)
P = cfg.get('MMU_PAGE_SIZE', 0x10000)
up = lambda x: (x + P - 1) // P * P
dn = lambda x: x // P * P
text = up(sym['_instruction_reserved_end']) - dn(sym['_instruction_reserved_start'])
rodata = up(sym['_rodata_reserved_end']) - dn(sym['_rodata_reserved_start'])
fetch = bool(cfg.get('SPIRAM_FETCH_INSTRUCTIONS')); ro = bool(cfg.get('SPIRAM_RODATA'))
need = (text if fetch else 0) + (rodata if ro else 0)
ok = need <= PSRAM
print(f'.text(页对齐) {text:,} B  .rodata(页对齐) {rodata:,} B  合计 {text + rodata:,} B')
print(f'SPIRAM_XIP_FROM_PSRAM={bool(cfg.get("SPIRAM_XIP_FROM_PSRAM"))} FETCH_INSTRUCTIONS={fetch} RODATA={ro}')
print(f'启动时需拷入 PSRAM {need:,} B / PSRAM {PSRAM:,} B → ' + ('可放下' if ok else '放不下：开机 abort("No enough psram memory")'))
print(f'PSRAM 留给堆（未扣 ECC/预留）约 {PSRAM - need:,} B')
# 内部 SRAM：链接脚本 memory.ld 里 sram_seg 的上界（扣掉 ROM bss/data/栈保留），_heap_start 到它为静态链接后余量；
# 运行时启动栈等区域会再回收进堆，实际可用以设备 /api/v1/health 的 heap.int 为准
import re
SRAM_END = 0x40860000
try:
    m = re.search(r'sram_seg\s*\(RWX\)\s*:\s*org\s*=\s*\(?(0x[0-9A-Fa-f]+)\)?,\s*len\s*=\s*(0x[0-9A-Fa-f]+)', open(os.path.join(B, 'esp-idf', 'esp_system', 'ld', 'memory.ld')).read())
    if m: SRAM_END = int(m.group(2), 16)
except OSError: pass
hs = sym.get('_heap_start')
if hs: print(f'内部 SRAM 静态占用 {hs - 0x40800000:,} B，链接上界 {SRAM_END:#x}，静态余量 {SRAM_END - hs:,} B')
print(f'IRAM 段 {sym.get("_iram_end", 0) - sym.get("_iram_start", 0):,} B')
sys.exit(0 if ok else 1)
