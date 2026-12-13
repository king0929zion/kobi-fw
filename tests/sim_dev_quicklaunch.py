#!/usr/bin/env python3
"""Test the App Developer Mode bridge against the real LVGL HTTP simulator.
Start the latest build with KOBI_SIM_DATA set to an empty temp directory.
Usage: python3 tests/sim_dev_quicklaunch.py http://127.0.0.1:18795
"""
import base64
import json
from pathlib import Path
import sys
import urllib.error
import urllib.request
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "protocol"))
from ks1 import pair_key, pair_proof, unseal

base = sys.argv[1].rstrip("/")
http = urllib.request.build_opener(urllib.request.ProxyHandler({}))
token = None


def req(path, data=None, *, status=200, auth=True):
    headers = {"Content-Type": "application/json", "X-Kobi-Proto": "1.3"}
    if auth and token:
        headers["Authorization"] = "Bearer " + token
    r = urllib.request.Request(base + path, headers=headers,
                               data=json.dumps(data).encode() if data is not None else None)
    try:
        response = http.open(r, timeout=10)
    except urllib.error.HTTPError as error:
        response = error
    with response:
        result = json.load(response)
        assert response.code == status, (path, status, response.code, result)
        return result


def choose(page, status=202):
    return req("/api/v1/tools/call", {"name": "dev_open_page", "args": {"page": page}},
               status=status).get("task")


def tap(x, y):
    req(f"/__sim/tap?v={x},{y}")


def top():
    return req("/__sim/state")["top"]


def task_state(task):
    return req(f"/api/v1/tasks/{task['id']}")["task"]


req("/api/v1/tools/call", {"name": "dev_open_page", "args": {"page": "maze"}}, status=401)
req("/__mock/pairwindow", {})
client = "devtools-" + uuid.uuid4().hex[:12]
start = req("/api/v1/pair/start", {"clientId": client, "clientName": "Simulator (Dev Mode)"})
code = req("/__mock/code")["code"]
key = pair_key(code, base64.b64decode(start["nonce"]))
finish = req("/api/v1/pair/finish", {"clientId": client, "proof": pair_proof(key, client)})
token = json.loads(unseal(key, finish["sealed"]))["token"]

tools = {x["name"]: x for x in req("/api/v1/tools")["items"]}
dev = tools["dev_open_page"]
assert dev["confirm"] and dev["app"] and not dev["ai"]
pages = set(dev["parameters"]["properties"]["page"]["enum"])
assert "maze" in pages and not {"ai", "voicechat", "settings", "ota"} & pages
assert not tools["open_page"]["app"] and not tools["kobi_bubble"]["app"]
choose("voicechat", 400)
choose("settingClock", 400)
assert top() == "desktop"

t = choose("maze")
assert t["state"] == "awaiting_confirm" and top() == "desktop"
req("/__sim/shot?name=quicklaunch-awaiting-confirm")  # Allow the modal animation to settle.
assert any("重力迷宫" in label for label in req("/__sim/labels"))
tap(5, 5)  # Tap the modal scrim to cancel.
assert task_state(t)["state"] == "cancelled" and top() == "desktop"

t = choose("maze")
assert top() == "desktop"
req("/__sim/shot?name=quicklaunch-confirm")
tap(230, 153)
result = task_state(t)
assert result["state"] == "succeeded" and result["result"]["page"] == "maze", result
assert top() == "maze"
req("/__sim/shot?name=quicklaunch-maze")

# Never dismiss a live Maze page to jump to another app.
t = choose("weather")
req("/__sim/shot?name=quicklaunch-busy")
tap(230, 153)
result = task_state(t)
assert result["state"] == "failed" and result["error"]["code"] == "navigation_busy", result
assert top() == "maze"
print("PASS: real paired request, page restrictions, native cancel, native confirm, and busy navigation")
