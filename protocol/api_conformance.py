#!/usr/bin/env python3
"""协议一致性测试：对任意实现（mock_server.py / 固件模拟器 sim --http）跑同一套请求，检查状态码和关键字段。
  python3 api_conformance.py http://127.0.0.1:8787 [--dump out.json]
需要被测实现提供 GET /__mock/code（读当前配对码，mock 与模拟器都有，真机没有）。
输出每一步的 (名称, 状态码, 错误码) 记录；两个实现的记录可以直接 diff。"""
import base64, hashlib, json, os, socket, struct, sys, time, urllib.request, urllib.error
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ks1, spec
EXPECTED_FW = os.environ.get("KOBI_EXPECT_FW", "r4.3.15")
DS_ONLY = os.getenv("KOBI_DEEPSEEK_ONLY") == "1"
SPEECH_IDS = ["deepseek"] if DS_ONLY else ["dashscope","openai","volc","deepseek"]

urllib.request.install_opener(urllib.request.build_opener(urllib.request.ProxyHandler({})))
BASE = sys.argv[1].rstrip("/") if len(sys.argv) > 1 else "http://127.0.0.1:8787"
LOG = []; FAIL = []; TOK = None; SEAL = None

def req(method, path, body=None, token=True, headers=None, raw=False):
    data = None; h = dict(headers or {})
    if body is not None:
        if isinstance(body, (bytes, bytearray)): data = bytes(body); h["Content-Type"] = "application/octet-stream"
        else: data = json.dumps(body, ensure_ascii=False).encode(); h["Content-Type"] = "application/json"
    if token and TOK: h["Authorization"] = "Bearer " + TOK
    r = urllib.request.Request(BASE + path, data=data, method=method, headers=h)
    try:
        with urllib.request.urlopen(r, timeout=15) as resp:
            b = resp.read(); st = resp.status; hd = dict(resp.headers)
    except urllib.error.HTTPError as e:
        b = e.read(); st = e.code; hd = dict(e.headers)
    if raw: return st, b, hd
    try: j = json.loads(b) if b else None
    except Exception: j = {"_raw": b[:80].decode("latin1")}
    return st, j

def step(name, st, j, want, check=None):
    code = (j or {}).get("error", {}).get("code") if isinstance(j, dict) else None
    LOG.append([name, st, code])
    ok = st == want
    msg = ""
    if ok and check:
        try:
            r = check(j)
            ok = r is not False
        except Exception as e:
            ok = False; msg = repr(e)
    if not ok:
        FAIL.append(name); print(f"  ✗ {name}: HTTP {st} {code or ''} (期望 {want}) {msg} {json.dumps(j, ensure_ascii=False)[:200]}")
    return j

def E(want_code):
    return lambda j: j["error"]["code"] == want_code

def wait(cond, t=8.0):
    t0 = time.time()
    while time.time() - t0 < t:
        if cond(): return True
        time.sleep(0.15)
    return False

V11 = {"X-Kobi-Proto": "1.1"}

def v11_pairing(cid):
    """配对窗口（§4）、令牌不进 URL、事件回卷（§5）"""
    st, j = req("GET", "/api/v1/hello", token=False); step("配对后窗口关闭", st, j, 200, lambda j: j["paired"] and j["pairWindow"]["open"] is False)
    st, j = req("POST", "/api/v1/pair/start", {"clientId": "second-" + os.urandom(3).hex(), "clientName": "第二部"}, token=False)
    step("第二部手机未开窗口 403", st, j, 403, E("pairing_closed"))
    st, j = req("GET", "/api/v1/settings?token=" + TOK, token=False); step("?token= 只在 WS 接受", st, j, 401, E("unauthorized"))
    st, j = req("GET", "/api/v1/events?since=99999999"); step("事件序号回卷 → reset", st, j, 200, lambda j: j["reset"] is True and j["dropped"] is True and j["events"] == [] and len(j["boot"]) == 8)
    st, j = req("GET", "/api/v1/events?since=0"); step("events 带 boot", st, j, 200, lambda j: j["reset"] is False and len(j["boot"]) == 8)
    st, j = req("GET", "/api/v1/tasks/nope"); step("任务不存在 404", st, j, 404, E("not_found"))

def v11_confirm():
    """清空记忆：旧客户端 428（上一步）；1.1 客户端 = 机身确认 + 任务（§2 §3）"""
    hd = dict(V11, **{"X-Kobi-Confirm": "clear-all"})
    st, j = req("DELETE", "/api/v1/stars", headers=hd)
    step("清空星星 1.1：等机身确认", st, j, 202, lambda j: j["deleted"] is None and j["task"]["kind"] == "clear_memory" and j["task"]["state"] == "awaiting_confirm" and j["task"]["failed"] == [])
    tid = (j or {}).get("task", {}).get("id")
    st, j = req("GET", f"/api/v1/tasks/{tid}"); step("任务查询", st, j, 200, lambda j: j["task"]["state"] == "awaiting_confirm")
    st, j = req("GET", "/__mock/confirm?yes=1", token=False); step("机身确认", st, j, 200, lambda j: j["task"] == tid)
    st, j = req("GET", f"/api/v1/tasks/{tid}"); step("清空任务 succeeded", st, j, 200, lambda j: j["task"]["state"] == "succeeded" and isinstance(j["task"]["result"]["deleted"], int))
    st, j = req("DELETE", "/api/v1/stars", headers=hd); t2 = (j or {}).get("task", {}).get("id"); step("再次清空", st, j, 202)
    st, j = req("GET", "/__mock/confirm?yes=0", token=False); step("机身取消清空", st, j, 200, lambda j: j["task"] == t2)
    st, j = req("GET", f"/api/v1/tasks/{t2}"); step("清空任务 cancelled", st, j, 200, lambda j: j["task"]["state"] == "cancelled" and j["task"]["result"] is None)
    st, j = req("GET", "/api/v1/tasks"); step("任务列表（新的在前）", st, j, 200, lambda j: [x["id"] for x in j["items"]][:2] == [t2, tid])
    st, j = req("GET", "/__mock/confirm?yes=1", token=False); step("没有待确认", st, j, 200, lambda j: j["task"] is None)

def v11_notes():
    """便签纯文本不截断（§6）、旧 App 置顶保留勾选框、读档来源（§5）、闹钟 lastRing、白日梦 autoPaused、提炼进度"""
    t80 = "长" * 80
    st, j = req("POST", "/api/v1/notes", {"text": t80}); step("80 字一行：标题 40 + 正文 40（cont）", st, j, 201, lambda j: j["title"] == "长" * 40 and j["blocks"] == [{"t": "text", "v": "长" * 40, "cont": True}] and j["text"] == t80)
    long_ = "第一行\n" + "\n".join(f"{i:03d}" + "字" * 96 for i in range(15))
    st, j = req("POST", "/api/v1/notes", {"text": long_}); step("1500 字多行：逐字读回", st, j, 201, lambda j: j["text"] == long_ and all(len(b["v"]) <= 500 for b in j["blocks"]))
    st, j = req("POST", "/api/v1/notes", {"text": "x" * 2001}); step("超 2000 字整条拒绝", st, j, 400, E("too_long"))
    st, c = req("POST", "/api/v1/notes", {"title": "出门", "blocks": [{"t": "check", "v": "带伞", "c": True}, {"t": "text", "v": "钥匙"}]}); step("勾选便签", st, c, 201)
    st, j = req("PATCH", f"/api/v1/notes/{c['id']}", {"text": c["text"], "pinned": True, "ver": c["ver"]})
    step("旧 App 置顶带原 text：勾选框保留", st, j, 200, lambda j: j["pinned"] and j["blocks"][0] == {"t": "check", "v": "带伞", "c": True} and j["text"] == c["text"])
    st, j = req("PATCH", f"/api/v1/notes/{c['id']}", {"text": "出门\n带伞\n钥匙\n手机"})
    step("旧 App 改 text：同名行仍是勾选框", st, j, 200, lambda j: j["blocks"][0] == {"t": "check", "v": "带伞", "c": True} and j["text"] == "出门\n带伞\n钥匙\n手机")
    st, j = req("GET", "/api/v1/notes"); step("集合 source", st, j, 200, lambda j: j["source"] == "file")
    st, j = req("GET", "/api/v1/dreams"); step("白日梦 autoPaused", st, j, 200, lambda j: j["autoPaused"] is None and j["source"] in ("file", "new"))
    st, a = req("POST", "/api/v1/alarms", {"time": "06:10", "label": "lr"}); step("闹钟 lastRing", st, a, 201, lambda j: j["lastRing"] is None)
    req("DELETE", f"/api/v1/alarms/{(a or {}).get('id')}")
    st, j = req("GET", "/api/v1/memory/extract"); step("提炼进度", st, j, 200, lambda j: j["running"] is False and "lastOkAt" in j and "lastError" in j and isinstance(j["sessions"], list))

