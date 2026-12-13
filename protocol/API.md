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

### 5.3 设置字段（由 spec.py 生成）


#### `device` · 设备

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `device.name` | str | 长度 1..12 字 | `"Kobi"` | Kobi 的名字（设备桌面、AI 人设里用） |
| `device.uiLang` | enum | `zh` \| `en` | `"zh"` | 设备界面语言 |
| `device.replyLang` | enum | `zh` \| `en` \| `auto` | `"zh"` | AI 回复语言 |
| `device.bt` | bool | true / false | `false` | 蓝牙开关 |
| `device.btAutoReconnect` | bool | true / false | `true` | 开机后自动重连已配对设备 |

#### `display` · 显示与声音

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `display.brightness` | int | 8..100 | `100` | 屏幕亮度 %（最低 8，防止全黑） |
| `display.volume` | int | 0..100 | `60` | 音量 % |
| `display.theme` | enum | `light` \| `dark` | `"light"` | 深浅色，手动选择，不随昼夜自动切换（总纲 2.1） |
| `display.screenOffSec` | int | 30 \| 60 \| 120 \| 300 \| 0 | `120` | 闲置自动息屏秒数，0 = 从不 |
| `display.wallpaper` | enum | `solid` \| `grad` \| `art` | `"solid"` | 桌面背景：纯色 / 渐变 / 最近一幅画板作品 |
| `display.wallLift` | int | 0..100 | `30` | 壁纸提亮 %（向背景色混合，只调背景，不加阴影） |
| `display.fontSize` | enum | `s` \| `m` \| `l` \| `xl` | `"m"` | 正文字号（便签、AI 对话正文） |
| `display.keepOnTimer` | bool | true / false | `false` | 计时器/番茄钟运行时保持亮屏 |

#### `kobi` · Kobi

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `kobi.personality` | enum | `gentle` \| `lively` \| `quiet` \| `cheeky` | `"lively"` | 性格：温柔 / 活泼 / 平静 / 调皮 |
| `kobi.expression` | enum | `calm` \| `happy` \| `curious` \| `sleepy` \| `shy` | `"calm"` | 桌面默认表情 |
| `kobi.animSpeed` | int | 75 \| 100 \| 125 | `100` | 动画速度 % |
| `kobi.idleLife` | bool | true / false | `true` | 待机小动作（眨眼、张望、游动） |
| `kobi.deco` | int | 0..15 | `0` | 角色装饰，0 无，1..15 见 capabilities.labels 的 kobi.deco |
| `kobi.shape` | int | 0..5 | `0` | 身体形状：Bloub、卵石、云朵、软方、胶囊、水滴；内置装饰位置见 [deco-fit.json](deco-fit.json) |
| `kobi.sleepIdleMin` | int | 5 \| 10 \| 30 \| 0 | `10` | 桌面闲置多少分钟后 Kobi 打盹，0 = 从不 |
| `kobi.nightSleep` | bool | true / false | `false` | 夜间休眠：时段内自动息屏（设备行为，不改变 Kobi 白天/夜晚的性格和活跃度） |
| `kobi.nightFrom` | time | `HH:MM` | `"23:00"` | 夜间休眠开始 |
| `kobi.nightTo` | time | `HH:MM` | `"07:00"` | 夜间休眠结束（可跨零点） |

#### `clock` · 时钟

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `clock.face` | enum | `digital` | `"digital"` | 表盘。设备只有数字时钟（用户 12-06 决定）；以 capabilities.clockFaces 为准 |
| `clock.hourFormat` | enum | `24` \| `12` | `"24"` | 12/24 小时制 |
| `clock.showSeconds` | bool | true / false | `false` | 显示秒 |
| `clock.showDate` | bool | true / false | `true` | 显示日期 |
| `clock.showWeekday` | bool | true / false | `true` | 显示星期 |
| `clock.ntp` | bool | true / false | `true` | 联网自动校时（SNTP）；关掉后只用 RTC |
| `clock.tz` | enum | `Asia/Shanghai` \| `Asia/Tokyo` \| `Asia/Seoul` \| `Asia/Bangkok` \| `Asia/Kolkata` \| `Europe/London` \| `Europe/Paris` \| `America/New_York` \| `America/Los_Angeles` \| `UTC` | `"Asia/Shanghai"` | 时区（含夏令时规则） |
| `clock.aod` | bool | true / false | `false` | 息屏时钟：息屏时显示低亮度时钟而不是全黑 |

#### `ai` · AI

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `ai.provider` | enum | `qwen` \| `deepseek` \| `custom` \| `openai` \| `moonshot` \| `""` | `""` | 默认对话服务商；"" = 未配置。只能选已保存的服务商 |
| `ai.persona` | str | 长度 0..800 字 | `""` | 人设提示词，"" = 用内置人设 |
| `ai.ctxBudget` | int | 2000 \| 6000 \| 12000 \| 24000 | `6000` | 上下文预算（字） |
| `ai.maxTokens` | int | 0 \| 256 \| 512 \| 1024 | `0` | 单次回复上限，0 = 不限 |
| `ai.useMemory` | bool | true / false | `true` | 对话时带上长期记忆（已保留的星星） |

