# Kobi 设备管理协议 v1 / v1.1 / v1.2 / v1.3（局域网 HTTP + JSON）

> 适用固件：r4.0 起（v1）；r4.1 起 v1.1（`protoMinor:1`，客户端请求头 `X-Kobi-Proto: 1.1`）；r4.2 起 v1.2（`protoMinor:2`，`X-Kobi-Proto: 1.2`，增量见 §17 与 `CHANGES-r4.2.md`）；**r4.3 起 v1.3**（`protoMinor:3`，`X-Kobi-Proto: 1.3`，增量见 §18 与 `CHANGES-r4.3.md`）。配套 App：`bond.zzion.kobi`（1.0.2 起按 v1.1）。
> **v1.1 的完整规范是同目录 `CHANGES-r4.1.md`（D3 定稿）**；本文正文仍是 v1，v1.1 的增量在 §16 汇总，错误码已并入 §0.1。本文件冻结后（`.frozen` 存在）只做**向后兼容**的修改，并记入文末 CHANGELOG。
> 设置字段的唯一定义是 `spec.py`；本文的「设置字段」一节、`openapi.json` 都由 `gen_docs.py` 从它生成。
> 联调替身：`python3 mock_server.py --port 8787`（纯 Python、带状态、严格按本文实现）。固件模拟器：`sim --http 8787`（同一套 C 实现）。

---

## 0. 约定

| 项 | 约定 |
|---|---|
| 传输 | HTTP/1.1，端口 80（模拟器/mock 自定），路径前缀 `/api/v1`，`Content-Type: application/json; charset=utf-8` |
| 编码 | UTF-8；时间戳一律 **Unix 秒**（整数）；本地时间用 `HH:MM` / `YYYY-MM-DD` 字符串（设备时区） |
| 请求体上限 | **512 KiB**（524288 字节），超过返回 `413 too_large`。大文件（备份、OTA）分块，每块 ≤ 64 KiB |
| 鉴权 | 除 §2 开放接口外，每个请求带 `Authorization: Bearer <token>`（配对得到，§2） |
| 并发 | 设备单线程处理（HTTP 任务把请求投递到 UI 线程，最多等 10 秒，超时 `504 timeout`）；App 请勿并发超过 2 个请求 |
| 部分更新 | `PATCH` 只改提交的字段；一次请求里任何字段不合法 → 整个请求不生效（全有或全无） |
| 未知字段 | 设置里出现未知键 → `400 unknown_field`；集合对象里的未知键忽略（便于以后加字段） |
| 版本 | `GET /api/v1/hello` 的 `proto`（整数，当前 1）。App 遇到更高版本仍可用 v1 接口。r4.1 起另有 `protoMinor`（当前 1）；客户端带 `X-Kobi-Proto: 1.1` 即按 v1.1 处理（§16） |

### 0.1 错误格式

```json
{"error": {"code": "bad_value", "message": "范围 8..100", "field": "display.brightness"}}
```

| HTTP | code | 含义 |
|---|---|---|
| 400 | `bad_json` | 不是合法 JSON / 缺必填字段 |
| 400 | `bad_value` | 字段类型或范围不对（`field` 指出哪个） |
| 400 | `unknown_field` | 设置里没有这个键 |
| 400 | `unsupported` | 设备不支持这个取值（见 `capabilities`，例如指针表盘） |
| 400 | `too_long` | （v1.1）便签纯文本超过 2000 字 / 24 块，整条拒绝不截断 |
| 401 | `unauthorized` | 没带令牌或令牌无效（App 应回到配对） |
| 401 | `bad_code` | 配对码错误 |
| 403 | `pairing_closed` | （v1.1）已有手机配对且机身没打开「配对新手机」窗口 |
| 404 | `not_found` | 路径或 id 不存在 |
| 405 | `method_not_allowed` | 方法不对 |
| 409 | `conflict` | 版本冲突（集合写入时 `ver` 不匹配），响应里带 `current` |
| 409 | `not_configured` | 需要 AI 但没配置（缺 Key / 模型） |
| 409 | `busy` | 设备忙（正在 OTA、恢复、自检） |
| 409 | `full` | 集合已满（上限见 `capabilities.limits`） |
| 409 | `awaiting_confirm` | （v1.1）任务还在等机身确认（如 OTA 确认前上传分块） |
| 413 | `too_large` | 请求体超过 512 KiB / 分块超过 64 KiB |
| 423 | `locked` | 配对窗口已因错误次数过多关闭；v1.1 也用于全局失败锁定（带 `retryAfter`） |
| 428 | `confirm_required` | （v1.1）该操作需要机身确认，旧客户端（不带 `X-Kobi-Proto: 1.1`）不支持：恢复出厂、清空记忆、OTA |
| 429 | `rate_limited` | 配对请求过于频繁 |
| 500 | `internal` | 设备内部错误 |
| 500 | `data_corrupt` | （v1.1）集合主档与备份都损坏；读写都拒绝、原文件不动（`field` = 集合名） |
| 500 | `io_error` | （v1.1）存储读写失败（不是内容坏）；`field` = 文件名或集合名 |
| 503 | `no_entropy` | （v1.1）设备没有可靠随机源，拒绝开启配对 |
| 504 | `timeout` | 设备 UI 线程 10 秒内没处理完 |
| 507 | `storage_readonly` | 数据分区异常，已停写 |

