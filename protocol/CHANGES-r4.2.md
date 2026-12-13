# Kobi 设备管理协议 v1.2 变更（固件 r4.2 ⇄ App 下一版）

> 状态：**D3 定稿（2026-12-12 CST，随固件 r4.2 发布）**；D1（2026-12-11，动代码前发布）、D2（实现补充）见变更日志。以后 App 子代理按本文件实现；固件实现中的补充记为 D2，发布定稿记为 D3。变更日志最新的在上。
> 原则（与 v1.1 相同）：**v1 / v1.1 的对外字段、路径、状态码含义一律不删不改**，只「加字段 / 加路径 / 加事件类型 / 加错误码 / 加设置项」。
> 版本协商：新客户端发请求头 `X-Kobi-Proto: 1.2`；设备 `hello.protoMinor = 2`。App 1.0.2（发 `1.1`）与 App 1.0.1（不发）行为与 r4.1 完全相同（§7 列出对它们可见的全部差异）。
> 所有新接口都要配对令牌（`Authorization: Bearer …`），错误体沿用 `{"error":{"code","message","field?"}}`。

## 变更日志

- **D3 2026-12-12 CST（定稿）**：与固件 r4.2 实现逐条核对，无新增；API.md §17 汇总、openapi 版本 1.2。
- **D2 2026-12-12 CST（固件实现补充）**：§3.1 `state` 增加 `unknown`（开机后第一次采样之前，约 30 秒内；数值字段为 `null`，`capabilities.features.env` 此时为 `true`）；§1 旧客户端（`X-Kobi-Proto` < 1.2）的 `GET /capabilities` 不含 1.2 新能力与新设置枚举，`enums["ai.provider"]` 只列 v1/v1.1 的 6 个值；`capabilities.features` 另有 `otaPull`、`diag`（见 docs/OTA.md 与 `GET /api/v1/diag`）。mock_server 已实现 1.2（tools / env / bubbles / providers / diag / ota/source），一致性用例 +84（共 350 步，mock / 主机 kapi / 模拟器三份记录逐条相同）。
- **D1 2026-12-11 CST**：新增 §1 能力声明、§2 AI 工具、§3 温湿度、§4 供应商、§5 桌面气泡、§6 新设置组与事件、§7 兼容性、§8 新错误码。

---

## §1 能力与版本

- `GET /api/v1/hello`：`protoMinor: 2`；`fw: "r4.2"`。
- `GET /api/v1/capabilities` 的 `features` 增加：`"tools":true`、`"env":true|false`（`false` = 板上没有检测到 SHTC3）、`"bubbles":true`、`"providers":true`。
- `GET /api/v1/info` 增加：`"idf":"5.5.6"`（原字段，值变化）、`"perf"`（见 §6.3，仅调试开关打开时有数据）。

## §2 AI 工具（内置应用的 function calling，App 也可调用）

### 2.1 `GET /api/v1/tools`

```json
{"rev": 1,
 "items": [
  {"name":"note_add","app":"notes","description":"新建一条便签……",
   "parameters":{"type":"object","properties":{"text":{"type":"string","minLength":1,"maxLength":2000,"description":"便签内容"},"pinned":{"type":"boolean"}},"required":["text"],"additionalProperties":false},
   "perm":"write","confirm":false,"ai":true,"app":true}
 ]}
```
- `perm`：`read` | `write` | `destructive`；`confirm:true` 表示执行前必须在机身上确认。
- `ai` / `app`：该工具是否下发给模型 / 是否允许 App 调用（`app:false` 的工具出现在列表里但 `POST /tools/call` 返回 403）。
- `parameters` 是标准 JSON Schema（draft 2020-12 子集：`type/properties/required/enum/minimum/maximum/minLength/maxLength/pattern/additionalProperties:false`），可以直接作为 OpenAI `tools[].function.parameters` 使用。
- `rev`：工具表版本（固件升级可能变化），App 可缓存。
- 首批 35 个工具见 `docs/DESIGN-r4.2.md` §1.2。

### 2.2 `POST /api/v1/tools/call`

请求：`{"name":"alarm_add","args":{"time":"07:30","label":"起床","repeat":"wd"}}`（`args` 省略视为 `{}`）。