#### `voice` · 语音

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `voice.mode` | enum | `pipeline` \| `realtime` | `"pipeline"` | 三段式（识别→对话→合成）或实时模式（Qwen-Omni Realtime） |
| `voice.sttModel` | enum | `paraformer-realtime-v2` | `"paraformer-realtime-v2"` | 语音识别模型（DashScope） |
| `voice.ttsModel` | enum | `cosyvoice-v3-flash` | `"cosyvoice-v3-flash"` | 语音合成模型（DashScope） |
| `voice.ttsVoice` | enum | `longxiaochun_v3` \| `longanhuan_v3` \| `longhuhu_v3` \| `longanyun_v3` \| `longwan_v3` \| `longanlang_v3` | `"longxiaochun_v3"` | 合成音色 |
| `voice.ttsSpeed` | int | 0..100 | `50` | 语速：0 → 0.5 倍，50 → 1 倍，100 → 2 倍 |
| `voice.rtModel` | enum | `qwen3.5-omni-flash-realtime` \| `qwen3.5-omni-plus-realtime` | `"qwen3.5-omni-flash-realtime"` | 实时模式模型 |
| `voice.rtVoice` | enum | `Tina` \| `Serena` \| `Momo` \| `Maia` \| `Raymond` \| `Evan` | `"Tina"` | 实时模式音色 |
| `voice.wake` | bool | true / false | `false` | 唤醒词开关 |
| `voice.wakeWord` | enum | `xiaozhi` | `"xiaozhi"` | 唤醒词。ESP32-C5 只支持现成的「你好小智」（不能自定义 Kobi） |
| `voice.continuous` | bool | true / false | `true` | 连续对话：回答完自动再听一轮，6 秒没说话回到空闲 |

#### `memory` · 记忆

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `memory.autoExtract` | bool | true / false | `true` | 自动从对话里提炼星星（进入待审核） |
| `memory.extractFreq` | enum | `after_chat` \| `daily` \| `weekly` | `"after_chat"` | 提炼频率 |
| `memory.daydreamFreq` | enum | `off` \| `some` \| `often` | `"some"` | 白日梦频率：关 / 偶尔（2~3 天最多 1 段）/ 经常（每天最多 1 段） |

#### `notify` · 通知与勿扰

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `notify.forward` | bool | true / false | `true` | 接收手机转发的通知 |
| `notify.forwardApps` | obj | 键 wechat/qq/sms/phone/dingtalk/cal/mail → bool | `{"wechat": true, "qq": false, "sms": true, "phone": true, "dingtalk": false, "cal": true, "mail": false}` | 转发哪些应用（App 端过滤用，设备保存并同步） |
| `notify.dnd` | bool | true / false | `false` | 勿扰（手动，控制中心同一开关） |
| `notify.dndScheduled` | bool | true / false | `false` | 定时勿扰 |
| `notify.dndFrom` | time | `HH:MM` | `"22:30"` | 定时勿扰开始 |
| `notify.dndTo` | time | `HH:MM` | `"07:30"` | 定时勿扰结束（可跨零点） |
| `notify.dndAllowAlarm` | bool | true / false | `true` | 勿扰时闹钟/计时/日程提醒仍响 |

#### `sched` · 日程与提醒

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `sched.remindLead` | int | 0 \| 5 \| 10 \| 15 \| 30 \| 60 | `10` | 新建日程打开提醒时的默认提前分钟 |
| `sched.remindWay` | enum | `both` \| `face` \| `sound` | `"both"` | 到点提醒方式：表情+提示音 / 只表情 / 只提示音 |
| `sched.phoneCal` | bool | true / false | `false` | 同步手机日历（由 App 读取手机日历后写入 /calendar，设备只保存开关） |

#### `weather` · 天气

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `weather.source` | enum | `openmeteo` | `"openmeteo"` | 天气来源；以 capabilities.weatherSources 为准 |
| `weather.city` | obj | `{name,lat,lon}` | `{"name": "上海", "lat": 31.2222, "lon": 121.4581}` | 城市（不自动定位）：name ≤ 24 字，lat -90..90，lon -180..180 |
| `weather.unit` | enum | `c` \| `f` | `"c"` | 温度单位 |

---