---

## 1. 服务发现

- mDNS：服务类型 `_kobi._tcp`，端口 80，实例名 = 设备名（如 `Kobi-23F7`），主机名 `kobi-xxxx.local`。TXT 记录：`proto=1`、`fw=r4.0`、`sn=<序列号后 6 位>`、`paired=0|1`。
- 设备连上 Wi-Fi 后 HTTP 服务常开（不再是 r3 的 10 分钟窗口）；Wi-Fi 断开时停止，重连后自动恢复。
- 找不到 mDNS 时 App 可让用户在设备「设置 › 关于设备」里看 IP 手动输入。

## 2. 配网与配对（安全）

### 2.1 首次配网（设备没有 Wi-Fi）

- 设备「设置 › 网络与连接 › 手机配网」开启热点：SSID `Kobi-XXXX`，**WPA2-PSK**，密码是 8 位数字，**只显示在设备屏幕上**（每次开启重新生成）。地址 `http://192.168.4.1`。
- App 用 `WifiNetworkSpecifier`（SSID + 屏幕上的密码）连接热点，随后照常走 §2.2 配对（配对码同样显示在屏幕上），配对成功后 `POST /api/v1/wifi/connect` 下发家里 Wi-Fi（密码按 §2.4 加密）。
- r3 的 `/api/prov` 表单接口保留给设备内置网页，但同样只在 WPA2 热点上开放。
- **r4.3.1 配网收尾（重要）**：ESP32-C5 只有一个射频，设备连上家里路由器后，热点会跟着换到路由器的信道（可能是 5 GHz 信道），手机可能短暂掉线。所以：
  1. `POST /api/v1/wifi/connect` 返回的任务回执（`task`）完成时 `result` 里就带新网络的 `ssid` / `ip` / `rssi`（`state:"connected"`）；同一结果也推 `wifi.changed`。
  2. 热点**不会**因为连上路由器自动关闭，会保持到 App 调 `POST /api/v1/wifi/prov/done`（设备 3 秒后关热点，返回 `{"ok":true,"apOpen":bool}`）或 10 分钟窗口到期。App 掉线后可以重新连热点读回执，或直接回到家里网络用 mDNS（`_kobi._tcp`）/回执里的 IP 找设备。
  3. 密码长度错误：`400`，`code:"bad_value"`、`field:"pass"`，文案「Wi-Fi 密码须为 8–64 字节（开放网络不传 pass）」；App 按 `field=="pass"` 判断即可（不新增错误码，兼容 App 1.0.2）。内置网页 `/api/prov` 的表单错误另带 `code`：`ssid_length` / `pass_length` / `need_input` / `bad_base` / `need_model` / `need_key`。
  4. 设备双频（2.4 / 5 GHz），扫描结果包含两个频段。

### 2.2 配对：屏幕 6 位码换设备令牌

1. `POST /api/v1/pair/start`（开放）
   请求：`{"clientId":"<App 安装 id，8..64 字符 [A-Za-z0-9_-]>","clientName":"iQOO Neo10 Pro+"}`
   响应：`{"nonce":"<base64，16 字节>","expiresIn":120}`；设备屏幕弹出 6 位配对码（120 秒有效）。
   同一时间只有一个配对窗口；10 秒内重复调用返回 `429 rate_limited`。
2. App 让用户输入屏幕上的码，计算：
   `K = PBKDF2-HMAC-SHA256(password = 6 位码(ASCII), salt = nonce 原始字节, iterations = 4096, dkLen = 32)`
   `proof = HMAC-SHA256(K, "kobi-pair|" + clientId)`（base64）
3. `POST /api/v1/pair/finish`（开放）
   请求：`{"clientId":"…","proof":"<base64>"}`
   成功：`{"sealed":{…}}`，用 K 按 §2.4 解开得到 `{"token":"<base64url 32 字节>","sealKey":"<base64 32 字节>","deviceId":"KB-23F7A1"}`。
   失败：`401 bad_code`；累计 5 次错误 → 窗口关闭，`423 locked`，需重新 start。超时 → `404 not_found`。
4. 设备把 `{clientId, clientName, SHA-256(token), sealKey}` 存进 NVS（最多 4 台手机，满了挤掉最久未用的），屏幕提示「已配对」。
- **配对码从不以明文出现在网络上**；令牌在配对响应里也是加密的。
- 已知局限：配对那一刻同一网络里的窃听者理论上可以离线穷举 6 位码（PBKDF2 4096 次提高了成本）；之后的流量里 Key 等秘密始终用 `sealKey` 加密，`sealKey` 从不出现在网络上。

