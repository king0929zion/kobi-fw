import json, spec
def cons(t, c):
    if t == "bool": return "true / false"
    if t == "int": return f"{c[0]}..{c[1]}" if isinstance(c, tuple) else " \\| ".join(map(str, c))
    if t == "enum": return " \\| ".join(f"`{x}`" if x else '`""`' for x in c)
    if t == "str": return f"长度 {c[0]}..{c[1]} 字"
    if t == "time": return "`HH:MM`"
    if t == "obj" and c == "city": return "`{name,lat,lon}`"
    if t == "obj": return "键 " + "/".join(c) + " → bool"
def md():
    out = ["### 5.3 设置字段（由 spec.py 生成）\n"]
    names = {"device":"设备","display":"显示与声音","kobi":"Kobi","clock":"时钟","ai":"AI","voice":"语音","memory":"记忆","notify":"通知与勿扰","sched":"日程与提醒","weather":"天气"}
    for g, fs in spec.S.items():
        out.append(f"\n#### `{g}` · {names[g]}\n\n| 键 | 类型 | 范围 | 默认 | 说明 |\n|---|---|---|---|---|")
        for k, t, c, d, desc in fs:
            out.append(f"| `{g}.{k}` | {t} | {cons(t,c)} | `{json.dumps(d, ensure_ascii=False)}` | {desc} |")
    return "\n".join(out) + "\n"