| 结果 | 状态码 | 响应体 |
|---|---|---|
| 成功 | 200 | `{"ok":true,"result":{…工具结果…}}` |
| 需要机身确认 | 202 | `{"ok":false,"status":"awaiting_confirm","task":{…r4.1 任务对象 kind:"tool"…}}`，结果在任务完成后的 `task.result` 与事件 `task` 里 |
| 工具执行失败（业务失败） | 200 | `{"ok":false,"result":{"ok":false,"error":"<code>","message":"…"}}`，例如 `sensor_missing`、`not_found`、`no_data` |
| 参数不合法 | 400 | `bad_args`，`field` = 参数名 |
| 未知工具 | 404 | `unknown_tool` |
| 不对 App 开放 | 403 | `forbidden` |
| 同一确认任务进行中 | 409 | `busy` |

- 机身确认沿用 v1.1 机制（`/__mock/confirm` 测试替身同样适用）；用户 60 秒不确认 → 任务 `expired`，不执行。
- 执行后照常推对应数据事件（`notes.changed` 等，`source:"app"`），另推 `tool.called`（§6.2）。

## §3 温湿度

### 3.1 `GET /api/v1/env`

```json
{"present":true,"state":"ok",
 "tempC":23.4,"rh":46,"rawTempC":25.6,"rawRh":40,"offsetC":-2.2,
 "comfort":{"level":"comfortable","text":"舒适","temp":"comfortable","humidity":"normal"},
 "at":1765462800,
 "day":{"minC":21.0,"maxC":24.1,"minRh":38,"maxRh":52,"trend":"rising"}}
```
- `state`：`ok` | `missing`（未检测到传感器，或连续 3 次读失败；此时数值字段为 `null`）| `unknown`（开机后尚未采样，D2）| `warming`（开机 20 分钟内，补偿仍在逼近，数值可用但误差更大）。
- `comfort.temp`：`cold|cool|comfortable|warm|hot`；`comfort.humidity`：`dry|normal|humid`；`comfort.level` 两者合成：`comfortable` 当且仅当两项都在舒适/适中区间，否则取更严重一项。
- `offsetC` 是本次实际减去的补偿量（基础偏移 + 背光项 + 开机升温项），`rawTempC/rawRh` 是传感器原始读数。
- `trend`：最近 1 小时相对前 1 小时温度变化 `rising`（> +0.3）/`falling`（< −0.3）/`steady`。
- 温度一律摄氏，App 按 `weather.unit` 自行换算（与天气一致）。

### 3.2 `GET /api/v1/env/history?hours=24`

`hours` 1..24（默认 24）。`{"interval":600,"items":[[ts, tempC, rh], …]}`，`ts` 为该 10 分钟段起点（Unix 秒），升序；没有数据的段不出现；`present:false` 时 `items` 为空数组。

## §4 供应商（LLM / ASR / TTS）

### 4.1 `GET /api/v1/providers`

```json
{"llm":{"active":"deepseek","items":[
   {"id":"deepseek","name":"DeepSeek","kind":"openai","baseUrl":"https://api.deepseek.com/v1","model":"deepseek-chat",
    "hasKey":true,"keyMask":"sk-…3f9a","ready":true,"tools":"auto","toolsEffective":"native","preset":true}]},
 "asr":{"active":"dashscope","items":[
   {"id":"dashscope","name":"通义 Paraformer","model":"paraformer-realtime-v2","hasKey":true,"keyMask":"sk-…77c1","keyFrom":"llm:qwen","ready":true,"streaming":true}]},
 "tts":{"active":"dashscope","items":[
   {"id":"dashscope","name":"通义 CosyVoice","model":"cosyvoice-v3-flash","voice":"longxiaochun_v3","hasKey":true,"keyMask":"sk-…77c1","keyFrom":"llm:qwen","ready":true,"streaming":true}]},
 "presets":{"llm":[{"id":"zhipu","name":"智谱 GLM","kind":"openai","baseUrl":"…","model":"glm-4-flash"}, …],
            "asr":[{"id":"volc","name":"火山引擎 · 豆包语音","fields":["appId","key"]}, …],
            "tts":[…]}}
```
- `items` 只列已保存的；`presets` 列全部可选预设（LLM 11 个：deepseek、qwen、moonshot、zhipu、doubao、siliconflow、openrouter、openai、anthropic、gemini、custom；ASR：dashscope、openai、volc；TTS：dashscope、openai、volc）。
- **Key 永不以明文返回**：`hasKey` + `keyMask`（前 3 + `…` + 后 4；Key 短于 10 字符时只给 `"…"`）。
- DeepSeek 语音提供者在继承官方对话 Key 时返回 `keyFrom:"llm:deepseek"`、`hasKey:false` 和空 `keyMask`；`ready` 仍表示实际可用。单独填写后才显示独立 Key 的掩码。DashScope 旧返回值不变。
- `kind`：`openai`（兼容）/ `anthropic` / `gemini`。
- `tools`：`auto|on|off`（用户设置）；`toolsEffective`：`native|fallback|off`（`auto` 时设备是否已因模型不支持而降级为文本协议）。
- `keyFrom`：语音供应商 dashscope 没有单独 Key 时沿用 `llm:qwen` 的 Key（r4 行为）。