## 6. Wi-Fi 与蓝牙

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/wifi` | `{"on":bool,"current":{"state":"connected"\|"connecting"\|"off"\|"idle","ssid","rssi","ip"},"saved":["Zion-Home",…]}` |
| PATCH | `/api/v1/wifi` | `{"on":false}` 开关 Wi-Fi（关掉后 App 会失联，设备上提示） |
| POST | `/api/v1/wifi/scan` | `202 {"scanning":true}`；完成后推 `wifi.scan` 事件 |
| GET | `/api/v1/wifi/scan` | `{"scanning":bool,"ts","items":[{"ssid","rssi","secure":bool}]}`（仅 2.4/5 GHz，按信号排序，≤ 20） |
| POST | `/api/v1/wifi/connect` | `{"ssid":"1..32 字节","pass":sealed 或 null(开放网络)}` → `202`；结果推 `wifi.changed` |
| POST | `/api/v1/wifi/prov/done` | r4.3.1 配网收尾：设备 3 秒后关热点 → `{"ok":true,"apOpen":bool}`（见 §2.1） |
| DELETE | `/api/v1/wifi/saved/{ssid}` | 忘记已存网络（URL 编码） |
| GET | `/api/v1/bt` | `{"on":bool,"bonded":[{"name","addr"}]}`（开关本身在 `device.bt`） |
| DELETE | `/api/v1/bt/bonded/{addr}` | 解除某个蓝牙绑定 |

## 7. Kobi 远程

| 方法 | 路径 | 说明 |
|---|---|---|
| POST | `/api/v1/kobi/emote` | `{"expr":"happy"\|"curious"\|"shy"\|"sleepy"\|"surprised"\|"confused"\|"aggrieved"\|"calm","ms":300..10000(默认 1600)}` 设备桌面 Kobi 做一次表情后回到默认表情 |
| POST | `/api/v1/kobi/preview` | `{"deco":0..15}` 只预览 3 秒、不保存（主题页挑装饰用） |

## 8. 时钟与闹钟

闹钟对象：

| 字段 | 类型 | 范围 / 说明 |
|---|---|---|
| `id` | string | 设备生成，≤ 12 字符 |
| `time` | string | `HH:MM`（设备时区） |
| `label` | string | 0..20 字，`""` 显示「闹钟」 |
| `repeat` | enum | `once` \| `daily` \| `wd`(周一至五) \| `we`(周六日) \| `custom` |
| `days` | int[] | 0=周日 … 6=周六；`custom` 时必填且非空；其他取值时由设备按 repeat 生成，提交的值被忽略 |
| `enabled` | bool | 默认 true；`once` 响过后自动变 false |
| `ver` | int | 只读，每次修改 +1 |
| `nextAt` | int\|null | 只读，下次响铃 Unix 秒 |

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/alarms` | `{"rev","items":[…]}`（按 time 排序） |
| POST | `/api/v1/alarms` | 新建，返回对象（201）；满 16 个 `409 full` |
| GET/PUT/PATCH/DELETE | `/api/v1/alarms/{id}` | PUT 整体替换、PATCH 部分；带 `ver` 时做冲突检查（§11.1） |
| POST | `/api/v1/alarms/stop` | 停止正在响的闹钟（设备上点屏同样停止） |

- 到点：Kobi 切「惊讶→开心」表情 + 提示音循环（最长 60 秒），屏幕亮起显示时间与标签；勿扰时按 `notify.dndAllowAlarm` 决定是否响。推送 `alarm.ring` / `alarm.stop`。
- 设备「时钟」应用里有闹钟列表最小入口（开关、删除、新建），与这里同一份数据。

## 9. AI 与语音

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/ai` | `{"provider":"qwen","providers":[{"preset":"qwen","name":"通义千问","baseUrl":"https://dashscope.aliyuncs.com/compatible-mode/v1","model":"qwen-plus","hasKey":true,"ready":true}],"voiceReady":bool,"voiceMissing":"DashScope Key"\|null}` — **永远不返回 Key** |
| PUT | `/api/v1/ai/providers/{preset}` | `{"baseUrl"?:"https://…（custom 必填，其余可省用预设）","model":"1..63","key"?:sealed \| null(清除)}`；第一次保存且 `ai.provider` 为空时自动设为默认 |
| DELETE | `/api/v1/ai/providers/{preset}` | 删除（含 Key）；删的是默认则改为第一个可用的 |
| POST | `/api/v1/ai/test` | `{"target":"chat"\|"voice"}` → `202`；结果推 `ai.test` 事件并可 `GET /api/v1/ai/test` 读 `{"running","target","ok","steps":[{"n":"联网"\|"服务鉴权"\|"模型存在"\|"语音识别"\|"语音合成","s":"pass"\|"fail"\|"skip"\|"run","d":"…"}]}`；未配置直接 `409 not_configured` |

- 预设：`qwen`（DashScope 兼容模式）、`deepseek`（api.deepseek.com）、`custom`（任意 OpenAI 兼容）、`openai`、`moonshot`。模型下拉建议值见 `capabilities.labels["ai.models"]`，但允许自填。
- 语音（识别、合成、实时）统一用 **`qwen` 服务商的 Key**（DashScope；DeepSeek 没有语音接口）。没存 qwen Key 时 `voiceReady=false`，设备语音入口显示「未配置」。
- 语音相关设置在 `settings.voice`；人设在 `settings.ai.persona`。

## 10. 记忆：星星与白日梦

星星（Star）：

| 字段 | 类型 | 说明 |
|---|---|---|
| `id` | string | 设备生成 |
| `createdAt` / `happenedAt` | int | Unix 秒 |
| `what` | string | ≤ 40 字，发生了什么 |
| `summary` | string | 1..80 字，Kobi 的一句话总结，可编辑 |
| `funBit` | string\|null | ≤ 200 字，当时的有趣片段 |
| `importance` | int | 1..3 |
| `sourceTitle` | string | ≤ 24 字，来源对话标题或「来自白日梦」 |
| `sourceChatId` / `fromDreamId` | string\|null | |
| `status` | enum | `pending`（待审核）\| `kept`（已保留）。丢弃 = 删除，不留墓碑 |
| `userEdited` | bool | 只读 |
| `ver` | int | 只读 |

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/stars?status=kept\|pending` | `{"rev","items":[…]}`（新的在前） |
| GET/PATCH/DELETE | `/api/v1/stars/{id}` | PATCH 可改 `summary`、`importance`、`status`（只能 pending→kept）；DELETE = 丢弃/删除 |
| POST | `/api/v1/stars/{id}/keep` | 保留（审核通过） |
| DELETE | `/api/v1/stars` | 清空全部星星；必须带头 `X-Kobi-Confirm: clear-all`，否则 `400 bad_value`。白日梦不受影响 |
| POST | `/api/v1/memory/extract` | 立即提炼一次（`202`；未配置 `409 not_configured`；结果推 `stars.changed`） |