def openapi():
    def sch(t, c, d):
        if t == "bool": return {"type": "boolean", "default": d}
        if t == "int": return ({"type": "integer", "minimum": c[0], "maximum": c[1]} if isinstance(c, tuple) else {"type": "integer", "enum": c}) | {"default": d}
        if t == "enum": return {"type": "string", "enum": c, "default": d}
        if t == "str": return {"type": "string", "minLength": c[0], "maxLength": c[1], "default": d}
        if t == "time": return {"type": "string", "pattern": spec.TIME_RE, "default": d}
        if c == "city": return {"type": "object", "properties": {"name": {"type": "string", "maxLength": 24}, "lat": {"type": "number", "minimum": -90, "maximum": 90}, "lon": {"type": "number", "minimum": -180, "maximum": 180}}, "required": ["name", "lat", "lon"], "default": d}
        return {"type": "object", "properties": {k: {"type": "boolean"} for k in c}, "additionalProperties": False, "default": d}
    groups = {g: {"type": "object", "additionalProperties": False, "properties": {k: sch(t, c, d) | {"description": desc} for k, t, c, d, desc in fs}} for g, fs in spec.S.items()}
    err = {"type": "object", "properties": {"error": {"type": "object", "properties": {"code": {"type": "string"}, "message": {"type": "string"}, "field": {"type": "string"}}, "required": ["code"]}}}
    sealed = {"type": "object", "properties": {"alg": {"type": "string", "enum": ["ks1"]}, "n": {"type": "string"}, "c": {"type": "string"}, "t": {"type": "string"}}, "required": ["alg", "n", "c", "t"]}
    alarm = {"type": "object", "properties": {"id": {"type": "string"}, "time": {"type": "string", "pattern": spec.TIME_RE}, "label": {"type": "string", "maxLength": 20}, "repeat": {"type": "string", "enum": ["once", "daily", "wd", "we", "custom"]}, "days": {"type": "array", "items": {"type": "integer", "minimum": 0, "maximum": 6}}, "enabled": {"type": "boolean"}, "ver": {"type": "integer", "readOnly": True}, "nextAt": {"type": ["integer", "null"], "readOnly": True},
             "lastRing": {"readOnly": True, "description": "v1.1：最近一次到点结果（设备写入，不加 ver）", "oneOf": [{"type": "null"}, {"type": "object", "properties": {"at": {"type": "integer"}, "result": {"type": "string", "enum": ["ringing", "muted"]}}}]}}, "required": ["time"]}
    star = {"type": "object", "properties": {"id": {"type": "string"}, "createdAt": {"type": "integer"}, "happenedAt": {"type": "integer"}, "what": {"type": "string", "maxLength": 40}, "summary": {"type": "string", "maxLength": 80}, "funBit": {"type": ["string", "null"]}, "importance": {"type": "integer", "minimum": 1, "maximum": 3}, "sourceTitle": {"type": "string"}, "sourceChatId": {"type": ["string", "null"]}, "fromDreamId": {"type": ["string", "null"]}, "status": {"type": "string", "enum": ["pending", "kept"]}, "userEdited": {"type": "boolean"}, "ver": {"type": "integer"}}}
    dream = {"type": "object", "properties": {"id": {"type": "string"}, "createdAt": {"type": "integer"}, "title": {"type": "string", "maxLength": 16}, "body": {"type": "string", "maxLength": 400}, "inspiredBy": {"type": "string"}, "sourceChatIds": {"type": "array", "items": {"type": "string"}}, "favorite": {"type": "boolean"}, "starId": {"type": ["string", "null"]}, "mood": {"type": "string", "enum": ["calm", "happy", "curious", "sleepy", "shy"]}, "ver": {"type": "integer"}}}
    note = {"type": "object", "properties": {"id": {"type": "integer"}, "title": {"type": "string", "maxLength": 40}, "text": {"type": "string", "maxLength": 2000, "description": "纯文本入口：v1.1 超过 2000 字或切块超过 24 块 → 400 too_long（整条拒绝）"}, "blocks": {"type": "array", "maxItems": 24, "items": {"type": "object", "properties": {"t": {"type": "string", "enum": ["text", "check"]}, "v": {"type": "string", "maxLength": 500}, "c": {"type": "boolean"}, "cont": {"type": "boolean", "description": "v1.1：与前文直接相连（拼 text 时前面不加换行），只用于 text 块"}}}}, "pinned": {"type": "boolean"}, "ts": {"type": "integer"}, "ver": {"type": "integer"}}}
    cal = {"type": "object", "properties": {"id": {"type": "integer"}, "title": {"type": "string", "minLength": 1, "maxLength": 40}, "date": {"type": "string", "pattern": r"^\d{4}-\d{2}-\d{2}$"}, "time": {"type": "string", "pattern": spec.TIME_RE}, "remind": {"type": "integer", "enum": [-1, 0, 5, 10, 15, 30, 60]}, "repeat": {"type": "string", "enum": ["none", "daily", "weekly", "monthly"]}, "ver": {"type": "integer"},
           "lastRemind": {"readOnly": True, "description": "v1.1：最近一次提醒结果（设备写入，不加 ver）", "oneOf": [{"type": "null"}, {"type": "object", "properties": {"at": {"type": "integer"}, "result": {"type": "string", "enum": ["fired", "late", "missed"]}}}]}}, "required": ["title", "date", "time"]}
    R = lambda ref: {"$ref": f"#/components/schemas/{ref}"}
    J = lambda s: {"content": {"application/json": {"schema": s}}}
    ok = lambda s=None, code="200": {code: {"description": "OK", **(J(s) if s else {})}, "default": {"description": "错误", **J(R("Error"))}}
    def coll(name, schema, idtype="string"):
        lst = {"type": "object", "properties": {"rev": {"type": "integer"}, "items": {"type": "array", "items": R(schema)}, "deleted": {"type": "array"}, "full": {"type": "boolean"}}}
        p = {"in": "path", "name": "id", "required": True, "schema": {"type": idtype}}
        ver = [{"in": "query", "name": "ver", "schema": {"type": "integer"}}, {"in": "query", "name": "force", "schema": {"type": "integer", "enum": [0, 1]}}]
        return {f"/api/v1/{name}": {"get": {"parameters": [{"in": "query", "name": "since", "schema": {"type": "integer"}}], "responses": ok(lst)}, "post": {"requestBody": J(R(schema)), "responses": ok(R(schema), "201")}},
                f"/api/v1/{name}/{{id}}": {"parameters": [p], "get": {"responses": ok(R(schema))}, "put": {"parameters": ver, "requestBody": J(R(schema)), "responses": ok(R(schema))}, "patch": {"parameters": ver, "requestBody": J(R(schema)), "responses": ok(R(schema))}, "delete": {"parameters": ver, "responses": ok()}}}
    A = lambda: {"type": "object"}
    paths = {
        "/api/v1/hello": {"get": {"security": [], "responses": ok(A())}},
        "/api/v1/pair/start": {"post": {"security": [], "requestBody": J({"type": "object", "properties": {"clientId": {"type": "string"}, "clientName": {"type": "string"}}, "required": ["clientId"]}), "responses": ok({"type": "object", "properties": {"nonce": {"type": "string"}, "expiresIn": {"type": "integer"}}})}},
        "/api/v1/pair/finish": {"post": {"security": [], "requestBody": J({"type": "object", "properties": {"clientId": {"type": "string"}, "proof": {"type": "string"}}, "required": ["clientId", "proof"]}), "responses": ok({"type": "object", "properties": {"sealed": R("Sealed")}})}},
        "/api/v1/pair": {"delete": {"responses": ok()}},
        "/api/v1/clients": {"get": {"responses": ok(A())}}, "/api/v1/clients/{clientId}": {"delete": {"parameters": [{"in": "path", "name": "clientId", "required": True, "schema": {"type": "string"}}], "responses": ok()}},
        "/api/v1/info": {"get": {"responses": ok(A())}}, "/api/v1/status": {"get": {"responses": ok(A())}}, "/api/v1/capabilities": {"get": {"responses": ok(A())}},
        "/api/v1/settings": {"get": {"responses": ok(R("SettingsResp"))}, "patch": {"requestBody": J(R("SettingsPatch")), "responses": ok(R("SettingsResp"))}},
        "/api/v1/settings/{group}": {"parameters": [{"in": "path", "name": "group", "required": True, "schema": {"type": "string", "enum": list(spec.S)}}], "get": {"responses": ok(A())}, "patch": {"requestBody": J(A()), "responses": ok(A())}},
        "/api/v1/settings/reset": {"post": {"requestBody": J({"type": "object", "properties": {"groups": {"type": "array", "items": {"type": "string", "enum": list(spec.S)}}}}), "responses": ok(R("SettingsResp"))}},
        "/api/v1/wifi": {"get": {"responses": ok(A())}, "patch": {"requestBody": J({"type": "object", "properties": {"on": {"type": "boolean"}}}), "responses": ok(A())}},
        "/api/v1/wifi/scan": {"get": {"responses": ok(A())}, "post": {"responses": ok(A(), "202")}},
        "/api/v1/wifi/connect": {"post": {"requestBody": J({"type": "object", "properties": {"ssid": {"type": "string", "minLength": 1, "maxLength": 32}, "pass": {"oneOf": [R("Sealed"), {"type": "null"}]}}, "required": ["ssid"]}), "responses": ok(A(), "202")}},
        "/api/v1/wifi/prov/done": {"post": {"description": "r4.3.1 配网收尾：App 读到 wifi_connect 回执后调用，设备 3 秒后关配网热点", "responses": ok({"type": "object", "properties": {"ok": {"type": "boolean"}, "apOpen": {"type": "boolean", "description": "调用时热点是否开着"}}, "required": ["ok", "apOpen"]})}},
        "/api/v1/wifi/saved/{ssid}": {"delete": {"parameters": [{"in": "path", "name": "ssid", "required": True, "schema": {"type": "string"}}], "responses": ok()}},
        "/api/v1/bt": {"get": {"responses": ok(A())}},
        "/api/v1/bt/bonded/{addr}": {"delete": {"parameters": [{"in": "path", "name": "addr", "required": True, "schema": {"type": "string"}}], "responses": ok()}},
        "/api/v1/kobi/emote": {"post": {"requestBody": J({"type": "object", "properties": {"expr": {"type": "string", "enum": spec.EXPRS}, "ms": {"type": "integer", "minimum": 300, "maximum": 10000}}, "required": ["expr"]}), "responses": ok(A())}},
        "/api/v1/kobi/preview": {"post": {"requestBody": J({"type": "object", "properties": {"deco": {"type": "integer", "minimum": 0, "maximum": len(spec.DECOS) - 1}}, "required": ["deco"]}), "responses": ok(A())}},
        "/api/v1/alarms/stop": {"post": {"responses": ok(A())}},
        "/api/v1/ai": {"get": {"responses": ok(A())}},
        "/api/v1/ai/providers/{preset}": {"parameters": [{"in": "path", "name": "preset", "required": True, "schema": {"type": "string", "enum": spec.AI_PRESETS}}], "put": {"requestBody": J({"type": "object", "properties": {"baseUrl": {"type": "string"}, "model": {"type": "string"}, "key": {"oneOf": [R("Sealed"), {"type": "null"}]}}}), "responses": ok(A())}, "delete": {"responses": ok()}},
        "/api/v1/ai/test": {"get": {"responses": ok(A())}, "post": {"requestBody": J({"type": "object", "properties": {"target": {"type": "string", "enum": ["chat", "voice"]}}}), "responses": ok(A(), "202")}},
        "/api/v1/stars/{id}/keep": {"post": {"parameters": [{"in": "path", "name": "id", "required": True, "schema": {"type": "string"}}], "responses": ok(R("Star"))}},
        "/api/v1/memory/extract": {"post": {"responses": ok(A(), "202")}},
        "/api/v1/dreams/{id}/star": {"post": {"parameters": [{"in": "path", "name": "id", "required": True, "schema": {"type": "string"}}], "responses": ok(R("Star"), "201")}},
        "/api/v1/dreams/generate": {"post": {"responses": ok(A(), "202")}},
        "/api/v1/notify": {"post": {"requestBody": J({"type": "object", "properties": {"app": {"type": "string"}, "title": {"type": "string", "maxLength": 40}, "text": {"type": "string", "maxLength": 120}}, "required": ["app", "title"]}), "responses": ok(A())}},
        "/api/v1/weather": {"get": {"responses": ok(A())}}, "/api/v1/weather/refresh": {"post": {"responses": ok(A(), "202")}},
        "/api/v1/weather/search": {"get": {"parameters": [{"in": "query", "name": "q", "required": True, "schema": {"type": "string"}}], "responses": ok(A())}},
        "/api/v1/events": {"get": {"parameters": [{"in": "query", "name": "since", "schema": {"type": "integer"}}], "responses": ok(A())}},
        "/api/v1/ws": {"get": {"description": "WebSocket 升级", "parameters": [{"in": "query", "name": "token", "schema": {"type": "string"}}], "responses": {"101": {"description": "Switching Protocols"}}}},
        "/api/v1/backup": {"get": {"responses": ok(A())}},
        "/api/v1/backup/files/{name}": {"get": {"parameters": [{"in": "path", "name": "name", "required": True, "schema": {"type": "string"}}, {"in": "query", "name": "offset", "schema": {"type": "integer"}}, {"in": "query", "name": "len", "schema": {"type": "integer", "maximum": 65536}}], "responses": {"200": {"description": "bytes", "content": {"application/octet-stream": {}}}}}},
        "/api/v1/restore/begin": {"post": {"requestBody": J(A()), "responses": ok(A())}},
        "/api/v1/restore/files/{name}": {"put": {"parameters": [{"in": "path", "name": "name", "required": True, "schema": {"type": "string"}}, {"in": "query", "name": "offset", "required": True, "schema": {"type": "integer"}}], "requestBody": {"content": {"application/octet-stream": {}}}, "responses": ok(A())}},
        "/api/v1/restore/commit": {"post": {"responses": ok(A(), "202")}}, "/api/v1/restore/abort": {"post": {"responses": ok()}},
        "/api/v1/storage": {"get": {"responses": ok(A())}}, "/api/v1/storage/clean": {"post": {"responses": ok(A())}},
        "/api/v1/selftest": {"get": {"responses": ok(A())}, "post": {"responses": ok(A(), "202")}},
        "/api/v1/coredump": {"get": {"responses": ok(A())}},
        "/api/v1/reboot": {"post": {"requestBody": J({"type": "object", "properties": {"delayMs": {"type": "integer", "minimum": 500, "maximum": 5000}}}), "responses": ok(A(), "202")}},
        "/api/v1/factory-reset": {"post": {"requestBody": J({"type": "object", "properties": {"confirm": {"type": "string", "enum": ["factory-reset"]}}, "required": ["confirm"]}), "responses": ok(A(), "202")}},
        "/api/v1/ota": {"get": {"responses": ok(A())}},
        "/api/v1/ota/begin": {"post": {"requestBody": J({"type": "object", "properties": {"board": {"type": "string"}, "version": {"type": "string"}, "size": {"type": "integer"}, "sha256": {"type": "string"}, "sig": {"type": "string"}}, "required": ["board", "version", "size", "sha256", "sig"]}), "responses": ok(A())}},
        "/api/v1/ota/chunk": {"put": {"parameters": [{"in": "query", "name": "offset", "required": True, "schema": {"type": "integer"}}], "requestBody": {"content": {"application/octet-stream": {}}}, "responses": ok(A())}},
        "/api/v1/ota/commit": {"post": {"responses": ok(A(), "202")}}, "/api/v1/ota/abort": {"post": {"responses": ok()}},
        # v1.1（CHANGES-r4.1.md）
        "/api/v1/tasks": {"get": {"description": "v1.1：最近 8 个任务（新的在前）", "responses": ok({"type": "object", "properties": {"items": {"type": "array", "items": R("Task")}}})}},
        "/api/v1/tasks/{id}": {"get": {"description": "v1.1：任务回执", "parameters": [{"in": "path", "name": "id", "required": True, "schema": {"type": "string"}}], "responses": ok({"type": "object", "properties": {"task": R("Task")}})}},
        "/api/v1/memory/extract": {"post": {"responses": ok(A(), "202")}, "get": {"description": "v1.1：提炼进度", "responses": ok({"type": "object", "properties": {"running": {"type": "boolean"}, "lastOkAt": {"type": ["integer", "null"]}, "lastError": {"type": ["string", "null"], "enum": [None, "network", "parse", "not_configured"]}, "sessions": {"type": "array", "items": {"type": "object", "properties": {"chatId": {"type": "string"}, "doneUpTo": {"type": "integer"}}}}}})}},
        "/api/v1/restore": {"get": {"description": "v1.1：恢复会话（断线后从 received 续传）", "responses": ok({"type": "object", "properties": {"session": {"type": ["string", "null"]}, "files": {"type": "array", "items": {"type": "object", "properties": {"name": {"type": "string"}, "received": {"type": "integer"}, "size": {"type": "integer"}}}}, "task": {"oneOf": [{"type": "null"}, R("Task")]}}})}},
    }
    for n, s, it in [("alarms", "Alarm", "string"), ("notes", "Note", "integer"), ("calendar", "CalEvent", "integer"), ("stars", "Star", "string"), ("dreams", "Dream", "string")]:
        paths.update(coll(n, s, it))
    paths["/api/v1/stars"]["delete"] = {"parameters": [{"in": "header", "name": "X-Kobi-Confirm", "required": True, "schema": {"type": "string", "enum": ["clear-all"]}}], "responses": ok()}
    del paths["/api/v1/stars"]["post"]; del paths["/api/v1/dreams"]["post"]
    task = {"type": "object", "description": "v1.1 统一任务回执（CHANGES-r4.1.md §2）", "properties": {"id": {"type": "string"}, "kind": {"type": "string", "enum": ["restore", "factory_reset", "clear_memory", "ota", "ai_test", "memory_extract", "dream_generate", "selftest", "wifi_connect"]},
            "state": {"type": "string", "enum": ["accepted", "awaiting_confirm", "running", "succeeded", "failed", "cancelled", "expired"]}, "progress": {"type": ["integer", "null"], "minimum": 0, "maximum": 100},
            "createdAt": {"type": "integer"}, "updatedAt": {"type": "integer"}, "result": {"type": ["object", "null"]}, "error": {"oneOf": [{"type": "null"}, {"type": "object", "properties": {"code": {"type": "string"}, "message": {"type": "string"}}}]},
            "failed": {"type": "array", "items": {"type": "object", "properties": {"item": {"type": "string"}, "code": {"type": "string"}, "message": {"type": "string"}}}}}}
    proto_def = {"in": "header", "name": "X-Kobi-Proto", "required": False, "schema": {"type": "string", "enum": ["1.1"]}, "description": "v1.1 客户端声明；不带 = 旧客户端（敏感操作 428 confirm_required）"}
    proto_hdr = {"$ref": "#/components/parameters/KobiProto"}
    for pth, ops in paths.items():
        if pth.startswith("/api/v1/") and pth != "/api/v1/hello":
            for op in ops.values():
                if isinstance(op, dict) and ("responses" in op): op.setdefault("parameters", []).append(proto_hdr)
    return {"openapi": "3.1.0", "info": {"title": "Kobi 设备管理协议", "version": "1.3", "description": "见 API.md 与 CHANGES-r4.1.md（v1.1 D3）、CHANGES-r4.2.md（v1.2 D3）、CHANGES-r4.3.md（v1.3 D3）；设置字段由 spec.py 生成（v1.2 / v1.3 新字段的完整定义以对应 CHANGES 为准）"},
            "servers": [{"url": "http://kobi.local"}, {"url": "http://127.0.0.1:8787"}],
            "security": [{"bearer": []}],
            "components": {"securitySchemes": {"bearer": {"type": "http", "scheme": "bearer"}}, "parameters": {"KobiProto": proto_def},
                           "schemas": {"Error": err, "Sealed": sealed, "Task": task, "Alarm": alarm, "Star": star, "Dream": dream, "Note": note, "CalEvent": cal,
                                       "Settings": {"type": "object", "properties": groups},
                                       "SettingsPatch": {"type": "object", "additionalProperties": False, "properties": {g: {**v, "required": []} for g, v in groups.items()}},
                                       "SettingsResp": {"type": "object", "properties": {"rev": {"type": "integer"}, "settings": R("Settings")}}}},
            "paths": paths}
if __name__ == "__main__":
    head = open("API.head.md").read(); tail = open("API.tail.md").read()
    al = "\n".join(f"- {a}：`{b}` —— {c}" for a, b, c in spec.APP_LOCAL)
    open("API.md", "w").write(head + md() + tail.replace("{{APP_LOCAL}}", al))
    json.dump(openapi(), open("openapi.json", "w"), ensure_ascii=False, indent=1)
    print("ok")
