#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Kobi OS 一键全新安装 + 抓串口日志（r4.3.1 起；Windows / macOS / Linux 通用，flash-and-log.bat 调用它）

用法：
  python flash_and_log.py COM3                       全擦 → 0x0 写 merged.bin → 复位 → 抓 60 秒启动日志 boot-log-日期.txt
  python flash_and_log.py COM3 --log-only --name perf-log      不烧录，只抓日志（perf 日志：先在设备「诊断」页打开「串口性能日志」）
  python flash_and_log.py COM3 --log-only --wait-replug --name coldboot-log --seconds 20   冷启动日志：提示拔插 USB 后抓
选项：--bin 指定镜像（默认同目录 kobi-os-fw-*-merged.bin）、--seconds 抓取秒数（默认 60）、--baud 烧录波特率（默认 460800）、--yes 不再确认
依赖：python -m pip install -U "esptool>=5" pyserial   （esptool v4 也能用，会自动换成 erase_flash / write_flash 写法）
"""
import argparse, datetime, glob, os, re, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))


def say(s=""):
    print(s, flush=True)


def check_deps():
    """返回 esptool 主版本号；缺依赖时打印安装提示并退出"""
    ok = True
    try:
        import serial  # noqa: F401
    except ImportError:
        say("✗ 缺少 pyserial（抓串口日志用）"); ok = False
    v = None
    try:
        r = subprocess.run([sys.executable, "-m", "esptool", "version"], capture_output=True, text=True, timeout=60)
        m = re.search(r"v?(\d+)\.(\d+)", r.stdout + r.stderr)
        if r.returncode == 0 and m: v = int(m.group(1))
    except Exception:
        pass
    if v is None:
        say("✗ 缺少 esptool（烧录用）"); ok = False
    if not ok:
        say("\n请先安装依赖（命令行执行）：")
        say(f'   "{sys.executable}" -m pip install -U "esptool>=5" pyserial')
        say("国内网络慢可加镜像：  -i https://pypi.tuna.tsinghua.edu.cn/simple")
        sys.exit(2)
    if v < 5: say(f"提示：esptool 是 v{v}，建议升级到 v5（python -m pip install -U \"esptool>=5\"）；本脚本会改用 v4 写法继续。")
    return v


def esptool(port, args, v):
    if v < 5: args = [a.replace("erase-flash", "erase_flash").replace("write-flash", "write_flash").replace("no-reset", "no_reset")
                      .replace("--flash-mode", "--flash_mode").replace("--flash-freq", "--flash_freq").replace("--flash-size", "--flash_size") for a in args]
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32c5", "-p", port] + args
    say("> " + " ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        say("\n✗ esptool 失败。连不上时：按住 BOOT → 按一下 RESET（或按住 BOOT 再插 USB）→ 松开 BOOT，再运行一次；"
            "并确认端口号（设备管理器 › 端口）没被串口监视器等程序占用。")
        sys.exit(r.returncode or 1)


def open_port(port, timeout_s):
    import serial
    t0 = time.time(); last = None
    while time.time() - t0 < timeout_s:
        try:
            s = serial.Serial(port, 115200, timeout=0.2)
            return s
        except Exception as e:  # USB 串口/JTAG 复位后会重新枚举，端口短暂消失
            last = e; time.sleep(0.3)
    raise RuntimeError(f"打不开串口 {port}：{last}")


def reset_chip(s):
    # 与 esptool 对 USB 串口/JTAG 的硬复位相同：RTS 拉起再放开（DTR 保持低，不进下载模式）
    try:
        s.dtr = False; s.rts = True; time.sleep(0.2); s.rts = False
    except Exception:
        pass


def capture(port, seconds, out_path, do_reset):
    say(f"\n开始抓串口日志 {seconds} 秒 → {out_path}")
    s = open_port(port, 20)
    if do_reset: reset_chip(s)
    end = time.time() + seconds; n = 0
    with open(out_path, "wb") as f:
        f.write(f"# Kobi 串口日志 {datetime.datetime.now().isoformat(timespec='seconds')} 端口 {port}\n".encode("utf-8"))
        while time.time() < end:
            try:
                b = s.read(4096)
            except Exception:  # 复位导致端口断开：重连继续抓
                try: s.close()
                except Exception: pass
                f.write("\n# [串口断开，重连中]\n".encode("utf-8")); f.flush()
                try: s = open_port(port, max(1, end - time.time()))
                except Exception: break
                continue
            if b:
                f.write(b); f.flush(); n += len(b)
                sys.stdout.write(b.decode("utf-8", "replace")); sys.stdout.flush()
    try: s.close()
    except Exception: pass
    say(f"\n已保存 {out_path}（{n} 字节）")
    if n == 0: say("⚠ 没抓到任何输出：确认端口号正确、没有别的程序占用串口；可再运行一次（--log-only）。")
    return n


def main():
    ap = argparse.ArgumentParser(description="Kobi 全新安装 + 抓串口日志")
    ap.add_argument("port", help="串口，例如 COM3（macOS：/dev/cu.usbmodemXXXX）")
    ap.add_argument("--bin", help="合并镜像路径（默认同目录 kobi-os-fw-*-merged.bin）")
    ap.add_argument("--seconds", type=int, default=60)
    ap.add_argument("--baud", type=int, default=460800)
    ap.add_argument("--log-only", action="store_true", help="不烧录，只抓日志")
    ap.add_argument("--wait-replug", action="store_true", help="抓日志前提示拔插 USB（冷启动日志）")
    ap.add_argument("--name", default="boot-log", help="日志文件名前缀（默认 boot-log）")
    ap.add_argument("--no-reset", action="store_true", help="--log-only 时不复位设备")
    ap.add_argument("--yes", action="store_true")
    a = ap.parse_args()
    out = os.path.join(os.getcwd(), f"{a.name}-{datetime.datetime.now().strftime('%Y%m%d-%H%M%S')}.txt")
    try:
        import serial  # noqa: F401
    except ImportError:
        check_deps()
    if a.log_only:
        if a.wait_replug:
            input("\n请拔掉 USB 线，等 3 秒，再插回去，然后马上按回车（脚本会等待端口重新出现）…")
        capture(a.port, a.seconds, out, do_reset=not (a.no_reset or a.wait_replug)); return
    v = check_deps()
    b = a.bin or next(iter(sorted(glob.glob(os.path.join(HERE, "kobi-os-fw-*-merged.bin")), reverse=True)), None)
    if not b or not os.path.exists(b): say("✗ 找不到 kobi-os-fw-*-merged.bin，请把本脚本放在烧录包解压目录里运行，或用 --bin 指定"); sys.exit(1)
    say(f"镜像：{os.path.basename(b)}（{os.path.getsize(b):,} 字节）  端口：{a.port}")
    say("⚠ 这是全新安装：会先擦除整片 Flash，设置、Wi-Fi、配对、便签、日程、画作、聊天全部清空。")
    if not a.yes and input("确认继续请输入 y 回车：").strip().lower() != "y": say("已取消"); return
    esptool(a.port, ["erase-flash"], v)
    esptool(a.port, ["-b", str(a.baud), "--after", "no-reset", "write-flash", "--flash-mode", "dio", "--flash-freq", "80m", "--flash-size", "32MB", "0x0", b], v)
    time.sleep(0.5)
    capture(a.port, a.seconds, out, do_reset=True)
    say("\n请把上面这个 boot-log 文件发回来。")


if __name__ == "__main__":
    try: main()
    except KeyboardInterrupt: say("\n已中断")