### 2.3 令牌使用与管理

- 之后每个请求带 `Authorization: Bearer <token>`；WebSocket 用 `?token=<token>`。
- `GET /api/v1/clients` → `{"items":[{"clientId","clientName","pairedAt","lastSeen","current":bool}]}`
- `DELETE /api/v1/clients/{clientId}` 解除某台手机；`DELETE /api/v1/pair` 解除当前手机。设备「恢复出厂」清空全部令牌。

### 2.4 秘密字段加密（sealed，`ks1`）

Key、Wi-Fi 密码等秘密**只写不读**，并且只以加密形式传输。算法只用 HMAC-SHA256（各平台标准库都有）：

```
kEnc = HMAC(sealKey, "kobi-enc")      kMac = HMAC(sealKey, "kobi-mac")
nonce = 12 随机字节
keystream 第 i 块(32 字节) = HMAC(kEnc, nonce || uint32_be(i))，i 从 0 开始
c = plaintext(UTF-8) XOR keystream（截到明文长度）
tag = HMAC(kMac, nonce || c) 的前 16 字节
sealed = {"alg":"ks1","n":base64(nonce),"c":base64(c),"t":base64(tag)}
```

- 配对响应用的 key 是 §2.2 的 K（把 K 当 sealKey 代入）；其余请求用配对得到的 `sealKey`。
- 设备解不开（tag 不符）→ `400 bad_value`，`field` 指向该秘密字段。
- 秘密不进日志、事件、错误文本，也不进备份。

---

## 3. 开放接口

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/hello` | `{"proto":1,"fw":"r4.0","board":"esp32c5-touch-lcd-2.8","model":"Kobi One","sn":"KB-23F7A1","name":"Kobi","paired":true,"pairing":false}` |
| POST | `/api/v1/pair/start` | §2.2 |
| POST | `/api/v1/pair/finish` | §2.2 |

以下全部需要令牌。

## 4. 设备信息与状态

| 方法 | 路径 | 响应 |
|---|---|---|
| GET | `/api/v1/info` | `{"fw","board","model","sn","name","idf":"5.5.4","uptime":秒,"bootReason","safeMode":bool,"heap":{"internalFree","psramFree"},"storage":{"total","used","free"},"wifi":{…同 /wifi.current},"bt":{"on":bool},"app":{"partition":字节,"size":字节}}` |
| GET | `/api/v1/status` | `{"online":true,"battery":{"pct":0..100 或 null,"charging":bool 或 null},"conn":{"wifi":"connected"\|"connecting"\|"off","ssid","rssi","ip"},"expression":"calm","screen":"on"\|"off"\|"aod","page":"desk","voice":"idle"\|"listening"\|"thinking"\|"speaking","alarmRinging":id 或 null,"time":Unix 秒}` |
| GET | `/api/v1/capabilities` | 各字段在本设备上的可选值与限制，见 §5.2。App 的单选列表**以它为准**（例如表盘、唤醒词、音色） |

- 电量：开发板未接电量计时 `pct` 为 `null`（App 显示「—」，不编造）。

## 5. 设置（11 组）

### 5.1 读写

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/settings` | `{"rev":N,"settings":{"device":{…},"display":{…},…}}` |
| PATCH | `/api/v1/settings` | 请求 `{"display":{"brightness":60},"kobi":{"deco":3}}` → 响应同 GET（新的 rev 与完整设置） |
| GET | `/api/v1/settings/{group}` | `{"rev":N,"group":"display","values":{…}}` |
| PATCH | `/api/v1/settings/{group}` | 请求 `{"brightness":60}` → 响应同上 |
| POST | `/api/v1/settings/reset` | `{"groups":["display"]}` 把这些组恢复默认（`device.name` 不重置） |

- 设备端修改（设置页、控制中心、语音工具调用）与 App 修改走同一条路径：立刻生效、存 NVS、`rev+1`、推送 `settings.changed` 事件（§12）。
- 时间类字段（`HH:MM`）按设备时区解释，时段可跨零点（`from > to` 表示跨夜）。

### 5.2 capabilities

```json
{"proto":1,
 "enums":{"<group>.<key>":[允许值…], …},           // 与下表一致，但以设备实际为准
 "labels":{"voice.ttsVoice":{"longxiaochun_v3":"龙小淳",…},"voice.rtVoice":{…},"clock.tz":{"Asia/Shanghai":"UTC+8",…},"kobi.deco":["无","消防帽",…]},
 "features":{"wake":bool,"realtime":true,"ota":true,"sd":bool,"bt":true,"battery":false,"mdns":true},
 "limits":{"alarms":16,"notes":64,"calendar":64,"stars":200,"dreams":60,"bodyMax":524288,"chunkMax":65536}}
```

