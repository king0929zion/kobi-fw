#!/usr/bin/env python3
"""Kobi 设备管理协议 v1 的模拟设备（纯 Python 标准库，带状态）。严格按 API.md 实现，供 App 联调与一致性测试。

  python3 mock_server.py --port 8787 [--code 123456] [--state mock_state.json] [--seed] [--fast]

模拟专用接口（真设备没有，路径以 /__mock 开头，不需要令牌）：
  GET  /__mock/code          当前配对码（真设备只显示在屏幕上）
  POST /__mock/device        {"settings":{...}} 模拟在设备上改设置（推 settings.changed，source=device）
  POST /__mock/seed          注入示例星星、白日梦和两段对话记录（标题带 [mock]）
  POST /__mock/chat          r4.3：模拟设备上聊了一段（{"title","pairs":[["问","答"],…],"summary"}）
  POST /__mock/ring          {"id":...} 模拟闹钟响（勿扰且不放行闹钟时推 alarm.muted，一次性闹钟算消耗）
  GET  /__mock/confirm?yes=1|0   模拟在机身按「确认 / 取消」（v1.1 机身确认，返回 {"task":id|null}）；也接受 POST {"accept":bool}
  POST /__mock/pairwindow    {"open":true|false} 模拟在机身打开 / 关闭「配对新手机」窗口（3 分钟；不给 open = 打开）

v1.1（固件 r4.1，CHANGES-r4.1.md）：带 X-Kobi-Proto: 1.1 的请求为新客户端；恢复出厂 / 清空记忆 / OTA 对旧客户端 428 confirm_required，
新客户端走「机身确认 + 任务回执」；任务、配对窗口、读档来源、便签纯文本不截断、闹钟 muted、白日梦全收藏、恢复 apply/plan 都已实现。
v1.2（固件 r4.2，CHANGES-r4.2.md）：带 X-Kobi-Proto: 1.2 的请求可见新设置组 bubble/env 与新字段、11 个 LLM 预设；
/tools（工具表取自 tools-r4.2.json，与固件注册表逐字相同）、/tools/call（参数校验、机身确认、note_add/note_delete/set_volume 等常用工具执行）、
/env、/env/history（固定示例读数）、/bubbles、/providers（读写删、切换、测试参数校验）、/diag、/ota/source。
v1.3（固件 r4.3，CHANGES-r4.3.md）：带 X-Kobi-Proto: 1.3 的请求可见 power 组与人设/情绪/摘要/对话记录设置；/power、/kobi/mood（固定 active / calm）、
/persona/preview（与固件同一模板）、/chats 全套（分页游标、详情、消息分页、搜索、导出 md/json、删除、清空、摘要清除，事件 chats.changed）、
/coredump 1.3 字段（mock 没有转储：state=none，/coredump/file 404）。
"""
import argparse, base64, copy, hashlib, json, os, random, re, secrets, select, socket, struct, threading, time, zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit, parse_qs, unquote
import spec, ks1

FW = os.environ.get("KOBI_EXPECT_FW", "r4.3.15"); BOARD = "esp32c5-touch-lcd-2.8"
L = spec.LIMITS

class ApiError(Exception):
    def __init__(self, status, code, message="", field=None, extra=None):
        self.status, self.code, self.message, self.field, self.extra = status, code, message, field, extra

def now(): return int(time.time())

# ---------------------------------------------------------------- 状态
class Device:
    def __init__(self, args):
        self.args = args
        self.lock = threading.RLock()
        self.settings = spec.default_settings(3); self.rev = 1   # 内部总是完整（1.3）视图，给旧客户端的响应再过滤
        self.clients = {}            # clientId -> {name, th, seal, pairedAt, lastSeen}
        self.pairing = None          # {clientId, name, code, nonce, exp, fails}
        self.last_pair_start = 0
        self.events = []; self.seq = 0
        self.colls = {n: {"rev": 1, "items": {}, "deleted": []} for n in ("alarms", "notes", "calendar", "stars", "dreams")}
        self.next_int = {"notes": 1, "calendar": 1}
        self.ai = {}                 # preset -> {baseUrl, model, key}
        self.ai_test = {"running": False, "target": None, "ok": None, "steps": []}
        self.wifi = {"on": True, "current": {"state": "connected", "ssid": "Zion-Home", "rssi": -52, "ip": "192.168.31.42"}, "saved": ["Zion-Home"]}
        self.wifi_pw = {}
        self.scan = {"scanning": False, "ts": None, "items": []}
        self.bt_bonded = []
        self.ota = {"state": "idle", "received": 0, "size": 0, "version": None, "msg": ""}
        self.ota_buf = None; self.ota_meta = None
        self.restore = None
        self.selftest = {"running": False, "ts": None, "items": []}
        self.status_extra = {"expression": "calm", "screen": "on", "page": "desk", "voice": "idle", "alarmRinging": None}
        self.fw = FW
        # ---- v1.1
        self.boot = secrets.token_hex(4)
        self.tasks = []              # 最近 8 个任务（dict），新的在后
        self.pwin_exp = 0            # 配对窗口到期（Unix 秒）；没有已配对手机时窗口总是开着
        self.gfail = []; self.lock_until = 0
        self.last_reset = None       # {"state","ts","failed"}，下一次配对成功后清除
        self.mx = {"running": False, "lastOkAt": None, "lastError": None, "sessions": []}
        # ---- v1.3（r4.3）
        self.chats = {}              # id(int) -> {id, title, createdAt, updatedAt, msgs:[{q,role,text,t}], nextQ, summary:{text,upto,at}|None}
        self.chat_rev = 1; self.chat_next = 1
        self.power = {"state": "active", "since": now()}
        self.mood = {"state": "calm", "since": now(), "cause": "none"}
        self.load()

    # ---- 持久化（--state）
    def load(self):
        p = self.args.state
        if p and os.path.exists(p):
            d = json.load(open(p))
            for k in ("settings", "rev", "clients", "colls", "next_int", "ai", "fw", "last_reset"):
                if k in d: setattr(self, k, d[k])
            for g, kv in spec.default_settings(3).items():   # 旧状态文件补齐 1.2 / 1.3 新组与新字段
                for k, v in kv.items(): self.settings.setdefault(g, {}).setdefault(k, v)
            for c in self.clients.values(): c["seal"] = bytes.fromhex(c["seal"]) if isinstance(c["seal"], str) else c["seal"]
            for c in self.colls.values(): c["deleted"] = [tuple(x) for x in c["deleted"]]
    def save(self):
        p = self.args.state
        if not p: return
        cl = {k: {**v, "seal": v["seal"].hex()} for k, v in self.clients.items()}
        json.dump({"settings": self.settings, "rev": self.rev, "clients": cl, "colls": self.colls, "next_int": self.next_int, "ai": self.ai, "fw": self.fw, "last_reset": self.last_reset}, open(p, "w"), ensure_ascii=False)

    def emit(self, typ, data):
        self.seq += 1
        self.events.append({"seq": self.seq, "ts": now(), "type": typ, "data": data})
        del self.events[:-L["eventsBuffer"]]

D = None

# ---------------------------------------------------------------- 工具
def body_json(b, required=True):
    if not b:
        if required: raise ApiError(400, "bad_json", "需要 JSON 请求体")
        return {}
    try: v = json.loads(b)
    except Exception: raise ApiError(400, "bad_json", "不是合法 JSON")
    if not isinstance(v, dict): raise ApiError(400, "bad_json", "需要 JSON 对象")
    return v

def need(cond, field, msg):
    if not cond: raise ApiError(400, "bad_value", msg, field)

def strlen_ok(s, lo, hi): return isinstance(s, str) and lo <= len(s) <= hi

TIME = re.compile(spec.TIME_RE)

def ver_cmp(a, b):
    na = [int(x) for x in re.findall(r"\d+", a or "")]; nb = [int(x) for x in re.findall(r"\d+", b or "")]
    return (na > nb) - (na < nb)

# ---------------------------------------------------------------- 设置
# r4.2：当前请求是否 1.2 客户端（X-Kobi-Proto >= 1.2）；mock 自己内部调用时按 1.2
CUR = threading.local()
def LV(): return getattr(CUR, "lv", 3)          # r4.3：客户端可见级别 0（1.0/1.1）/ 2（1.2）/ 3（1.3）；mock 内部调用按 1.3
def V12(): return LV() >= 2
def V13(): return LV() >= 3
def group_view(g):
    """旧客户端：去掉高版本新字段；ai.provider 是新预设时对 1.0/1.1 报 custom（CHANGES-r4.2 §4.6）"""
    v = D.settings[g]
    if V13(): return v
    o = {k: x for k, x in v.items() if spec.field(g, k, LV())}
    if not V12() and g == "ai" and o.get("provider") in spec.AI_PRESETS12: o["provider"] = "custom"
    return o
def settings_view(): return {g: group_view(g) for g in spec.groups(LV())}
def settings_resp():
    return {"rev": D.rev, "settings": settings_view()}

def apply_settings(patch, source="app"):
    if not isinstance(patch, dict): raise ApiError(400, "bad_json", "需要对象")
    staged = {}
    for g, kv in patch.items():
        if g not in spec.groups(LV()): raise ApiError(400, "unknown_field", "没有这个设置组", g)
        if not isinstance(kv, dict): raise ApiError(400, "bad_json", "需要对象", g)
        for k, v in kv.items():
            f = spec.field(g, k, LV())
            if not f: raise ApiError(400, "unknown_field", "没有这个设置", f"{g}.{k}")
            if v in spec.KNOWN_UNSUPPORTED.get(f"{g}.{k}", []): raise ApiError(400, "unsupported", "设备不支持这个取值", f"{g}.{k}")
            ok, nv, msg = spec.check(g, k, v, LV())
            if not ok: raise ApiError(400, "bad_value", msg, f"{g}.{k}")
            if g == "ai" and k == "provider" and nv and nv not in D.ai:
                raise ApiError(400, "bad_value", "这个服务商还没保存", "ai.provider")
            if g == "notify" and k == "forwardApps": nv = {**D.settings[g][k], **nv}
            staged.setdefault(g, {})[k] = nv
    changes = {}
    for g, kv in staged.items():
        for k, v in kv.items():
            if D.settings[g][k] != v:
                D.settings[g][k] = v; changes.setdefault(g, {})[k] = v
    if changes:
        D.rev += 1
        D.emit("settings.changed", {"rev": D.rev, "source": source, "changes": changes})
        D.save()
    return changes

# ---------------------------------------------------------------- 集合
WD = {"once": [], "daily": [0, 1, 2, 3, 4, 5, 6], "wd": [1, 2, 3, 4, 5], "we": [0, 6]}

def next_alarm(a):
    if not a["enabled"]: return None
    hh, mm = map(int, a["time"].split(":")); t = time.localtime(); base = time.mktime((t.tm_year, t.tm_mon, t.tm_mday, hh, mm, 0, 0, 0, -1))
    for d in range(0, 8):
        ts = base + d * 86400
        if ts <= time.time(): continue
        wd = (time.localtime(ts).tm_wday + 1) % 7
        if a["repeat"] == "once" or wd in a["days"]: return int(ts)
    return None

def v_alarm(o, cur=None, partial=False):
    r = dict(cur) if cur else {"label": "", "repeat": "once", "days": [], "enabled": True}
    if not partial or "time" in o:
        need(isinstance(o.get("time"), str) and TIME.match(o["time"]), "time", "格式 HH:MM"); r["time"] = o["time"]
    if "label" in o: need(isinstance(o["label"], str) and len(o["label"].strip()) <= L["alarmLabel"], "label", "0..20 字"); r["label"] = o["label"].strip()
    if "repeat" in o: need(o["repeat"] in ("once", "daily", "wd", "we", "custom"), "repeat", "once|daily|wd|we|custom"); r["repeat"] = o["repeat"]
    if "enabled" in o: need(isinstance(o["enabled"], bool), "enabled", "true/false"); r["enabled"] = o["enabled"]
    if r["repeat"] == "custom":
        days = o.get("days", r.get("days"))
        need(isinstance(days, list) and days and all(isinstance(x, int) and not isinstance(x, bool) and 0 <= x <= 6 for x in days), "days", "custom 需要 0..6 的非空数组")
        r["days"] = sorted(set(days))
    else: r["days"] = WD[r["repeat"]]
    return r

def note_text(n):
    """标题后每块前加换行；cont 块不加；空块跳过（与设备 to_proto 相同）"""
    t = n["title"]
    for b in n["blocks"]:
        v = b.get("v", "")
        if not v: continue
        t += ("" if (b.get("cont") and b["t"] == "text") or not t else "\n") + v
    return t