白日梦（Dream）：`{id, createdAt, title(≤16 字), body(≤400 字), inspiredBy(≤16 字), sourceChatIds[], favorite, starId|null, mood: calm|happy|curious|sleepy|shy, ver}`

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/dreams` | `{"rev","items":[…]}` |
| GET/PATCH/DELETE | `/api/v1/dreams/{id}` | PATCH 只能改 `favorite` |
| POST | `/api/v1/dreams/{id}/star` | 存成星星：建 `importance=1, status=kept, sourceTitle="来自白日梦", summary=title, funBit=body`，返回星星；已存过 `409 conflict` |
| POST | `/api/v1/dreams/generate` | 立即做一个白日梦（`202`；未配置 `409 not_configured`；最近 3 天没对话 `409 busy` + message「最近没有聊天」） |

- 生成在**设备上**进行，用设备上配置的默认服务商（DeepSeek 或 Qwen），提示词与 COMPOSE-PLAN §8 一致；**没配置就不生成，也不编造**。模型返回解析失败时丢弃，不重试编造。
- 频率：`memory.daydreamFreq`；`memory.autoExtract` + `extractFreq` 控制星星提炼（`after_chat` = 一次对话 ≥ 6 轮且离开 AI 页时）。

## 11. 便签与日程

### 11.1 版本与冲突策略（适用于 notes、calendar、alarms、stars、dreams）

- 每个集合有 `rev`（任何增删改 +1），每个对象有 `ver`（自己被修改 +1）。
- `GET /api/v1/{coll}?since=<rev>` 只返回 rev 之后改过的对象，外加 `deleted:[id…]`（设备保留最近 64 条删除记录；since 太旧时返回全量并带 `"full":true`）。
- 写入时带上读到的 `ver`：一致 → 成功，`ver+1`；不一致 → `409 conflict`，响应 `{"error":{…},"current":<设备上的对象>}`。App 默认策略：**设备优先**——把冲突展示给用户，可选「用手机版本覆盖」（重发并加 `?force=1`）或「另存一份」（POST 新建）。不带 `ver` 视为 `force`。
- 删除：`DELETE /…/{id}?ver=N` 同样检查；对象已不存在返回 `404 not_found`（App 视为已删除）。

### 11.2 便签

对象：`{id:int, title:string(≤40 字), text:string(≤2000 字，只读，= 标题 + 换行 + 各块文字), blocks:[{"t":"text"|"check","v":"≤500 字","c":bool(仅 check)}](≤ 24 块), pinned:bool, ts:Unix 秒(最后修改), ver}`

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/notes` | `{"rev","items":[…]}`（置顶在前，再按 ts 新到旧） |
| POST | `/api/v1/notes` | 新建：可以只给 `text`（第一行当标题，其余为一个 text 块），或给 `title`+`blocks`；满 64 条 `409 full` |
| GET/PUT/PATCH/DELETE | `/api/v1/notes/{id}` | 见 11.1 |

### 11.3 日程

