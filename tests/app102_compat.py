#!/usr/bin/env python3
"""App 1.0.2 ⇄ 固件 r4.1 兼容性对照（不是一致性测试：按 App 1.0.2 源码 /workspace/work/kobi-android@e9cce5e 实际发出的请求体与
读取方式，打到真实 kapi 实现上，检查 App 能否按它自己的解析逻辑得到正确结果）。

  python3 tests/app102_compat.py http://127.0.0.1:PORT [--json out.json]

每项给出：OK / INCOMPAT（App 会出错或数据走样）/ MINOR（可见但不丢数据）。退出码 = INCOMPAT 项数。
App 侧规则摘自：data/NoteText.kt（split/join/fits）、data/Colls.kt（noteBody/eventBody/alarmBody，ver 放在请求体）、
data/Device.kt（每个请求带 X-Kobi-Proto: 1.1；clearStars 带 X-Kobi-Confirm；factoryReset；task 轮询）、
data/BackupFiles.kt（restore：manifest 只含所选文件 + apply）、data/Repo.kt（events 的 reset/boot/dropped）。
"""
import base64, json, os, sys, time, urllib.request, urllib.error, zlib
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "protocol"))
import ks1

urllib.request.install_opener(urllib.request.build_opener(urllib.request.ProxyHandler({})))
BASE = sys.argv[1].rstrip("/"); TOK = None; R = []

def req(method, path, body=None, auth=True, headers=None, raw=None):
    h = {"X-Kobi-Proto": "1.1"}; h.update(headers or {})
    data = None
    if raw is not None: data = raw; h["Content-Type"] = "application/octet-stream"
    elif body is not None or method in ("POST", "PUT", "PATCH"): data = json.dumps(body if body is not None else {}, ensure_ascii=False).encode(); h["Content-Type"] = "application/json"
    if auth and TOK: h["Authorization"] = "Bearer " + TOK
    r = urllib.request.Request(BASE + path, data=data, method=method, headers=h)
    try:
        with urllib.request.urlopen(r, timeout=15) as resp: b = resp.read(); st = resp.status
    except urllib.error.HTTPError as e: b = e.read(); st = e.code
    try: return st, (json.loads(b) if b else None), b
    except Exception: return st, None, b

def rec(item, level, detail=""):
    R.append({"item": item, "level": level, "detail": detail}); print(f"  {'✓' if level == 'OK' else ('△' if level == 'MINOR' else '✗')} [{level}] {item}{('：' + detail) if detail else ''}")

# ---- App 1.0.2 NoteText（逐行照抄 Kotlin 语义；Kotlin String.length = UTF-16 单元，这里只用 BMP 字符，二者相同）
TITLE, BLOCK, BLOCKS, TOTAL = 40, 500, 24, 2000
def join(title, blocks): return title + "".join(("" if b.get("cont") else "\n") + b["v"] for b in blocks)
def split(text, cont=True):
    if len(text) > TOTAL: return None
    nl = text.find("\n"); first = text if nl < 0 else text[:nl]
    if len(first) <= TITLE: title, body, c, has = first, ("" if nl < 0 else text[nl + 1:]), False, nl >= 0
    else: title, body, c, has = first[:TITLE], text[TITLE:], True, True
    out = []
    if has:
        while True:
            if len(body) <= BLOCK: out.append({"t": "text", "v": body, **({"cont": True} if c else {})}); break
            w = body[:BLOCK + 1]; cut = w.rfind("\n")
            if cut >= 0: out.append({"t": "text", "v": body[:cut], **({"cont": True} if c else {})}); body = body[cut + 1:]; c = False
            else: out.append({"t": "text", "v": body[:BLOCK], **({"cont": True} if c else {})}); body = body[BLOCK:]; c = True
    return None if len(out) > BLOCKS else (title, out)
def app_note_text(o):   # CollMap.note：优先用设备给的 text
    return o.get("text") if o.get("text") is not None else join(o.get("title", ""), o.get("blocks", []))