NOTE_TITLE, NOTE_BLOCK, NOTE_BLOCKS = 40, 500, 24
def split_text(s, cont):
    out = []
    while s:
        if len(s) <= NOTE_BLOCK: out.append({"t": "text", "v": s, **({"cont": True} if cont else {})}); break
        win = s[:NOTE_BLOCK]; nl = win.rfind("\n", NOTE_BLOCK // 2 + 1)
        if nl > NOTE_BLOCK // 2: out.append({"t": "text", "v": s[:nl], **({"cont": True} if cont else {})}); s = s[nl + 1:]; cont = False
        else: out.append({"t": "text", "v": win, **({"cont": True} if cont else {})}); s = s[NOTE_BLOCK:]; cont = True
    return out

def note_from_text(t, cur_blocks):
    """v1.1 纯文本入口：一个字、一个换行都不丢；放不下整条拒绝（400 too_long）。cur_blocks 里的勾选框按整行文字保留勾选值"""
    line, sep, rest = t.partition("\n")
    if len(line) <= NOTE_TITLE: title, cont0 = line, False
    else: title, rest, cont0 = line[:NOTE_TITLE], t[NOTE_TITLE:], True
    checks = [b for b in (cur_blocks or []) if b.get("t") == "check"]
    if not checks: bl = split_text(rest, cont0)
    else:
        bl = []; used = [False] * len(checks); seg = []; cont = cont0; lines = rest.split("\n")
        for i, ln in enumerate(lines):
            hit = -1
            if not (i == 0 and cont0) and ln:
                hit = next((k for k, c in enumerate(checks) if not used[k] and c.get("v") == ln), -1)
            if hit >= 0:
                if seg: bl += split_text("\n".join(seg), cont); seg = []
                used[hit] = True; bl.append({"t": "check", "v": ln, "c": bool(checks[hit].get("c"))}); cont = False
            else: seg.append(ln)
        if seg and "\n".join(seg): bl += split_text("\n".join(seg), cont)
    if len(bl) > NOTE_BLOCKS: raise ApiError(400, "too_long", "内容太长，设备放不下（最多 24 块），未保存", "text")
    return title, bl

def v_note(o, cur=None, partial=False):
    r = dict(cur) if cur else {"title": "", "blocks": [], "pinned": False}
    if "text" in o and "title" not in o and "blocks" not in o:
        need(isinstance(o["text"], str), "text", "字符串")
        if len(o["text"]) > L["noteText"]: raise ApiError(400, "too_long", "内容超过 2000 字，设备放不下，未保存", "text")
        # 旧 App（1.0.1）置顶时带原样 text：与设备上一致就忽略，勾选框原样保留
        if not (cur and note_text(cur) == o["text"]):
            r["title"], r["blocks"] = note_from_text(o["text"], cur["blocks"] if cur else None)
    if "title" in o: need(strlen_ok(o["title"], 0, 40), "title", "0..40 字"); r["title"] = o["title"]
    if "blocks" in o:
        b = o["blocks"]; need(isinstance(b, list) and len(b) <= 24, "blocks", "≤ 24 块")
        nb = []
        for x in b:
            need(isinstance(x, dict) and x.get("t") in ("text", "check") and strlen_ok(x.get("v", ""), 0, 500) and isinstance(x.get("cont", False), bool), "blocks", "块格式 {t,v,c,cont}")
            nb.append({"t": x["t"], "v": x.get("v", ""), **({"c": bool(x.get("c", False))} if x["t"] == "check" else ({"cont": True} if x.get("cont") else {}))})
        r["blocks"] = nb
    if "pinned" in o: need(isinstance(o["pinned"], bool), "pinned", "true/false"); r["pinned"] = o["pinned"]
    need(r["title"] or r["blocks"], "text", "便签不能为空")
    r["ts"] = now(); r["text"] = note_text(r)
    return r

def v_cal(o, cur=None, partial=False):
    r = dict(cur) if cur else {"remind": -1, "repeat": "none"}
    for k in ("title", "date", "time"):
        if not partial or k in o:
            v = o.get(k)
            if k == "title": need(isinstance(v, str) and 1 <= len(v.strip()) <= 40, "title", "1..40 字"); v = v.strip()
            if k == "date":
                ok = isinstance(v, str) and re.match(r"^\d{4}-\d{2}-\d{2}$", v)
                if ok:
                    try: y = time.strptime(v, "%Y-%m-%d").tm_year; cy = time.localtime().tm_year; ok = cy - 1 <= y <= cy + 8
                    except Exception: ok = False
                need(ok, "date", "YYYY-MM-DD，当前年 -1..+8")
            if k == "time": need(isinstance(v, str) and TIME.match(v), "time", "HH:MM")
            r[k] = v
    if "remind" in o: need(o["remind"] in (-1, 0, 5, 10, 15, 30, 60) and not isinstance(o["remind"], bool), "remind", "-1|0|5|10|15|30|60"); r["remind"] = o["remind"]
    if "repeat" in o: need(o["repeat"] in ("none", "daily", "weekly", "monthly"), "repeat", "none|daily|weekly|monthly"); r["repeat"] = o["repeat"]
    return r

def v_star(o, cur, partial=True):
    r = dict(cur)
    if "summary" in o:
        need(isinstance(o["summary"], str) and 1 <= len(o["summary"].strip()) <= L["starSummary"], "summary", "1..80 字")
        r["summary"] = o["summary"].strip(); r["userEdited"] = True
    if "importance" in o: need(o["importance"] in (1, 2, 3) and not isinstance(o["importance"], bool), "importance", "1..3"); r["importance"] = o["importance"]
    if "status" in o: need(o["status"] == "kept", "status", "只能改成 kept"); r["status"] = "kept"
    return r

def v_dream(o, cur, partial=True):
    r = dict(cur)
    if "favorite" in o: need(isinstance(o["favorite"], bool), "favorite", "true/false"); r["favorite"] = o["favorite"]
    return r

VALID = {"alarms": v_alarm, "notes": v_note, "calendar": v_cal, "stars": v_star, "dreams": v_dream}

def out_item(name, o):
    if name == "alarms": return {**o, "nextAt": next_alarm(o)}
    return o

def sorted_items(name, items):
    L_ = list(items)
    if name == "alarms": L_.sort(key=lambda a: a["time"])
    elif name == "notes": L_.sort(key=lambda n: (not n["pinned"], -n["ts"]))
    elif name == "calendar": L_.sort(key=lambda e: (e["date"], e["time"]))
    else: L_.sort(key=lambda s: -s["createdAt"])
    return L_

def coll_touch(name, ids=(), deleted=()):
    c = D.colls[name]; c["rev"] += 1; c["written"] = True
    for i in deleted: c["deleted"].append((c["rev"], i))
    c["deleted"] = c["deleted"][-64:]
    D.emit(f"{name}.changed", {"rev": c["rev"], "ids": list(ids), "deleted": list(deleted)})
    D.save()

def find(name, sid):
    c = D.colls[name]
    key = sid if name in ("alarms", "stars", "dreams") else (int(sid) if sid.isdigit() else None)
    k = str(key)
    if key is None or k not in c["items"]: raise ApiError(404, "not_found", "没有这一项")
    return k, c["items"][k]

def coll_list(name, q):
    c = D.colls[name]; items = list(c["items"].values())
    since = q.get("since")
    resp = {"rev": c["rev"]}
    if name == "stars" and q.get("status") in ("kept", "pending"): items = [s for s in items if s["status"] == q["status"]]
    if since is not None:
        try: since = int(since)
        except ValueError: raise ApiError(400, "bad_value", "since 需要整数", "since")
        oldest = c["deleted"][0][0] if c["deleted"] else 0
        if len(c["deleted"]) >= 64 and since < oldest: resp["full"] = True
        else:
            items = [o for o in items if o.get("_rev", 0) > since]
            resp["deleted"] = [i for r, i in c["deleted"] if r > since]
    resp["items"] = [out_item(name, {k: v for k, v in o.items() if k != "_rev"}) for o in sorted_items(name, items)]
    resp["source"] = "file" if c.get("written") else "new"   # v1.1：mock 没有损坏 / 备份读出的情况
    if name == "dreams": resp["autoPaused"] = "full_favorites" if dreams_full_favorites() else None
    return resp

def dreams_full_favorites():
    it = list(D.colls["dreams"]["items"].values())
    return len(it) >= L["dreams"] and all(d.get("favorite") for d in it)

def clean(name, o): return out_item(name, {k: v for k, v in o.items() if k != "_rev"})

def coll_create(name, b):
    c = D.colls[name]
    if len(c["items"]) >= L[name]: raise ApiError(409, "full", f"最多 {L[name]} 项")
    o = VALID[name](b)
    if name == "alarms": o["lastRing"] = None
    if name == "calendar": o["lastRemind"] = None   # v1.1：设备写入的最近一次提醒结果（fired / late / missed），只读
    if name in ("notes", "calendar"):
        o["id"] = D.next_int[name]; D.next_int[name] += 1
    else: o["id"] = name[0] + secrets.token_hex(4)
    o["ver"] = 1; o["_rev"] = c["rev"] + 1
    c["items"][str(o["id"])] = o
    coll_touch(name, [o["id"]])
    return clean(name, o)

def check_ver(name, cur, q, b):
    force = q.get("force") == "1"
    v = b.get("ver") if isinstance(b, dict) and "ver" in b else q.get("ver")
    if v is None or force: return
    try: v = int(v)
    except (TypeError, ValueError): raise ApiError(400, "bad_value", "ver 需要整数", "ver")
    if v != cur["ver"]: raise ApiError(409, "conflict", "设备上的版本更新", "ver", {"current": clean(name, cur)})

def coll_write(name, sid, b, q, partial):
    k, cur = find(name, sid)
    check_ver(name, cur, q, b)
    o = VALID[name](b, cur if partial else None, partial) if name not in ("stars", "dreams") else VALID[name](b, cur)
    if name in ("stars", "dreams") and not partial: raise ApiError(405, "method_not_allowed", "用 PATCH")
    o["id"] = cur["id"]; o["ver"] = cur["ver"] + 1; o["_rev"] = D.colls[name]["rev"] + 1
    for keep in ("createdAt", "lastRing", "lastRemind"):
        if keep in cur: o[keep] = cur[keep]
    D.colls[name]["items"][k] = o
    coll_touch(name, [o["id"]])
    return clean(name, o)

def coll_delete(name, sid, q):
    k, cur = find(name, sid)
    check_ver(name, cur, q, None)
    del D.colls[name]["items"][k]
    if name == "dreams":
        pass
    coll_touch(name, deleted=[cur["id"]])
    return {"ok": True}

# ---------------------------------------------------------------- 其他
CHAT_LIMITS = {"chatSessions": 24, "chatMessagesPerSession": 60, "chatBytes": 1572864, "chatSearchMax": 50, "summaryMaxChars": 400}   # r4.3（固件 CL_MAX_*）
def caps():
    enums = {}
    for g in spec.groups(LV()):
        for k, t, c, d, _ in spec.fields(g, LV()):
            f = spec.field(g, k, LV()); c = f[2]
            if t in ("enum",) or (t == "int" and isinstance(c, list)): enums[f"{g}.{k}"] = c
    return {"proto": spec.PROTO, "enums": enums,
            "labels": {"voice.ttsVoice": dict(zip(spec.TTS_VOICES, ["龙小淳", "龙安欢", "龙呼呼", "龙安昀", "龙婉", "龙安朗"])),
                       "voice.rtVoice": dict(zip(spec.RT_VOICES, ["甜甜", "苏瑶", "茉兔", "四月", "林川野", "江晨"])),
                       "voice.wakeWord": {"xiaozhi": "你好小智"},
                       "clock.tz": {z: ("UTC" + ("+" if m >= 0 else "−") + f"{abs(m)//60}" + (f":{abs(m)%60:02d}" if m % 60 else "")) for z, m, _ in spec.TZS},
                       "kobi.deco": spec.DECOS,
                       "ai.presets": {"qwen": {"name": "通义千问", "baseUrl": "https://dashscope.aliyuncs.com/compatible-mode/v1", "model": "qwen-plus"},
                                      "deepseek": {"name": "DeepSeek", "baseUrl": "https://api.deepseek.com/v1", "model": "deepseek-chat"},
                                      "custom": {"name": "自定义", "baseUrl": "", "model": ""},
                                      "openai": {"name": "OpenAI", "baseUrl": "https://api.openai.com/v1", "model": "gpt-4o-mini"},
                                      "moonshot": {"name": "Moonshot", "baseUrl": "https://api.moonshot.cn/v1", "model": "moonshot-v1-8k"}},
                       "ai.models": {"qwen": ["qwen-plus", "qwen-max", "qwen-turbo", "qwen3-235b-a22b"], "deepseek": ["deepseek-chat", "deepseek-reasoner"]}},
            "features": {"wake": True, "realtime": True, "ota": True, "sd": False, "bt": True, "battery": False, "mdns": True, "mock": True,
                         **({"tools": True, "env": True, "bubbles": True, "providers": True, "otaPull": False, "diag": True} if V12() else {}),
                         **({"power": True, "persona": True, "chats": True, "chatSummary": True, "mood": True, "coredumpUpload": False} if V13() else {})},
            "limits": {**{k: L[k] for k in ("alarms", "notes", "calendar", "stars", "dreams", "bodyMax", "chunkMax")}, **(CHAT_LIMITS if V13() else {})}}

PRESET_DEF = caps()["labels"]["ai.presets"]

def ai_view():
    provs = []
    for p in spec.AI_PRESETS:
        if p in D.ai:
            a = D.ai[p]; ready = bool(a["key"] and a["model"] and re.match(r"^https?://\S+$", a["baseUrl"] or ""))
            provs.append({"preset": p, "name": PRESET_DEF[p]["name"], "baseUrl": a["baseUrl"], "model": a["model"], "hasKey": bool(a["key"]), "ready": ready})
    vr = bool(D.ai.get("qwen", {}).get("key"))
    dp = D.settings["ai"]["provider"]
    o = {"provider": "custom" if dp in spec.AI_PRESETS12 else dp, "providers": provs, "voiceReady": vr, "voiceMissing": None if vr else "DashScope Key"}
    if dp in spec.AI_PRESETS12: o["providerV12"] = dp   # r4.2：当前是新预设（旧视图报 custom）
    return o

def ai_ready():
    p = D.settings["ai"]["provider"]
    return bool(p and p in D.ai and D.ai[p]["key"] and D.ai[p]["model"])

def status():
    w = D.wifi["current"]
    return {"online": True, "battery": {"pct": None, "charging": None}, "conn": {"wifi": w["state"], "ssid": w.get("ssid"), "rssi": w.get("rssi"), "ip": w.get("ip")}, **D.status_extra, "time": now()}

def backup_files():
    S = {g: v for g, v in D.settings.items()}
    files = {"notes.json": [clean("notes", o) for o in D.colls["notes"]["items"].values()],
             "events.json": [clean("calendar", o) for o in D.colls["calendar"]["items"].values()],
             "alarms.json": [clean("alarms", o) for o in D.colls["alarms"]["items"].values()],
             "stars.json": [clean("stars", o) for o in D.colls["stars"]["items"].values()],
             "dreams.json": [clean("dreams", o) for o in D.colls["dreams"]["items"].values()],
             "settings.json": S, "arts.json": [], "ltm.json": [], "chats/index.json": []}
    return {k: json.dumps(v, ensure_ascii=False).encode() for k, v in files.items()}

def manifest():
    F = backup_files()
    return {"ver": D.fw, "ts": now(), "files": [{"name": n, "size": len(b), "crc32": zlib.crc32(b), "count": len(json.loads(b)) if n != "settings.json" else 1} for n, b in F.items()]}

def run_later(sec, fn):
    def w():
        time.sleep(sec)
        with D.lock: fn()
    threading.Thread(target=w, daemon=True).start()

# ---------------------------------------------------------------- 路由
# ---------------------------------------------------------------- v1.1：任务回执、机身确认、配对窗口
TK_TERMINAL = ("succeeded", "failed", "cancelled", "expired")
def tk_new(kind, state="running", deadline=None):
    t = {"id": "t" + secrets.token_hex(4), "kind": kind, "state": state, "progress": None, "createdAt": now(), "updatedAt": now(),
         "result": None, "error": None, "failed": [], "_deadline": deadline, "_on_yes": None}
    D.tasks.append(t); del D.tasks[:-8]; tk_emit(t); return t
def tk_view(t): return {k: v for k, v in t.items() if not k.startswith("_")} if t else None
def tk_emit(t): D.emit("task", tk_view(t))
def tk_set(t, state, code=None, msg=None, result=None):
    if not t or t["state"] in TK_TERMINAL: return
    t["state"] = state; t["updatedAt"] = now()
    if result is not None: t["result"] = result
    if code: t["error"] = {"code": code, "message": msg or ""}
    tk_emit(t)
def tk_find(tid): return next((t for t in D.tasks if t["id"] == tid), None)
def tk_active(kind): return next((t for t in D.tasks if t["kind"] == kind and t["state"] not in TK_TERMINAL), None)
def tk_tick():
    for t in D.tasks:
        if t["state"] == "awaiting_confirm" and t["_deadline"] and time.time() > t["_deadline"]:
            tk_set(t, "expired", "timeout", "60 秒内没有在 Kobi 上确认")
            if t["kind"] == "ota": D.ota = {"state": "idle", "received": 0, "size": 0, "version": None, "msg": "已取消"}; D.ota_buf = None
def pending_confirm(): return next((t for t in D.tasks if t["state"] == "awaiting_confirm"), None)
def v11(ctx): return (ctx["headers"].get("X-Kobi-Proto") or "") >= "1.1"
def pwin_open(): return not D.clients or D.pwin_exp > time.time()
def pwin_left(): return None if not D.clients else max(0, int(D.pwin_exp - time.time()))

R = []
def route(method, pattern, auth=True):
    def deco(fn): R.append((method, re.compile("^" + pattern + "$"), auth, fn)); return fn
    return deco

@route("GET", "/api/v1/hello", auth=False)
def h_hello(m, q, b, ctx):
    return 200, {"proto": spec.PROTO, "fw": D.fw, "board": BOARD, "model": "Kobi One", "sn": "KB-MOCK01", "name": D.settings["device"]["name"], "paired": bool(D.clients), "pairing": bool(D.pairing and D.pairing["exp"] > time.time()),
                 "protoMinor": 3, "boot": D.boot, "deviceId": "KB-MOCK01", "pairWindow": {"open": pwin_open(), "expiresIn": pwin_left()}, "lastReset": D.last_reset}

@route("POST", "/api/v1/pair/start", auth=False)
def h_pair_start(m, q, b, ctx):
    o = body_json(b)
    cid = o.get("clientId")
    need(isinstance(cid, str) and re.match(r"^[A-Za-z0-9_-]{8,64}$", cid), "clientId", "8..64 位 [A-Za-z0-9_-]")
    name = o.get("clientName", "") if isinstance(o.get("clientName", ""), str) else ""
    if D.lock_until > time.time(): raise ApiError(423, "locked", "配对失败次数过多，请稍后再试", extra={"retryAfter": int(D.lock_until - time.time())})
    if not pwin_open(): raise ApiError(403, "pairing_closed", "请先在 Kobi 上打开「设置 › 手机 App › 配对新手机」")
    if not D.args.fast and time.time() - D.last_pair_start < 10: raise ApiError(429, "rate_limited", "请稍后再试")
    D.last_pair_start = time.time()
    code = D.args.code or f"{random.randint(0, 999999):06d}"
    nonce = os.urandom(16)
    D.pairing = {"clientId": cid, "name": name[:32], "code": code, "nonce": nonce, "exp": time.time() + 120, "fails": 0}
    print(f"[mock] 屏幕配对码：{code}", flush=True)
    return 200, {"nonce": base64.b64encode(nonce).decode(), "expiresIn": 120}

@route("POST", "/api/v1/pair/finish", auth=False)
def h_pair_finish(m, q, b, ctx):
    o = body_json(b); P = D.pairing
    if not P or P["exp"] < time.time(): raise ApiError(404, "not_found", "没有进行中的配对")
    if P["fails"] >= 5 or D.lock_until > time.time(): raise ApiError(423, "locked", "错误次数过多，请重新开始")
    if o.get("clientId") != P["clientId"]: raise ApiError(400, "bad_value", "clientId 与 start 不一致", "clientId")
    K = ks1.pair_key(P["code"], P["nonce"])
    if not isinstance(o.get("proof"), str) or not secrets.compare_digest(o["proof"], ks1.pair_proof(K, P["clientId"])):
        P["fails"] += 1
        t = time.time(); D.gfail = [x for x in D.gfail if t - x < 600] + [t]   # 全局：10 分钟内 10 次 → 锁 15 分钟
        if len(D.gfail) >= 10: D.lock_until = t + 900; D.gfail = []
        if P["fails"] >= 5 or D.lock_until > t: D.pairing = None; raise ApiError(423, "locked", "错误次数过多，请重新开始")
        raise ApiError(401, "bad_code", "配对码不正确")
    token = base64.urlsafe_b64encode(os.urandom(32)).decode().rstrip("="); seal = os.urandom(32)
    if len(D.clients) >= L["clients"] and P["clientId"] not in D.clients:
        old = min(D.clients, key=lambda k: D.clients[k]["lastSeen"]); del D.clients[old]
    D.clients[P["clientId"]] = {"name": P["name"], "th": hashlib.sha256(token.encode()).hexdigest(), "seal": seal, "pairedAt": now(), "lastSeen": now()}
    D.pairing = None; D.pwin_exp = 0; D.last_reset = None
    D.emit("pair", {"clientId": o["clientId"], "clientName": D.clients[o["clientId"]]["name"], "action": "paired"}); D.save()
    return 200, {"sealed": ks1.seal(K, json.dumps({"token": token, "sealKey": base64.b64encode(seal).decode(), "deviceId": "KB-MOCK01"}))}

@route("DELETE", "/api/v1/pair")
def h_unpair(m, q, b, ctx):
    D.clients.pop(ctx["cid"], None); D.emit("pair", {"clientId": ctx["cid"], "clientName": "", "action": "removed"}); D.save()
    return 200, {"ok": True, "revoked": True}

@route("GET", "/api/v1/clients")
def h_clients(m, q, b, ctx):
    return 200, {"items": [{"clientId": k, "clientName": v["name"], "pairedAt": v["pairedAt"], "lastSeen": v["lastSeen"], "current": k == ctx["cid"]} for k, v in D.clients.items()]}

@route("DELETE", "/api/v1/clients/(?P<id>[^/]+)")
def h_client_del(m, q, b, ctx):
    cid = unquote(m["id"])
    if cid not in D.clients: raise ApiError(404, "not_found", "没有这台手机")
    del D.clients[cid]; D.emit("pair", {"clientId": cid, "clientName": "", "action": "removed"}); D.save()
    return 200, {"ok": True, "revoked": True}

@route("GET", "/api/v1/tasks")
def h_tasks(m, q, b, ctx): return 200, {"items": [tk_view(t) for t in reversed(D.tasks)]}

@route("GET", "/api/v1/tasks/(?P<id>[^/]+)")
def h_task(m, q, b, ctx):
    t = tk_find(m["id"])
    if not t: raise ApiError(404, "not_found", "没有这个任务")
    return 200, {"task": tk_view(t)}

@route("GET", "/api/v1/info")
def h_info(m, q, b, ctx):
    return 200, {"fw": D.fw, "board": BOARD, "model": "Kobi One", "sn": "KB-MOCK01", "name": D.settings["device"]["name"], "idf": "5.5.6", "uptime": int(time.time() - START),
                 "bootReason": "poweron", "safeMode": False, "heap": {"internalFree": None, "psramFree": None, "internalMin": None, "psramMin": None},
                 "health": {"ota": "confirmed", "reason": None, "degraded": []},
                 "storage": {"total": 12451840, "used": 1048576, "free": 11403264}, "wifi": D.wifi["current"], "bt": {"on": D.settings["device"]["bt"]}, "app": {"partition": 10485760, "size": None}}

@route("GET", "/api/v1/status")
def h_status(m, q, b, ctx): return 200, status()

@route("GET", "/api/v1/capabilities")
def h_caps(m, q, b, ctx): return 200, caps()

@route("GET", "/api/v1/settings")
def h_set_get(m, q, b, ctx): return 200, settings_resp()

@route("PATCH", "/api/v1/settings")
def h_set_patch(m, q, b, ctx): apply_settings(body_json(b)); return 200, settings_resp()

@route("POST", "/api/v1/settings/reset")
def h_set_reset(m, q, b, ctx):
    o = body_json(b); gs = o.get("groups")
    need(isinstance(gs, list) and all(g in spec.groups(LV()) for g in gs), "groups", "设置组名数组")
    dflt = spec.default_settings(LV()); patch = {}
    for g in gs:
        patch[g] = {k: v for k, v in dflt[g].items() if not (g == "device" and k == "name") and not (g == "ai" and k == "provider")}
    apply_settings(patch); return 200, settings_resp()

@route("GET", "/api/v1/settings/(?P<g>[a-z]+)")
def h_setg_get(m, q, b, ctx):
    if m["g"] not in spec.groups(LV()): raise ApiError(404, "not_found", "没有这个设置组")
    return 200, {"rev": D.rev, "group": m["g"], "values": group_view(m["g"])}

@route("PATCH", "/api/v1/settings/(?P<g>[a-z]+)")
def h_setg_patch(m, q, b, ctx):
    if m["g"] not in spec.groups(LV()): raise ApiError(404, "not_found", "没有这个设置组")
    apply_settings({m["g"]: body_json(b)}); return 200, {"rev": D.rev, "group": m["g"], "values": group_view(m["g"])}

# Wi-Fi / 蓝牙
@route("GET", "/api/v1/wifi")
def h_wifi(m, q, b, ctx): return 200, D.wifi

@route("PATCH", "/api/v1/wifi")
def h_wifi_patch(m, q, b, ctx):
    o = body_json(b); need(set(o) <= {"on"} and isinstance(o.get("on"), bool), "on", "true/false")
    D.wifi["on"] = o["on"]; D.wifi["current"]["state"] = "connected" if o["on"] else "off"
    D.emit("wifi.changed", D.wifi["current"]); return 200, D.wifi

@route("POST", "/api/v1/wifi/scan")
def h_scan(m, q, b, ctx):
    D.scan["scanning"] = True
    def done():
        D.scan.update(scanning=False, ts=now(), items=[{"ssid": "Zion-Home", "rssi": -52, "secure": True}, {"ssid": "Zion-5G", "rssi": -60, "secure": True}, {"ssid": "CMCC-Guest", "rssi": -78, "secure": False}])
        D.emit("wifi.scan", D.scan)
    run_later(0.8, done); return 202, {"scanning": True}

@route("GET", "/api/v1/wifi/scan")
def h_scan_get(m, q, b, ctx): return 200, D.scan

@route("POST", "/api/v1/wifi/connect")
def h_wconn(m, q, b, ctx):
    o = body_json(b); ssid = o.get("ssid")
    need(isinstance(ssid, str) and 1 <= len(ssid.encode()) <= 32, "ssid", "1..32 字节")
    pw = None
    if o.get("pass") is not None:
        pw = ks1.unseal(D.clients[ctx["cid"]]["seal"], o["pass"])
        need(pw is not None, "pass", "解密失败（ks1）")
        need(8 <= len(pw.encode()) <= 64, "pass", "Wi-Fi 密码须为 8–64 字节（开放网络不传 pass）")
    D.wifi["current"] = {"state": "connecting", "ssid": ssid, "rssi": None, "ip": None}
    def done():
        D.wifi["current"] = {"state": "connected", "ssid": ssid, "rssi": -55, "ip": "192.168.31.42"}
        if ssid not in D.wifi["saved"]: D.wifi["saved"].insert(0, ssid)
        D.wifi["saved"] = D.wifi["saved"][:5]; D.emit("wifi.changed", D.wifi["current"])
    run_later(1.0, done); return 202, {"connecting": True}

@route("POST", "/api/v1/wifi/prov/done")
def h_prov_done(m, q, b, ctx): return 200, {"ok": True, "apOpen": False}   # r4.3.1：模拟器没有热点

@route("DELETE", "/api/v1/wifi/saved/(?P<s>.+)")
def h_wforget(m, q, b, ctx):
    s = unquote(m["s"])
    if s not in D.wifi["saved"]: raise ApiError(404, "not_found", "没有这个网络")
    D.wifi["saved"].remove(s); return 200, {"ok": True}

@route("GET", "/api/v1/bt")
def h_bt(m, q, b, ctx): return 200, {"on": D.settings["device"]["bt"], "bonded": D.bt_bonded}

@route("DELETE", "/api/v1/bt/bonded/(?P<a>[^/]+)")
def h_bt_del(m, q, b, ctx):
    a = unquote(m["a"]); n = len(D.bt_bonded); D.bt_bonded = [x for x in D.bt_bonded if x["addr"] != a]
    if len(D.bt_bonded) == n: raise ApiError(404, "not_found", "没有这个绑定")
    return 200, {"ok": True}

# Kobi
@route("POST", "/api/v1/kobi/emote")
def h_emote(m, q, b, ctx):
    o = body_json(b); need(o.get("expr") in spec.EXPRS, "expr", "表情 id")
    ms = o.get("ms", 1600); need(isinstance(ms, int) and not isinstance(ms, bool) and 300 <= ms <= 10000, "ms", "300..10000")
    D.status_extra["expression"] = o["expr"]; D.emit("status", {"expression": o["expr"]})
    def back(): D.status_extra["expression"] = D.settings["kobi"]["expression"]; D.emit("status", {"expression": D.status_extra["expression"]})
    run_later(ms / 1000, back); return 200, {"ok": True}

@route("POST", "/api/v1/kobi/preview")
def h_preview(m, q, b, ctx):
    o = body_json(b); need(isinstance(o.get("deco"), int) and not isinstance(o.get("deco"), bool) and 0 <= o["deco"] < len(spec.DECOS), "deco", f"0..{len(spec.DECOS)-1}")
    return 200, {"ok": True}

# 集合
for _n in ("alarms", "notes", "calendar", "stars", "dreams"):
    def _mk(name):
        @route("GET", f"/api/v1/{name}")
        def _l(m, q, b, ctx): return 200, coll_list(name, q)
        if name in ("alarms", "notes", "calendar"):
            @route("POST", f"/api/v1/{name}")
            def _c(m, q, b, ctx): return 201, coll_create(name, body_json(b))
            @route("PUT", f"/api/v1/{name}/(?P<id>[^/]+)")
            def _p(m, q, b, ctx): return 200, coll_write(name, m["id"], body_json(b), q, False)
        @route("GET", f"/api/v1/{name}/(?P<id>[^/]+)")
        def _g(m, q, b, ctx): return 200, clean(name, find(name, m["id"])[1])
        @route("PATCH", f"/api/v1/{name}/(?P<id>[^/]+)")
        def _pa(m, q, b, ctx): return 200, coll_write(name, m["id"], body_json(b), q, True)
        @route("DELETE", f"/api/v1/{name}/(?P<id>[^/]+)")
        def _d(m, q, b, ctx): return 200, coll_delete(name, m["id"], q)
    _mk(_n)

@route("POST", "/api/v1/alarms/stop")
def h_alarm_stop(m, q, b, ctx):
    r = D.status_extra["alarmRinging"]
    if r: D.status_extra["alarmRinging"] = None; D.emit("alarm.stop", {"id": r})
    return 200, {"stopped": bool(r)}

@route("POST", "/api/v1/stars/(?P<id>[^/]+)/keep")
def h_keep(m, q, b, ctx): return 200, coll_write("stars", m["id"], {"status": "kept"}, {}, True)

@route("DELETE", "/api/v1/stars")
def h_clear_stars(m, q, b, ctx):
    if ctx["headers"].get("X-Kobi-Confirm") != "clear-all": raise ApiError(400, "bad_value", "需要 X-Kobi-Confirm: clear-all", "X-Kobi-Confirm")
    if not v11(ctx): raise ApiError(428, "confirm_required", "清空记忆需要在 Kobi 上确认，请升级 App 或在设备上操作")
    if tk_active("clear_memory"): raise ApiError(409, "busy", "已有一个清空请求在等确认")
    t = tk_new("clear_memory", "awaiting_confirm", time.time() + 60)
    def yes():
        ids = [o["id"] for o in D.colls["stars"]["items"].values()]; D.colls["stars"]["items"] = {}
        for d in D.colls["dreams"]["items"].values(): d["starId"] = None
        coll_touch("stars", deleted=ids); tk_set(t, "succeeded", result={"deleted": len(ids)})
    t["_on_yes"] = yes
    return 202, {"deleted": None, "task": tk_view(t)}

def mk_star(**kw):
    s = {"id": "s" + secrets.token_hex(4), "createdAt": now(), "happenedAt": now(), "what": "", "summary": "", "funBit": None, "importance": 1,
         "sourceTitle": "", "sourceChatId": None, "fromDreamId": None, "status": "pending", "userEdited": False, "ver": 1, "_rev": D.colls["stars"]["rev"] + 1}
    s.update(kw); return s

@route("GET", "/api/v1/memory/extract")
def h_extract_get(m, q, b, ctx): return 200, D.mx

@route("POST", "/api/v1/memory/extract")
def h_extract(m, q, b, ctx):
    if not ai_ready(): raise ApiError(409, "not_configured", "未配置")
    if D.mx["running"]: raise ApiError(409, "busy", "设备忙")
    t = tk_new("memory_extract"); D.mx["running"] = True
    def done():
        added = []
        if len(D.colls["stars"]["items"]) < L["stars"]:
            s = mk_star(what="[mock] 你和 Kobi 聊了开发板", summary="[mock] 我们一起点亮了屏幕", importance=2, sourceTitle="[mock] 对话")
            D.colls["stars"]["items"][s["id"]] = s; coll_touch("stars", [s["id"]]); added.append(s["id"])
        D.mx.update(running=False, lastOkAt=now(), lastError=None); tk_set(t, "succeeded", result={"added": len(added)})
    run_later(0.5, done); return 202, {"started": True, "task": tk_view(t)}

@route("POST", "/api/v1/dreams/(?P<id>[^/]+)/star")
def h_dream_star(m, q, b, ctx):
    k, d = find("dreams", m["id"])
    ex = next((x for x in D.colls["stars"]["items"].values() if x.get("fromDreamId") == d["id"]), None)   # v1.1：fromDreamId 是唯一关联键
    if ex:
        if d.get("starId") != ex["id"]: d["starId"] = ex["id"]
        raise ApiError(409, "conflict", "已经存成星星了", extra={"current": clean("stars", ex)})
    if len(D.colls["stars"]["items"]) >= L["stars"]: raise ApiError(409, "full", "星星已满")
    s = mk_star(what=d["title"], summary=d["title"][:80], funBit=d["body"], importance=1, sourceTitle="来自白日梦", fromDreamId=d["id"], status="kept")
    D.colls["stars"]["items"][s["id"]] = s; d["starId"] = s["id"]; d["ver"] += 1; d["_rev"] = D.colls["dreams"]["rev"] + 1
    coll_touch("stars", [s["id"]]); coll_touch("dreams", [d["id"]])
    return 201, clean("stars", s)

def mk_dream(**kw):
    d = {"id": "d" + secrets.token_hex(4), "createdAt": now(), "title": "", "body": "", "inspiredBy": "", "sourceChatIds": [], "favorite": False, "starId": None, "mood": "happy", "ver": 1, "_rev": D.colls["dreams"]["rev"] + 1}
    d.update(kw); return d

@route("POST", "/api/v1/dreams/generate")
def h_dream_gen(m, q, b, ctx):
    o = body_json(b, required=False) if b else {}
    ff = dreams_full_favorites(); evict = None
    if ff:
        oldest = min(D.colls["dreams"]["items"].values(), key=lambda x: x["createdAt"])
        if o.get("evict") != oldest["id"]:
            raise ApiError(409, "full", "60 个白日梦都已收藏，生成新的需要先移除一个", extra={"evict": {"id": oldest["id"], "title": oldest["title"], "createdAt": oldest["createdAt"]}})
        evict = oldest["id"]
    if not ai_ready(): raise ApiError(409, "not_configured", "未配置")
    t = tk_new("dream_generate")
    def done():
        if evict: D.colls["dreams"]["items"].pop(str(evict), None)
        elif len(D.colls["dreams"]["items"]) >= L["dreams"]:
            nf = [x for x in D.colls["dreams"]["items"].values() if not x.get("favorite")]
            if not nf: tk_set(t, "failed", "full", "全是收藏"); return
            oldest = min(nf, key=lambda x: x["createdAt"]); del D.colls["dreams"]["items"][str(oldest["id"])]
        d = mk_dream(title="[mock] 电子元件王国", body="[mock] 这是模拟服务器生成的占位白日梦，真设备会用你配置的模型生成。", inspiredBy="开发板")
        D.colls["dreams"]["items"][d["id"]] = d; coll_touch("dreams", [d["id"]]); D.emit("dream.new", {"id": d["id"], "title": d["title"]}); tk_set(t, "succeeded", result={"id": d["id"]})
    run_later(0.5, done); return 202, {"started": True, "task": tk_view(t)}

# AI
@route("GET", "/api/v1/ai")
def h_ai(m, q, b, ctx): return 200, ai_view()

@route("PUT", "/api/v1/ai/providers/(?P<p>[a-z]+)")
def h_ai_put(m, q, b, ctx):
    p = m["p"]
    if p not in spec.AI_PRESETS: raise ApiError(404, "not_found", "没有这个服务商预设")
    o = body_json(b); cur = dict(D.ai.get(p) or {"baseUrl": PRESET_DEF[p]["baseUrl"], "model": PRESET_DEF[p]["model"], "key": ""})
    if "baseUrl" in o:
        need(isinstance(o["baseUrl"], str) and re.match(r"^https?://\S+$", o["baseUrl"]) and len(o["baseUrl"]) <= 159, "baseUrl", "http(s):// 开头，≤ 159")
        cur["baseUrl"] = o["baseUrl"].rstrip("/")
    if "model" in o: need(isinstance(o["model"], str) and 1 <= len(o["model"]) <= 63, "model", "1..63"); cur["model"] = o["model"]
    if "key" in o:
        if o["key"] is None: cur["key"] = ""
        else:
            k = ks1.unseal(D.clients[ctx["cid"]]["seal"], o["key"]); need(k is not None, "key", "解密失败（ks1）")
            need(1 <= len(k) <= 199 and not re.search(r"\s", k), "key", "1..199 字符，无空白"); cur["key"] = k
    need(p != "custom" or cur["baseUrl"], "baseUrl", "自定义服务商必须填 baseUrl")
    D.ai[p] = cur
    if not D.settings["ai"]["provider"]: apply_settings({"ai": {"provider": p}})
    D.save(); return 200, ai_view()

@route("DELETE", "/api/v1/ai/providers/(?P<p>[a-z]+)")
def h_ai_del(m, q, b, ctx):
    p = m["p"]
    if p not in D.ai: raise ApiError(404, "not_found", "没有保存这个服务商")
    del D.ai[p]
    if D.settings["ai"]["provider"] == p:
        nxt = next((x for x in spec.AI_PRESETS if x in D.ai), "")
        D.settings["ai"]["provider"] = nxt; D.rev += 1; D.emit("settings.changed", {"rev": D.rev, "source": "app", "changes": {"ai": {"provider": nxt}}})
    D.save(); return 200, ai_view()

@route("POST", "/api/v1/ai/test")
def h_ai_test(m, q, b, ctx):
    o = body_json(b, required=False); tg = o.get("target", "chat"); need(tg in ("chat", "voice"), "target", "chat|voice")
    if tg == "chat" and not ai_ready(): raise ApiError(409, "not_configured", "未配置")
    if tg == "voice" and not D.ai.get("qwen", {}).get("key"): raise ApiError(409, "not_configured", "未配置 DashScope Key")
    if D.ai_test["running"]: raise ApiError(409, "busy", "正在测试")
    names = ["联网", "服务鉴权", "模型存在"] if tg == "chat" else ["联网", "语音识别", "语音合成"]
    D.ai_test = {"running": True, "target": tg, "ok": None, "steps": [{"n": n, "s": "run" if i == 0 else "wait", "d": ""} for i, n in enumerate(names)]}
    def done():
        D.ai_test = {"running": False, "target": tg, "ok": True, "steps": [{"n": n, "s": "pass", "d": "mock：未真正联网"} for n in names]}
        D.emit("ai.test", D.ai_test)
    run_later(1.0, done); return 202, D.ai_test

@route("GET", "/api/v1/ai/test")
def h_ai_test_get(m, q, b, ctx): return 200, D.ai_test

# 通知 / 天气
@route("POST", "/api/v1/notify")
def h_notify(m, q, b, ctx):
    o = body_json(b)
    need(o.get("app") in spec.FWD_APPS + ["other"], "app", "应用 id")
    need(isinstance(o.get("title"), str) and 1 <= len(o["title"]) <= 40, "title", "1..40 字")
    need(isinstance(o.get("text", ""), str) and len(o.get("text", "")) <= 120, "text", "≤ 120 字")
    N = D.settings["notify"]
    if not N["forward"]: return 200, {"shown": False, "reason": "forward_off"}
    if o["app"] != "other" and not N["forwardApps"].get(o["app"], False): return 200, {"shown": False, "reason": "app_off"}
    if N["dnd"] or (N["dndScheduled"] and in_window(N["dndFrom"], N["dndTo"])): return 200, {"shown": False, "reason": "dnd"}
    return 200, {"shown": True, "reason": None}

def in_window(a, b):
    t = time.localtime(); cur = t.tm_hour * 60 + t.tm_min
    f = lambda s: int(s[:2]) * 60 + int(s[3:])
    x, y = f(a), f(b)
    return x <= cur < y if x <= y else (cur >= x or cur < y)

@route("GET", "/api/v1/weather")
def h_wx(m, q, b, ctx): return 200, {"city": D.settings["weather"]["city"], "fetchedAt": None}

@route("POST", "/api/v1/weather/refresh")
def h_wx_ref(m, q, b, ctx): return 202, {"refreshing": True}

@route("GET", "/api/v1/weather/search")
def h_wx_search(m, q, b, ctx):
    s = (q.get("q") or "").strip(); need(1 <= len(s) <= 24, "q", "1..24 字")
    C = [("上海", "上海", "中国", 31.2222, 121.4581), ("北京", "北京", "中国", 39.9075, 116.3972), ("杭州", "浙江", "中国", 30.2936, 120.1614), ("东京", "东京都", "日本", 35.6895, 139.6917)]
    return 200, {"items": [{"name": n, "admin": a, "country": c, "lat": la, "lon": lo} for n, a, c, la, lo in C if s in n]}

# 事件
@route("GET", "/api/v1/events")
def h_events(m, q, b, ctx):
    try: since = int(q.get("since", "0"))
    except ValueError: raise ApiError(400, "bad_value", "since 需要整数", "since")
    reset = since > D.seq   # v1.1：设备重启过（序号从 0 重来）→ 全量对账
    if reset: since = D.seq
    ev = [e for e in D.events if e["seq"] > since]
    dropped = reset or (bool(D.events) and since < D.events[0]["seq"] - 1 and since < D.seq)
    return 200, {"seq": D.seq, "boot": D.boot, "reset": reset, "dropped": dropped, "events": ev}

# 备份 / 恢复
@route("GET", "/api/v1/backup")
def h_backup(m, q, b, ctx): return 200, manifest()

@route("GET", "/api/v1/backup/files/(?P<n>.+)")
def h_bfile(m, q, b, ctx):
    n = unquote(m["n"]); F = backup_files()
    if n not in F: raise ApiError(404, "not_found", "没有这个文件")
    try: off = int(q.get("offset", "0")); ln = int(q.get("len", str(L["chunkMax"])))
    except ValueError: raise ApiError(400, "bad_value", "offset/len 需要整数")
    need(0 <= off <= len(F[n]) and 1 <= ln <= L["chunkMax"], "len", "offset 合法、len 1..65536")
    return 200, ("bytes", F[n][off:off + ln], {"X-Kobi-Size": str(len(F[n]))})

RESTORABLE = {"notes.json", "events.json", "alarms.json", "stars.json", "dreams.json", "settings.json", "arts.json", "ltm.json"}

@route("POST", "/api/v1/restore/begin")
def h_rbegin(m, q, b, ctx):
    if D.restore or D.ota["state"] in ("receiving", "awaiting_confirm"): raise ApiError(409, "busy", "设备忙")
    o = body_json(b); mf = o.get("manifest")
    need(isinstance(mf, dict) and isinstance(mf.get("files"), list), "manifest", "需要清单")
    files = {}
    for f in mf["files"]:
        need(isinstance(f, dict) and isinstance(f.get("name"), str) and ".." not in f["name"] and isinstance(f.get("size"), int) and isinstance(f.get("crc32"), int), "manifest", "文件条目 {name,size,crc32}")
    ap = o.get("apply")   # v1.1：只恢复这些；清单外 / apply 外的文件一律不动
    if ap is not None: need(isinstance(ap, list) and all(isinstance(x, str) and any(f["name"] == x for f in mf["files"]) for x in ap), "apply", "apply 必须是清单里的文件名")
    plan = []; F = backup_files()
    for f in mf["files"]:
        if ap is not None and f["name"] not in ap or f["name"] in files: continue
        files[f["name"]] = {"size": f["size"], "crc": f["crc32"], "buf": b""}
        cur = None
        if f["name"] == "settings.json": cur = {"count": 1, "size": None}
        elif f["name"] in F:
            try: cnt = len(json.loads(F[f["name"]]))
            except Exception: cnt = None
            cur = {"size": len(F[f["name"]]), "count": cnt}
        plan.append({"name": f["name"], "action": "replace", "current": cur, "backup": {"size": f["size"], "count": f.get("count") if isinstance(f.get("count"), int) else None}})
    t = tk_new("restore"); t["progress"] = 0
    D.restore = {"session": secrets.token_hex(6), "files": files, "t": time.time(), "task": t["id"]}; D.restore_last = t["id"]
    return 200, {"session": D.restore["session"], "chunkMax": L["chunkMax"], "plan": plan, "task": tk_view(t)}

@route("GET", "/api/v1/restore")
def h_rget(m, q, b, ctx):
    R_ = D.restore
    t = tk_find(R_["task"] if R_ else getattr(D, "restore_last", ""))
    return 200, {"session": R_["session"] if R_ else None, "files": [{"name": n, "received": len(f["buf"]), "size": f["size"]} for n, f in R_["files"].items()] if R_ else [], "task": tk_view(t)}

@route("PUT", "/api/v1/restore/files/(?P<n>.+)")
def h_rput(m, q, b, ctx):
    if not D.restore: raise ApiError(404, "not_found", "没有进行中的恢复")
    n = unquote(m["n"]); f = D.restore["files"].get(n)
    if not f: raise ApiError(404, "not_found", "清单里没有这个文件")
    if len(b) > L["chunkMax"]: raise ApiError(413, "too_large", "每块 ≤ 64 KiB")
    try: off = int(q.get("offset", "-1"))
    except ValueError: off = -1
    need(off == len(f["buf"]), "offset", f"需要按顺序上传，下一个 offset={len(f['buf'])}")
    need(off + len(b) <= f["size"], "offset", "超出清单大小")
    f["buf"] += b; D.restore["t"] = time.time()
    return 200, {"received": len(f["buf"]), "size": f["size"]}

@route("POST", "/api/v1/restore/commit")
def h_rcommit(m, q, b, ctx):
    if not D.restore: raise ApiError(404, "not_found", "没有进行中的恢复")
    R_ = D.restore; parsed = {}
    for n, f in R_["files"].items():
        t = tk_find(R_["task"])
        def bad(msg):
            D.restore = None; D.emit("restore", {"state": "failed", "msg": msg})
            if t: t["failed"].append({"item": n, "code": "bad_value", "message": msg}); tk_set(t, "failed", "bad_value", msg)
            raise ApiError(400, "bad_value", msg, n)
        if len(f["buf"]) != f["size"] or zlib.crc32(f["buf"]) != f["crc"]: bad(f"{n} 大小或 crc32 不符")
        if n in RESTORABLE:
            try: parsed[n] = json.loads(f["buf"])
            except Exception: bad(f"{n} 不是 JSON")
    for n, v in parsed.items():
        cn = {"notes.json": "notes", "events.json": "calendar", "alarms.json": "alarms", "stars.json": "stars", "dreams.json": "dreams"}.get(n)
        if cn and isinstance(v, list):
            D.colls[cn]["items"] = {str(o["id"]): {**o, "_rev": D.colls[cn]["rev"] + 1} for o in v if isinstance(o, dict) and "id" in o}
            if cn in D.next_int: D.next_int[cn] = max([int(o["id"]) for o in v if isinstance(o, dict) and str(o.get("id", "")).isdigit()] + [0]) + 1
            coll_touch(cn, [o["id"] for o in v if isinstance(o, dict) and "id" in o])
        if n == "settings.json" and isinstance(v, dict):
            patch = {g: {k: x for k, x in kv.items() if spec.field(g, k) and spec.check(g, k, x)[0] and not (g == "ai" and k == "provider")} for g, kv in v.items() if g in spec.S and isinstance(kv, dict)}
            apply_settings(patch, "app")
    t = tk_find(R_["task"]); skipped = []
    D.restore = None; D.emit("restore", {"state": "done", "msg": f"已恢复 {len(parsed)} 个文件"})
    tk_set(t, "succeeded", result={"files": len(parsed), "settings": {"applied": None, "skipped": skipped}})
    return 202, {"state": "done", "files": len(parsed), "task": tk_view(t)}

@route("POST", "/api/v1/restore/abort")
def h_rabort(m, q, b, ctx):
    if D.restore: tk_set(tk_find(D.restore["task"]), "cancelled", "cancelled", "已取消")
    D.restore = None; return 200, {"ok": True}

# 存储 / 自检 / 维护
@route("GET", "/api/v1/storage")
def h_storage(m, q, b, ctx):
    F = backup_files(); used = sum(len(x) for x in F.values()) + 1048576
    return 200, {"total": 12451840, "used": used, "free": 12451840 - used, "readonly": False,
                 "parts": {"notes": len(F["notes.json"]), "chats": 0, "arts": 0, "memory": len(F["stars.json"]) + len(F["dreams.json"]), "other": used - len(F["notes.json"]) - len(F["stars.json"]) - len(F["dreams.json"])}}

@route("POST", "/api/v1/storage/clean")
def h_clean(m, q, b, ctx): return 200, {"freed": 0}

ST_IDS = ["screen", "touch", "mic", "spk", "wifi", "bt", "imu", "env", "rtc", "sd", "storage"]
@route("POST", "/api/v1/selftest")
def h_st(m, q, b, ctx):
    if D.selftest["running"]: raise ApiError(409, "busy", "正在自检")
    D.selftest = {"running": True, "ts": None, "items": [{"id": i, "s": "wait", "d": ""} for i in ST_IDS]}
    def done():
        D.selftest = {"running": False, "ts": now(), "items": [{"id": i, "s": "skip" if i == "sd" else "pass", "d": "mock" if i != "sd" else "未插卡"} for i in ST_IDS]}
        D.emit("selftest", D.selftest)
    run_later(1.2, done); return 202, D.selftest

@route("GET", "/api/v1/selftest")
def h_st_get(m, q, b, ctx): return 200, D.selftest


@route("POST", "/api/v1/reboot")
def h_reboot(m, q, b, ctx):
    o = body_json(b, required=False); d = o.get("delayMs", 500)
    need(isinstance(d, int) and not isinstance(d, bool) and 500 <= d <= 5000, "delayMs", "500..5000")
    return 202, {"rebooting": True}

@route("POST", "/api/v1/factory-reset")
def h_factory(m, q, b, ctx):
    o = body_json(b); need(o.get("confirm") == "factory-reset", "confirm", "需要 confirm=factory-reset")
    if not v11(ctx): raise ApiError(428, "confirm_required", "恢复出厂需要在 Kobi 上确认，请升级 App 或在设备「设置 › 关于设备」里操作")
    if tk_active("factory_reset"): raise ApiError(409, "busy", "已有一个恢复出厂请求在等确认")
    t = tk_new("factory_reset", "awaiting_confirm", time.time() + 60)
    fw = D.fw; args = D.args
    def reset():
        global D
        if args.state and os.path.exists(args.state): os.remove(args.state)
        nd = Device(args); nd.fw = fw; nd.last_reset = {"state": "done", "ts": now(), "failed": []}; D = nd   # 「重启」：新 boot、序号从 0
    def yes(): tk_set(t, "running"); run_later(0.3, reset)
    t["_on_yes"] = yes
    return 202, {"resetting": False, "task": tk_view(t)}

# OTA
@route("GET", "/api/v1/ota")
def h_ota(m, q, b, ctx): return 200, {**ota_view(), "task": tk_view(tk_find(D.ota.get("_task", ""))) if D.ota.get("_task") else None}

@route("POST", "/api/v1/ota/begin")
def h_ota_begin(m, q, b, ctx):
    if D.restore or D.ota["state"] in ("receiving", "verifying", "rebooting", "awaiting_confirm"): raise ApiError(409, "busy", "设备忙")
    o = body_json(b)
    need(o.get("board") == BOARD, "board", "板型不符")
    need(isinstance(o.get("version"), str) and ver_cmp(o["version"], D.fw) > 0, "version", "不是更新的版本")
    need(isinstance(o.get("size"), int) and 0 < o["size"] <= 10485760, "size", "大小不合理")
    need(isinstance(o.get("sha256"), str) and re.match(r"^[0-9a-f]{64}$", o["sha256"]), "sha256", "64 位十六进制")
    need(isinstance(o.get("sig"), str) and len(o["sig"]) >= 16, "sig", "签名格式不完整")
    if not v11(ctx): raise ApiError(428, "confirm_required", "升级需要在 Kobi 上确认，请使用新版 App")
    # mock 不验签（真设备在这里用内置公钥验签，失败 400 bad_value field=sig）
    t = tk_new("ota", "awaiting_confirm", time.time() + 60); t["progress"] = 0
    D.ota = {"state": "awaiting_confirm", "received": 0, "size": o["size"], "version": o["version"], "msg": "", "_task": t["id"]}; D.ota_meta = o; D.ota_buf = bytearray()
    def yes(): D.ota["state"] = "receiving"; tk_set(t, "running"); D.emit("ota", ota_view())
    t["_on_yes"] = yes
    D.emit("ota", ota_view()); return 202, {"chunkMax": L["chunkMax"], "task": tk_view(t)}

def ota_view(): return {k: v for k, v in D.ota.items() if not k.startswith("_")}

@route("PUT", "/api/v1/ota/chunk")
def h_ota_chunk(m, q, b, ctx):
    if D.ota["state"] == "awaiting_confirm": raise ApiError(409, "awaiting_confirm", "请先在 Kobi 上确认升级")
    if D.ota["state"] != "receiving": raise ApiError(404, "not_found", "没有进行中的 OTA")
    if len(b) > L["chunkMax"]: raise ApiError(413, "too_large", "每块 ≤ 64 KiB")
    try: off = int(q.get("offset", "-1"))
    except ValueError: off = -1
    need(off == len(D.ota_buf), "offset", f"需要按顺序，下一个 offset={len(D.ota_buf)}")
    need(off + len(b) <= D.ota["size"], "offset", "超出大小")
    D.ota_buf += b; D.ota["received"] = len(D.ota_buf); D.emit("ota", ota_view())
    return 200, {"received": len(D.ota_buf)}

@route("POST", "/api/v1/ota/commit")
def h_ota_commit(m, q, b, ctx):
    if D.ota["state"] != "receiving": raise ApiError(404, "not_found", "没有进行中的 OTA")
    if len(D.ota_buf) != D.ota["size"] or hashlib.sha256(D.ota_buf).hexdigest() != D.ota_meta["sha256"]:
        D.ota.update(state="failed", msg="哈希不符"); D.emit("ota", ota_view()); tk_set(tk_find(D.ota.get("_task", "")), "failed", "bad_value", "哈希不符"); raise ApiError(400, "bad_value", "大小或 sha256 不符", "sha256")
    D.ota.update(state="rebooting", msg=""); D.emit("ota", ota_view())
    v = D.ota["version"]; tid = D.ota.get("_task", "")
    def reboot(): tk_set(tk_find(tid), "succeeded", result={"version": v}); D.fw = v; D.boot = secrets.token_hex(4); D.ota = {"state": "idle", "received": 0, "size": 0, "version": None, "msg": "已更新"}; D.save()
    run_later(1.0, reboot); return 202, ota_view()

@route("POST", "/api/v1/ota/abort")
def h_ota_abort(m, q, b, ctx):
    if D.ota.get("_task"): tk_set(tk_find(D.ota["_task"]), "cancelled", "cancelled", "已取消")
    D.ota = {"state": "idle", "received": 0, "size": 0, "version": None, "msg": "已取消"}; D.ota_buf = None; return 200, {"ok": True}

# 模拟专用
@route("GET", "/__mock/code", auth=False)
def m_code(m, q, b, ctx): return 200, {"code": D.pairing["code"] if D.pairing else None}

@route("POST", "/__mock/device", auth=False)
def m_device(m, q, b, ctx): apply_settings(body_json(b).get("settings", {}), "device"); return 200, settings_resp()

@route("POST", "/__mock/seed", auth=False)
def m_seed(m, q, b, ctx):
    for i, (w, s, imp, st) in enumerate([("[mock] 第一次叫你 Kobi", "[mock] 那天我有了名字", 3, "kept"), ("[mock] 一起熬夜调屏幕", "[mock] 屏幕亮的那一刻你笑了", 2, "kept"), ("[mock] 你说明天去看海", "[mock] 记得带上我", 2, "pending")]):
        x = mk_star(what=w, summary=s, importance=imp, status=st, sourceTitle="[mock] 对话", happenedAt=now() - 86400 * (i + 1)); D.colls["stars"]["items"][x["id"]] = x
    d = mk_dream(title="[mock] 电子元件王国", body="[mock] 示例白日梦正文。", inspiredBy="开发板"); D.colls["dreams"]["items"][d["id"]] = d
    coll_touch("stars"); coll_touch("dreams")
    chat_add("[mock] 周末去哪玩", [("周末去哪玩比较好？", "去江边走走吧，天气不错。"), ("要带什么？", "带件薄外套和水。")], now() - 7200)   # r4.3：示例对话记录
    chat_add("[mock] 番茄钟", [("帮我开个 25 分钟番茄钟", "好的，已经开始计时。")], now() - 3600)
    return 200, {"ok": True}

@route("POST", "/__mock/ring", auth=False)
def m_ring(m, q, b, ctx):
    o = body_json(b); a = D.colls["alarms"]["items"].get(o.get("id", ""))
    if not a: raise ApiError(404, "not_found", "没有这个闹钟")
    N = D.settings["notify"]; dnd = N["dnd"] or (N["dndScheduled"] and in_window(N["dndFrom"], N["dndTo"]))
    muted = dnd and not N.get("dndAllowAlarm", True)
    a["lastRing"] = {"at": now(), "result": "muted" if muted else "ringing"}   # 设备写入，不加 ver
    consumed = a["repeat"] == "once"
    if consumed: a["enabled"] = False
    a["_rev"] = D.colls["alarms"]["rev"] + 1; coll_touch("alarms", [a["id"]])
    if muted: D.emit("alarm.muted", {"id": a["id"], "label": a["label"], "time": a["time"], "result": "muted", "consumed": consumed})
    else: D.status_extra["alarmRinging"] = a["id"]; D.emit("alarm.ring", {"id": a["id"], "label": a["label"], "time": a["time"], "result": "ringing"})
    return 200, {"ok": True, "result": "muted" if muted else "ringing"}

@route("GET", "/__mock/confirm", auth=False)
def m_confirm(m, q, b, ctx):
    t = pending_confirm()
    if not t: return 200, {"task": None}
    if q.get("yes") == "1":
        if t["_on_yes"]: t["_on_yes"]()
        else: tk_set(t, "running")
    else:
        tk_set(t, "cancelled", "cancelled", "在 Kobi 上取消了")
        if t["kind"] == "ota": D.ota = {"state": "idle", "received": 0, "size": 0, "version": None, "msg": "已取消"}; D.ota_buf = None
    return 200, {"task": t["id"]}

@route("POST", "/__mock/pairwindow", auth=False)
def m_pairwin(m, q, b, ctx):
    # D3：不给 open（含空 body）= 打开 3 分钟；{"open":false} = 关闭。设备不推 pair.window 事件（看 hello.pairWindow / TXT pw），mock 也不推
    o = body_json(b) if b else {}; D.pwin_exp = time.time() + 180 if o.get("open", True) else 0
    return 200, {"open": pwin_open(), "expiresIn": pwin_left()}

@route("POST", "/__mock/confirm", auth=False)
def m_confirm_post(m, q, b, ctx):
    # D3：与 GET ?yes=1|0 相同；App 1.0.2 测试替身写法 {"accept":true|false}
    o = body_json(b) if b else {}
    return m_confirm(m, {"yes": "1" if o.get("accept", True) else "0"}, b, ctx)

# ---------------------------------------------------------------- v1.2（固件 r4.2，CHANGES-r4.2.md）
TOOLS = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "tools-r4.2.json"), encoding="utf-8"))   # 与固件 ktools 注册表逐字相同（tools/gen_tools_json）
TOOL = {t["name"]: t for t in TOOLS}
LLM_PRESETS = [("deepseek", "DeepSeek", "openai", "https://api.deepseek.com/v1", "deepseek-chat"), ("qwen", "通义千问", "openai", "https://dashscope.aliyuncs.com/compatible-mode/v1", "qwen-plus"),
               ("moonshot", "Kimi（月之暗面）", "openai", "https://api.moonshot.cn/v1", "moonshot-v1-8k"), ("zhipu", "智谱 GLM", "openai", "https://open.bigmodel.cn/api/paas/v4", "glm-4-flash"),
               ("doubao", "豆包 · 火山方舟", "openai", "https://ark.cn-beijing.volces.com/api/v3", ""), ("siliconflow", "硅基流动", "openai", "https://api.siliconflow.cn/v1", "Qwen/Qwen2.5-7B-Instruct"),
               ("openrouter", "OpenRouter", "openai", "https://openrouter.ai/api/v1", "deepseek/deepseek-chat"), ("openai", "OpenAI", "openai", "https://api.openai.com/v1", "gpt-4o-mini"),
               ("anthropic", "Anthropic", "anthropic", "https://api.anthropic.com/v1", "claude-3-5-haiku-latest"), ("gemini", "Google Gemini", "gemini", "https://generativelanguage.googleapis.com/v1beta", "gemini-2.0-flash"),
               ("custom", "自定义（OpenAI 兼容）", "openai", "", "")]