def v11_restore(raw):
    """恢复 apply / plan / 会话查询 / 取消（§10）"""
    import zlib
    mf = {"files": [{"name": "notes.json", "size": len(raw), "crc32": zlib.crc32(raw)}, {"name": "stars.json", "size": 2, "crc32": zlib.crc32(b"[]")}]}
    st, j = req("POST", "/api/v1/restore/begin", {"manifest": mf, "apply": ["nope.json"]}); step("恢复 apply 不在清单", st, j, 400, lambda j: j["error"]["field"] == "apply")
    st, j = req("POST", "/api/v1/restore/begin", {"manifest": mf, "apply": ["notes.json"]})
    step("恢复 begin（apply + plan + task）", st, j, 200, lambda j: [p["name"] for p in j["plan"]] == ["notes.json"] and j["plan"][0]["action"] == "replace"
         and j["plan"][0]["backup"]["size"] == len(raw) and j["task"]["kind"] == "restore" and j["task"]["state"] == "running")
    tid = (j or {}).get("task", {}).get("id")
    st, j = req("GET", "/api/v1/restore"); step("恢复会话查询", st, j, 200, lambda j: j["session"] and j["files"] == [{"name": "notes.json", "received": 0, "size": len(raw)}] and j["task"]["id"] == tid)
    st, j = req("PUT", "/api/v1/restore/files/stars.json?offset=0", b"[]"); step("apply 外的文件不收", st, j, 404)
    st, j = req("POST", "/api/v1/restore/abort"); step("恢复取消", st, j, 200)
    st, j = req("GET", "/api/v1/restore"); step("取消后任务 cancelled", st, j, 200, lambda j: j["session"] is None and j["task"]["state"] == "cancelled")

V12H = {"X-Kobi-Proto": "1.2"}
TOOLS_REF = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "tools-r4.2.json"), encoding="utf-8"))

