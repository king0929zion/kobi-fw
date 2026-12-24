"""Kobi C5 r4.4.0 USB preview. Read-only unless all preconditions and consent pass."""
from hashlib import sha256
from pathlib import Path
import argparse
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
APP = ROOT / "kobi_os_fw.bin"
TABLE_SHA = "bcdf420ea65b0912220bdc893aa485a6b96a549fde379195e9141c6613b80e83"
SLOT = 0x520000
OFFSET = "0x20000"

def require(ok, message):
    if not ok:
        raise SystemExit(message)

def descriptor(data):
    require(len(data) >= 112 and data[0] == 0xE9 and data[12:14] == b'\x17\x00'
            and data[32:36] == b'\x32\x54\xcd\xab'
            and data[80:112].rstrip(b'\0') == b'kobi_os_fw', '未识别为 Kobi ESP32-C5 镜像。')
    return data[48:80].rstrip(b'\0')

def check_image(data, expected):
    require(144 <= len(data) <= SLOT and sha256(data).hexdigest() == expected,
            '升级文件不完整或校验错误。')
    require(descriptor(data) == b'r4.4.0' and data[23] == 1
            and sha256(data[:-32]).digest() == data[-32:], '应用版本或镜像摘要异常。')

def check_device(table, state, header):
    require(sha256(table).hexdigest() == TABLE_SHA, '分区表不匹配，停止写入。')
    require(state == b'\xff' * 8192, '存在 OTA 记录或状态不明确，请等待签名 OTA。')
    require(descriptor(header) in (b'r4.3.14', b'r4.3.15'), '只支持未进行过 OTA 的 r4.3.14 或 r4.3.15 USB 测试版。')

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('port', nargs='?', help='COM3 或 /dev/ttyACM0')
    parser.add_argument('--check-only', action='store_true', help='只核验本地镜像，不访问设备')
    args = parser.parse_args()
    expected = (ROOT / 'app.sha256').read_text(encoding='ascii').split()[0]
    data = APP.read_bytes()
    check_image(data, expected)
    print('r4.4.0 应用镜像校验通过。此 USB 测试包无 OTA 签名。')
    if args.check_only:
        return
    port = args.port or input('开发板串口号 ').strip()
    require(port and not port.startswith('-'), '串口号无效。')
    def run(*cmd):
        subprocess.run([sys.executable, '-m', 'esptool', '--chip', 'esp32c5',
                        '--port', port, '--baud', '460800', *cmd], check=True)
    with tempfile.TemporaryDirectory() as tmp:
        def read(addr, size):
            path = Path(tmp) / addr
            run('--after', 'no-reset', 'read-flash', addr, str(size), str(path))
            raw = path.read_bytes()
            require(len(raw) == size, '设备读回长度异常。')
            return raw
        check_device(read('0x8000', 3072), read('0xf000', 8192), read(OFFSET, 256))
        print('只写 ota_0 应用分区。请先备份个人数据，写入期间保持供电。')
        if input('输入 YES 继续，其余输入退出 ').strip() != 'YES':
            print('已取消，请按 RESET 重启。')
            return
        backup = ROOT / 'previous-ota0.bin'
        require(not backup.exists(), '目录已有备份，请另用一个新目录。')
        old = read(OFFSET, SLOT)
        check_device(read('0x8000', 3072), read('0xf000', 8192), old[:256])
        with backup.open('xb') as out:
            out.write(old)
        require(backup.read_bytes() == old, '旧应用备份写入失败。')
        print('已保存旧应用副本，备份文件不含个人数据分区。')
        image = Path(tmp) / 'checked.bin'
        image.write_bytes(data)
        check_image(image.read_bytes(), expected)
        run('write-flash', OFFSET, str(image))
        print('请在设备关于页面确认 r4.4.0，等待健康检查完成后再断电。')

if __name__ == '__main__':
    main()