LLM = {p[0]: p for p in LLM_PRESETS}
SPEECH = ["dashscope", "openai", "volc", "deepseek"]
SP_NAME = {"asr": {"deepseek": "DeepSeek", "dashscope": "通义 Paraformer", "openai": "OpenAI 兼容 Whisper", "volc": "火山引擎 · 豆包语音"},
           "tts": {"deepseek": "DeepSeek", "dashscope": "通义 CosyVoice", "openai": "OpenAI 兼容 TTS", "volc": "火山引擎 · 豆包语音合成"}}
D_SP = {"asr": {}, "tts": {}}      # 已保存的语音供应商（dashscope 视为总是可用的默认，不在这里）
D_BUB = {"current": None, "queue": [], "recent": []}
OTA_SRC = {"url": None}
OTA_DEFAULT = "https://cdn.jsdelivr.net/gh/king0929zion/kobi-fw@ota/cdn.json"   # 与固件 KOBI_OTA_DEFAULT_URL 相同

def mask(k): return "" if not k else ("…" if len(k) < 10 else k[:3] + "…" + k[-4:])
def llm_ready(a): return bool(a.get("key") and a.get("model") and re.match(r"^https?://\S+$", a.get("baseUrl") or ""))
def prov_view():
    items = []
    for pid, a in D.ai.items():
        p = LLM.get(pid, (pid, pid, "openai", "", ""))
        items.append({"id": pid, "name": a.get("name") or p[1], "kind": p[2], "baseUrl": a["baseUrl"], "model": a["model"], "hasKey": bool(a["key"]), "keyMask": mask(a["key"]),
                      "ready": llm_ready(a), "tools": a.get("tools", "auto"), "toolsEffective": "off" if a.get("tools") == "off" else "native", "preset": pid != "custom"})
    def sp(kind):
        its = []
        for sid, c in D_SP[kind].items():
            x = {"id": sid, "name": SP_NAME[kind][sid], "model": c.get("model", "")}
            if sid == "openai": x["baseUrl"] = c.get("baseUrl", "")
            if sid == "volc": x["appId"] = c.get("appId", "")
            x.update({"hasKey": bool(c.get("key")), "keyMask": mask(c.get("key")), "keyFrom": None, "ready": bool(c.get("key")) and (sid != "volc" or bool(c.get("appId"))), "streaming": sid == "dashscope"})
            its.append(x)
        return {"active": D.settings["voice"]["asrProvider" if kind == "asr" else "ttsProvider"], "items": its}
    return {"llm": {"active": D.settings["ai"]["provider"], "items": items}, "asr": sp("asr"), "tts": sp("tts"),
            "presets": {"llm": [{"id": p[0], "name": p[1], "kind": p[2], "baseUrl": p[3], "model": p[4]} for p in LLM_PRESETS],
                        "asr": [{"id": i, "name": SP_NAME["asr"][i]} for i in SPEECH], "tts": [{"id": i, "name": SP_NAME["tts"][i]} for i in SPEECH]}}