def v12():
    """协议 v1.2（CHANGES-r4.2.md）：版本与能力、新设置组、工具、温湿度、气泡、供应商、诊断、OTA 更新源"""
    H = V12H
    def r(m, p, body=None): return req(m, p, body, headers=H)
    # §1 能力（旧客户端看不到新能力与新预设）
    st, j = r("GET", "/api/v1/capabilities")
    step("1.2 capabilities features", st, j, 200, lambda j: all(j["features"].get(k) is True for k in ("tools", "bubbles", "providers", "diag")) and isinstance(j["features"].get("env"), bool) and isinstance(j["features"].get("otaPull"), bool))
    step("1.2 capabilities 新枚举", st, j, 200, lambda j: j["enums"]["bubble.freq"] == ["low", "normal", "high"] and j["enums"]["voice.asrProvider"] == SPEECH_IDS and j["enums"]["ai.provider"] == spec.AI_PRESETS + [""] + spec.AI_PRESETS12)
    st, j = req("GET", "/api/v1/capabilities")
    step("旧客户端 capabilities 不含 1.2", st, j, 200, lambda j: "tools" not in j["features"] and "bubble.freq" not in j["enums"] and j["enums"]["ai.provider"] == spec.AI_PRESETS + [""])
    st, j = r("GET", "/api/v1/info"); step("info fw " + EXPECTED_FW, st, j, 200, lambda j: j["fw"] == EXPECTED_FW)
    # §6.1 设置
    d12 = spec.default_settings(True)
    st, j = r("GET", "/api/v1/settings")
    step("1.2 settings 新组 / 新字段默认值", st, j, 200, lambda j: set(j["settings"]) == set(spec.groups(True)) and j["settings"]["bubble"] == d12["bubble"] and j["settings"]["env"] == d12["env"]
         and j["settings"]["ai"]["tools"] is True and j["settings"]["voice"]["asrProvider"] == "deepseek" and j["settings"]["voice"]["ttsProvider"] == "deepseek" and j["settings"]["device"]["perfStats"] is False)
    st, j = req("GET", "/api/v1/settings"); step("旧客户端 settings 不含 1.2", st, j, 200, lambda j: "bubble" not in j["settings"] and "env" not in j["settings"] and "tools" not in j["settings"]["ai"] and "perfStats" not in j["settings"]["device"])
    st, j = req("PATCH", "/api/v1/settings", {"bubble": {"freq": "low"}}); step("旧客户端 PATCH bubble → unknown_field", st, j, 400, E("unknown_field"))
    st, j = req("PATCH", "/api/v1/settings/ai", {"tools": False}); step("旧客户端 PATCH ai.tools → unknown_field", st, j, 400, E("unknown_field"))
    st, j = r("PATCH", "/api/v1/settings/bubble", {"freq": "high"}); step("bubble.freq 合法", st, j, 200, lambda j: j["values"]["freq"] == "high")
    st, j = r("PATCH", "/api/v1/settings/bubble", {"freq": "max"}); step("bubble.freq 非法", st, j, 400, lambda j: j["error"]["code"] == "bad_value" and j["error"]["field"] == "bubble.freq")
    st, j = r("PATCH", "/api/v1/settings/env", {"offset": -2.25}); step("env.offset 步 0.1", st, j, 400, lambda j: j["error"]["field"] == "env.offset")
    st, j = r("PATCH", "/api/v1/settings/env", {"offset": 2.1}); step("env.offset 上限 2.0", st, j, 400, lambda j: j["error"]["field"] == "env.offset")
    st, j = r("PATCH", "/api/v1/settings/env", {"offset": -2.3}); step("env.offset 合法", st, j, 200, lambda j: abs(j["values"]["offset"] + 2.3) < 1e-9)
    st, j = r("PATCH", "/api/v1/settings", {"bubble": {"freq": "normal"}, "env": {"offset": -1.5}}); step("新组恢复默认", st, j, 200, lambda j: j["settings"]["bubble"]["freq"] == "normal" and j["settings"]["env"]["offset"] == -1.5)
    # §2 工具
    st, j = r("GET", "/api/v1/tools"); step("tools 列表与注册表一致", st, j, 200, lambda j: j["rev"] == 2 and j["items"] == TOOLS_REF and len(j["items"]) == 36)
    st, j = r("GET", "/api/v1/events?since=0"); seq0 = j["seq"]
    st, j = r("POST", "/api/v1/tools/call", {"args": {}}); step("tools/call 缺工具名", st, j, 400, lambda j: j["error"]["code"] == "bad_value" and j["error"]["field"] == "name")
    st, j = r("POST", "/api/v1/tools/call", {"name": "nope"}); step("未知工具 404", st, j, 404, E("unknown_tool"))
    st, j = r("POST", "/api/v1/tools/call", {"name": "open_page", "args": {"page": "notes"}}); step("不对 App 开放 403", st, j, 403, E("forbidden"))
    st, j = r("POST", "/api/v1/tools/call", {"name": "note_add", "args": []}); step("args 不是对象", st, j, 400, lambda j: j["error"]["code"] == "bad_args" and j["error"]["field"] == "args")
    st, j = r("POST", "/api/v1/tools/call", {"name": "note_add", "args": {}}); step("缺必填参数", st, j, 400, lambda j: j["error"]["code"] == "bad_args" and j["error"]["field"] == "text")
    st, j = r("POST", "/api/v1/tools/call", {"name": "note_add", "args": {"text": "x", "foo": 1}}); step("未知参数", st, j, 400, lambda j: j["error"]["code"] == "bad_args" and j["error"]["field"] == "foo")
    st, j = r("POST", "/api/v1/tools/call", {"name": "set_volume", "args": {"level": 101}}); step("整数越界", st, j, 400, lambda j: j["error"]["field"] == "level")
    st, j = r("POST", "/api/v1/tools/call", {"name": "set_volume", "args": {"level": "40"}}); step("类型不对", st, j, 400, lambda j: j["error"]["field"] == "level")
    st, j = r("POST", "/api/v1/tools/call", {"name": "alarm_add", "args": {"time": "25:00"}}); step("枚举 / 格式不对", st, j, 400, lambda j: j["error"]["field"] == "time")
    st, j = r("POST", "/api/v1/tools/call", {"name": "set_volume", "args": {"level": 37}}); step("工具改音量", st, j, 200, lambda j: j["ok"] is True and j["result"]["ok"] is True)
    st, j = r("GET", "/api/v1/settings/display"); step("音量已同步到设置", st, j, 200, lambda j: j["values"]["volume"] == 37)
    st, j = r("POST", "/api/v1/tools/call", {"name": "note_add", "args": {"text": "工具便签\n第二行"}}); step("工具新建便签", st, j, 200, lambda j: j["ok"] is True and j["result"]["id"] is not None)
    nid = str(((j or {}).get("result") or {}).get("id"))
    st, j = r("GET", f"/api/v1/notes/{nid}"); step("便签已写入", st, j, 200, lambda j: j["text"].startswith("工具便签"))
    st, j = r("GET", f"/api/v1/events?since={seq0}"); step("tool.called 事件", st, j, 200, lambda j: any(e["type"] == "tool.called" and e["data"]["name"] == "note_add" and e["data"]["by"] == "app" and e["data"]["ok"] is True for e in j["events"]))
    st, j = r("POST", "/api/v1/tools/call", {"name": "note_delete", "args": {"id": nid}})
    step("删除工具：等机身确认", st, j, 202, lambda j: j["ok"] is False and j["status"] == "awaiting_confirm" and j["task"]["kind"] == "tool" and j["task"]["state"] == "awaiting_confirm")
    t1 = ((j or {}).get("task") or {}).get("id")
    st, j = r("POST", "/api/v1/tools/call", {"name": "note_delete", "args": {"id": nid}}); step("确认进行中再调 409", st, j, 409, E("busy"))
    st, j = req("GET", "/__mock/confirm?yes=0", token=False); step("机身取消工具", st, j, 200, lambda j: j["task"] == t1)
    wait(lambda: req("GET", f"/api/v1/tasks/{t1}")[1]["task"]["state"] != "awaiting_confirm")
    st, j = r("GET", f"/api/v1/tasks/{t1}"); step("工具任务 cancelled", st, j, 200, lambda j: j["task"]["state"] == "cancelled")
    st, j = r("GET", f"/api/v1/notes/{nid}"); step("取消后便签仍在", st, j, 200)
    st, j = r("POST", "/api/v1/tools/call", {"name": "note_delete", "args": {"id": nid}}); t2 = ((j or {}).get("task") or {}).get("id"); step("再次删除", st, j, 202)
    st, j = req("GET", "/__mock/confirm?yes=1", token=False); step("机身确认工具", st, j, 200, lambda j: j["task"] == t2)
    wait(lambda: req("GET", f"/api/v1/tasks/{t2}")[1]["task"]["state"] not in ("awaiting_confirm", "running"))
    st, j = r("GET", f"/api/v1/tasks/{t2}"); step("工具任务 succeeded", st, j, 200, lambda j: j["task"]["state"] == "succeeded")
    st, j = r("GET", f"/api/v1/notes/{nid}"); step("确认后便签已删", st, j, 404, E("not_found"))
    # §3 温湿度
    st, j = r("GET", "/api/v1/env"); step("env", st, j, 200, lambda j: isinstance(j["present"], bool) and j["state"] in ("ok", "missing", "warming", "unknown"))
    st, j = r("GET", "/api/v1/env/history?hours=0"); step("env/history hours=0", st, j, 400, lambda j: j["error"]["field"] == "hours")
    st, j = r("GET", "/api/v1/env/history?hours=25"); step("env/history hours=25", st, j, 400, E("bad_value"))
    st, j = r("GET", "/api/v1/env/history?hours=2"); step("env/history", st, j, 200, lambda j: j["interval"] == 600 and isinstance(j["items"], list) and all(len(x) == 3 for x in j["items"]))
    # §5 气泡
    for nm, body, fld in (("换行", {"text": "a\nb"}, "text"), ("空", {"text": ""}, "text"), ("超长", {"text": "字" * 61}, "text"), ("ttl 3", {"text": "hi", "ttl": 3}, "ttl"),
                          ("ttl 小数", {"text": "hi", "ttl": 8.5}, "ttl"), ("important 非布尔", {"text": "hi", "important": 1}, "important"), ("action 页面不存在", {"text": "hi", "action": {"page": "nope"}}, "action")):
        st, j = r("POST", "/api/v1/bubbles", body); step(f"气泡 {nm}", st, j, 400, lambda j, f=fld: j["error"]["code"] == "bad_value" and j["error"]["field"] == f)
    st, j = r("POST", "/api/v1/bubbles", {"text": "快递到楼下了", "ttl": 8, "action": {"page": "notes"}})
    step("气泡发送", st, j, 200, lambda j: isinstance(j["id"], str) and isinstance(j["shown"], bool) and isinstance(j["queued"], bool) and j["reason"] in (None, "disabled", "source_off", "rate", "quiet", "busy"))
    st, j = r("GET", "/api/v1/bubbles"); step("气泡列表", st, j, 200, lambda j: {"current", "queue", "recent"} <= set(j) and isinstance(j["recent"], list))
    st, j = r("DELETE", "/api/v1/bubbles/bzzzzzzz"); step("收起已结束的气泡 404", st, j, 404, E("not_found"))
    st, j = r("PUT", "/api/v1/bubbles"); step("气泡方法不对 405", st, j, 405, E("method_not_allowed"))
    st, j = r("PATCH", "/api/v1/settings/bubble", {"enabled": False}); step("关气泡总开关", st, j, 200)
    st, j = r("POST", "/api/v1/bubbles", {"text": "关了就不显示"}); step("总开关关：reason disabled", st, j, 200, lambda j: j["shown"] is False and j["reason"] == "disabled")
    st, j = r("PATCH", "/api/v1/settings/bubble", {"enabled": True}); step("开气泡总开关", st, j, 200)
    # §4 供应商（Key 只回掩码）
    KEY = "sk-test-conformance-zhipu-7f3a"
    st, j = r("GET", "/api/v1/providers"); step("providers 预设", st, j, 200, lambda j: {p["id"] for p in j["presets"]["llm"]} == set(spec.AI_PRESETS + spec.AI_PRESETS12) and len(j["presets"]["llm"]) == 11
         and [p["id"] for p in j["presets"]["asr"]] == SPEECH_IDS and j["llm"]["active"] == "")
    st, j = r("PUT", "/api/v1/providers/llm/nope", {"model": "m"}); step("LLM 未知预设 404", st, j, 404, E("not_found"))
    st, j = r("PUT", "/api/v1/providers/xyz/abc", {"model": "m"}); step("未知类别 404", st, j, 404, E("not_found"))
    st, j = r("PUT", "/api/v1/providers/llm/custom", {"model": "m"}); step("custom 缺 baseUrl（1.2）", st, j, 400, lambda j: j["error"]["field"] == "baseUrl")
    st, j = r("PUT", "/api/v1/providers/llm/zhipu", {"tools": "maybe"}); step("tools 取值非法", st, j, 400, lambda j: j["error"]["field"] == "tools")
    st, j = r("PUT", "/api/v1/providers/llm/zhipu", {"key": {"alg": "ks1", "n": "AAAAAAAAAAAAAAAA", "c": "AA==", "t": "AAAAAAAAAAAAAAAAAAAAAA=="}}); step("Key 解密失败（1.2）", st, j, 400, lambda j: j["error"]["field"] == "key")
    st, j = r("PUT", "/api/v1/providers/llm/zhipu", {"key": ks1.seal(SEAL, KEY), "tools": "on"})
    step("保存智谱（新预设）", st, j, 200, lambda j: j["llm"]["active"] == "zhipu" and any(x["id"] == "zhipu" and x["hasKey"] and x["ready"] and x["keyMask"] == KEY[:3] + "…" + KEY[-4:] and x["tools"] == "on" and x["kind"] == "openai" for x in j["llm"]["items"]) and KEY not in json.dumps(j))
    st, j = req("GET", "/api/v1/ai"); step("旧客户端 /ai：新预设报 custom + providerV12", st, j, 200, lambda j: j["provider"] == "custom" and j["providerV12"] == "zhipu" and all(p["preset"] in spec.AI_PRESETS for p in j["providers"]))
    st, j = req("GET", "/api/v1/settings/ai"); step("旧客户端 ai.provider 报 custom", st, j, 200, lambda j: j["values"]["provider"] == "custom")
    st, j = r("GET", "/api/v1/settings/ai"); step("1.2 ai.provider 真实 id", st, j, 200, lambda j: j["values"]["provider"] == "zhipu")
    st, j = r("PATCH", "/api/v1/providers", {"llm": "zhipu"}); step("切换 LLM", st, j, 200, lambda j: j["llm"]["active"] == "zhipu")
    st, j = r("PATCH", "/api/v1/providers", {"llm": "gemini"}); step("切到未保存的 LLM 409", st, j, 409, lambda j: j["error"]["code"] == "not_configured" and j["error"]["field"] == "llm")
    st, j = r("PATCH", "/api/v1/providers", {"foo": "x"}); step("providers 未知字段", st, j, 400, lambda j: j["error"]["code"] == "unknown_field" and j["error"]["field"] == "foo")
    st, j = r("PUT", "/api/v1/providers/asr/openai", {"appId": "a1"}); step("ASR openai 不能填 appId", st, j, 400, lambda j: j["error"]["code"] == "unsupported" if DS_ONLY else j["error"]["field"] == "appId")
    st, j = r("PUT", "/api/v1/providers/asr/volc", {"baseUrl": "https://x.example"}); step("ASR volc 不能改地址", st, j, 400, lambda j: j["error"]["code"] == "unsupported" if DS_ONLY else j["error"]["field"] == "baseUrl")
    st, j = r("PUT", "/api/v1/providers/tts/nope", {"model": "m"}); step("TTS 未知供应商 404", st, j, 404, E("not_found"))
    st, j = r("PUT", "/api/v1/providers/asr/volc", {"appId": "app-1"}); step("保存火山 ASR（无 Key）", st, j, 400 if DS_ONLY else 200, lambda j: j["error"]["code"] == "unsupported" if DS_ONLY else any(x["id"] == "volc" and x["appId"] == "app-1" and x["hasKey"] is False and x["ready"] is False for x in j["asr"]["items"]))
    st, j = r("PATCH", "/api/v1/providers", {"asr": "volc"}); step("切到没 Key 的 ASR 409", st, j, 409, lambda j: j["error"]["code"] == "not_configured" and j["error"]["field"] == "asr")
    st, j = r("DELETE", "/api/v1/providers/asr/volc"); step("删除火山 ASR", st, j, 404 if DS_ONLY else 200, lambda j: j["error"]["code"] == "not_found" if DS_ONLY else all(x["id"] != "volc" for x in j["asr"]["items"]))
    st, j = r("DELETE", "/api/v1/providers/asr/volc"); step("重复删除 404", st, j, 404, E("not_found"))
    st, j = r("POST", "/api/v1/providers/test", {"kind": "video"}); step("测试连接 kind 非法", st, j, 400, lambda j: j["error"]["field"] == "kind")
    st, j = r("GET", "/api/v1/providers"); step("任何视图都不含 Key 明文", st, j, 200, lambda j: KEY not in json.dumps(j))
    st, j = r("DELETE", "/api/v1/providers/llm/zhipu"); step("删除智谱", st, j, 200, lambda j: j["llm"]["active"] == "" and all(x["id"] != "zhipu" for x in j["llm"]["items"]))
    st, j = r("DELETE", "/api/v1/providers/llm/zhipu"); step("重复删除 LLM 404", st, j, 404, E("not_found"))
    st, j = r("GET", f"/api/v1/events?since={seq0}"); step("providers.changed 事件不含 Key", st, j, 200, lambda j: any(e["type"] == "providers.changed" and e["data"]["kind"] == "llm" for e in j["events"]) and KEY not in json.dumps(j))
    # 诊断 / OTA 更新源
    st, j = r("GET", "/api/v1/diag"); step("diag（脱敏）", st, j, 200, lambda j: isinstance(j, dict) and KEY not in json.dumps(j) and TOK not in json.dumps(j))
    st, j = r("GET", "/api/v1/ota/source"); step("OTA 更新源", st, j, 200, lambda j: j["url"].startswith("https://") and isinstance(j["isDefault"], bool))
    st, j = r("PUT", "/api/v1/ota/source", {"url": "http://example.com/m.json"}); step("OTA 更新源必须 https", st, j, 400, lambda j: j["error"]["code"] == "bad_value" and j["error"]["field"] == "url")

