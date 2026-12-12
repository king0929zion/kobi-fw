#!/usr/bin/env python3
"""Kobi OS 正式 OTA 发布清单生成（manifest v2，r4.2 起；r4.3 沿用）。

签名内容（UTF-8，竖线分隔，与固件 kota_message 一致）：
    board|version|secureVersion|size|sha256|channel|ptab
签名：
    rsa-pss-3072  正式发布密钥（RSA-3072，PSS，MGF1-SHA256，salt 32，SHA-256）—— 私钥只在发布机上，绝不进仓库
    ecdsa-p256    开发密钥（tools/ota_keys/dev_private.pem）—— 只在 --dev 时附加，供开发板测试。
                  r4.3 设备拉取通道默认仍双认（正式或开发任一通过，界面标出「开发签名」）；只认正式是编译开关
                  CONFIG_KOBI_OTA_PULL_RELEASE_ONLY（默认关），开启后设备拒绝只有开发签名的清单。见 docs/OTA.md §5

用法：
    make_ota_release.py --app build/kobi_os_fw.bin --version r4.3 --url https://…/kobi_os_fw.bin \
        --key /path/release_private.pem [--dev tools/ota_keys/dev_private.pem] [--res build/kobi-res.bin --res-url …] \
        [--channel stable] [--secure-version 1] [--ptab kobi-pt-r431] [--notes "…"] -o kobi-ota.json
输出清单里不含任何私钥信息；同时在 stderr 打印公钥指纹（DER SubjectPublicKeyInfo 的 SHA-256）。
"""
import argparse, base64, hashlib, json, os, sys
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, padding, rsa

BOARD = 'esp32c5-touch-lcd-2.8'

def fp(pub):
    return hashlib.sha256(pub.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)).hexdigest()

def message(m):
    return '%s|%s|%d|%d|%s|%s|%s' % (m['board'], m['version'], m['secureVersion'], m['size'], m['sha256'], m['channel'], m['ptab'])

def sign_rsa(key, msg):
    assert isinstance(key, rsa.RSAPrivateKey) and key.key_size == 3072, '正式密钥必须是 RSA-3072'
    return base64.b64encode(key.sign(msg, padding.PSS(mgf=padding.MGF1(hashes.SHA256()), salt_length=32), hashes.SHA256())).decode()

def sign_ec(key, msg):
    assert isinstance(key, ec.EllipticCurvePrivateKey) and key.curve.name == 'secp256r1'
    return base64.b64encode(key.sign(msg, ec.ECDSA(hashes.SHA256()))).decode()

def load(p):
    return serialization.load_pem_private_key(open(p, 'rb').read(), None)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--app', required=True); ap.add_argument('--version', required=True); ap.add_argument('--url', required=True)
    ap.add_argument('--key', help='正式 RSA-3072 私钥 PEM'); ap.add_argument('--dev', help='开发 ECDSA 私钥 PEM（测试用）')
    ap.add_argument('--channel', default='stable'); ap.add_argument('--secure-version', type=int, default=1); ap.add_argument('--ptab', default='kobi-pt-r431')
    ap.add_argument('--res'); ap.add_argument('--res-url'); ap.add_argument('--res-version', type=int, default=1)
    ap.add_argument('--notes', default=''); ap.add_argument('-o', '--out', required=True)
    a = ap.parse_args()
    if not a.key and not a.dev: sys.exit('至少要一把签名密钥（--key 正式 / --dev 开发）')
    if not a.url.startswith('https://') and not a.url.startswith('http://127.0.0.1'): sys.exit('下载地址必须是 https://')
    data = open(a.app, 'rb').read()
    if data[:1] != b'\xe9': sys.exit('不是 ESP 应用镜像（首字节应为 0xE9）')
    m = {'sigv': 2, 'board': BOARD, 'version': a.version, 'secureVersion': a.secure_version, 'channel': a.channel, 'ptab': a.ptab,
         'size': len(data), 'sha256': hashlib.sha256(data).hexdigest(), 'url': a.url}
    if a.notes: m['notes'] = a.notes
    if a.res:
        r = open(a.res, 'rb').read()
        if r[:4] != b'KRES': sys.exit('资源包格式不对')
        m['res'] = {'version': a.res_version, 'size': len(r), 'sha256': hashlib.sha256(r).hexdigest(), 'url': a.res_url or '', 'ota': False,
                    'note': '资源分区只能用 USB 刷写；设备只比较版本并提示'}
    msg = message(m).encode()
    sigs = []
    if a.key:
        k = load(a.key); sigs.append({'alg': 'rsa-pss-3072', 'kid': fp(k.public_key())[:16], 'sig': sign_rsa(k, msg)})
        print('正式公钥指纹 SHA-256:', fp(k.public_key()), file=sys.stderr)
    if a.dev:
        k = load(a.dev); sigs.append({'alg': 'ecdsa-p256', 'kid': 'dev-' + fp(k.public_key())[:12], 'sig': sign_ec(k, msg)})
        print('开发公钥指纹 SHA-256:', fp(k.public_key()), file=sys.stderr)
    m['sigs'] = sigs
    tmp = a.out + '.tmp'; open(tmp, 'w', encoding='utf8').write(json.dumps(m, ensure_ascii=False, indent=1) + '\n'); os.replace(tmp, a.out)
    print('清单已写入', a.out, '· 签名内容', msg.decode(), file=sys.stderr)

if __name__ == '__main__':
    main()