def prov_changed(kind): D.emit("providers.changed", {"kind": kind, "source": "app"})

def tool_validate(t, a):
    ps = t["parameters"].get("properties", {}); req = t["parameters"].get("required", [])
    for k in a:
        if k not in ps: raise ApiError(400, "bad_args", "没有这个参数", k)
    for k, sch in ps.items():
        v = a.get(k)
        if v is None:
            if k in req: raise ApiError(400, "bad_args", "缺少必填参数", k)
            continue
        ty = sch.get("type")
        if ty == "integer":
            if isinstance(v, bool) or not isinstance(v, (int, float)) or v != int(v): raise ApiError(400, "bad_args", "需要整数", k)
            if ("minimum" in sch and v < sch["minimum"]) or ("maximum" in sch and v > sch["maximum"]) or ("enum" in sch and int(v) not in sch["enum"]): raise ApiError(400, "bad_args", "超出范围", k)
        elif ty == "boolean":
            if not isinstance(v, bool): raise ApiError(400, "bad_args", "需要 true/false", k)
        elif k == "id":   # 固件参数类型 k：字符串（1..16 字节）或非负整数
            if isinstance(v, bool) or not (isinstance(v, str) and 1 <= len(v.encode()) <= 16 or isinstance(v, int) and v >= 0): raise ApiError(400, "bad_args", "id 不合法", k)
        else:
            if not isinstance(v, str): raise ApiError(400, "bad_args", "需要文字", k)
            if "enum" in sch and v not in sch["enum"]: raise ApiError(400, "bad_args", "取值不在允许范围", k)
            if "pattern" in sch and not re.search(sch["pattern"], v): raise ApiError(400, "bad_args", "格式不对", k)
            if ("minLength" in sch and len(v) < sch["minLength"]) or ("maxLength" in sch and len(v) > sch["maxLength"]): raise ApiError(400, "bad_args", "长度不对", k)

