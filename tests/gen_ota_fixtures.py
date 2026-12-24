#!/usr/bin/env python3
"""r4.2 OTA 主机测试夹具：一次性测试密钥（RSA-3072 / ECDSA-P256，每次运行新生成，不落仓库）+ 假应用镜像 + 各种清单。
签名内容与 tools/make_ota_release.py（同一个 message() 函数）完全一致。输出目录 build-host/ota/。"""
import os, sys, json, hashlib, copy
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import make_ota_release as mr
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import rsa, ec

out = sys.argv[1] if len(sys.argv) > 1 else 'build-host/ota'
os.makedirs(out, exist_ok=True)
def pub_pem(k): return k.public_key().public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo)
def w(name, data, mode='wb'):
    with open(os.path.join(out, name), mode) as f: f.write(data)

rel = rsa.generate_private_key(public_exponent=65537, key_size=3072)
other = rsa.generate_private_key(public_exponent=65537, key_size=3072)
rsa2k = rsa.generate_private_key(public_exponent=65537, key_size=2048)
dev = ec.generate_private_key(ec.SECP256R1())
w('rel_pub.pem', pub_pem(rel)); w('other_pub.pem', pub_pem(other)); w('dev_pub.pem', pub_pem(dev)); w('rsa2k_pub.pem', pub_pem(rsa2k))

from pathlib import Path
import re
header=(Path(__file__).resolve().parents[1]/'components/kobi_core/include/kobi_r3.h').read_text()
current=re.search(r'^#define KOBI_FW_VERSION "(r[0-9.]+)"',header,re.M)[1]
def newer(delta):
    prefix,patch=current.rsplit('.',1)
    return prefix+'.'+str(int(patch)+delta)
img = bytes([0xE9]) + os.urandom(65535)
w('app.bin', img)
base = {'sigv': 2, 'board': mr.BOARD, 'version': newer(1), 'secureVersion': 1, 'channel': 'stable', 'ptab': 'kobi-pt-r431',
        'size': len(img), 'sha256': hashlib.sha256(img).hexdigest(), 'url': 'https://example.invalid/kobi_os_fw.bin'}

def sign(m, keys):
    m = copy.deepcopy(m); msg = mr.message(m).encode(); s = []
    for k in keys:
        if k == 'rel': s.append({'alg': 'rsa-pss-3072', 'kid': mr.fp(rel.public_key())[:16], 'sig': mr.sign_rsa(rel, msg)})
        if k == 'other': s.append({'alg': 'rsa-pss-3072', 'kid': 'x', 'sig': mr.sign_rsa(other, msg)})
        if k == 'dev': s.append({'alg': 'ecdsa-p256', 'kid': 'dev', 'sig': mr.sign_ec(dev, msg)})
    m['sigs'] = s; return m
def put(name, m): w(name, json.dumps(m, ensure_ascii=False, indent=1).encode())
put('m_rel.json', sign(base, ['rel']))
put('m_dev.json', sign(base, ['dev']))
put('m_both.json', sign(base, ['dev', 'rel']))
put('m_other.json', sign(base, ['other']))
put('m_none.json', sign(base, []))
t = sign(base, ['rel']); t['version'] = newer(2); put('m_tamper_ver.json', t)            # 签名后改字段
t = sign(base, ['rel']); t['sha256'] = '0' * 64; put('m_tamper_sha.json', t)
t = sign(base, ['rel']); t['size'] += 1; put('m_tamper_size.json', t)
t = sign(base, ['rel']); t['ptab'] = 'kobi-pt-r41'; put('m_tamper_ptab.json', t)
t = sign(base, ['rel']); t['channel'] = 'beta'; put('m_tamper_chan.json', t)
t = sign(base, ['rel']); s = t['sigs'][0]['sig']; t['sigs'][0]['sig'] = s[:10] + ('A' if s[10] != 'A' else 'B') + s[11:]; put('m_badsig.json', t)
t = sign(base, ['rel']); t['sigs'][0]['alg'] = 'ecdsa-p256'; put('m_algswap.json', t)    # 正式签名冒充开发签名
put('m_old.json', sign(dict(base, version='r4.3'), ['rel']))   # r4.3.1 固件：更旧
put('m_same.json', sign(dict(base, version=current), ['rel']))   # 同版本（KOBI_FW_VERSION）
put('m_secure0.json', sign(dict(base, secureVersion=0), ['rel']))
put('m_ptab.json', sign(dict(base, ptab='kobi-pt-r41'), ['rel']))
put('m_board.json', sign(dict(base, board='esp32s3-box'), ['rel']))
put('m_http.json', sign(dict(base, url='http://example.invalid/kobi_os_fw.bin'), ['rel']))
put('m_ftp.json', sign(dict(base, url='ftp://example.invalid/kobi_os_fw.bin'), ['rel']))
put('m_big.json', sign(dict(base, size=0x520000 + 1), ['rel']))
put('m_v1.json', dict(sign(base, ['dev']), sigv=1))
# r4.2 正式公钥指纹（仓库里的 main/ota_pub_release.pem）
pem = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'main', 'ota_pub_release.pem'), 'rb').read()
w('release_fp.txt', mr.fp(serialization.load_pem_public_key(pem)).encode())
print('fixtures ->', out)