对象：`{id:int, title:1..40 字, date:"YYYY-MM-DD", time:"HH:MM", remind:-1|0|5|10|15|30|60（提前分钟，-1 不提醒）, repeat:"none"|"daily"|"weekly"|"monthly", ver}`；`date` 年份范围：当前年 -1 … +8。

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/calendar` | `{"rev","items":[…]}`（按日期时间） |
| POST | `/api/v1/calendar` | 新建（201）；满 64 条 `409 full` |
| GET/PUT/PATCH/DELETE | `/api/v1/calendar/{id}` | 见 11.1 |

- 到点提醒方式由 `sched.remindWay` 决定；勿扰时按 `notify.dndAllowAlarm`。

## 12. 事件通道

- **WebSocket**：`GET /api/v1/ws?token=<token>`（文本帧，每帧一个 JSON 事件）。连上先收到 `{"type":"hello","seq":当前序号}`。设备最多同时 2 条连接。
- **轮询兜底**（必须支持）：`GET /api/v1/events?since=<seq>` → `{"seq":最新序号,"events":[…],"dropped":bool}`，立即返回不挂起。设备只保留最近 64 条，`dropped=true` 表示中间丢了，App 应全量刷新。
- 事件：`{"seq":N,"ts":Unix 秒,"type":"…","data":{…}}`

| type | data | 何时 |
|---|---|---|
| `settings.changed` | `{"rev","source":"device"\|"app"\|"voice","changes":{"display":{"brightness":60}}}` | 任何设置变更（包括本 App 自己的，App 可按 rev 去重） |
| `status` | 同 `GET /status` 的子集（变化的键） | 表情、屏幕、语音状态、Wi-Fi 变化 |
| `alarms.changed` / `notes.changed` / `calendar.changed` / `stars.changed` / `dreams.changed` | `{"rev","ids":[…],"deleted":[…]}` | 集合变化 |
| `alarm.ring` / `alarm.stop` | `{"id","label","time"}` | 闹钟 |
| `dream.new` | `{"id","title"}` | 做了新的白日梦 |
| `ai.test` | 同 `GET /ai/test` | 测试完成 |
| `wifi.scan` / `wifi.changed` | 同 `GET /wifi/scan` / `GET /wifi` 的 current | |
| `selftest` | 同 `GET /selftest` | 进度与完成 |
| `ota` | 同 `GET /ota` | 进度与结果 |
| `restore` | `{"state","msg"}` | 恢复进度与结果 |
| `pair` | `{"clientId","clientName","action":"paired"\|"removed"}` | |

## 13. 通知、勿扰、天气

| 方法 | 路径 | 说明 |
|---|---|---|
| POST | `/api/v1/notify` | App 转发手机通知：`{"app":"wechat"\|…(见 notify.forwardApps 的键)\|"other","title":"≤ 40 字","text":"≤ 120 字"}` → `{"shown":bool,"reason":null\|"forward_off"\|"app_off"\|"dnd"}`（勿扰时只进通知中心列表、不弹横幅不响） |
| GET | `/api/v1/weather` | 设备缓存的天气：`{"city":{…},"fetchedAt","stale":bool,"temp","code","text","todayMin","todayMax","hours":[{"hour","temp","code","prob"}],"days":[{"wday","min","max","code"}]}`；从没拉到过 → `{"city":…,"fetchedAt":null}`（不编造） |
| POST | `/api/v1/weather/refresh` | 让设备立即刷新（`202`，结果推 `status`/重读） |
| GET | `/api/v1/weather/search?q=上海` | 设备代查 open-meteo 地理编码：`{"items":[{"name","admin","country","lat","lon"}]}`（App 也可自己查，再 PATCH `weather.city`） |

## 14. 数据、存储、维护

### 14.1 备份（下载）

- `GET /api/v1/backup` → 清单 `{"ver":"r4.0","ts","files":[{"name":"notes.json","size","crc32","count"}]}`。包含：`notes.json`、`events.json`、`arts.json`、`ltm.json`、`stars.json`、`dreams.json`、`alarms.json`、`settings.json`（设置导出，不含秘密）、`chats/index.json`、`chats/sN.json`。**永不包含** `ai.json` 中的 Key、Wi-Fi 密码、配对令牌。
- `GET /api/v1/backup/files/{name}?offset=0&len=65536` → 原始字节（`application/octet-stream`，`X-Kobi-Size` 头给总大小）。逐块拉取，App 校验 `crc32`。
- 导出（App「导出」）就是按需下载这些文件后在手机上合成 JSON；设备不另设导出接口。

### 14.2 恢复（上传，分块，解决 512 KiB 上限）

1. `POST /api/v1/restore/begin` `{"manifest":<同上清单>}` → `{"session":"…","chunkMax":65536}`；设备忙 `409 busy`。
2. `PUT /api/v1/restore/files/{name}?offset=N`，请求体是原始字节（≤ 64 KiB），按顺序上传。
3. `POST /api/v1/restore/commit` → 设备先校验全部文件（大小、crc32、JSON），全部通过才替换（原子写），失败原数据不动；成功后重新加载各应用，推 `restore` 事件。
4. `POST /api/v1/restore/abort` 放弃。会话 5 分钟无活动自动放弃。

### 14.3 存储、自检、维护

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/storage` | `{"total","used","free","readonly":bool,"parts":{"notes","chats","arts","memory","other"}}`（字节） |
| POST | `/api/v1/storage/clean` | 清理缓存（天气缓存、临时录音）→ `{"freed":字节}` |
| POST | `/api/v1/selftest` | 运行硬件自检（`202`）；运行中 `409 busy` |
| GET | `/api/v1/selftest` | `{"running":bool,"ts","items":[{"id":"screen"\|"touch"\|"mic"\|"spk"\|"wifi"\|"bt"\|"imu"\|"env"\|"rtc"\|"sd"\|"storage","s":"pass"\|"warn"\|"fail"\|"skip"\|"run"\|"wait","d":"…"}]}` |
| GET | `/api/v1/coredump` | 最近一次崩溃摘要 `{"present":bool,"ts","reason","task","fw","pc","backtrace":[…]}` |
| POST | `/api/v1/reboot` | `{"delayMs":500..5000}` → `202`，设备随后重启 |
| POST | `/api/v1/factory-reset` | 必须 `{"confirm":"factory-reset"}`，否则 `400`；→ `202`，清除 NVS 与 /data 后重启（令牌也被清除） |

### 14.4 OTA 推送