def tool_exec(name, a):
    try:
        if name == "note_add":
            o = coll_create("notes", {"text": a["text"], **({"pinned": True} if a.get("pinned") else {})}); return {"ok": True, "id": o["id"]}
        if name == "note_delete": coll_delete("notes", str(a["id"]), {}); return {"ok": True}
        if name == "note_list": return {"ok": True, "notes": [{"id": n["id"], "pinned": bool(n.get("pinned"))} for n in D.colls["notes"]["items"].values()][:a.get("limit", 10)], "count": len(D.colls["notes"]["items"])}
        if name == "set_volume": apply_settings({"display": {"volume": a["level"]}}); return {"ok": True, "volume": a["level"]}
        if name == "set_decoration":
            idx = TOOL[name]["parameters"]["properties"]["name"]["enum"].index(a["name"])
            apply_settings({"kobi": {"deco": idx}}); return {"ok": True, "deco": idx}
        if name == "set_brightness": apply_settings({"display": {"brightness": a["level"]}}); return {"ok": True, "brightness": a["level"]}
        if name == "env_get": return {"ok": True, **{k: ENV[k] for k in ("tempC", "rh", "comfort", "state")}}
    except ApiError as e: return {"ok": False, "error": e.code, "message": e.message}
    return {"ok": False, "error": "unavailable", "message": "mock 未实现这个工具"}

