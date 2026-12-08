"""ks1 秘密封装与配对密钥（API.md §2.2、§2.4）。只用标准库。"""
import base64, hashlib, hmac, json, os, struct

def _h(k, m): return hmac.new(k, m, hashlib.sha256).digest()

def pair_key(code: str, nonce: bytes) -> bytes:
    return hashlib.pbkdf2_hmac("sha256", code.encode(), nonce, 4096, 32)

def pair_proof(K: bytes, client_id: str) -> str:
    return base64.b64encode(_h(K, b"kobi-pair|" + client_id.encode())).decode()

def _ks(key, nonce, n):
    ke = _h(key, b"kobi-enc"); out = b""; i = 0
    while len(out) < n:
        out += _h(ke, nonce + struct.pack(">I", i)); i += 1
    return out[:n]

def seal(key: bytes, text: str, nonce: bytes = None) -> dict:
    nonce = nonce or os.urandom(12)
    pt = text.encode()
    c = bytes(a ^ b for a, b in zip(pt, _ks(key, nonce, len(pt))))
    t = _h(_h(key, b"kobi-mac"), nonce + c)[:16]
    b = lambda x: base64.b64encode(x).decode()
    return {"alg": "ks1", "n": b(nonce), "c": b(c), "t": b(t)}

def unseal(key: bytes, s) -> str:
    """失败返回 None"""
    try:
        if not isinstance(s, dict) or s.get("alg") != "ks1": return None
        n, c, t = (base64.b64decode(s[k]) for k in ("n", "c", "t"))
        if len(n) != 12 or len(t) != 16: return None
        if not hmac.compare_digest(_h(_h(key, b"kobi-mac"), n + c)[:16], t): return None
        return bytes(a ^ b for a, b in zip(c, _ks(key, n, len(c)))).decode()
    except Exception:
        return None