### 4.2 `PUT /api/v1/providers/{llm|asr|tts}/{id}`

请求字段（都可选，未给的保持原值；第一次保存时取预设默认）：

| 字段 | 适用 | 约束 |
|---|---|---|
| `baseUrl` | llm 全部、asr/tts `openai` | `http(s)://`，≤159，无空白；`custom` 必填 |
| `model` | 全部 | 1..63 |
| `key` | 全部 | **ks1 密封**（与 v1 `/ai/providers` 相同的 `{"n","c","t"}`），解密后 1..199、无空白；`null` = 删除 Key |
| `appId` | asr/tts `volc` | 1..32 |
| `voice` | tts | 1..63 |
| `tools` | llm | `auto|on|off` |
| `name` | llm `custom` | 1..20 |

返回 200 + 该类的完整视图（同 GET 的 `llm`/`asr`/`tts` 段）。`custom` 之外的 id 必须是预设 id（否则 404 `not_found`）。LLM 最多保存 8 个（满了 409 `full`）。

### 4.3 `DELETE /api/v1/providers/{kind}/{id}`

删除保存的配置与 Key。删的是当前 `active` 时：LLM 退回第一个 `ready` 的；语音退回 `dashscope`。

### 4.4 `PATCH /api/v1/providers`

`{"llm":"zhipu","asr":"volc","tts":"openai"}`（任选）。目标必须已保存且 `ready`，否则 409 `not_configured`（`field` = 类名）。推 `settings.changed`（`ai.provider` 等，§6.1）与 `providers.changed`。

### 4.5 `POST /api/v1/providers/test`

`{"kind":"llm|asr|tts","id":"…"}`（`id` 省略 = 当前）。返回 202 + 任务（kind `provider_test`），任务结果：`{"ok":bool,"error":"auth|quota|bad_request|not_found|server|net|timeout|nocfg","message":"一句话","latencyMs":N}`。LLM 测试发一句「ping」要求回复不超过 5 个字；ASR 测试上传 1 秒内置静音 WAV（只验证鉴权与连通，期望空文本或 `nospeech`）；TTS 测试合成「你好」并在 Kobi 上播放。同一时刻只跑一个测试（409 `busy`）。

### 4.6 与 v1/v1.1 的关系

- `GET /api/v1/ai`、`PUT/DELETE /api/v1/ai/providers/{qwen|deepseek|custom|openai|moonshot}`、`POST /api/v1/ai/test` 保持原样，内部转新层；`/ai` 视图只列这 5 个旧预设。
- 设置 `ai.provider` 对 1.2 客户端的枚举扩展为 11 个 id；对旧客户端，若当前 LLM 是新预设，则 `ai.provider` 报 `"custom"`，`/ai` 增加只读字段 `"providerV12":"<真实 id>"`（旧 App 忽略未知字段）。旧客户端 `PATCH ai.provider` 仍只接受旧 5 个值。

## §5 桌面气泡

### 5.1 `POST /api/v1/bubbles`

请求：`{"text":"快递到楼下了","ttl":8,"important":false,"action":{"page":"notes"}}`
- `text` 1..60 字（码点），不得含换行（多余空白折叠）；`ttl` 4..30 秒（默认 8）；`important`：静默时是否排队等待（默认 false = 静默时直接丢弃）；`action.page` 可选，取值同工具 `open_page`。
- 返回 200：`{"id":"b1a2b3c4","shown":true|false,"queued":bool,"reason":null|"disabled"|"source_off"|"rate"|"quiet"|"busy"}`。
  - `disabled`：总开关关；`source_off`：`bubble.srcApp` 关；`rate`：超过频率上限；`quiet`：勿扰/夜间/息屏/不在桌面（`important:true` 时 `queued:true`）；`busy`：屏幕上已有气泡且队列满。