def tool_run(name, a):
    r = tool_exec(name, a); D.emit("tool.called", {"name": name, "by": "app", "ok": r["ok"], "error": None if r["ok"] else r.get("error")}); return r

@route("GET", "/api/v1/tools")
def h_tools(m, q, b, ctx): return 200, {"rev": 2, "items": TOOLS}

@route("POST", "/api/v1/tools/call")
def h_tool_call(m, q, b, ctx):
    o = body_json(b); nm = o.get("name"); a = o.get("args")
    if not isinstance(nm, str): raise ApiError(400, "bad_value", "需要工具名", "name")
    if a is not None and not isinstance(a, dict): raise ApiError(400, "bad_args", "args 必须是对象", "args")
    a = a or {}
    t = TOOL.get(nm)
    if not t: raise ApiError(404, "unknown_tool", "没有这个工具")
    if not t["app"]: raise ApiError(403, "forbidden", "这个工具不对 App 开放")
    tool_validate(t, a)
    if t["confirm"] and (nm != "set_wifi" or a.get("on") is False):
        if tk_active("tool"): raise ApiError(409, "busy", "已有一个操作在等待机身确认")
        tk = tk_new("tool", "awaiting_confirm", time.time() + 60)
        def yes():
            r = tool_run(nm, a)
            if r["ok"]: tk_set(tk, "succeeded", result=r)
            else: tk_set(tk, "failed", r.get("error", "failed"), "工具执行失败", result=r)
        tk["_on_yes"] = yes
        return 202, {"ok": False, "status": "awaiting_confirm", "task": tk_view(tk)}
    r = tool_run(nm, a); return 200, {"ok": r["ok"], "result": r}

ENV = {"present": True, "state": "ok", "tempC": 23.4, "rh": 46, "rawTempC": 24.9, "rawRh": 42, "offsetC": -1.5,
       "comfort": {"level": "comfortable", "text": "舒适", "temp": "comfortable", "humidity": "normal"}, "at": None,
       "day": {"minC": 22.8, "maxC": 23.9, "minRh": 44, "maxRh": 49, "trend": "steady"}}
@route("GET", "/api/v1/env")
def h_env(m, q, b, ctx): return 200, {**ENV, "at": now()}

@route("GET", "/api/v1/env/history")
def h_env_hist(m, q, b, ctx):
    h = q.get("hours", "24")
    need(re.match(r"^-?\d+$", h or "") and 1 <= int(h) <= 24, "hours", "1..24")
    t0 = now() // 600 * 600
    return 200, {"interval": 600, "items": [[t0 - 600 * i, ENV["tempC"], ENV["rh"]] for i in range(min(int(h) * 6, 3) - 1, -1, -1)]}

BUB_PAGES = ["clock", "alarms", "weather", "notes", "timer", "calendar", "calc", "pomo", "draw", "vmemo", "env", "settings"]
@route("GET", "/api/v1/bubbles")
def h_bub_get(m, q, b, ctx): return 200, {"current": D_BUB["current"], "queue": D_BUB["queue"], "recent": D_BUB["recent"][-20:]}

@route("POST", "/api/v1/bubbles")
def h_bub_post(m, q, b, ctx):
    o = body_json(b); tx = o.get("text"); tl = o.get("ttl"); im = o.get("important"); ac = o.get("action")
    need(isinstance(tx, str) and 1 <= len(tx) <= 60 and "\n" not in tx and "\r" not in tx, "text", "1..60 字，不能有换行")
    need(tl is None or (isinstance(tl, (int, float)) and not isinstance(tl, bool) and tl == int(tl) and 4 <= tl <= 30), "ttl", "4..30 秒")
    need(im is None or isinstance(im, bool), "important", "true/false")
    need(ac is None or (isinstance(ac, dict) and ac.get("page") in BUB_PAGES), "action", "{page} 取值同 open_page")
    st = D.settings["bubble"]; why = None
    if not st["enabled"]: why = "disabled"
    elif not st["srcApp"]: why = "source_off"
    bid = "b" + secrets.token_hex(4)
    it = {"id": bid, "text": tx, "source": "app", "at": now(), "ttl": int(tl or 8), "state": "shown" if not why else "dropped"}
    D_BUB["recent"].append(it)
    if not why:
        if D_BUB["current"]: D_BUB["current"]["state"] = "dismissed"; D.emit("bubble.dismissed", {"id": D_BUB["current"]["id"], "how": "api"})
        D_BUB["current"] = it; D.emit("bubble.shown", it)
    return 200, {"id": bid, "shown": not why, "queued": False, "reason": why}

