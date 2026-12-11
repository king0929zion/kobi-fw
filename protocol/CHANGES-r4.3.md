# Kobi 设备管理协议 v1.3 变更（固件 r4.3 ⇄ App 下一版）

> 状态：**D3 定稿（2026-12-12 CST，随固件 r4.3 发布）**，内容与 D2 相同。历史：D1 草案（动代码前发布）→ D2 固件实现补充 → D3 发布定稿。App 线按本文件实现；字段名以本文件为准，D2/D3 只加不改，若必须改会在变更日志写明。
> 原则：v1 / v1.1 / v1.2 的路径、字段、状态码含义一律不删不改，只加。
> 版本协商：新客户端发 `X-Kobi-Proto: 1.3`；设备 `hello.protoMinor = 3`、`fw: "r4.3"`。App 1.0.2（发 `1.1`）与 1.2 客户端看到的 `/settings`、`/capabilities` 与 r4.2 完全相同（§9）。
> 所有新接口都要配对令牌；错误体沿用 `{"error":{"code","message","field?"}}`。设计依据见 `docs/DESIGN-r4.3.md`。

## 变更日志

- **D3 2026-12-12 CST（发布定稿）**：随固件 r4.3 发布，内容与 D2 相同，无字段变化。
- **D2 2026-12-12 CST（固件实现补充，只加不改）**：§4 列表项（`GET /chats`）不含 `firstQ`/`lastQ` 与 `summary.text/upto`（只有 `summary.state/at`），读详情 `GET /chats/{id}` 才有；`summary.state` 在 AI 未配置或 `ai.autoSummary=false` 时为 `off`（已有摘要仍报 `ok`）；导出类响应带 `Content-Disposition`。§4 删除一条**已被摘要覆盖**的消息时，摘要一并清除（不保留被删内容），下一轮按需重新生成。§7 `coredump.available` 在 App 拉 `GET /events`（或 WebSocket 连上）时推送，每次开机 / 每次擦除后最多一次；`GET /coredump` 对 1.3 客户端总有 `state`（无转储 = `none`）。§7 `/coredump/file` 的内容是 **ESP-IDF 闪存转储原样**（24 字节头 + ELF + CRC32），不是裸 ELF：设备只在 ELF 区内脱敏并**重算 CRC32**，`esp-coredump` 用 `--core-format raw` 直接解析；新增响应头 `X-Kobi-Format`（`idf-raw-crc32` 正常 / `idf-raw-badcrc` 原转储 CRC 就不对、未重算 / `elf` 非闪存布局）。文件名仍是 `.elf`（D1 定的，不改）。§6 `curious` 的 `cause=app`：某台已配对手机本次开机后第一次带令牌请求，或距它上次请求 ≥ 600 秒。
- **D1 2026-12-12 CST**：§1 能力、§2 息屏与夜间（`power` 组）、§3 人设与称呼、§4 对话记录、§5 上下文摘要、§6 情绪、§7 崩溃转储、§8 事件、§9 兼容、§10 错误码。

---

## §1 能力与版本

- `GET /api/v1/hello`：`protoMinor: 3`，`fw: "r4.3"`。
- `GET /api/v1/capabilities`（1.3 客户端）`features` 增加：`"power":true`、`"persona":true`、`"chats":true`、`"chatSummary":true`、`"mood":true`、`"coredumpUpload":true`。
- `capabilities.limits` 增加：`{"chatSessions":24,"chatMessagesPerSession":60,"chatBytes":1572864,"chatSearchMax":50,"summaryMaxChars":400}`。

## §2 息屏与夜间（设置组 `power`，1.3 新组）

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `power.dimAfterMin` | int | 0 \| 1 \| 2 \| 5 \| 10 | `0` | 无人触摸 N 分钟后暗屏（背光 = max(4%, 亮度×20%)）；0 = 不暗屏。≥ `display.screenOffSec` 时不暗屏直接息屏 |
| `power.nightMode` | bool | | `false` | 夜间模式：在 `kobi.nightFrom`–`kobi.nightTo` 时段，闲置 60 秒后 Kobi 睡着、屏幕极暗（代替 `kobi.nightSleep` 的熄屏） |
| `power.nightLevel` | int | 1..10 | `3` | 夜间背光 % |
| `power.nightWakeSec` | int | 15 \| 30 \| 60 | `30` | 夜间被触摸唤醒后，闲置多少秒回到极暗 |

- 夜间时段仍由 `kobi.nightFrom/nightTo` 决定，本版不改它们的含义与默认值。
- 触摸唤醒：暗屏 / 夜间时第一次触摸只唤醒，不作为点击。闹钟、计时结束、日程到点会点亮屏幕。
- r4.3 起 `bubble.quietNight` 在 `kobi.nightSleep` **或** `power.nightMode` 开启时按该时段静默（r4.2 只认 nightSleep）。