- 来源记为 `app`，受同一套频率上限约束。

### 5.2 `GET /api/v1/bubbles`

`{"current":null|{bubble},"queue":[…],"recent":[…最近 20 条…]}`；`bubble = {"id","text","source":"sched|env|weather|thought|app|ai","at","ttl","state":"shown|dismissed|expired|tapped|queued|dropped"}`。

### 5.3 `DELETE /api/v1/bubbles/{id}`

收起正在显示或排队的气泡；已结束的返回 404。

## §6 设置与事件

### 6.1 新设置组 / 字段（`GET/PATCH /api/v1/settings` 统一读写）

| 组.字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `bubble.enabled` | bool | true | 总开关 |
| `bubble.freq` | `low|normal|high` | `normal` | 频率档（每小时 1/3/6，日上限 12/30/60） |
| `bubble.quietNight` | bool | true | 夜间时段（`display.nightFrom/nightTo`）不冒气泡 |
| `bubble.srcSched` / `srcEnv` / `srcWeather` / `srcThought` / `srcApp` | bool | true/true/true/true/true | 各来源开关（`srcThought` 只在 AI 已配置时有效） |
| `env.offset` | number | −1.5 | 基础偏移（°C，−5.0..2.0，步 0.1） |
| `env.alerts` | bool | true | 温湿度越界时冒气泡 |
| `ai.tools` | bool | true | AI 工具总开关 |
| `ai.provider` | enum | 不变 | 1.2 客户端枚举扩展（§4.6） |
| `voice.asrProvider` | `dashscope|openai|volc` | `dashscope` | 也可用 `PATCH /providers` 改 |
| `voice.ttsProvider` | `dashscope|openai|volc` | `dashscope` | 同上 |

旧客户端（`X-Kobi-Proto` < 1.2）：`GET /settings` **不返回** `bubble`、`env` 组与 `ai.tools`、`voice.asrProvider/ttsProvider` 字段（避免旧 App 对未知组做全量回写时出错）；`PATCH` 带这些字段返回 400 `unknown_field`（v1 原有行为）。

### 6.2 新事件（`/events` 与 WebSocket）

| type | data |
|---|---|
| `tool.called` | `{"name","by":"ai|voice|app","ok":bool,"error":null|code}` |
| `env.update` | `{"tempC","rh","comfort":"…","state"}`（每 10 分钟一次，或 state 变化时立即） |
| `bubble.shown` | bubble 对象 |
| `bubble.dismissed` | `{"id","how":"tap|swipe|expired|api|nav"}` |
| `providers.changed` | `{"kind":"llm|asr|tts","source":"device|app|ai"}`（不含任何 Key 信息） |

旧客户端也会收到这些事件（v1 规定未知事件类型忽略）。

### 6.3 性能统计（调试开关）

`PATCH /settings` `device.perfStats: bool`（默认 false，1.2 新字段）。打开后 `GET /info` 的 `perf`：`{"fps":{"avg","min","p95FrameMs"},"render":{"avgMs","maxMs"},"flush":{"avgMs","maxMs"},"touch":{"rateHz","latencyMsAvg","latencyMsMax"},"window":秒}`（最近一个窗口，默认 10 秒）。关闭时 `perf:null`。诊断页同样可看。

## §7 兼容性（App 1.0.2 / 协议 1.1）

- 1.0.2 用到的所有路径、字段、状态码不变。新预设、新设置组、新字段只对 `X-Kobi-Proto: 1.2` 显示（§4.6、§6.1）。
- `/ai/providers/{preset}` 写入的 Key 现在存 NVS（不再写 ai.json），对 App 不可见。
- `GET /info.idf` 从 `"5.5.4"` 变为 `"5.5.6"`（1.0.2 只显示）。
- 备份（`/backup`）不包含任何 Key（与 v1 相同），也不包含 `env24.bin`（趋势数据不备份）。

## §8 新错误码

| code | 状态码 | 场景 |
|---|---|---|
| `unknown_tool` | 404 | 工具名不存在 |
| `bad_args` | 400 | 工具参数不合法（`field` = 参数名） |
| `forbidden` | 403 | 工具不对 App 开放 |
| `sensor_missing` | 200（工具结果内）/ 409（`/env/history` 不用，返回空） | 温湿度传感器缺失 |
| `not_configured` | 409 | 切换到未配置好的供应商（v1.1 已有，复用） |