1. `POST /api/v1/ota/begin` `{"board","version","size","sha256":"hex","sig":"base64 ECDSA-P256(SHA-256(board|version|size|sha256))"}` → 设备用 `ota_meta_check` 与内置公钥验签；失败 `400 bad_value`（message 说明）。成功 `{"chunkMax":65536}`。
2. `PUT /api/v1/ota/chunk?offset=N`（原始字节，按顺序；乱序 `400 bad_value`）。
3. `POST /api/v1/ota/commit` → 核对 sha256，设置启动分区，`202` 后 1 秒重启。新固件开机自检通过才确认，否则自动回滚到旧版本。
4. `POST /api/v1/ota/abort`；`GET /api/v1/ota` → `{"state":"idle"|"receiving"|"verifying"|"rebooting"|"failed","received","size","version","msg"}`。
- App 判断结果：重启后轮询 `/hello`，`fw` 变成新版本 = 成功；回到旧版本 = 已回滚。
- 提醒：OTA 公钥目前是开发密钥；Flash 加密与 Secure Boot 未开启。

---

## 15. 11 组设置对齐表（App 设置页 → 协议）

| App 组 | 条目 | 协议 |
|---|---|---|
| 设备 | 名字 / 型号 / 序列号 / Wi-Fi / 蓝牙 / 固件 / 存储 / 自检 / 重启 / 恢复出厂 | `device.name`、`/info`、`/wifi*`、`device.bt`+`/bt`、`/ota`、`/storage`、`/selftest`、`/reboot`、`/factory-reset` |
| 显示 | 亮度 / 深色模式 / 自动息屏 / 壁纸 / 壁纸提亮 / 字体大小 | `display.*`（深色只有 light/dark，App 的「日落自动」去掉） |
| Kobi | 性格 / 默认表情 / 装饰 / 动画速度 / 待机小动作 / 休眠（闲置、夜间、起止） / 导航手势 | `kobi.*`；导航手势是静态说明，无字段 |
| 时钟 | 表盘 / 12-24 / 秒 / 日期 / 星期 / NTP / 时区 / 息屏时钟 / 闹钟 | `clock.*`、`/alarms` |
| AI 与语音 | 服务商 / Base URL / Key / 模型 / 实时模式 / STT / 音色 / 语速 / 唤醒 / 唤醒词 / 人设 / 测试 | `/ai*`、`ai.*`、`voice.*` |
| 记忆 | AI 提炼状态 / 自动提炼 / 频率 / 白日梦频率 / 记录 / 清空 | `memory.*`、`/stars`、`/dreams` |
| 通知 | 转发 / 转发的应用 / 勿扰时段 | `notify.*`、`/notify` |
| 日程与提醒 | 日程列表 / 提前提醒 / 提醒方式 / 同步手机日历 | `/calendar`、`sched.*` |
| 天气 | 来源 / 城市 / 单位 | `weather.*`、`/weather*` |
| 数据 | 自动备份 / 频率 / 备份 / 恢复 / 导出 | App 本地 + `/backup`、`/restore` |
| 应用 | 语言 / 外观 / 新手引导 / 隐私 / 关于 | App 本地 |

App 本地设置（不进设备）：

- 数据：`autoBackup / backupFreq(daily|weekly)` —— App 定时调用 /backup 拉取备份，备份文件存手机
- 应用：`language(9 种) / appearance(system|light|dark) / usageStats / crashReport` —— App 自身外观与语言
- 固件：`autoCheck / channel(stable|beta)` —— App 检查发布源，再走 /ota 推送

---

## 16. v1.1 增量汇总（固件 r4.1；规范全文见 `CHANGES-r4.1.md` D3）

只加不改：v1 的字段、路径、状态码含义都不变；不带 `X-Kobi-Proto: 1.1` 的旧客户端要么照旧可用，要么被明确拒绝（新错误码 + 中文 message）。

| 范围 | 增量 | CHANGES 章节 |
|---|---|---|
| 版本协商 | `hello` 加 `protoMinor`、`boot`、`deviceId`、`pairWindow`、`lastReset`；mDNS TXT 加 `id`/`pm`/`pw`；请求头 `X-Kobi-Proto: 1.1` | §0 |
| 任务回执 | 异步操作响应追加 `task`；`GET /api/v1/tasks`、`GET /api/v1/tasks/{id}`；事件 `task`；只有 `succeeded` 算完成 | §2 |
| 机身确认 | 恢复出厂、清空记忆（`X-Kobi-Confirm: clear-all`）、OTA：1.1 客户端 `202` + `awaiting_confirm`；旧客户端 `428 confirm_required` | §3 |
| 配对加固 | 已有手机时需机身开 3 分钟窗口（否则 `403 pairing_closed`）；全局失败锁定；无随机源 `503 no_entropy`；`?token=` 只在 `/ws`；撤销即时生效、响应 `revoked:true` | §4 |
| 集合 | 列表 `source: file\|backup\|new`；损坏 / I/O 失败 `500 data_corrupt\|io_error` 且禁止回写；`/events` 加 `boot`、序号回卷 `reset:true`；WS 每 20 秒 `ping` | §5 |
| 便签 | 纯文本不截断：首行超 40 字余下进正文 `cont:true` 块；> 2000 字 / 24 块 `400 too_long`；结构化入口超限仍是 `400 bad_value`；旧 App 原样 `text` 不重建块 | §6、D3 |
| 闹钟 | `nextAt` 按本地日历（夏令时正确）；勿扰静音发 `alarm.muted`（一次性算消耗）；只读 `lastRing` | §7 |
| 日程 | 设备新建默认提前量 = `sched.remindLead`；只读 `lastRemind`；事件 `calendar.remind`（`fired`/`late`/`missed`），错过 60 分钟内补响、24 小时内只记「错过」 | §8、D3 |
| 星星 / 白日梦 | `fromDreamId` 稳定关联、两份都写成功才 `201`；全收藏时 `autoPaused` + `409 full` + `evict`；`GET /memory/extract` 提炼进度 | §9 |
| 恢复 | `restore/begin` 的 `apply` 与 `plan`；分块直写临时文件；`GET /restore` 断点续传；按日志提交、任一失败全部回滚；过期会话主动回收 | §10 |
| 自检 / 健康 | AI 自检每个出口落终态、识别与合成分步；`/info.health`（`ota`、`reason`、`degraded`）与内存低水位 | §11、§12 |
| 时限 | 读请求体总时限 15 秒；UI 线程超时后排队任务取消、只回收一次 | §13 |
| 测试替身 | `/__mock/confirm`（GET `?yes=` 或 POST `{"accept"}`）、`/__mock/pairwindow`（不给 `open` = 打开）三方都有 | D3 |