@route("DELETE", "/api/v1/bubbles/(?P<id>[^/]+)")
def h_bub_del(m, q, b, ctx):
    c = D_BUB["current"]
    if not c or c["id"] != m["id"]: raise ApiError(404, "not_found", "这个气泡已经结束")
    c["state"] = "dismissed"; D_BUB["current"] = None; D.emit("bubble.dismissed", {"id": c["id"], "how": "api"}); return 200, {"ok": True}

@route("GET", "/api/v1/providers")
def h_prov(m, q, b, ctx): return 200, prov_view()

@route("PATCH", "/api/v1/providers")
def h_prov_patch(m, q, b, ctx):
    o = body_json(b)
    for k in o:
        if k not in ("llm", "asr", "tts"): raise ApiError(400, "unknown_field", "只能是 llm / asr / tts", k)
    if "llm" in o and not (o["llm"] in D.ai and llm_ready(D.ai[o["llm"]])): raise ApiError(409, "not_configured", "目标服务商还没配好", "llm")
    for kind in ("asr", "tts"):
        if kind in o:
            v = o[kind]; c = D_SP[kind].get(v) if isinstance(v, str) else None
            ok = v == "dashscope" and bool(D.ai.get("qwen", {}).get("key")) or bool(c and c.get("key") and (v != "volc" or c.get("appId")))
            if not ok: raise ApiError(409, "not_configured", "目标服务商还没配好", kind)
    patch = {}
    if "llm" in o: patch["ai"] = {"provider": o["llm"]}
    if "asr" in o: patch.setdefault("voice", {})["asrProvider"] = o["asr"]
    if "tts" in o: patch.setdefault("voice", {})["ttsProvider"] = o["tts"]
    apply_settings(patch)
    for k in ("llm", "asr", "tts"):
        if k in o: prov_changed(k)
    return 200, prov_view()

@route("POST", "/api/v1/providers/test")
def h_prov_test(m, q, b, ctx):
    o = body_json(b, required=False); k = o.get("kind")
    need(k in ("llm", "asr", "tts"), "kind", "llm|asr|tts")
    raise ApiError(409, "busy", "mock 不做真实连通性测试")

def prov_item(method, rest, b, ctx):
    parts = rest.split("/")
    if len(parts) != 2: raise ApiError(404, "not_found", "路径 /providers/{llm|asr|tts}/{id}")
    kind, pid = parts
    if kind not in ("llm", "asr", "tts"): raise ApiError(404, "not_found", "类别只能是 llm / asr / tts")
    if kind == "llm":
        if pid not in LLM: raise ApiError(404, "not_found", "没有这个服务商预设")
        if method == "DELETE":
            if pid not in D.ai: raise ApiError(404, "not_found", "没有保存这个服务商")
            del D.ai[pid]
            if D.settings["ai"]["provider"] == pid:
                nxt = next((x for x in D.ai if llm_ready(D.ai[x])), "")
                D.settings["ai"]["provider"] = nxt; D.rev += 1; D.emit("settings.changed", {"rev": D.rev, "source": "app", "changes": {"ai": {"provider": nxt}}})
            prov_changed("llm"); D.save(); return 200, prov_view()
        o = body_json(b); p = LLM[pid]
        cur = dict(D.ai.get(pid) or {"baseUrl": p[3], "model": p[4], "key": "", "tools": "auto", "name": p[1]})
        if "baseUrl" in o: need(isinstance(o["baseUrl"], str) and re.match(r"^https?://\S+$", o["baseUrl"]) and len(o["baseUrl"]) <= 159, "baseUrl", "http(s):// 开头，≤ 159"); cur["baseUrl"] = o["baseUrl"].rstrip("/")
        if "model" in o: need(isinstance(o["model"], str) and 1 <= len(o["model"].encode()) <= 63 and "\n" not in o["model"], "model", "1..63"); cur["model"] = o["model"]
        if "tools" in o: need(o["tools"] in ("auto", "on", "off"), "tools", "auto|on|off"); cur["tools"] = o["tools"]
        if "name" in o: need(pid == "custom" and isinstance(o["name"], str) and 1 <= len(o["name"]) <= 20, "name", "只有 custom 能改名，1..20 字"); cur["name"] = o["name"]
        if "key" in o:
            if o["key"] is None: cur["key"] = ""
            else:
                k = ks1.unseal(D.clients[ctx["cid"]]["seal"], o["key"]) if ctx.get("cid") else None
                need(k is not None and 1 <= len(k) <= 199 and not re.search(r"\s", k), "key", "1..199 字符，无空白" if k is not None else "解密失败（ks1）"); cur["key"] = k
        need(pid != "custom" or cur["baseUrl"], "baseUrl", "自定义服务商必须填 baseUrl")
        if pid not in D.ai and len(D.ai) >= 8: raise ApiError(409, "full", "服务商已满（最多 8 个）")
        D.ai[pid] = cur
        if not D.settings["ai"]["provider"] and llm_ready(cur): apply_settings({"ai": {"provider": pid}})
        prov_changed("llm"); D.save(); return 200, prov_view()
    if pid not in SPEECH: raise ApiError(404, "not_found", "没有这个语音服务商")
    if method == "DELETE":
        if pid != "dashscope":
            if pid not in D_SP[kind]: raise ApiError(404, "not_found", "没有保存这个语音服务商")
            del D_SP[kind][pid]
            fk = "asrProvider" if kind == "asr" else "ttsProvider"
            if D.settings["voice"][fk] == pid: apply_settings({"voice": {fk: "deepseek"}})
        else: D_SP[kind].pop("dashscope", None)
        prov_changed(kind); return 200, prov_view()
    o = body_json(b); cur = dict(D_SP[kind].get(pid) or {"model": "", "key": ""})
    if "baseUrl" in o: need(pid == "openai" and isinstance(o["baseUrl"], str) and re.match(r"^https?://\S+$", o["baseUrl"]) and len(o["baseUrl"]) <= 159, "baseUrl", "http(s):// 开头，≤ 159"); cur["baseUrl"] = o["baseUrl"].rstrip("/")
    if "model" in o: need(isinstance(o["model"], str) and 1 <= len(o["model"].encode()) <= 63, "model", "1..63"); cur["model"] = o["model"]
    if "voice" in o: need(kind == "tts" and isinstance(o["voice"], str) and 1 <= len(o["voice"].encode()) <= 63, "voice", "1..63（只有 TTS）"); cur["voice"] = o["voice"]
    if "appId" in o: need(pid == "volc" and isinstance(o["appId"], str) and 1 <= len(o["appId"].encode()) <= 32, "appId", "1..32（只有火山引擎）"); cur["appId"] = o["appId"]
    if "key" in o:
        if o["key"] is None: cur["key"] = ""
        else:
            k = ks1.unseal(D.clients[ctx["cid"]]["seal"], o["key"]) if ctx.get("cid") else None
            need(k is not None and 1 <= len(k) <= 199 and not re.search(r"\s", k), "key", "1..199 字符，无空白" if k is not None else "解密失败（ks1）"); cur["key"] = k
    D_SP[kind][pid] = cur; prov_changed(kind); return 200, prov_view()

@route("PUT", "/api/v1/providers/(?P<rest>.+)")
def h_prov_put(m, q, b, ctx): return prov_item("PUT", m["rest"], b, ctx)
@route("DELETE", "/api/v1/providers/(?P<rest>.+)")
def h_prov_del(m, q, b, ctx): return prov_item("DELETE", m["rest"], b, ctx)

@route("GET", "/api/v1/diag")
def h_diag(m, q, b, ctx):
    return 200, {"v": 1, "fw": D.fw, "mock": True, "uptime": int(time.time() - START), "heap": None, "wifi": {"state": D.wifi["current"]["state"]}, "providers": {"llm": D.settings["ai"]["provider"]}}

def ota_src(): return {"url": OTA_SRC["url"] or OTA_DEFAULT, "default": OTA_DEFAULT, "placeholder": False, "isDefault": not OTA_SRC["url"], "fw": D.fw}
@route("GET", "/api/v1/ota/source")
def h_ota_src(m, q, b, ctx): return 200, ota_src()
@route("PUT", "/api/v1/ota/source")
def h_ota_src_put(m, q, b, ctx):
    o = body_json(b, required=False); u = o.get("url")
    if u is None: OTA_SRC["url"] = None
    else: need(isinstance(u, str) and u.startswith("https://") and 8 < len(u.encode()) < 160 and not re.search(r'[ \r\n"<>]', u), "url", "更新源必须是 https:// 地址（≤159 字节），或 null 恢复默认")
    if u is not None: OTA_SRC["url"] = u
    v = ota_src(); D.emit("ota.source", v); return 200, v
@route("POST", "/api/v1/ota/check")
def h_ota_check(m, q, b, ctx): raise ApiError(501, "not_supported", "mock 不拉取更新源")

# ---------------------------------------------------------------- HTTP
def auth(headers, q, allow_query=False):
    h = headers.get("Authorization", "")
    tok = h[7:] if h.startswith("Bearer ") else (q.get("token") if allow_query else None)   # v1.1：?token= 只在 /ws 接受
    if not tok: return None
    th = hashlib.sha256(tok.encode()).hexdigest()
    for cid, c in D.clients.items():
        if secrets.compare_digest(c["th"], th): c["lastSeen"] = now(); return cid
    return None

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "KobiMock/1"
    def log_message(self, fmt, *a):
        if D.args.verbose: super().log_message(fmt, *a)
    def _send(self, st, obj, extra_headers=None):
        if isinstance(obj, tuple) and obj[0] == "bytes":
            data, ctype, extra_headers = obj[1], "application/octet-stream", obj[2]
        elif isinstance(obj, tuple) and obj[0] == "text":   # r4.3：("text", 内容, ctype, 额外头)
            data, ctype, extra_headers = obj[1].encode(), obj[2], obj[3]
        elif isinstance(obj, tuple) and obj[0] == "json":   # r4.3：("json", 对象, 额外头)
            data, ctype, extra_headers = json.dumps(obj[1], ensure_ascii=False).encode(), "application/json; charset=utf-8", obj[2]
        else:
            data, ctype = (json.dumps(obj, ensure_ascii=False).encode() if obj is not None else b""), "application/json; charset=utf-8"
        self.send_response(st); self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(data)))
        for k, v in (extra_headers or {}).items(): self.send_header(k, v)
        self.end_headers(); self.wfile.write(data)
    def _handle(self, method):
        u = urlsplit(self.path); path = u.path; q = {k: v[0] for k, v in parse_qs(u.query).items()}
        n = int(self.headers.get("Content-Length") or 0)
        if n > L["bodyMax"]:
            # 与设备一致（esp_http_server 在处理函数返回后丢弃剩余请求体；模拟器 kapi_http.c 同样先读完）：先把请求体读掉再回 413，
            # 否则客户端还在发送时连接被关，可能拿到 Broken pipe 而不是 413（r4.0 修正，之前被 run_api.sh 的 | tail 掩盖）
            left = n
            while left > 0:
                k = len(self.rfile.read(min(left, 65536)) or b"")
                if not k: break
                left -= k
            self.close_connection = True
            return self._send(413, {"error": {"code": "too_large", "message": "请求体超过 512 KiB"}})
        body = self.rfile.read(n) if n else b""
        if method == "GET" and path == "/api/v1/ws": return self._ws(q)
        try:
            with D.lock:
                tk_tick()
                matched = [r for r in R if r[1].match(path)]
                if not matched: raise ApiError(404, "not_found", "没有这个接口")
                hit = next((r for r in matched if r[0] == method), None)
                if not hit: raise ApiError(405, "method_not_allowed", "方法不对")
                _, rx, need_auth, fn = hit
                ctx = {"headers": self.headers, "cid": None}
                pv = self.headers.get("X-Kobi-Proto") or ""
                CUR.lv = 3 if pv >= "1.3" else 2 if pv >= "1.2" else 0
                if need_auth:
                    ctx["cid"] = auth(self.headers, q)
                    if not ctx["cid"]: raise ApiError(401, "unauthorized", "需要配对令牌")
                if method in ("GET", "DELETE") or isinstance(body, bytes) and path.startswith(("/api/v1/restore/files", "/api/v1/ota/chunk")):
                    b = body
                else:
                    b = body.decode("utf-8", "replace") if body else ""
                st, obj = fn(rx.match(path).groupdict(), q, b if not path.startswith(("/api/v1/restore/files", "/api/v1/ota/chunk")) else body, ctx)
            self._send(st, obj)
        except ApiError as e:
            err = {"error": {"code": e.code, "message": e.message, **({"field": e.field} if e.field else {})}}
            if e.extra: err.update(e.extra)
            self._send(e.status, err)
    def do_GET(self): self._handle("GET")
    def do_POST(self): self._handle("POST")
    def do_PUT(self): self._handle("PUT")
    def do_PATCH(self): self._handle("PATCH")
    def do_DELETE(self): self._handle("DELETE")

    # ---- 最小 WebSocket（RFC 6455，只发文本帧）
    def _ws(self, q):
        with D.lock:
            cid = auth(self.headers, q, allow_query=True)
            th = D.clients[cid]["th"] if cid else None
        if not cid: return self._send(401, {"error": {"code": "unauthorized", "message": "需要配对令牌"}})
        key = self.headers.get("Sec-WebSocket-Key")
        if not key or self.headers.get("Upgrade", "").lower() != "websocket":
            return self._send(400, {"error": {"code": "bad_value", "message": "需要 WebSocket 升级"}})
        acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        self.send_response(101); self.send_header("Upgrade", "websocket"); self.send_header("Connection", "Upgrade"); self.send_header("Sec-WebSocket-Accept", acc); self.end_headers()
        sock = self.connection
        def send(obj):
            p = json.dumps(obj, ensure_ascii=False).encode(); n = len(p)
            hdr = bytes([0x81, n]) if n < 126 else bytes([0x81, 126]) + struct.pack(">H", n) if n < 65536 else bytes([0x81, 127]) + struct.pack(">Q", n)
            sock.sendall(hdr + p)
        with D.lock: last = D.seq; boot = D.boot; pw = {"open": pwin_open(), "expiresIn": pwin_left()}
        send({"type": "hello", "seq": last, "boot": boot, "pairWindow": pw}); last_ping = time.time()
        try:
            while True:
                r, _, _ = select.select([sock], [], [], 0.2)
                if r:
                    h = sock.recv(2)
                    if len(h) < 2: break
                    op = h[0] & 0x0F; ln = h[1] & 0x7F
                    if ln == 126: ln = struct.unpack(">H", sock.recv(2))[0]
                    elif ln == 127: ln = struct.unpack(">Q", sock.recv(8))[0]
                    mask = sock.recv(4) if h[1] & 0x80 else b""; data = sock.recv(ln) if ln else b""
                    if op == 8: sock.sendall(bytes([0x88, 0])); break
                    if op == 9:
                        if mask: data = bytes(c ^ mask[i % 4] for i, c in enumerate(data))
                        sock.sendall(bytes([0x8A, len(data)]) + data)
                with D.lock:
                    ev = [e for e in D.events if e["seq"] > last]
                    revoked = not any(c["th"] == th for c in D.clients.values())
                if revoked: sock.sendall(bytes([0x88, 0])); break   # v1.1：撤销后设备主动关闭
                for e in ev: send(e); last = e["seq"]
                if time.time() - last_ping >= 20: send({"type": "ping", "seq": last}); last_ping = time.time()
        except OSError:
            pass
        self.close_connection = True