V13H = {"X-Kobi-Proto": "1.3"}
def v13():
    """协议 v1.3（CHANGES-r4.3.md）：版本与能力、power 组与新字段可见性、/power、/kobi/mood、/persona/preview、/chats、/coredump 扩展"""
    def r(m, p, body=None, headers=None): return req(m, p, body, headers={**V13H, **(headers or {})})
    # §1 能力
    st, j = r("GET", "/api/v1/capabilities")
    step("1.3 capabilities features", st, j, 200, lambda j: all(j["features"].get(k) is True for k in ("power", "persona", "chats", "chatSummary", "mood")) and isinstance(j["features"].get("coredumpUpload"), bool))
    step("1.3 capabilities limits", st, j, 200, lambda j: {k: j["limits"].get(k) for k in ("chatSessions", "chatMessagesPerSession", "chatBytes", "chatSearchMax", "summaryMaxChars")} == {"chatSessions": 24, "chatMessagesPerSession": 60, "chatBytes": 1572864, "chatSearchMax": 50, "summaryMaxChars": 400})
    step("1.3 capabilities 新枚举", st, j, 200, lambda j: j["enums"]["power.dimAfterMin"] == [0, 1, 2, 5, 10] and j["enums"]["power.nightWakeSec"] == [15, 30, 60] and j["enums"]["kobi.speechStyle"] == ["natural", "brief", "playful", "formal", "classical"] and j["enums"]["kobi.moodLevel"] == ["low", "normal", "high"])
    st, j = req("GET", "/api/v1/capabilities", headers=V12H)
    step("1.2 客户端 capabilities 不含 1.3", st, j, 200, lambda j: "power" not in j["features"] and "chats" not in j["features"] and "chatSessions" not in j["limits"] and "power.dimAfterMin" not in j["enums"])
    # §2/§3/§5/§6 设置
    d13 = spec.default_settings(3)
    st, j = r("GET", "/api/v1/settings")
    step("1.3 settings power 组与新字段默认值", st, j, 200, lambda j: set(j["settings"]) == set(spec.groups(3)) and j["settings"]["power"] == d13["power"]
         and all(j["settings"]["kobi"][k] == d13["kobi"][k] for k in ("callUser", "speechStyle", "emoji", "mood", "moodLevel"))
         and j["settings"]["bubble"]["srcMood"] is True and j["settings"]["ai"]["autoSummary"] is True and j["settings"]["ai"]["memoryTopK"] == 6 and j["settings"]["memory"]["saveChats"] is True)
    st, j = req("GET", "/api/v1/settings", headers=V12H)
    step("1.2 客户端 settings 不含 1.3", st, j, 200, lambda j: "power" not in j["settings"] and "callUser" not in j["settings"]["kobi"] and "srcMood" not in j["settings"]["bubble"] and "autoSummary" not in j["settings"]["ai"] and "saveChats" not in j["settings"]["memory"])
    st, j = req("PATCH", "/api/v1/settings", {"power": {"nightMode": True}}, headers=V12H); step("1.2 客户端 PATCH power → unknown_field", st, j, 400, E("unknown_field"))
    st, j = req("PATCH", "/api/v1/settings/kobi", {"callUser": "皇上"}, headers=V12H); step("1.2 客户端 PATCH kobi.callUser → unknown_field", st, j, 400, E("unknown_field"))
    st, j = r("PATCH", "/api/v1/settings/power", {"dimAfterMin": 3}); step("power.dimAfterMin 非法档", st, j, 400, lambda j: j["error"]["code"] == "bad_value" and j["error"]["field"] == "power.dimAfterMin")
    st, j = r("PATCH", "/api/v1/settings/power", {"nightLevel": 11}); step("power.nightLevel 上限 10", st, j, 400, lambda j: j["error"]["field"] == "power.nightLevel")
    st, j = r("PATCH", "/api/v1/settings/power", {"dimAfterMin": 5, "nightWakeSec": 60}); step("power 合法", st, j, 200, lambda j: j["values"]["dimAfterMin"] == 5 and j["values"]["nightWakeSec"] == 60)
    st, j = r("PATCH", "/api/v1/settings/kobi", {"callUser": "皇{上"}); step("kobi.callUser 花括号", st, j, 400, lambda j: j["error"]["code"] == "bad_value" and j["error"]["field"] == "kobi.callUser")
    st, j = r("PATCH", "/api/v1/settings/kobi", {"callUser": "一二三四五六七八九十十一十二"}); step("kobi.callUser 超 12 字", st, j, 400, lambda j: j["error"]["field"] == "kobi.callUser")
    st, j = r("PATCH", "/api/v1/settings/kobi", {"speechStyle": "pirate"}); step("kobi.speechStyle 非法", st, j, 400, lambda j: j["error"]["field"] == "kobi.speechStyle")
    st, j = r("PATCH", "/api/v1/settings/kobi", {"callUser": " 皇上 ", "speechStyle": "classical"}); step("称呼去首尾空格 + 古风", st, j, 200, lambda j: j["values"]["callUser"] == "皇上" and j["values"]["speechStyle"] == "classical")
    st, j = r("PATCH", "/api/v1/settings/ai", {"memoryTopK": 13}); step("ai.memoryTopK 上限 12", st, j, 400, lambda j: j["error"]["field"] == "ai.memoryTopK")
    # 只读状态
    st, j = r("GET", "/api/v1/power"); step("GET /power", st, j, 200, lambda j: j["state"] in ("active", "dim", "off", "night", "night_wake", "ring") and isinstance(j["backlight"], (int, float)) and isinstance(j["nightWindow"], bool))
    st, j = r("POST", "/api/v1/power"); step("POST /power 405", st, j, 405, E("method_not_allowed"))
    st, j = r("GET", "/api/v1/kobi/mood"); step("GET /kobi/mood", st, j, 200, lambda j: isinstance(j["enabled"], bool) and j["state"] in ("calm", "happy", "curious", "bored", "sleepy", "sleeping", "shy"))
    st, j = r("GET", "/api/v1/persona/preview"); step("人设预览含称呼与古风", st, j, 200, lambda j: "「皇上」" in j["text"] and "宫廷" in j["text"] and j["chars"] == len(j["text"]) and "sk-" not in j["text"])
    # §4 对话记录（新设备：空）
    seq0 = req("GET", "/api/v1/events?since=0", headers=V13H)[1]["seq"]
    st, j = r("GET", "/api/v1/chats"); step("chats 列表（空）", st, j, 200, lambda j: j["items"] == [] and j["next"] is None and isinstance(j["rev"], int) and j["usage"]["sessions"] == 0)
    st, j = r("GET", "/api/v1/chats?limit=0"); step("chats limit 0", st, j, 400, lambda j: j["error"]["code"] == "bad_value" and j["error"]["field"] == "limit")
    st, j = r("GET", "/api/v1/chats?limit=51"); step("chats limit 51", st, j, 400, lambda j: j["error"]["field"] == "limit")
    st, j = r("GET", "/api/v1/chats?cursor=zz"); step("chats 坏游标", st, j, 400, lambda j: j["error"]["code"] == "bad_cursor" and j["error"]["field"] == "cursor")
    st, j = r("GET", "/api/v1/chats/999"); step("chats 不存在 404", st, j, 404, E("not_found"))
    st, j = r("GET", "/api/v1/chats/abc"); step("chats 非数字 id 404", st, j, 404, E("not_found"))
    st, j = r("GET", "/api/v1/chats/999/messages"); step("消息：会话不存在 404", st, j, 404, E("not_found"))
    st, j = r("DELETE", "/api/v1/chats/999"); step("删除不存在的会话 404", st, j, 404, E("not_found"))
    st, j = r("GET", "/api/v1/chats/search"); step("搜索缺 q", st, j, 400, lambda j: j["error"]["field"] == "q")
    st, j = r("GET", "/api/v1/chats/search?q=" + "%E5%95%8A" * 33); step("搜索 q 超 32 字", st, j, 400, lambda j: j["error"]["field"] == "q")
    st, j = r("GET", "/api/v1/chats/search?q=%E4%BD%A0%E5%A5%BD"); step("搜索（无结果）", st, j, 200, lambda j: j["items"] == [] and j["truncated"] is False)
    st, j = r("GET", "/api/v1/chats/search?q=a&limit=51"); step("搜索 limit 51", st, j, 400, lambda j: j["error"]["field"] == "limit")
    st, b, hd = req("GET", "/api/v1/chats/export", headers=V13H, raw=True); jj = json.loads(b) if st == 200 else None
    step("导出全部（空）", st, jj, 200, lambda j: j["chats"] == [] and j["fw"] == EXPECTED_FW and "kobi-chats.json" in hd.get("Content-Disposition", ""))
    st, j = r("POST", "/api/v1/chats"); step("POST /chats 405", st, j, 405, E("method_not_allowed"))
    st, j = r("DELETE", "/api/v1/chats"); step("清空缺确认头", st, j, 400, lambda j: j["error"]["code"] == "bad_value" and j["error"]["field"] == "X-Kobi-Confirm")
    st, j = r("DELETE", "/api/v1/chats", headers={"X-Kobi-Confirm": "clear-all"}); step("清空", st, j, 204)
    st, j = r("GET", f"/api/v1/events?since={seq0}"); step("chats.changed cleared 事件", st, j, 200, lambda j: any(e["type"] == "chats.changed" and e["data"]["op"] == "cleared" and e["data"]["id"] is None for e in j["events"]))
    # §7 崩溃转储（三份实现都没有转储）
    st, j = r("GET", "/api/v1/coredump"); step("1.3 coredump state=none", st, j, 200, lambda j: j["present"] is False and j["state"] == "none")
    st, j = req("GET", "/api/v1/coredump", headers=V12H); step("1.2 客户端 coredump 只有 present", st, j, 200, lambda j: j["present"] is False and "state" not in j)
    st, j = r("GET", "/api/v1/coredump/file"); step("没有转储 → 404", st, j, 404, E("not_found"))
    st, j = r("GET", "/api/v1/coredump/nope"); step("coredump 未知子路径 404", st, j, 404, E("not_found"))
    # 收尾：设置复原，不影响后面的用例
    st, j = r("PATCH", "/api/v1/settings", {"power": {"dimAfterMin": 0, "nightWakeSec": 30}, "kobi": {"callUser": "", "speechStyle": "natural"}}); step("1.3 设置复原", st, j, 200)