`GET /api/v1/power` → `{"state":"active|dim|off|night|night_wake|ring","backlight":0..100,"nightWindow":true|false,"since":ts}`（只读）。

## §3 人设与称呼

设置（组 `kobi` / `ai`，1.3 新字段）：

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `kobi.callUser` | str | 0..12 字（码点），不得含换行、控制字符、`{` `}` | `""` | Kobi 对用户的称呼；`""` = 不刻意称呼 |
| `kobi.speechStyle` | enum | `natural` \| `brief` \| `playful` \| `formal` \| `classical` | `"natural"` | 说话风格：自然 / 简短 / 俏皮 / 正式 / 古风宫廷 |
| `kobi.emoji` | bool | | `false` | 回复里允许 emoji（设备只显示字库内符号） |

已有并继续使用：`device.name`（Kobi 名字）、`kobi.personality`、`ai.persona`（自定义人设，非空时性格/风格作补充）。

`GET /api/v1/persona/preview` → `{"text":"…设备实际使用的人设系统提示片段…","chars":N}`（不含记忆与对话；不含任何 Key）。

## §4 对话记录

会话对象：
```json
{"id":"12","title":"周末去哪玩","createdAt":1765400000,"updatedAt":1765462800,"count":42,"firstQ":1,"lastQ":42,
 "summary":{"text":"…","upto":18,"at":1765460000,"state":"ok|none|pending|failed|off"},"bytes":20480}
```
消息对象：`{"q":7,"role":"user|ai","text":"…","t":1765461000}`（`q` 会话内单调递增、删除不复用；r4.2 留下的旧消息 `t` 取会话时间）。

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/chats?limit=20&cursor=<opaque>` | `{"rev","items":[会话对象（不含 summary.text）],"next":<cursor>\|null,"usage":{"sessions","bytes"}}`，`limit` 1..50，按 `updatedAt` 降序 |
| GET | `/api/v1/chats/{id}` | 会话对象（含 `summary.text`）；不存在 404 |
| GET | `/api/v1/chats/{id}/messages?before=<q>&limit=50` | `{"items":[消息…升序],"next":<q>\|null}`：取 `q < before` 的最新 `limit` 条（省略 `before` = 最新）；`limit` 1..100 |
| GET | `/api/v1/chats/search?q=<文本>&limit=20` | `q` 1..32 字，不区分大小写子串匹配；`{"items":[{"chatId","q","role","t","snippet"}],"truncated":bool}`；`limit` 1..50；`snippet` ≤ 60 字，命中处前后截取 |
| GET | `/api/v1/chats/{id}/export?format=md\|json` | md：`text/markdown; charset=utf-8`；json：`{"chat":会话对象,"messages":[…]}` |
| GET | `/api/v1/chats/export` | 全部会话 JSON：`{"exportedAt","fw","chats":[{"chat":…,"messages":[…]}]}`，分块传输 |
| DELETE | `/api/v1/chats/{id}` | 删除会话（含摘要）→ 204 |
| DELETE | `/api/v1/chats/{id}/messages/{q}` | 删除单条 → 204；不存在 404 |
| DELETE | `/api/v1/chats` | 清空全部；必须带 `X-Kobi-Confirm: clear-all`，否则 400 `bad_value` |
| DELETE | `/api/v1/chats/{id}/summary` | 清除摘要（下一轮按需重生成）→ 204 |

- 容量：会话 ≤ 24、每会话 ≤ 60 条（更早的由摘要覆盖）、总量 ≤ 1.5 MiB；超出按 `updatedAt` 从旧到新整会话轮转（正在打开的会话除外），推 `chats.changed {op:"rotated"}`。
- 设置 `memory.saveChats`（bool，默认 true，1.3）：关掉后新对话不落盘。
- `rev` 每次会话变化 +1，可用于增量刷新。
- `cursor` 不透明字符串，原样带回；过期（期间有轮转/删除）时返回 400 `bad_cursor`，App 从头再拉。

## §5 上下文摘要与记忆召回

设置（组 `ai`，1.3）：

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `ai.autoSummary` | bool | | `true` | 长对话自动摘要（需已配置 AI 且联网；未配置时不生成，退回截断） |
| `ai.memoryTopK` | int | 0..12 | `6` | 每轮最多带入几颗相关星星（`ai.useMemory` 关时不带） |

摘要状态见会话对象 `summary.state`：`none`（不需要）/ `pending`（下一轮回复后生成）/ `ok` / `failed`（连续 3 次不合格，本会话停止尝试）/ `off`（关闭或 AI 未配置）。

## §6 情绪

设置（1.3）：

| 键 | 类型 | 范围 | 默认 | 说明 |
|---|---|---|---|---|
| `kobi.mood` | bool | | `true` | 情绪状态机总开关；关 = r4.2 行为（默认表情 + 打盹） |
| `kobi.moodLevel` | enum | `low` \| `normal` \| `high` | `"normal"` | 情绪变化的灵敏度；`low` 不出情绪气泡 |
| `bubble.srcMood` | bool | | `true` | 情绪气泡（重逢问候、无聊、早安），受气泡频率与静默约束 |

`GET /api/v1/kobi/mood` → `{"enabled":true,"state":"calm|happy|curious|bored|sleepy|sleeping|shy","expression":"<引擎表情 id>","since":ts,"cause":"touch|chat|idle|night|reunion|poke|notify|app|none"}`。
气泡对象 `source` 枚举增加 `mood`（对所有客户端都原样返回 `"mood"`；见 §9）。

## §7 崩溃转储

扩展 v1 的 `GET /api/v1/coredump`（1.3 客户端多出的字段用 `+` 标记）：
```json
{"present":true,"reason":"panic",
 "+state":"ok|overflow|corrupt|none","+size":41234,"+at":1765462800,"+fw":"r4.3","+elfSha256":"9f3c…（16 字节 hex）",
 "+summary":{"task":"lvgl","pc":"0x4200abcd","cause":"Load access fault","causeCode":5,"backtrace":["0x4200abcd","0x42001234"],"btCorrupted":false}}