## 17. v1.2 增量汇总（固件 r4.2；规范全文见 `CHANGES-r4.2.md` D3）

只加不改：v1 / v1.1 的字段、路径、状态码含义不变。新内容只对请求头 `X-Kobi-Proto: 1.2` 的客户端可见；App 1.0.2（发 `1.1`）与 1.0.1（不发）看到的与 r4.1 相同（新预设报 `custom`，`/ai` 另加只读 `providerV12`）。

| 范围 | 增量 | CHANGES 章节 |
|---|---|---|
| 版本 | `hello.protoMinor = 2`、`fw = "r4.2"`；`capabilities.features` 加 `tools`、`env`、`bubbles`、`providers`、`otaPull`、`diag`（只给 1.2 客户端） | §1、D2 |
| AI 工具 | `GET /api/v1/tools`（35 个，JSON Schema 参数，`perm`/`confirm`/`ai`/`app`）、`POST /api/v1/tools/call`（`400 bad_args`、`404 unknown_tool`、`403 forbidden`、破坏性工具 `202` + 机身确认任务 `kind:"tool"`、`409 busy`）；事件 `tool.called` | §2 |
| 温湿度 | `GET /api/v1/env`（`state`：`ok`/`missing`/`warming`/`unknown`，补偿后与原始读数、舒适度、日内高低与趋势）、`GET /api/v1/env/history?hours=1..24`（10 分钟一段）；事件 `env.update` | §3、D2 |
| 供应商 | `GET/PATCH /api/v1/providers`、`PUT/DELETE /api/v1/providers/{llm\|asr\|tts}/{id}`、`POST /api/v1/providers/test`；LLM 11 个预设（OpenAI 兼容 / Anthropic / Gemini），ASR·TTS 各 3 个（dashscope / openai / volc）；Key 只收 ks1 密封、只回 `keyMask`；事件 `providers.changed` | §4 |
| 桌面气泡 | `POST/GET /api/v1/bubbles`、`DELETE /api/v1/bubbles/{id}`（`reason`：`disabled`/`source_off`/`rate`/`quiet`/`busy`）；事件 `bubble.shown`、`bubble.dismissed` | §5 |
| 设置 | 新组 `bubble`（`enabled`/`freq`/`quietNight`/`srcSched`/`srcEnv`/`srcWeather`/`srcThought`/`srcApp`）、`env`（`offset` −5.0..2.0 步 0.1、`alerts`）；新字段 `ai.tools`、`voice.asrProvider`/`ttsProvider`、`device.perfStats`；旧客户端看不到，PATCH 报 `unknown_field` | §6 |
| 诊断 / OTA | `GET /api/v1/diag`（脱敏诊断包，同设备「启动与诊断」页导出）；设备拉取式 OTA：`GET/PUT /api/v1/ota/source`、`POST /api/v1/ota/check`、`POST /api/v1/ota/install`（机身确认）；清单签名与防降级见 `docs/OTA.md` | OTA.md |
| 测试 | `api_conformance.py` 350 步（含 v1.2 84 步），mock / 主机 kapi / 模拟器逐条相同；`tools-r4.2.json` 为工具表快照 | D2 |

## 18. v1.3 增量汇总（固件 r4.3；规范全文见 `CHANGES-r4.3.md` D3）

只加不改：v1 / v1.1 / v1.2 的字段、路径、状态码含义不变。新设置只对请求头 `X-Kobi-Proto: 1.3` 的客户端可见；新接口路径对所有已配对客户端可用，但只在 1.3 文档化。App 1.0.2（发 `1.1`）看到的与 r4.2 相同。