def main():
    global TOK
    cid = "app102-" + os.urandom(3).hex()
    req("POST", "/__mock/pairwindow", {}, auth=False)   # 已有手机配对时（例如一致性用例之后）先在「机身」打开配对窗口
    st, j, _ = req("GET", "/api/v1/hello", auth=False)
    rec("hello：protoMinor(≥1，App 只判 minor >= 1，Device.kt:92)/boot/deviceId/pairWindow/lastReset 可解析", "OK" if st == 200 and isinstance(j.get("protoMinor"), int) and j["protoMinor"] >= 1 and j.get("boot") and "lastReset" in j else "INCOMPAT", f"HTTP {st}")
    st, j, _ = req("POST", "/api/v1/pair/start", {"clientId": cid, "clientName": "App 1.0.2"}, auth=False)
    if st == 429: time.sleep(10.5); st, j, _ = req("POST", "/api/v1/pair/start", {"clientId": cid, "clientName": "App 1.0.2"}, auth=False)
    nonce = base64.b64decode(j["nonce"]); code = req("GET", "/__mock/code", auth=False)[1]["code"]; K = ks1.pair_key(code, nonce)
    st, j, _ = req("POST", "/api/v1/pair/finish", {"clientId": cid, "proof": ks1.pair_proof(K, cid)}, auth=False)
    TOK = json.loads(ks1.unseal(K, j["sealed"]))["token"]
    rec("配对（首台手机，窗口自动开着）", "OK" if TOK else "INCOMPAT")

    # ---------- 便签：App 一律发结构化 title+blocks（1.1 带 cont），ver 放在请求体 ----------
    def save_plain(text, nid=None, ver=None, pinned=False):
        sp = split(text); assert sp, text[:20]
        body = {"title": sp[0], "blocks": sp[1], "pinned": pinned}
        if ver: body["ver"] = ver
        return req("PATCH", f"/api/v1/notes/{nid}", body) if nid else req("POST", "/api/v1/notes", body)
    cases = [("一行 80 个汉字（评审实测场景）", "长" * 80), ("满 2000 字（多段，按 App 规则切块）", ("这是一段测试文字。" * 55 + "\n") * 4 + "尾" * (2000 - (len("这是一段测试文字。" * 55) + 1) * 4)),
             ("500 字无换行的长行 ×3（cont 衔接）", "字" * 1500), ("普通多行", "购物清单\n牛奶\n\n面包  \n  鸡蛋")]
    for name, text in cases:
        st, j, _ = save_plain(text)
        if st != 201: rec(f"便签保存：{name}", "INCOMPAT", f"HTTP {st} {json.dumps(j, ensure_ascii=False)[:120]}"); continue
        st2, g, _ = req("GET", f"/api/v1/notes/{j['id']}")
        rec(f"便签保存并读回逐字相同：{name}（{len(text)} 字）", "OK" if app_note_text(g) == text else "INCOMPAT", "" if app_note_text(g) == text else f"读回 {len(app_note_text(g))} 字")
    for name, text in [("末尾换行「abc\\n」", "abc\n"), ("首行为空「\\n正文」", "\n正文"), ("中间空段落前后各一行", "标题\n\n正文")]:
        st, j, _ = save_plain(text)
        g = req("GET", f"/api/v1/notes/{j['id']}")[1] if st == 201 else {}
        same = st == 201 and app_note_text(g) == text
        rec(f"便签边界：{name}", "OK" if same else "MINOR", "" if same else f"HTTP {st}，读回 {json.dumps(app_note_text(g) if g else None, ensure_ascii=False)}（App 编辑器里会看到这个差异，内容字不丢）")
    over = "超" * 2001
    rec("便签 2001 字：App 本地先拒（NoteText.split=null → too_long），不会发出", "OK" if split(over) is None else "INCOMPAT")
    st, j, _ = req("POST", "/api/v1/notes", {"text": over})
    rec("便签 2001 字：设备同样拒绝 400 too_long（App 按 too_long 处理）", "OK" if st == 400 and j["error"]["code"] == "too_long" else "INCOMPAT", f"HTTP {st}")
    # 勾选框 + 只改置顶（App：结构化原样回传 + pinned）
    st, n, _ = req("POST", "/api/v1/notes", {"title": "出门", "blocks": [{"t": "check", "v": "带伞", "c": True}, {"t": "text", "v": "钥匙"}], "pinned": False})
    st, p, _ = req("PATCH", f"/api/v1/notes/{n['id']}", {"title": "出门", "blocks": n["blocks"], "pinned": True, "ver": n["ver"]})
    ok = st == 200 and p["pinned"] is True and p["blocks"][0] == {"t": "check", "v": "带伞", "c": True}
    rec("置顶勾选框便签：块类型和勾选值保留", "OK" if ok else "INCOMPAT", f"HTTP {st}")
    st, c, _ = req("PATCH", f"/api/v1/notes/{n['id']}", {"title": "出门", "blocks": n["blocks"], "pinned": False, "ver": n["ver"]})
    rec("请求体里的旧 ver → 409 conflict + current（App CollSync 靠它走冲突）", "OK" if st == 409 and isinstance((c or {}).get("current"), dict) else "INCOMPAT", f"HTTP {st} {json.dumps(c, ensure_ascii=False)[:100]}")
    st, d, _ = req("DELETE", f"/api/v1/notes/{n['id']}?ver={p['ver']}")
    rec("删除带 ?ver=", "OK" if st in (200, 204) else "INCOMPAT", f"HTTP {st}")

    # ---------- 日程 / 闹钟 ----------
    st, e, _ = req("POST", "/api/v1/calendar", {"title": "体检", "date": "2026-12-20", "time": "09:00", "remind": 10})
    rec("日程新建（App eventBody，不带 repeat）", "OK" if st == 201 and e["remind"] == 10 else "INCOMPAT", f"HTTP {st}")
    if st == 201:
        rec("日程对象多出 lastRemind：App 不读，忽略无害", "OK" if "lastRemind" in e else "OK", "字段" + ("存在" if "lastRemind" in e else "不存在"))
        st, e2, _ = req("PATCH", f"/api/v1/calendar/{e['id']}", {"title": "体检（改）", "date": "2026-12-20", "time": "09:00", "remind": -1, "ver": e["ver"]})
        rec("日程改标题、关提醒（ver 在请求体）", "OK" if st == 200 and e2["title"] == "体检（改）" and e2["remind"] == -1 else "INCOMPAT", f"HTTP {st}")
    st, a, _ = req("POST", "/api/v1/alarms", {"time": "07:30", "label": "起床", "repeat": "wd", "days": [], "enabled": True})
    rec("闹钟新建（App alarmBody）", "OK" if st == 201 and a.get("nextAt") else "INCOMPAT", f"HTTP {st}")
    if st == 201:
        st, a2, _ = req("PATCH", f"/api/v1/alarms/{a['id']}", {"time": "07:30", "label": "改名", "repeat": "wd", "days": [], "enabled": False, "ver": a["ver"]})
        rec("已关闭闹钟改名后仍关闭", "OK" if st == 200 and a2["enabled"] is False and a2["label"] == "改名" else "INCOMPAT", f"HTTP {st}")
        rec("闹钟 lastRing（App 读 lastRing.result 显示「已静音」）", "OK" if "lastRing" in a2 else "MINOR", json.dumps(a2.get("lastRing")))

    # ---------- 事件 ----------
    st, ev, _ = req("GET", "/api/v1/events?since=0")
    rec("events：seq + boot（App 记 evSeq/evBoot）", "OK" if st == 200 and "seq" in ev and ev.get("boot") else "INCOMPAT")
    st, ev, _ = req("GET", "/api/v1/events?since=99999999")
    rec("events 序号回卷：reset=true（App 走全量对账）", "OK" if st == 200 and ev.get("reset") is True else "INCOMPAT")

    # ---------- 清空记忆：机身确认 + 任务 ----------
    st, j, _ = req("DELETE", "/api/v1/stars", headers={"X-Kobi-Confirm": "clear-all"})
    tid = (j or {}).get("task", {}).get("id")
    rec("清空记忆：202 + task awaiting_confirm", "OK" if st == 202 and tid and j["task"]["state"] == "awaiting_confirm" else "INCOMPAT", f"HTTP {st}")
    if tid:
        req("GET", "/__mock/confirm?yes=1", auth=False)
        for _ in range(40):
            t = req("GET", f"/api/v1/tasks/{tid}")[1]["task"]
            if t["state"] in ("succeeded", "failed", "cancelled", "expired"): break
            time.sleep(0.1)
        rec("清空记忆：确认后任务 succeeded（App 只认终态）", "OK" if t["state"] == "succeeded" else "INCOMPAT", t["state"])

    # ---------- 恢复出厂：机身取消 ----------
    st, j, _ = req("POST", "/api/v1/factory-reset", {"confirm": "factory-reset"})
    tid = (j or {}).get("task", {}).get("id")
    rec("恢复出厂：202 + awaiting_confirm（App 显示「请在 Kobi 上确认」）", "OK" if st == 202 and tid and j["task"]["state"] == "awaiting_confirm" else "INCOMPAT", f"HTTP {st}")
    st2, j2, _ = req("POST", "/api/v1/factory-reset", {"confirm": "factory-reset"})
    rec("恢复出厂连点第二次：设备 409 busy（App 1.0.2 显示「失败」而不是继续等第一次）", "MINOR" if st2 == 409 else "OK", f"HTTP {st2}")
    if tid:
        req("GET", "/__mock/confirm?yes=0", auth=False)
        t = req("GET", f"/api/v1/tasks/{tid}")[1]["task"]
        rec("恢复出厂机身取消：任务 cancelled（App Refused(cancelled)，配对保留）", "OK" if t["state"] == "cancelled" else "INCOMPAT", t["state"])

    # ---------- 备份 → 只恢复便签 ----------
    st, m, _ = req("GET", "/api/v1/backup")
    files = {f["name"]: f for f in (m or {}).get("files", [])}
    if st != 200 or "notes.json" not in files: rec("备份清单", "INCOMPAT", f"HTTP {st}"); return
    name = "notes.json"; size = files[name]["size"]; buf = b""
    while len(buf) < size:
        stc, _, b = req("GET", f"/api/v1/backup/files/{name}?offset={len(buf)}&len=65536")
        if stc != 200 or not b: break
        buf += b
    rec("备份分块下载 notes.json（App backupChunk）", "OK" if len(buf) == size and zlib.crc32(buf) == files[name].get("crc32", zlib.crc32(buf)) else "INCOMPAT", f"{len(buf)}/{size} B")
    mf = dict(m); mf["files"] = [files[name]]
    st, b, _ = req("POST", "/api/v1/restore/begin", {"manifest": mf, "apply": [name]})
    rec("恢复 begin（manifest 只含所选 + apply）", "OK" if st == 200 and b.get("plan") is not None else "INCOMPAT", f"HTTP {st} {json.dumps(b, ensure_ascii=False)[:120]}")
    if st == 200:
        ch = min(b.get("chunkMax", 65536), 65536); off = 0; okp = True
        while off < len(buf):
            stp, jp, _ = req("PUT", f"/api/v1/restore/files/{name}?offset={off}", raw=buf[off:off + ch]); okp &= stp == 200; off += ch
        st, c, _ = req("POST", "/api/v1/restore/commit")
        t = (c or {}).get("task") or {}
        if t and t.get("state") not in ("succeeded", "failed", "cancelled", "expired"):
            for _ in range(50):
                t = req("GET", f"/api/v1/tasks/{t['id']}")[1]["task"]
                if t["state"] in ("succeeded", "failed", "cancelled", "expired"): break
                time.sleep(0.1)
        rec("恢复 commit：任务 succeeded（App 认定成功的唯一条件）", "OK" if okp and st in (200, 202) and t.get("state") == "succeeded" else "INCOMPAT", f"HTTP {st} task={t.get('state')}")

    # ---------- 记忆提炼 / 白日梦（未配置 AI） ----------
    st, j, _ = req("POST", "/api/v1/memory/extract")
    rec("POST /memory/extract 未配置 AI → 409 not_configured（App 提示去配置）", "OK" if st == 409 and j["error"]["code"] == "not_configured" else ("OK" if st in (200, 202) else "INCOMPAT"), f"HTTP {st}")
    st, j, _ = req("GET", "/api/v1/dreams")
    rec("GET /dreams 多出 autoPaused：App 不读，忽略无害", "OK" if st == 200 else "INCOMPAT", f"autoPaused={json.dumps((j or {}).get('autoPaused'))}")

if __name__ == "__main__":
    main()
    bad = [r for r in R if r["level"] == "INCOMPAT"]; minor = [r for r in R if r["level"] == "MINOR"]
    print(f"[App 1.0.2 兼容] {len(R)} 项：OK {len(R) - len(bad) - len(minor)}，MINOR {len(minor)}，INCOMPAT {len(bad)}")
    if "--json" in sys.argv: json.dump(R, open(sys.argv[sys.argv.index("--json") + 1], "w"), ensure_ascii=False, indent=1)
    sys.exit(len(bad))