```
| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/coredump/file` | 脱敏后的 ELF 转储（`application/octet-stream`，`Content-Disposition: attachment; filename="kobi-coredump-r4.3-<时间>.elf"`）；头 `X-Kobi-Sha256`（脱敏后文件）、`X-Kobi-Redacted`（覆盖处数）、`X-Kobi-Elf-Sha256`、`X-Kobi-Format`（D2）。内容是 IDF 闪存转储原样（头 + ELF + CRC32，脱敏后 CRC 已重算）。无转储 404 `not_found`；`state=overflow/corrupt` 时 409 `corrupt` |
| DELETE | `/api/v1/coredump` | 擦除转储分区与摘要 → 204（App 上传成功后调用） |

- 脱敏：设备已知的全部秘密（供应商 / 语音 Key、Wi-Fi 密码、配对令牌、会话密钥）在转储中的明文出现处覆盖为 `*`；`Bearer `、`Authorization:`、`x-api-key:`、`api-key=` 之后到行尾覆盖。**摘要不含任何内存内容。**
- 事件 `coredump.available`（§8）：设备有未上交转储时，App 订阅事件通道后推一次（每次连接最多一次）。
- 解析：用同版本发布附带的 `kobi_os_fw.elf`（Release 附件，SHA-256 前 16 字节应等于 `elfSha256`），`esp-coredump info_corefile --core <文件> --core-format raw kobi_os_fw.elf`（D2 更正：D1 写的 `elf` 不对）。详见固件仓库 `docs/COREDUMP.md`。

## §8 新事件

| type | data |
|---|---|
| `power.state` | `{"state","backlight"}`（状态变化时，同状态不重复） |
| `chats.changed` | `{"id":"12"\|null,"op":"created\|updated\|deleted\|cleared\|rotated\|summary","rev"}` |
| `mood.changed` | `{"state","prev","cause"}`（同一状态 10 秒内不重复推） |
| `coredump.available` | `{"state","at","fw","size"}` |

旧客户端也会收到（v1 规定未知事件类型忽略）。

## §9 兼容性

- 1.2 / 1.1 / 1.0 客户端：`GET /settings` 不含 `power` 组及 §3/§4/§5/§6 新字段；`PATCH` 带它们 → 400 `unknown_field`（原有行为）；`/capabilities` 与 r4.2 相同（`protoMinor` 在 `hello` 里为 3，旧 App 只显示）。
- `GET /api/v1/coredump` 对旧客户端只返回 `present`、`reason`（与 r4.2 相同）。
- 气泡 `source` 新值 `mood` 对所有客户端可见（旧 App 1.0.2 不读 `/bubbles`；1.2 客户端应把未知来源按普通气泡显示）。
- 备份 / 恢复：会话文件新格式（带 `q`、`t`、`sum`），r4.2 固件恢复时忽略新字段。

## §10 新错误码

| code | 状态码 | 场景 |
|---|---|---|
| `bad_cursor` | 400 | 分页游标无效或已过期 |
| `corrupt` | 409 | 转储溢出或校验失败，无法提供文件（摘要仍可读） |

（`not_found`、`bad_value`、`unknown_field` 沿用。）