# ---------------------------------------------------------------- v1.3（固件 r4.3，CHANGES-r4.3.md）
# 息屏与夜间（只读状态）、情绪（只读）、人设预览、对话记录（列表分页 / 详情 / 消息分页 / 搜索 / 导出 / 删除 / 清空 / 摘要）、崩溃转储扩展。
# mock 没有真实屏幕与崩溃：/power 恒为 active、/kobi/mood 恒为 calm（或 enabled=false）、/coredump 恒为无转储。
PS13 = ["性格温柔：语气体贴，句子短而舒缓，先回应感受再给答案。表情多用 calm 或 happy。",
        "性格活泼：语气热情轻快，可以用感叹句，回答一到三句。表情多用 happy 或 surprised。",
        "性格平静：语气克制，尽量一两句话说完，不用感叹号。表情多用 calm。",
        "性格调皮：语气俏皮，偶尔开个小玩笑，但一定给出有用的答案。表情多用 curious 或 happy。"]
STY13 = {"natural": "", "brief": "说话风格简短：每次尽量一两句话，不寒暄。", "playful": "说话风格俏皮：轻松有趣，可以用语气词，但不油腻。",
         "formal": "说话风格正式：措辞得体礼貌，不用网络用语。", "classical": "说话风格古风宫廷：用宫廷奏对的口吻（如「回禀」「遵旨」），内容仍要清楚简短。"}
LR13 = {"zh": "请用简体中文回答。", "en": "Always reply in English.", "auto": "使用用户提问所用的语言回答。"}

def persona_text():
    """与固件 kpersona_build 同一模板（kr43.c）"""
    st = D.settings; k = st["kobi"]
    t = f"你是桌宠 {st['device']['name'] or 'Kobi'}，回答简短口语化。"
    t += PS13[["gentle", "lively", "quiet", "cheeky"].index(k["personality"])] if k["personality"] in ("gentle", "lively", "quiet", "cheeky") else PS13[1]
    t += STY13.get(k.get("speechStyle", "natural"), "")
    if k.get("callUser"): t += f"称呼用户为「{k['callUser']}」，自然地使用，不必每句都叫。"
    if not k.get("emoji"): t += "不要使用 emoji。"
    t += "回复第一行以 [emo:calm|happy|curious|puzzled|surprised|aggrieved] 标记情绪，标记不会展示给用户。"
    t += LR13.get(st["device"]["replyLang"], LR13["zh"])
    if st["ai"]["persona"]: t += "\n\n主人设定的人设（优先遵守）：" + st["ai"]["persona"]
    return t

@route("GET", "/api/v1/power")
def h_power(m, q, b, ctx):
    return 200, {"state": D.power["state"], "backlight": D.settings["display"]["brightness"], "nightWindow": night_window(), "since": D.power["since"]}

def night_window():
    a, z = D.settings["kobi"]["nightFrom"], D.settings["kobi"]["nightTo"]
    t = time.strftime("%H:%M", time.localtime())
    return (a <= t < z) if a <= z else (t >= a or t < z)

@route("GET", "/api/v1/kobi/mood")
def h_mood(m, q, b, ctx):
    en = D.settings["kobi"]["mood"]
    exp = {"calm": "neutre", "happy": "heureux", "curious": "curieux"}.get(D.mood["state"], "neutre") if en else "neutre"
    return 200, {"enabled": en, "state": D.mood["state"] if en else "calm", "expression": exp, "since": D.mood["since"], "cause": D.mood["cause"] if en else "none"}

@route("GET", "/api/v1/persona/preview")
def h_persona(m, q, b, ctx):
    t = persona_text(); return 200, {"text": t, "chars": len(t)}

# ---- 对话记录
def chat_bytes(c): return 64 + sum(len(x["text"].encode()) + 24 for x in c["msgs"]) + (len(c["summary"]["text"].encode()) if c.get("summary") else 0)
def chat_sum_state(c):
    if not D.settings["ai"]["autoSummary"] or not ai_ready(): return "ok" if c.get("summary") else "off"
    return "ok" if c.get("summary") else "none"
def chat_obj(c, full):
    o = {"id": str(c["id"]), "title": c["title"], "createdAt": c["createdAt"], "updatedAt": c["updatedAt"], "count": len(c["msgs"])}
    if full: o["firstQ"] = c["msgs"][0]["q"] if c["msgs"] else 0; o["lastQ"] = c["msgs"][-1]["q"] if c["msgs"] else 0
    su = c.get("summary"); u = {}
    if full and su: u["text"] = su["text"]; u["upto"] = su["upto"]
    u["at"] = su["at"] if su else None; u["state"] = chat_sum_state(c)
    o["summary"] = u; o["bytes"] = chat_bytes(c)
    return o
def chat_order(): return sorted(D.chats.values(), key=lambda c: (-c["updatedAt"], -c["id"]))
def chat_changed(cid, op):
    D.chat_rev += 1; D.emit("chats.changed", {"id": str(cid) if cid else None, "op": op, "rev": D.chat_rev})
def q_int(q, k, dflt, lo, hi):
    if k not in q: return dflt
    v = q[k]
    if not re.match(r"^-?\d+$", v or "") or not lo <= int(v) <= hi: raise ApiError(400, "bad_value", f"{k} 范围 {lo}..{hi}", k)
    return int(v)
def chat_get(cid):
    c = D.chats.get(int(cid)) if re.match(r"^\d+$", cid or "") and int(cid) > 0 else None
    if not c: raise ApiError(404, "not_found", "没有这个会话")
    return c

@route("GET", "/api/v1/chats/search")
def h_chat_search(m, q, b, ctx):
    s = q.get("q")
    if s is None or not 1 <= len(s) <= 32: raise ApiError(400, "bad_value", "q 1..32 字", "q")
    lim = q_int(q, "limit", 20, 1, 50); items = []; trunc = False; scanned = 0
    for c in chat_order():
        if len(items) >= lim: break
        if scanned + chat_bytes(c) > CHAT_LIMITS["chatBytes"]: trunc = True; break
        scanned += chat_bytes(c)
        for x in reversed(c["msgs"]):
            if len(items) >= lim: break
            i = x["text"].lower().find(s.lower())
            if i < 0: continue
            a = max(0, i - 20); sn = x["text"][a:a + 60]
            items.append({"chatId": str(c["id"]), "q": x["q"], "role": x["role"], "t": x["t"], "snippet": ("…" if a else "") + sn})
    if len(items) >= lim: trunc = True
    return 200, {"items": items, "truncated": trunc}

@route("GET", "/api/v1/chats/export")
def h_chat_export_all(m, q, b, ctx):
    return 200, ("json", {"exportedAt": now(), "fw": D.fw, "chats": [{"chat": chat_obj(c, True), "messages": c["msgs"]} for c in chat_order()]},
                 {"Content-Disposition": 'attachment; filename="kobi-chats.json"'})

@route("GET", "/api/v1/chats")
def h_chats(m, q, b, ctx):
    lim = q_int(q, "limit", 20, 1, 50); off = 0; cur = q.get("cursor")
    if cur:
        mm = re.match(r"^(\d+)\.(\d+)$", cur)
        if not mm or int(mm.group(1)) != D.chat_rev or int(mm.group(2)) > len(D.chats): raise ApiError(400, "bad_cursor", "游标已过期，请从头再拉", "cursor")
        off = int(mm.group(2))
    od = chat_order(); page = od[off:off + lim]
    return 200, {"rev": D.chat_rev, "items": [chat_obj(c, False) for c in page], "next": f"{D.chat_rev}.{off + len(page)}" if off + len(page) < len(od) else None,
                 "usage": {"sessions": len(od), "bytes": sum(chat_bytes(c) for c in od)}}

@route("DELETE", "/api/v1/chats")
def h_chats_clear(m, q, b, ctx):
    if ctx["headers"].get("X-Kobi-Confirm") != "clear-all": raise ApiError(400, "bad_value", "需要请求头 X-Kobi-Confirm: clear-all", "X-Kobi-Confirm")
    D.chats.clear(); chat_changed(None, "cleared"); return 204, None

CHAT_ID = r"/api/v1/chats/(?P<id>(?!search$|export$)[^/]+)"
@route("GET", CHAT_ID)
def h_chat(m, q, b, ctx): return 200, chat_obj(chat_get(m["id"]), True)

@route("DELETE", CHAT_ID)
def h_chat_del(m, q, b, ctx):
    c = chat_get(m["id"]); del D.chats[c["id"]]; chat_changed(c["id"], "deleted"); return 204, None

@route("GET", CHAT_ID + "/messages")
def h_chat_msgs(m, q, b, ctx):
    c = chat_get(m["id"]); bf = q_int(q, "before", 0, 0, 0x7fffffff); lim = q_int(q, "limit", 50, 1, 100)
    ms = c["msgs"]; end = len(ms) if not bf else len([x for x in ms if x["q"] < bf]); st = max(0, end - lim)
    return 200, {"items": ms[st:end], "next": ms[st]["q"] if end - st and st > 0 else None}

@route("DELETE", CHAT_ID + "/messages/(?P<q>[^/]+)")
def h_chat_msg_del(m, q, b, ctx):
    c = chat_get(m["id"])
    k = next((i for i, x in enumerate(c["msgs"]) if re.match(r"^\d+$", m["q"]) and x["q"] == int(m["q"])), None)
    if k is None: raise ApiError(404, "not_found", "没有这条消息")
    qq = c["msgs"].pop(k)["q"]
    if not c["msgs"]: del D.chats[c["id"]]; chat_changed(c["id"], "deleted")
    else:
        if c.get("summary") and qq <= c["summary"]["upto"]: c["summary"] = None   # 被摘要覆盖的消息删了：摘要一并清掉
        chat_changed(c["id"], "updated")
    return 204, None

@route("DELETE", CHAT_ID + "/summary")
def h_chat_sum_del(m, q, b, ctx):
    c = chat_get(m["id"]); c["summary"] = None; chat_changed(c["id"], "summary"); return 204, None

@route("GET", CHAT_ID + "/export")
def h_chat_export(m, q, b, ctx):
    c = chat_get(m["id"]); f = q.get("format", "md")
    if f == "json": return 200, ("json", {"chat": chat_obj(c, True), "messages": c["msgs"]}, {"Content-Disposition": f'attachment; filename="kobi-chat-{c["id"]}.json"'})
    if f != "md": raise ApiError(400, "bad_value", "format 只能是 md 或 json", "format")
    t = f"# {c['title'] or '对话'}\n\n" + (f"> 摘要：{c['summary']['text']}\n\n" if c.get("summary") else "")
    for x in c["msgs"]:
        t += f"**{(D.settings['device']['name'] or 'Kobi') if x['role'] == 'ai' else '我'}**（{time.strftime('%Y-%m-%d %H:%M', time.gmtime(x['t']))} UTC）\n\n{x['text']}\n\n"
    return 200, ("text", t, "text/markdown; charset=utf-8", {"Content-Disposition": f'attachment; filename="kobi-chat-{c["id"]}.md"'})

def chat_add(title, pairs, at=None):
    """mock 注入一段对话：pairs = [(用户, Kobi), …]"""
    at = at or now(); cid = D.chat_next; D.chat_next += 1
    c = {"id": cid, "title": title[:24], "createdAt": at, "updatedAt": at, "msgs": [], "summary": None}
    qn = 1
    for u, a in pairs:
        c["msgs"].append({"q": qn, "role": "user", "text": u, "t": at}); qn += 1; at += 5
        c["msgs"].append({"q": qn, "role": "ai", "text": a, "t": at}); qn += 1; at += 5
    c["msgs"] = c["msgs"][-CHAT_LIMITS["chatMessagesPerSession"]:]   # 每会话 ≤ 60 条（固件同）
    c["updatedAt"] = at; D.chats[cid] = c
    while len(D.chats) > CHAT_LIMITS["chatSessions"]: del D.chats[min(D.chats.values(), key=lambda x: x["updatedAt"])["id"]]
    chat_changed(cid, "created"); return c

@route("POST", "/__mock/chat", auth=False)
def m_chat(m, q, b, ctx):
    """模拟设备上聊了一段：{"title","pairs":[["问","答"],…],"summary":"…"(可选，覆盖到最后一条)}"""
    o = body_json(b); c = chat_add(o.get("title") or "对话", [tuple(p) for p in o.get("pairs", [])])
    if o.get("summary"): c["summary"] = {"text": o["summary"][:400], "upto": c["msgs"][-1]["q"] if c["msgs"] else 0, "at": now()}
    return 200, chat_obj(c, True)

# ---- 崩溃转储（mock 没有转储）
@route("GET", "/api/v1/coredump")
def h_core(m, q, b, ctx): return 200, ({"present": False, "state": "none"} if V13() else {"present": False})

@route("DELETE", "/api/v1/coredump")
def h_core_del(m, q, b, ctx): return 204, None

@route("GET", "/api/v1/coredump/file")
def h_core_file(m, q, b, ctx): raise ApiError(404, "not_found", "没有崩溃转储")

START = time.time()

def main():
    global D
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8787); ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--code", help="固定配对码（测试用）"); ap.add_argument("--state", help="状态持久化文件")
    ap.add_argument("--seed", action="store_true", help="启动时注入示例星星/白日梦"); ap.add_argument("--fast", action="store_true", help="关闭配对 10 秒限频")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    D = Device(args)
    if args.seed: m_seed(None, {}, "", {})
    srv = ThreadingHTTPServer((args.host, args.port), H); srv.daemon_threads = True
    print(f"Kobi mock 设备：http://{args.host}:{args.port}/api/v1/hello  （协议 v{spec.PROTO}，固件 {FW}）", flush=True)
    srv.serve_forever()

if __name__ == "__main__":
    main()