| 范围 | 增量 | CHANGES 章节 |
|---|---|---|
| 版本 | `hello.protoMinor = 3`、`fw = "r4.3"`；`capabilities.features` 加 `power`、`persona`、`chats`、`chatSummary`、`mood`、`coredumpUpload`；`limits` 加 `chatSessions` 24、`chatMessagesPerSession` 60、`chatBytes` 1572864、`chatSearchMax` 50、`summaryMaxChars` 400 | §1 |
| 息屏与夜间 | 新组 `power`（`dimAfterMin` 0\|1\|2\|5\|10、`nightMode`、`nightLevel` 1..10、`nightWakeSec` 15\|30\|60）；`GET /api/v1/power`（`active`/`dim`/`off`/`night`/`night_wake`/`ring`）；事件 `power.state` | §2 |
| 人设与称呼 | `kobi.callUser`（0..12 字，无换行 / 控制字符 / `{}`）、`kobi.speechStyle`（`natural`/`brief`/`playful`/`formal`/`classical`）、`kobi.emoji`；`GET /api/v1/persona/preview` | §3 |
| 对话记录 | `GET /api/v1/chats`（游标分页，`400 bad_cursor`）、`GET/DELETE /api/v1/chats/{id}`、`GET /chats/{id}/messages`、`DELETE /chats/{id}/messages/{q}`、`GET /chats/search`、`GET /chats/{id}/export?format=md\|json`、`GET /chats/export`、`DELETE /chats`（`X-Kobi-Confirm: clear-all`）、`DELETE /chats/{id}/summary`；`memory.saveChats`；事件 `chats.changed` | §4 |
| 摘要与记忆 | `ai.autoSummary`、`ai.memoryTopK` 0..12；会话 `summary.state` `none`/`pending`/`ok`/`failed`/`off` | §5 |
| 情绪 | `kobi.mood`、`kobi.moodLevel`（`low`/`normal`/`high`）、`bubble.srcMood`；`GET /api/v1/kobi/mood`；事件 `mood.changed`；气泡来源 `mood` | §6 |
| 崩溃转储 | `GET /api/v1/coredump` 对 1.3 多 `state`/`size`/`at`/`fw`/`elfSha256`/`summary`；`GET /coredump/file`（IDF 闪存转储原样，已脱敏并重算 CRC32；头 `X-Kobi-Sha256`、`X-Kobi-Redacted`、`X-Kobi-Elf-Sha256`、`X-Kobi-Format`；`409 corrupt`）；`DELETE /coredump`；事件 `coredump.available`；解析见固件仓库 `docs/COREDUMP.md` | §7 |
| 测试 | `api_conformance.py` 392 步（含 v1.3 42 步），mock / 主机 kapi / 模拟器逐条相同 | D2 |

---

## CHANGELOG

- v1（2026-12-07，r4.0）：首个冻结版本。
- v1 兼容补充（2026-12-08，r4.0）：只把已有行为写明，`proto` 仍为 1，字段与路径不变，旧 App 不受影响。
  - **不支持的取值**（`spec.py` 的 `KNOWN_UNSUPPORTED`）：App 原型里出现过、本设备不支持的取值，提交时返回 `400 unsupported`（`field` = `组.键`），而不是 `bad_value`，App 据此隐藏选项：
    `display.theme` = `auto`（深浅色手动选择）；`clock.face` = `analog`（设备只保留数字时钟）；`weather.source` = `qweather`（和风需另配 Key，固件未接）；`voice.wakeWord` = `hi` / `hey` / `kk`（ESP32-C5 不能自定义唤醒词）。
  - **角色装饰名称**（`spec.py` 的 `DECOS`）：`capabilities.labels["kobi.deco"]` 是按 `kobi.deco` 下标排列：0 `无`、1–9 原日常装饰（索引不变）；10–12 `圣诞帽`、`冬青夹`、`铃铛围巾`；13–15 `小巫帽`、`南瓜胸针`、`蝙蝠发夹`。旧版客户端可能不绘制新装饰，仍应原样传递已读到的数字。
  - **日程**（§11）：对外字段不变（`date` / `time` / `remind` / `repeat` 字符串）。设备读档时隔离的损坏条目不出现在列表里，按 id 访问返回 `404 not_found`。备份里的 `events.json` 是设备内部格式（`repeat` 为 0..3）；恢复时设备也接受 `repeat` 写成 `none` / `daily` / `weekly` / `monthly`。
  - **请求体超限**（§0）：设备先读完并丢弃请求体，再回 `413 too_large`，客户端不会在发送途中被断开。
- **v1.1（2026-12-09，r4.1，`protoMinor:1`）**：新增内容见 §16 与 `CHANGES-r4.1.md`（D1 → D2 → D3 定稿）。`proto` 仍为 1；§0.1 并入 7 个新错误码（`locked` 扩展用途）；`openapi.json` 版本 `1.1`，加 `tasks`、`memory/extract`、`restore` 查询路径与 `X-Kobi-Proto` 头、便签块 `cont`、闹钟 `lastRing`、日程 `lastRemind` 等字段。App 1.0.2 兼容性见 `CHANGES-r4.1.md` §15。
- **v1.2（2026-12-12，r4.2，`protoMinor:2`）**：新增内容见 §17 与 `CHANGES-r4.2.md`（D1 → D2 → D3 定稿）。`proto` 仍为 1；只对 `X-Kobi-Proto: 1.2` 可见；`openapi.json` 版本 `1.2`（新接口的完整定义以 CHANGES-r4.2.md 为准）。
- **v1.3（2026-12-12，r4.3，`protoMinor:3`）**：新增内容见 §18 与 `CHANGES-r4.3.md`（D1 → D2 → D3 定稿）。`proto` 仍为 1；新设置只对 `X-Kobi-Proto: 1.3` 可见；`openapi.json` 版本 `1.3`。
