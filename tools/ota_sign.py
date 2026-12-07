#!/usr/bin/env python3
# 生成 OTA 元数据（板型、版本、大小、SHA256、ECDSA-P256 签名）。签名内容：board|version|size|sha256hex
# 用法：python tools/ota_sign.py <app.bin> <版本 r4> <下载 URL> [私钥 PEM，默认 tools/ota_keys/dev_private.pem] > meta.json
# 注意：仓库里的 main/ota_pub.pem 对应开发密钥（私钥不进 git）；正式发布前请换成自己的密钥对并重新编译固件。
import sys, json, hashlib, base64, os
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
app, ver, url = sys.argv[1], sys.argv[2], sys.argv[3]
key = sys.argv[4] if len(sys.argv) > 4 else os.path.join(os.path.dirname(__file__), 'ota_keys/dev_private.pem')
data = open(app, 'rb').read(); h = hashlib.sha256(data).hexdigest()
board = 'esp32c5-touch-lcd-2.8'
msg = f'{board}|{ver}|{len(data)}|{h}'.encode()
pk = serialization.load_pem_private_key(open(key, 'rb').read(), None)
sig = pk.sign(msg, ec.ECDSA(hashes.SHA256()))
print(json.dumps({'board': board, 'version': ver, 'size': len(data), 'sha256': h, 'sig': base64.b64encode(sig).decode(), 'url': url}, ensure_ascii=False, indent=1))