def main():
    global TOK, SEAL
    st, j = req("GET", "/api/v1/hello", token=False); step("hello", st, j, 200, lambda j: j["proto"] == 1 and j["fw"])
    BOOT = j.get("boot")
    # v1.1 版本协商（CHANGES-r4.1 §0）：首次设置（没有已配对手机）时配对窗口不限时
    step("hello v1.1/1.2/1.3 字段", st, j, 200, lambda j: j["protoMinor"] == 3 and j["fw"] == EXPECTED_FW and len(j["boot"]) == 8 and int(j["boot"], 16) >= 0 and j["deviceId"] == j["sn"]
         and j["pairWindow"]["open"] is True and j["pairWindow"]["expiresIn"] is None and "lastReset" in j)
    st, j = req("GET", "/api/v1/settings", token=False); step("无令牌 401", st, j, 401, E("unauthorized"))
    st, j = req("GET", "/api/v1/settings", token=False, headers={"Authorization": "Bearer nope"}); step("错令牌 401", st, j, 401, E("unauthorized"))
    # 配对
    cid = "conformance-" + os.urandom(3).hex()
    st, j = req("POST", "/api/v1/pair/start", {"clientId": "x"}, token=False); step("pair/start 坏 clientId", st, j, 400, E("bad_value"))
    st, j = req("POST", "/api/v1/pair/start", {"clientId": cid, "clientName": "测试机"}, token=False)
    if st == 429: time.sleep(10.5); st, j = req("POST", "/api/v1/pair/start", {"clientId": cid, "clientName": "测试机"}, token=False)
    step("pair/start", st, j, 200, lambda j: len(base64.b64decode(j["nonce"])) == 16 and j["expiresIn"] == 120)
    nonce = base64.b64decode(j["nonce"])
    code = req("GET", "/__mock/code", token=False)[1]["code"]
    wrong = f"{(int(code) + 1) % 1000000:06d}"
    st, j = req("POST", "/api/v1/pair/finish", {"clientId": cid, "proof": ks1.pair_proof(ks1.pair_key(wrong, nonce), cid)}, token=False); step("pair/finish 错码", st, j, 401, E("bad_code"))
    K = ks1.pair_key(code, nonce)
    st, j = req("POST", "/api/v1/pair/finish", {"clientId": cid, "proof": ks1.pair_proof(K, cid)}, token=False)
    j = step("pair/finish", st, j, 200, lambda j: ks1.unseal(K, j["sealed"]) is not None)
    inner = json.loads(ks1.unseal(K, j["sealed"])); TOK = inner["token"]; SEAL = base64.b64decode(inner["sealKey"])
    st, j = req("POST", "/api/v1/pair/finish", {"clientId": cid, "proof": ks1.pair_proof(K, cid)}, token=False); step("pair/finish 重复", st, j, 404, E("not_found"))
    st, j = req("GET", "/api/v1/clients"); step("clients", st, j, 200, lambda j: any(c["clientId"] == cid and c["current"] for c in j["items"]))
    v11_pairing(cid)
    # 信息
    for p in ("info", "status", "capabilities"):
        st, j = req("GET", "/api/v1/" + p); step(p, st, j, 200)
    st, caps = req("GET", "/api/v1/capabilities")
    def enums_ok(c):
        bad = [f"{g}.{k}" for g, fs in spec.S.items() for k, t, cc, d, _ in fs if (t == "enum" or (t == "int" and isinstance(cc, list))) and c["enums"].get(f"{g}.{k}") != (["pipeline"] if DS_ONLY and (g,k)==("voice","mode") else cc)]
        if bad: print("    枚举不同：", [(b, c["enums"].get(b)) for b in bad])
        return not bad
    step("capabilities 枚举对齐 spec", 200, caps, 200, enums_ok)
    st, j = req("GET", "/api/v1/status"); step("status 字段", st, j, 200, lambda j: {"online", "battery", "conn", "expression", "screen", "voice", "time"} <= set(j))
    # 设置：默认值与 spec 一致
    st, j = req("POST", "/api/v1/settings/reset", {"groups": [g for g in spec.S if g != "ai"]}); step("settings/reset", st, j, 200)
    st, s0 = req("GET", "/api/v1/settings")
    dflt = spec.default_settings()
    def same_defaults(j):
        bad = [f"{g}.{k}" for g in spec.S for k in dflt[g] if g != "ai" and not (g == "device" and k == "name") and j["settings"][g][k] != dflt[g][k]]
        if bad: print("    默认值不同：", bad)
        return not bad and set(j["settings"]) == set(spec.S) and all(set(j["settings"][g]) == set(dflt[g]) for g in spec.S)
    step("settings 默认值/键集合", st, s0, 200, same_defaults)
    rev0 = s0["rev"]
    st, j = req("GET", "/api/v1/events?since=0"); seq0 = j["seq"]
    st, j = req("PATCH", "/api/v1/settings", {"display": {"brightness": 55, "theme": "dark"}, "kobi": {"deco": 3}}); step("PATCH settings", st, j, 200, lambda j: j["rev"] > rev0 and j["settings"]["display"]["brightness"] == 55 and j["settings"]["kobi"]["deco"] == 3)
    st, j = req("GET", f"/api/v1/events?since={seq0}"); step("settings.changed 事件", st, j, 200, lambda j: any(e["type"] == "settings.changed" and e["data"]["changes"].get("display", {}).get("brightness") == 55 for e in j["events"]))
    # 逐字段：合法边界、非法值
    for g, fs in spec.S.items():
        for k, t, c, d, _ in fs:
            if g == "ai" and k == "provider": continue
            if DS_ONLY and (g,k)==("voice","mode"): c = ["pipeline"]
            good = bad = None
            if t == "bool": good, bad = (not d), 1
            elif t == "int" and isinstance(c, tuple): good, bad = c[1], c[1] + 1
            elif t == "int": good, bad = c[-1], 7777
            elif t == "enum": good, bad = c[-1], "__nope__"
            elif t == "str": good, bad = "x" * c[1], "x" * (c[1] + 1)
            elif t == "time": good, bad = "06:45", "24:00"
            elif t == "obj" and c == "city": good, bad = {"name": "杭州", "lat": 30.2936, "lon": 120.1614}, {"name": "x", "lat": 91, "lon": 0}
            elif t == "obj": good, bad = {c[0]: True}, {"nope": True}
            st, j = req("PATCH", f"/api/v1/settings/{g}", {k: good}); step(f"{g}.{k} 合法", st, j, 200, lambda j: j["values"][k] == good or (t == "obj" and all(j["values"][k][x] == good[x] for x in good)))
            st, j = req("PATCH", f"/api/v1/settings/{g}", {k: bad}); step(f"{g}.{k} 非法", st, j, 400, lambda j: j["error"]["code"] == ("unsupported" if DS_ONLY and (g,k)==("voice","mode") else "bad_value") and j["error"]["field"] == f"{g}.{k}")
    st, j = req("PATCH", "/api/v1/settings/display", {"brightness": 7}); step("brightness 下限 7 拒绝", st, j, 400, E("bad_value"))
    st, j = req("PATCH", "/api/v1/settings/display", {"theme": "auto"}); step("theme auto 不支持", st, j, 400, E("unsupported"))
    st, j = req("PATCH", "/api/v1/settings/clock", {"face": "analog"}); step("指针表盘不支持", st, j, 400, E("unsupported"))
    st, j = req("PATCH", "/api/v1/settings/display", {"nope": 1}); step("未知键", st, j, 400, E("unknown_field"))
    st, j = req("PATCH", "/api/v1/settings", {"nope": {}}); step("未知组", st, j, 400, E("unknown_field"))
    st, j = req("PATCH", "/api/v1/settings/display", {"brightness": 40, "volume": 999}); step("全有或全无：整体拒绝", st, j, 400)
    st, j = req("GET", "/api/v1/settings/display"); step("全有或全无：亮度未改", st, j, 200, lambda j: j["values"]["brightness"] != 40)
    st, j = req("PATCH", "/api/v1/settings/ai", {"provider": "deepseek"}); step("ai.provider 未保存的服务商", st, j, 400, E("bad_value"))
    st, j = req("PATCH", "/api/v1/settings", b"{oops", headers={"Content-Type": "application/json"}); step("坏 JSON", st, j, 400, E("bad_json"))
    st, j = req("GET", "/api/v1/settings/nope"); step("未知组 GET 404", st, j, 404, E("not_found"))
    st, j = req("POST", "/api/v1/settings"); step("方法不对 405", st, j, 405, E("method_not_allowed"))
    st, j = req("GET", "/api/v1/nope"); step("未知路径 404", st, j, 404, E("not_found"))
    # AI
    st, j = req("POST", "/api/v1/ai/test", {"target": "chat"}); step("ai/test 未配置", st, j, 409, E("not_configured"))
    st, j = req("POST", "/api/v1/dreams/generate"); step("白日梦未配置不生成", st, j, 409, E("not_configured"))
    st, j = req("POST", "/api/v1/memory/extract"); step("提炼未配置", st, j, 409, E("not_configured"))
    st, j = req("PUT", "/api/v1/ai/providers/deepseek", {"model": "deepseek-chat", "key": {"alg": "ks1", "n": "AAAAAAAAAAAAAAAA", "c": "AA==", "t": "AAAAAAAAAAAAAAAAAAAAAA=="}}); step("Key 解密失败", st, j, 400, lambda j: j["error"]["field"] == "key")
    st, j = req("PUT", "/api/v1/ai/providers/deepseek", {"model": "deepseek-chat", "key": ks1.seal(SEAL, "sk-test-conformance-0001")})
    step("保存 DeepSeek", st, j, 200, lambda j: j["provider"] == "deepseek" and j["providers"][0]["hasKey"] and "key" not in json.dumps(j["providers"]) and "sk-test" not in json.dumps(j))
    st, j = req("GET", "/api/v1/ai"); step("GET ai 不回 Key", st, j, 200, lambda j: "sk-test" not in json.dumps(j) and j["voiceReady"] is DS_ONLY)
    st, j = req("PUT", "/api/v1/ai/providers/custom", {"model": "m"}); step("custom 缺 baseUrl", st, j, 400, lambda j: j["error"]["field"] == "baseUrl")
    st, j = req("PUT", "/api/v1/ai/providers/nope", {"model": "m"}); step("未知预设 404", st, j, 404)
    st, j = req("GET", "/api/v1/settings/ai"); step("ai.provider 自动设为默认", st, j, 200, lambda j: j["values"]["provider"] == "deepseek")
    st, j = req("DELETE", "/api/v1/ai/providers/deepseek"); step("删除服务商", st, j, 200, lambda j: j["provider"] == "")
    # 闹钟
    st, j = req("POST", "/api/v1/alarms", {"time": "25:00"}); step("闹钟非法时间", st, j, 400, lambda j: j["error"]["field"] == "time")
    st, j = req("POST", "/api/v1/alarms", {"time": "07:30", "repeat": "custom", "days": []}); step("custom 空 days", st, j, 400, lambda j: j["error"]["field"] == "days")
    st, a = req("POST", "/api/v1/alarms", {"time": "07:30", "label": "起床", "repeat": "wd"}); step("新建闹钟", st, a, 201, lambda j: j["days"] == [1, 2, 3, 4, 5] and j["enabled"] and j["ver"] == 1 and isinstance(j["nextAt"], int))
    st, j = req("PATCH", f"/api/v1/alarms/{a['id']}", {"enabled": False, "ver": 1}); step("PATCH 闹钟", st, j, 200, lambda j: j["ver"] == 2 and j["nextAt"] is None)
    st, j = req("PATCH", f"/api/v1/alarms/{a['id']}", {"label": "x", "ver": 1}); step("闹钟版本冲突", st, j, 409, lambda j: j["error"]["code"] == "conflict" and j["current"]["ver"] == 2)
    st, j = req("PATCH", f"/api/v1/alarms/{a['id']}?force=1", {"label": "x", "ver": 1}); step("force 覆盖", st, j, 200, lambda j: j["label"] == "x")
    st, j = req("PUT", f"/api/v1/alarms/{a['id']}", {"time": "08:00", "repeat": "custom", "days": [6, 0, 6]}); step("PUT 闹钟", st, j, 200, lambda j: j["days"] == [0, 6] and j["label"] == "")
    st, j = req("GET", "/api/v1/alarms"); step("闹钟列表", st, j, 200, lambda j: len(j["items"]) >= 1)
    rv = j["rev"]
    st, j = req("DELETE", f"/api/v1/alarms/{a['id']}"); step("删除闹钟", st, j, 200)
    st, j = req("GET", f"/api/v1/alarms?since={rv}"); step("since 增量含删除", st, j, 200, lambda j: a["id"] in j["deleted"])
    st, j = req("DELETE", f"/api/v1/alarms/{a['id']}"); step("删除不存在 404", st, j, 404)
    st, j = req("POST", "/api/v1/alarms/stop"); step("停止闹钟", st, j, 200)
    # 便签
    st, n = req("POST", "/api/v1/notes", {"text": "买菜\n鸡蛋 牛奶"}); step("新建便签(text)", st, n, 201, lambda j: j["title"] == "买菜" and j["blocks"][0]["v"] == "鸡蛋 牛奶" and j["text"] == "买菜\n鸡蛋 牛奶")
    st, j = req("POST", "/api/v1/notes", {"title": "清单", "blocks": [{"t": "check", "v": "电池", "c": True}]}); step("新建便签(blocks)", st, j, 201, lambda j: j["blocks"][0]["c"] is True)
    st, j = req("POST", "/api/v1/notes", {"text": ""}); step("空便签", st, j, 400)
    st, j = req("PATCH", f"/api/v1/notes/{n['id']}", {"pinned": True, "ver": n["ver"]}); step("置顶便签", st, j, 200, lambda j: j["pinned"] and j["ver"] == n["ver"] + 1)
    st, j = req("PUT", f"/api/v1/notes/{n['id']}", {"text": "冲突", "ver": n["ver"]}); step("便签冲突", st, j, 409, E("conflict"))
    st, j = req("GET", "/api/v1/notes"); step("便签列表置顶在前", st, j, 200, lambda j: j["items"][0]["id"] == n["id"])
    v11_notes()
    # 日程
    y = time.localtime().tm_year
    st, e = req("POST", "/api/v1/calendar", {"title": "体检", "date": f"{y}-12-20", "time": "09:00", "remind": 10, "repeat": "none"}); step("新建日程", st, e, 201, lambda j: j["remind"] == 10)
    st, j = req("POST", "/api/v1/calendar", {"title": "x", "date": f"{y + 20}-01-01", "time": "09:00"}); step("日程年份越界", st, j, 400, lambda j: j["error"]["field"] == "date")
    st, j = req("POST", "/api/v1/calendar", {"title": "x", "date": f"{y}-02-30", "time": "09:00"}); step("日程非法日期", st, j, 400, lambda j: j["error"]["field"] == "date")
    st, j = req("PATCH", f"/api/v1/calendar/{e['id']}", {"remind": 7}); step("日程 remind 非法", st, j, 400, lambda j: j["error"]["field"] == "remind")
    st, j = req("DELETE", f"/api/v1/calendar/{e['id']}?ver=99"); step("日程删除版本冲突", st, j, 409, E("conflict"))
    st, j = req("DELETE", f"/api/v1/calendar/{e['id']}?ver={e['ver']}"); step("删除日程", st, j, 200)
    # 星星与白日梦
    st, j = req("GET", "/api/v1/stars?status=pending"); step("星星列表", st, j, 200, lambda j: isinstance(j["items"], list))
    st, j = req("DELETE", "/api/v1/stars"); step("清空缺确认头", st, j, 400, E("bad_value"))
    st, j = req("DELETE", "/api/v1/stars", headers={"X-Kobi-Confirm": "clear-all"}); step("清空星星（旧客户端 428）", st, j, 428, E("confirm_required"))
    v11_confirm()
    st, j = req("GET", "/api/v1/stars/nope"); step("星星不存在", st, j, 404)
    st, j = req("GET", "/api/v1/dreams"); step("白日梦列表", st, j, 200)
    st, j = req("POST", "/api/v1/dreams/nope/star"); step("白日梦不存在", st, j, 404)
    # 通知
    st, j = req("PATCH", "/api/v1/settings/notify", {"forward": True, "dnd": False, "dndScheduled": False, "forwardApps": {"wechat": True, "qq": False}}); step("通知设置", st, j, 200)
    st, j = req("POST", "/api/v1/notify", {"app": "wechat", "title": "妈妈", "text": "晚饭回来吃吗"}); step("转发通知", st, j, 200, lambda j: j["shown"] is True)
    st, j = req("POST", "/api/v1/notify", {"app": "qq", "title": "群消息"}); step("未勾选应用", st, j, 200, lambda j: j["shown"] is False and j["reason"] == "app_off")
    req("PATCH", "/api/v1/settings/notify", {"dnd": True})
    st, j = req("POST", "/api/v1/notify", {"app": "wechat", "title": "x"}); step("勿扰不弹", st, j, 200, lambda j: j["reason"] == "dnd")
    req("PATCH", "/api/v1/settings/notify", {"dnd": False})
    st, j = req("POST", "/api/v1/notify", {"app": "wechat", "title": "x" * 41}); step("通知标题过长", st, j, 400)
    # Kobi
    st, j = req("POST", "/api/v1/kobi/emote", {"expr": "happy", "ms": 600}); step("远程表情", st, j, 200)
    st, j = req("POST", "/api/v1/kobi/emote", {"expr": "angry"}); step("未知表情", st, j, 400)
    st, j = req("POST", "/api/v1/kobi/preview", {"deco": 15}); step("节日装饰预览", st, j, 200)
    st, j = req("POST", "/api/v1/kobi/preview", {"deco": 16}); step("装饰预览越界", st, j, 400)
    # 天气、Wi-Fi
    st, j = req("GET", "/api/v1/weather"); step("天气", st, j, 200, lambda j: "city" in j and "fetchedAt" in j)
    st, j = req("GET", "/api/v1/wifi"); step("wifi", st, j, 200, lambda j: {"on", "current", "saved"} <= set(j))
    st, j = req("POST", "/api/v1/wifi/connect", {"ssid": "", "pass": None}); step("wifi 空 ssid", st, j, 400)
    st, j = req("POST", "/api/v1/wifi/connect", {"ssid": "X", "pass": {"alg": "ks1", "n": "AAAAAAAAAAAAAAAA", "c": "", "t": "AAAAAAAAAAAAAAAAAAAAAA=="}}); step("wifi 密码解密失败", st, j, 400, lambda j: j["error"]["field"] == "pass")
    st, j = req("GET", "/api/v1/wifi/prov/done"); step("配网收尾 GET", st, j, 405)
    st, j = req("POST", "/api/v1/wifi/prov/done", {}); step("配网收尾（无热点）", st, j, 200, lambda j: j["ok"] is True and j["apOpen"] is False)
    st, j = req("POST", "/api/v1/wifi/prov/done", token=False); step("配网收尾 未鉴权", st, j, 401)
    # 备份 / 恢复
    st, mf = req("GET", "/api/v1/backup"); step("备份清单", st, mf, 200, lambda j: any(f["name"] == "notes.json" for f in j["files"]) and not any("ai.json" == f["name"] for f in j["files"]))
    st, raw, hd = req("GET", "/api/v1/backup/files/notes.json?offset=0&len=65536", raw=True); step("下载 notes.json", st, None, 200)
    nb = next(f for f in mf["files"] if f["name"] == "notes.json")
    import zlib
    step("notes.json crc32", 200, None, 200, lambda _: zlib.crc32(raw) == nb["crc32"] and len(raw) == nb["size"])
    st, j = req("GET", "/api/v1/backup/files/ai.json"); step("ai.json 不可下载", st, j, 404)
    m2 = {"files": [{"name": "notes.json", "size": len(raw), "crc32": zlib.crc32(raw)}]}
    st, j = req("POST", "/api/v1/restore/begin", {"manifest": m2}); step("恢复 begin", st, j, 200, lambda j: j["chunkMax"] == 65536)
    st, j = req("PUT", "/api/v1/restore/files/notes.json?offset=5", raw[:10]); step("恢复乱序", st, j, 400)
    st, j = req("PUT", "/api/v1/restore/files/notes.json?offset=0", raw); step("恢复上传", st, j, 200)
    st, j = req("POST", "/api/v1/restore/commit"); step("恢复 commit", st, j, 202)
    st, j = req("GET", "/api/v1/notes"); step("恢复后便签仍在", st, j, 200, lambda j: any(x["id"] == n["id"] for x in j["items"]))
    v11_restore(raw)
    # 存储 / 自检 / 维护
    st, j = req("GET", "/api/v1/storage"); step("存储", st, j, 200, lambda j: j["total"] > 0 and j["used"] + j["free"] == j["total"])
    st, j = req("POST", "/api/v1/selftest"); step("自检开始", st, j, 202)
    step("自检完成", 200, None, 200, lambda _: wait(lambda: req("GET", "/api/v1/selftest")[1]["running"] is False, 20))
    st, j = req("POST", "/api/v1/factory-reset", {}); step("恢复出厂缺确认", st, j, 400)
    st, j = req("POST", "/api/v1/factory-reset", {"confirm": "factory-reset"}); step("恢复出厂（旧客户端 428）", st, j, 428, E("confirm_required"))
    st, j = req("POST", "/api/v1/factory-reset", {"confirm": "factory-reset"}, headers=V11)
    step("恢复出厂 1.1：等机身确认", st, j, 202, lambda j: j["resetting"] is False and j["task"]["kind"] == "factory_reset" and j["task"]["state"] == "awaiting_confirm")
    tid = (j or {}).get("task", {}).get("id")
    st, j = req("POST", "/api/v1/factory-reset", {"confirm": "factory-reset"}, headers=V11); step("恢复出厂重复请求 409", st, j, 409, E("busy"))
    st, j = req("GET", "/__mock/confirm?yes=0", token=False); step("机身取消", st, j, 200, lambda j: j["task"] == tid)
    st, j = req("GET", f"/api/v1/tasks/{tid}"); step("恢复出厂任务 cancelled", st, j, 200, lambda j: j["task"]["state"] == "cancelled")
    st, j = req("GET", "/api/v1/hello", token=False); step("取消后设备未重置", st, j, 200, lambda j: j["paired"] is True and j["lastReset"] is None)
    st, j = req("POST", "/api/v1/reboot", {"delayMs": 1}); step("重启参数越界", st, j, 400)
    # OTA 参数校验（不真正刷写）
    st, j = req("POST", "/api/v1/ota/begin", {"board": "other", "version": "r9", "size": 10, "sha256": "0" * 64, "sig": "A" * 20}); step("OTA 板型不符", st, j, 400)
    st, j = req("POST", "/api/v1/ota/begin", {"board": "esp32c5-touch-lcd-2.8", "version": "r1", "size": 10, "sha256": "0" * 64, "sig": "A" * 20}); step("OTA 旧版本", st, j, 400)
    st, j = req("PUT", "/api/v1/ota/chunk?offset=0", b"x"); step("OTA 未开始", st, j, 404)
    st, j = req("GET", "/api/v1/ota"); step("OTA 状态", st, j, 200, lambda j: j["state"] == "idle")
    meta = {"board": "esp32c5-touch-lcd-2.8", "version": "r99.0", "size": 10, "sha256": "0" * 64, "sig": "A" * 20}
    st, j = req("POST", "/api/v1/ota/begin", meta); step("OTA 旧客户端 428（验签前拒绝）", st, j, 428, E("confirm_required"))
    st, j = req("GET", "/api/v1/ota"); step("OTA 旧客户端未开始", st, j, 200, lambda j: j["state"] == "idle")
    # 413
    st, j = req("PATCH", "/api/v1/settings", b"x" * 524289, headers={"Content-Type": "application/json"}); step("请求体超限 413", st, j, 413, E("too_large"))
    # WebSocket
    def ws():
        u = BASE.split("//")[1]; host, port = (u.split(":") + ["80"])[:2]
        s = socket.create_connection((host, int(port)), timeout=5)
        key = base64.b64encode(os.urandom(16)).decode()
        s.sendall(f"GET /api/v1/ws?token={TOK} HTTP/1.1\r\nHost: {u}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n".encode())
        hdr = b""
        while b"\r\n\r\n" not in hdr: hdr += s.recv(1)
        assert b" 101 " in hdr.split(b"\r\n")[0], hdr
        def frame():
            h = s.recv(2); ln = h[1] & 0x7F
            if ln == 126: ln = struct.unpack(">H", s.recv(2))[0]
            d = b""
            while len(d) < ln: d += s.recv(ln - len(d))
            return json.loads(d)
        f0 = frame(); assert f0["type"] == "hello"
        req("PATCH", "/api/v1/settings/display", {"volume": 33})
        for _ in range(10):
            f = frame()
            if f["type"] == "settings.changed" and f["data"]["changes"].get("display", {}).get("volume") == 33:
                s.close(); return True
        return False
    try: okw = ws()
    except Exception as e: print("    ws:", e); okw = False
    step("WebSocket 推送", 200 if okw else 0, None, 200)
    v12()
    v13()
    # 收尾：解除配对
    st, j = req("DELETE", "/api/v1/pair"); step("解除配对", st, j, 200, lambda j: j.get("revoked") is True)
    st, j = req("GET", "/api/v1/settings"); step("解除后 401", st, j, 401)
    print(f"{len(LOG)} 项，失败 {len(FAIL)}")
    if "--dump" in sys.argv: json.dump(LOG, open(sys.argv[sys.argv.index("--dump") + 1], "w"), ensure_ascii=False, indent=0)
    sys.exit(1 if FAIL else 0)

if __name__ == "__main__":
    main()
