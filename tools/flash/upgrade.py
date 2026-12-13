"""USB update for a clean r4.3.1 through r4.3.5 installation. No partition remapping or chip erase."""
from pathlib import Path
import hashlib, subprocess, sys, tempfile

ROOT = Path(__file__).resolve().parent
APP = ROOT / 'kobi-os-fw-r4.3.6-app.bin'
TABLE = 'bcdf420ea65b0912220bdc893aa485a6b96a549fde379195e9141c6613b80e83'

def require(test, message):
    if not test:
        raise SystemExit(message)

def check_device(table, state, header):
    require(hashlib.sha256(table).hexdigest() == TABLE, '分区表不匹配，停止写入。')
    require(state == b'\xff' * 8192, '发现已有 OTA 记录，无法确认活动分区，停止写入。')
    require(header[48:80].rstrip(b'\0') in (b'r4.3.1',b'r4.3.2',b'r4.3.3',b'r4.3.4',b'r4.3.5') and
            header[80:112].rstrip(b'\0') == b'kobi_os_fw', '仅支持原版 r4.3.1 / r4.3.2 / r4.3.3 / r4.3.4 / r4.3.5 无 OTA 记录的安装，停止写入。')

def upgrade(port):
    data = APP.read_bytes()
    require(hashlib.sha256(data).hexdigest() == (ROOT / 'app.sha256').read_text().split()[0]
            and data[48:80].rstrip(b'\0') == b'r4.3.6' and len(data) <= 0x520000,
            '固件校验失败，请重新解压。')
    def run(*args):
        subprocess.run([sys.executable, '-m', 'esptool', '--chip', 'esp32c5',
                        '--port', port, '--baud', '460800', *args], check=True)
    with tempfile.TemporaryDirectory() as tmp:
        def read(addr, size):
            path = Path(tmp) / addr
            run('--after','no-reset','read-flash',addr,size,str(path))
            return path.read_bytes()
        check_device(read('0x8000','3072'),read('0xf000','8192'),read('0x20000','256'))
    print('检查通过。仅更新 ota_0 应用，保留 NVS、配对和文件。写入期间请勿断电。')
    if input('输入 y 继续，其他输入退出 ').strip().lower() != 'y':
        return
    run('write-flash', '0x20000', str(APP))
    print('写入完成。请在设备关于页面核对 r4.3.6。')

if __name__ == '__main__':
    upgrade(sys.argv[1] if len(sys.argv)>1 else input('串口号，例如 COM3 ').strip())
