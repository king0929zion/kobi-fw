# Kobi 设备管理协议 v1.1 变更（固件 r4.1 ⇄ App 1.0.2）

> 状态：**D3（随固件 r4.1 发布定稿，2026-12-09 CST）**。D1 2026-12-08 12:27 CST 动代码前发布；D2 12:33 CST 随固件实现补充；D3 = 固件 r4.1 的实际行为（以 mock_server / 主机 kapi / 模拟器三方一致性 266 步为准）。变更日志最新的在上。
> **App 1.0.2 按 D1/D2 发布**，D3 没有改动 D1/D2 的任何已定字段与状态码；与 App 1.0.2 的实测兼容结论见文末 §15。
> 原则：**v1 的对外字段、路径、状态码含义一律不删不改**，新东西只做「加字段 / 加路径 / 加事件类型 / 加错误码」。
> 旧 App（1.0.1，不发 `X-Kobi-Proto`）要么照旧能用，要么被**明确拒绝**（带新错误码和中文 message，不会被误报成功）。

## 变更日志

- **D3 2026-12-09 CST（固件 r4.1 定稿；以下全部是实际已实现的行为，附加为主，不改 D1/D2 已定内容）**：
  - **便签上限的准确口径**（§6）：
    - 纯文本入口（只给 `text`）：`text` 超过 **2000 个字符（Unicode 码点）**，或 UTF-8 超过 7999 字节 → `400 too_long`，`field:"text"`，message「内容超过 2000 字，设备放不下，未保存」；切块后超过 24 块 → `400 too_long`（「最多 24 块」）。整条拒绝，不截断，原便签不变。
    - 结构化入口（给 `title`/`blocks`，App 1.0.2 走这条）：`title` > 40 字、单块 `v` > 500 字、块数 > 24 → **`400 bad_value`**（`field` = `title` / `blocks`，**不是** `too_long`）；结构化入口**不检查总字数**（最大 40 + 24×500）。
    - 输入块里的 `cont` 只在 `t:"text"` 块上保留；勾选块带 `cont` 时设备丢弃该键（不报错）。
    - 读回 `text` 的拼接：**空块跳过、标题为空时第一块前不加换行**。因此「末尾只有一个换行」「首行为空」这两种纯文本读回会少掉那个换行（字不丢，见 §15）。
    - 设备内部字符串拷贝一律按 UTF-8 字符边界截断（修 r4.1 早期 428 提示被截成半个汉字导致响应非法 UTF-8）。
  - **日程错过提醒**（§8 新增，设备本地行为 + 只读字段 + 新事件）：
    - 每 20 秒检查一次。提醒时刻在 **60 分钟内** 才发现（开机、睡眠、时钟跳变）→ 照常响铃弹横幅，横幅注明「已过 N 分钟」，结果 `late`；**超过 60 分钟、24 小时以内**的 → 不响不弹，只在通知列表记一条「错过提醒 · HH:MM」，结果 `missed`；更早的不补报。新建 / 改时间时把当前分钟记为已处理（之前的发生不算错过）。
    - 日程对象增加**只读** `lastRemind: null | {"at":Unix 秒,"result":"fired"|"late"|"missed"}`（设备写入，不加 `ver`；PUT/PATCH 里带了会被忽略）。mock 没有时钟驱动的提醒，`lastRemind` 恒为 `null`。
    - 新事件 **`calendar.remind`** `{"id","title","result":"fired"|"late"|"missed","late":秒}`（每次提醒结果推一次）。mock 不推（无时钟）；App 可忽略。
  - **Base64 严格解码**（§2.4 / 配对）：`proof`、`sealed.n/c/t`、令牌持久化字段一律标准 Base64，`=` 位置或个数不对、长度余 1、非规范尾位 → 视为无效（配对 `401 bad_code`、sealed 字段 `400 bad_value`）。App 1.0.2 用 `java.util.Base64` 标准编码，不受影响。
  - **WebSocket**：`hello` 带 `boot` 与 `pairWindow`；设备每 20 秒发 `{"type":"ping","seq":N}`；单个连接发送超过 3 秒即关闭该连接；令牌撤销后 1 秒内关闭（D2 已述，D3 确认实现）。
  - **请求时限**（§13，确认实现）：读请求体总时限 15 秒，单次读超时 5 秒、**连续 3 次**读超时即放弃并关闭连接；UI 线程任务超时（10 秒，`504 timeout`）后排队任务被取消，不在 504 之后再改数据；超时晚完成只回收一次。
  - **网页管理码**（§4，确认实现）：`X-Kobi-Code` 错 5 次关闭配对窗口；mDNS TXT `id=` / `pm=1` / `pw=0|1` 已实现。
  - **OTA 健康确认**（§12，确认实现）：界面无响应时 30 秒后复查，仍无响应才判失败回滚；数据分区不可写 → 不确认、提示重启回旧版。可选传感器缺失记 `health.degraded`（`imu`/`env`/`rtc`/`audio`），不阻止确认。
  - **`pair.window` 事件不存在**：设备不推这个事件（配对窗口状态看 `hello.pairWindow`、mDNS TXT `pw`、WS `hello`）。D2 期间 mock 在 `/__mock/pairwindow` 时会推它，已删除，三方一致。
  - **测试替身接口**（真机没有，路径 `/__mock/*`，不需要令牌）：
    - `POST /__mock/pairwindow`：body `{"open":false}` 关闭；**不给 `open`（含空 body）= 打开 3 分钟**（与 App 1.0.2 测试替身的写法一致）；返回 `{"open","expiresIn"}`。D3 起 mock / 主机 kapi / 模拟器（`kobi_sim --http`）**三方都有**（D2 只有 mock）。
    - `/__mock/confirm`：`GET ?yes=1|0`，或 **`POST {"accept":true|false}`**（D3 新增别名，兼容 App 1.0.2 测试替身）；返回 `{"task":id|null}`。三方都有。
    - 仅 App 1.0.2 自带的测试替身有、固件侧替身没有：`/__mock/corrupt`、`/__mock/fail`、`/__mock/reboot`、`/__mock/log`（固件侧用主机 C 测试 `tests/test_r41.c` 的写失败注入覆盖同样的场景）。
  - **恢复出厂重复请求**：已有一个 `factory_reset` 任务在 `awaiting_confirm` / `running` 时再请求 → `409 busy`（D1/D2 未写明，三方一致）。
  - 版本号：`hello.fw` / `GET /info.fw` = `"r4.1"`；`proto` 仍为 `1`，`protoMinor` = `1`。
- D2 2026-12-08 12:33 CST（实现中补充，均为附加，不改 D1 已定内容）：
  - 写盘失败：只有数据分区只读时才是 `507 storage_readonly`，其他写失败一律 `500 io_error`（`field` = 集合名或文件名）。
  - OTA：`POST /ota/begin`（1.1）成功返回 **202**（等确认）；`GET /ota` 的 `state` 增加 `awaiting_confirm`；旧客户端 `428` 在验签之前返回（不擦写分区）。
  - 便签块的 `cont` 只出现在 `t:"text"` 块上；勾选块不会有。
  - 闹钟对象的 `lastRing` 由设备写入，不算内容修改（不加 `ver`）。
  - WebSocket `hello` 增加 `boot`；设备每 20 秒发 `{"type":"ping","seq":N}`，App 收到忽略即可（也可用来判断连接活着）。
  - `hello.pairWindow.expiresIn`：设备尚无已配对手机时为 `null`（不限时）。
  - `POST /dreams/generate` 请求体可为 `{"evict":"<id>"}`（仅在收到 `409 full` + `evict` 后使用）。
  - 测试替身（mock_server / 模拟器 / 主机 kapi）：`GET /__mock/confirm?yes=1|0` 模拟在机身按「确认 / 取消」（返回 `{"task":id|null}`）。真机没有这个接口。
- D1 2026-12-08 12:27 CST：首版草案。

---

## 0. 版本协商

| 项 | 内容 |
|---|---|
| 设备声明 | `GET /api/v1/hello` 增加 `"protoMinor":1`、`"boot":"<8 位十六进制，每次开机随机>"`、`"deviceId":"KB-xxxxxx"`（= `sn`，便于按 ID 重新发现）、`"pairWindow":{"open":bool,"expiresIn":秒}`、`"lastReset":null\|{"state":"done"\|"failed","ts":Unix 秒,"failed":[…]}`。`proto` 仍为 `1`。 |
| mDNS TXT | 增加 `id=<deviceId>`、`pm=1`（protoMinor）、`pw=0\|1`（配对窗口是否开着）。原有 `proto/fw/sn/paired` 不变。 |
| App 声明 | 新 App 每个请求带头 **`X-Kobi-Proto: 1.1`**。不带 = 旧客户端（1.0.1）。 |
| 只对 1.1 客户端生效的行为 | ① 敏感操作走「机身确认 + 任务」（§3）；旧客户端调这些接口得到 `428 confirm_required`。② 其余新增全是附加字段，旧客户端忽略即可。 |

## 1. 新错误码（加入 API.md §0.1）

| HTTP | code | 含义 | 何时 |
|---|---|---|---|
| 403 | `pairing_closed` | 配对窗口没开 | 设备已有手机配对、而机身没打开「配对新手机」时调 `/pair/start` |
| 428 | `confirm_required` | 该操作需要机身确认，旧客户端不支持 | 旧客户端调 `factory-reset`、`DELETE /stars`（清空记忆）、`/ota/begin` |
| 409 | `awaiting_confirm` | 任务还在等机身确认 | 1.1 客户端在 OTA 未确认时上传分块 |
| 500 | `data_corrupt` | 集合主档与备份都损坏 | 读写 notes / calendar / alarms / stars / dreams；**设备不回写、原文件保留**；`field` = 集合名 |
| 500 | `io_error` | 存储读写失败（不是内容坏） | 同上；或恢复 / 写盘失败；`field` = 文件名或集合名 |
| 503 | `no_entropy` | 设备没有可靠随机源 | `/pair/start`（拒绝开启配对，而不是用伪随机数发令牌） |
| 400 | `too_long` | 内容超出设备能完整保存的上限 | 便签纯文本入口放不下（总字数 / 块数 / 单块字数），**整条拒绝，不截断** |
| 423 | `locked` | （已有）配对或管理码失败过多 | 现在也用于「全局失败锁定」，带 `retryAfter` 秒 |

## 2. 统一任务回执（Task）

所有「受理后异步完成」的操作（恢复、恢复出厂、清空记忆、OTA、AI 自检、提炼记忆、生成白日梦、硬件自检、Wi-Fi 连接）在原响应里**追加** `task` 字段（旧字段照旧保留）：

```json
{"task":{"id":"t3f9a01c2","kind":"restore","state":"running","progress":40,
         "createdAt":1765190000,"updatedAt":1765190004,
         "result":null,"error":null,"failed":[]}}
```

| 字段 | 说明 |
|---|---|
| `kind` | `restore` \| `factory_reset` \| `clear_memory` \| `ota` \| `ai_test` \| `memory_extract` \| `dream_generate` \| `selftest` \| `wifi_connect` |
| `state` | `accepted`（已受理）→ `awaiting_confirm`（等机身确认，可选）→ `running`（进行中）→ 终态 `succeeded` \| `failed` \| `cancelled`（机身点了取消 / App abort）\| `expired`（确认超时 60 秒、会话超时） |
| `progress` | 0..100 或 `null` |
| `result` | 成功时的结果对象（各 kind 自定，如恢复 `{"files":n,"settings":{"applied":n,"skipped":[…]}}`） |
| `error` | 失败时 `{"code","message"}`（code 用 §0.1 / §1 的错误码） |
| `failed` | 失败项列表 `[{"item":"stars.json","code":"io_error","message":"写入失败"}]`；部分成功也必须列出 |

- `GET /api/v1/tasks/{id}` → `{"task":{…}}`；`GET /api/v1/tasks` → `{"items":[最近 8 个]}`。设备内存里保留最近 8 个任务；重启后只保留 `factory_reset` 的终态（见 `hello.lastReset`）。
- 事件 `task`：`data` = task 对象，每次 state 变化推一次（进度每 25% 推一次）。
- **只有终态 `succeeded` 才算完成**。App 不得以 HTTP 2xx 判定完成。
- 旧事件（`restore`、`ota`、`ai.test`、`selftest`）照推，内容不变；`restore` 事件的 `state` 现在也会是 `failed`（之前部分失败也发 `done`）。

## 3. 敏感操作：机身确认（仅 1.1 客户端；旧客户端 `428 confirm_required`）

| 操作 | 请求 | 响应 |
|---|---|---|
| 恢复出厂 | `POST /api/v1/factory-reset {"confirm":"factory-reset"}` | `202 {"resetting":false,"task":{"kind":"factory_reset","state":"awaiting_confirm"}}`；设备弹「App 请求恢复出厂」确认框（60 秒） |
| 清空记忆 | `DELETE /api/v1/stars` + `X-Kobi-Confirm: clear-all` | `202 {"deleted":null,"task":{"kind":"clear_memory","state":"awaiting_confirm"}}`；确认后 `succeeded`，`result.deleted` = 删掉的颗数 |
| 升级 | `POST /api/v1/ota/begin {…}` | 验签通过后 `202 {"chunkMax":65536,"task":{"kind":"ota","state":"awaiting_confirm"}}`；确认前 `PUT /ota/chunk` → `409 awaiting_confirm` |

- 机身点「取消」→ `cancelled`；60 秒无操作 → `expired`。
- **恢复出厂的结果核实**：确认后设备进入 `running` 并推 `task`（尽力而为，可能来不及送达），清除 NVS 与 /data、核对清除结果、写入重置记录后重启。重启后 `GET /hello`（开放接口）的 `lastReset` = `{"state":"done"\|"failed","ts","failed":[…]}`，`paired=false`。App 应：先显示「设备正在重置」→ 通过 mDNS（`id=`）/ `hello` 找回设备 → `lastReset.state=="done"` 才显示成功并忘记配对；`failed` 或找不到设备显示「未知，请查看设备屏幕」，**不要先忘记设备**。`lastReset` 在下一次配对成功后清除。

## 4. 配对与管理码加固

- **配对窗口**：
  - 设备**没有任何已配对手机**时（首次设置），配对窗口自动可用（与 r4.0 相同，屏幕码本身即机身在场证明）。
  - 已有手机配对时，必须在机身「设置 › 手机 App › 配对新手机」打开**限时 3 分钟**的窗口；窗口外 `POST /pair/start` → `403 pairing_closed`（旧 App 同样被拒，message 指引去机身打开）。打开窗口这一步就是「第二部手机的机身确认」；屏幕配对码旁显示请求方 `clientName`。
  - 配对成功、窗口超时、机身点关闭 → 窗口关闭。`hello.pairWindow` / TXT `pw` 反映状态。
- **失败限制**：每个配对会话 5 次错码 → `423 locked`（同 v1）；另加**全局**计数：10 分钟内累计 10 次错码 → 15 分钟内所有 `/pair/*` 返回 `423 locked` + `retryAfter`。r3 网页管理的 `X-Kobi-Code` 同样计数：5 次错 → 窗口关闭（需机身重开）。管理码在窗口到期后失效。
- **无随机源**：宿主报告随机源不可用时 `/pair/start` → `503 no_entropy`。
- **令牌不进 URL**：`?token=` 只在 `GET /api/v1/ws` 上接受（旧 App 兼容）；其余路径的 `?token=` 一律忽略（按未带令牌处理 → 401）。1.1 客户端 WebSocket 握手改用 `Authorization: Bearer` 头。
- **撤销**：`DELETE /pair`、`DELETE /clients/{id}` 立即生效：该令牌之后的 HTTP 请求 `401 unauthorized`，已建立的 WebSocket 在 1 秒内被设备关闭。响应增加 `"revoked":true`（设备已撤销授权）。App 离线解除时只能显示「仅本机已忘记」。

## 5. 集合读写（notes / calendar / alarms / stars / dreams）

- **读档状态**：列表响应增加 `"source":"file"\|"backup"\|"new"`（`backup` = 主档损坏、已从健康备份读出；`new` = 首次创建、真没有文件）。
  - 主档 + 备份都损坏 → `500 data_corrupt`；读失败 → `500 io_error`。**这两种情况下所有写入（POST/PUT/PATCH/DELETE）同样被拒，原文件不动**；设备端页面也不回写。只有 `new` 从空集合开始。
  - 从备份读出后第一次成功写入会把主档修好。
- **写入结果**：写盘失败一律 `507 storage_readonly`（只读）或 `500 io_error`（写失败），不再返回成功。
- **事件序号回卷 / 全量对账**：
  - `GET /events?since=N`：若 `N > 当前 seq`（设备重启后序号从 0 开始）→ `{"seq":当前,"dropped":true,"reset":true,"boot":"…","events":[]}`，App 应全量刷新并采用新 `seq`。
  - 每个 `/events` 响应与 WebSocket `hello` 增加 `"boot"`；`boot` 变了 = 设备重启过 = 全量对账。
  - WebSocket：设备每 20 秒发 `{"type":"ping","seq":当前}`；App 若 45 秒收不到任何帧应断开重连并用 `/events?since=` 补拉。设备发送失败（含超时 3 秒）直接关闭该连接，不阻塞其他连接。

## 6. 便签

- **纯文本入口**（`POST`/`PUT`/`PATCH` 只给 `text`）：第一行 ≤ 40 字作标题；**第一行超过 40 字时，前 40 字作标题，余下内容放进正文第一块并标 `"cont":true`**（表示与前文直接相连、中间没有换行）；正文超过 500 字按块切分（同样用 `cont:true` 衔接）。所有字、换行都保留；`text` 读回与提交的逐字相同。超出 2000 字或 24 块 → `400 too_long`（整条拒绝）。
- 块对象增加可选 `cont:bool`（默认 false）；`text` 拼接规则：标题后每块前加 `\n`，`cont:true` 的块不加。
- **局部更新**：`PATCH {"pinned":true}` 只改 `pinned`，块原样保留（v1 本来如此；1.1 App 置顶必须只发 `pinned`）。
- **旧 App 兼容**：PATCH/PUT 里带的 `text` 与设备上当前 `text` 完全相同 → 忽略 `text`（不重建块，勾选框保留）；不同则按行合并：与原勾选框文字相同的行保留为勾选框及其勾选值，其余为文本块。

## 7. 闹钟

- `nextAt` 按设备时区的**本地日历**逐日构造候选时间再换成 Unix 秒（夏令时切换日正确）。春季跳过的本地时刻（如纽约 02:30）按标准规则顺延到跳过后的同一时刻（03:30）；秋季重复的时刻只响一次。
- 到点结果统一：
  - 响铃：事件 `alarm.ring` `{"id","label","time","result":"ringing"}`（v1 字段不变，加 `result`）。
  - 勿扰且 `notify.dndAllowAlarm=false`：**不再发 `alarm.ring`**，改发 `alarm.muted` `{"id","label","time","result":"muted","consumed":bool}`。一次性闹钟**算作已消耗**（`enabled→false`，`consumed:true`），和真的响过一样。App 不应在 `alarm.muted` 时以「闹钟正在响」通知用户。
  - 闹钟对象增加只读 `lastRing:null|{"at":Unix 秒,"result":"ringing"|"muted"}`。
- `GET /status` 的 `alarmRinging` 只在真正响铃时非空。

## 8. 日程

- 原有字段不变。设备上新建日程的默认提前量 = `sched.remindLead`（App 写的设置现在生效）；23 点后在当天新建，默认时间按完整时间加一小时（跨到次日 00:xx 时日期也到次日）。
- （D3）只读 `lastRemind`、事件 `calendar.remind`、错过 / 补报规则见变更日志 D3。

## 9. 星星 / 白日梦

- **稳定关联**：星星的 `fromDreamId` 是唯一关联键。`POST /dreams/{id}/star`：先按 `fromDreamId` 查已有星星 —— 有则（必要时修复梦里的 `starId`）返回 `409 conflict` + `current`（同 v1）；没有才新建。两份记录都写盘并能读回后才返回 `201`；任一写失败 → 回滚（删掉刚建的星）并返回 `500 io_error`，重试仍只会得到一颗星。
- 白日梦对象的 `starId` 由设备按 `fromDreamId` 推导（梦里存的旧值失效时自动纠正），双向一致。
- **满 60 且全是收藏**：自动生成暂停（`GET /dreams` 增加 `"autoPaused":"full_favorites"|null`）；`POST /dreams/generate` → `409 full`，响应附 `"evict":{"id","title","createdAt"}`（建议移除的最旧收藏）；1.1 客户端确认后重发 `{"evict":"<id>"}` 才会删那一项并生成。非全收藏时仍删最旧的非收藏。
- **提炼进度**：新增 `GET /api/v1/memory/extract` → `{"running":bool,"lastOkAt":Unix 秒|null,"lastError":null|"network"|"parse"|"not_configured","sessions":[{"chatId","doneUpTo":消息序号}]}`。提炼按「成功处理到第几条消息」记账：网络错误不推进、可重试；模型返回空数组才把该段标记为已处理。

## 10. 恢复（备份上传）

- `POST /restore/begin` 请求可加 `"apply":["notes.json",…]`（只恢复这些；不给 = 清单里全部，同 v1）。清单外 / `apply` 外的文件**一律不动**（例如只恢复便签时，备份后新增的星星仍在）。
- 响应增加 `"plan":[{"name","action":"replace","current":{"count":n,"size":字节}|null,"backup":{"count":n,"size":字节}}]`（App 先展示「将替换的实际集合」）和 `task`。
- 上传的分块**直接写临时文件**（边传边写、增量 CRC），设备不再按整份备份分配内存。
- `GET /api/v1/restore` → `{"session":…|null,"files":[{"name","received","size"}],"task":…}`：App 断线重连后可从 `received` 处继续（5 分钟内）。
- `POST /restore/commit`：全部文件已完整、crc32 与 JSON 校验通过后，按日志（journal）逐个替换；**任一项失败 → 已替换的全部回滚**，`restore` 事件 `state:"failed"`，任务 `failed`，`failed[]` 列出失败项，HTTP `500 io_error`（`field` = 失败文件）。成功：`202 {"state":"done","files":n,"task":{…succeeded}}`（同 v1）。中途掉电：下次开机按日志回滚到恢复前的一致版本，并在 `GET /restore` 的 `task` 报 `failed` + `failed[]`。
- 设置（`settings.json`）先校验；只有全部文件替换成功后才应用；无效字段列在 `result.settings.skipped`。
- 过期会话（5 分钟无活动）由设备定时主动回收（不再等下一次上传），回收后 `restore/begin`、`ota/begin` 立即可用。

## 11. AI 自检

- `GET /ai/test` 的 `running` 在每个出口都会落到终态（`ok:true|false`）；`steps` 只列实际测过的步骤，没测的标 `skip`。语音测试分别给出「语音识别」「语音合成」两步各自的 `pass/fail/skip` 与 `d`（如「录音不可用」「合成失败：HTTP 401」）。缺 Key：`ok:false`，`steps:[{"n":"服务鉴权","s":"fail","d":"缺少 DashScope Key"}]`（`POST` 仍先返回 `409 not_configured`，同 v1）。

## 12. 设备信息与健康

- `GET /info` 的 `heap` 增加 `internalMin`、`psramMin`（开机以来最低水位）；增加 `"health":{"ota":"confirmed"|"pending"|"rolled_back","reason":"…"|null,"degraded":["env",…]}`。
- 新固件开机后确认 OTA 前检查：界面心跳（UI 线程 30 秒内有响应）、数据分区可读写；可选传感器缺失只记 `degraded`，不阻止确认；数据分区只读或界面无响应 → 不确认（看门狗重启后回滚），原因写入下次开机的 `health.reason`。

## 13. 请求时限

- 设备侧：读请求体总时限 15 秒（含重试），单次读超时 5 秒，超时 → 关闭连接（`408` 不保证能送达）；UI 线程处理时限仍为 10 秒（`504 timeout`）。超时后排队任务由设备负责回收（不再泄漏、不再访问已释放内存）。

## 14. 兼容性小结（旧 App 1.0.1）

| 旧行为 | r4.1 设备 |
|---|---|
| 首次配对（无已配手机） | 照旧可用 |
| 已有手机时再配一台 | `403 pairing_closed`（需机身开窗口；开了窗口后旧 App 照旧可配） |
| 恢复出厂 / 清空记忆 | `428 confirm_required`（明确拒绝；请在设备上操作或升级 App） |
| OTA | 旧 App 没有 OTA 流程；若调用 → `428` |
| 置顶时带 `text` | 文本未改 → 忽略，勾选框保留 |
| 恢复部分失败 | 不再 2xx；`500 io_error` + `restore` 事件 `failed` |
| 集合损坏 | `500 data_corrupt`（之前返回空列表） |
| 勿扰静音的闹钟 | 不再发 `alarm.ring`（旧 App 不会误通知） |
| WebSocket `?token=` | 照旧可用；其他路径的 `?token=` 不再接受 |

## 15. 与 App 1.0.2 的实测兼容性（D3，2026-12-09）

App 1.0.2（versionCode 3，源码 commit e9cce5e）按 D1/D2 实现。用两种方法对照，**没有发现会让 App 出错或丢数据的不兼容**；有 4 处可见的小差异。

**方法 A：按 App 源码的真实请求打真实固件逻辑** —— `tests/app102_compat.py`（照抄 App 的 `NoteText` 切块规则、`noteBody/eventBody/alarmBody`、`ver` 放请求体、每个请求带 `X-Kobi-Proto: 1.1`、清空记忆 / 恢复出厂的任务轮询、只恢复便签的 manifest + `apply`、events 的 `reset/boot`），打主机 kapi（与固件同一份 C 代码）：**32 项：OK 29，MINOR 3，INCOMPAT 0**。

**方法 B：拿固件的一致性用例去跑 App 自带的测试替身**（`app/src/test/resources/mock/mock_server.py`）：266 步中 20 步不同。逐条看过：都是 App 替身**比设备宽松**或**替身控制接口写法不同**，App 1.0.2 的产品代码不走这些路径。

| # | 差异 | 级别 | 影响与处理 |
|---|---|---|---|
| 1 | 纯文本「末尾只有一个换行」（`abc\n`）或「首行为空」（`\n正文`）保存后，读回的 `text` 少掉那个换行（设备拼接时跳过空块、空标题不加前导换行） | 小差异 | 字不丢；App 编辑器里看到的是去掉换行的版本。固件保持现状（改拼接规则会影响设备上已有的空标题便签），App 下一版可在比较时忽略首尾换行 |
| 2 | 同一台设备上已有一个恢复出厂任务在等机身确认时再发一次 → `409 busy`；App 1.0.2 页面有 `busy` 防连点，但离开页面再回来会再发一次，显示「失败」，而设备上第一次的确认框仍在 | 小差异 | 若此时在机身点确认，设备照常重置；App 会在重连时通过 `hello.lastReset` 发现。App 下一版遇到 `409 busy` 应去查 `GET /tasks` 里那个 `factory_reset` 任务继续等 |
| 3 | 结构化入口（App 用的）设备不限总字数，设备上可能存在 > 2000 字的便签（结构化写入或本机输入）；App 1.0.2 的 `NoteText.fits` 对总字数 > 2000 的便签拒绝保存编辑 | 小差异 | 只在便签超过 2000 字时出现；App 只读显示正常 |
| 4 | App 自带测试替身的控制接口与固件侧替身不同（`POST /__mock/confirm {"accept"}`、空 body 打开配对窗口、`/__mock/corrupt|fail|reboot|log`） | 测试工具 | D3 已让固件侧三方替身接受前两种写法；后四个接口固件侧没有，App 的这部分测试仍只能对它自带的替身跑 |
| 5 | App 替身接受非 WS 路径的 `?token=`、接受 `apply` 外文件的分块、旧客户端 OTA 不回 428 | 替身宽松 | App 产品代码只用 `Authorization` 头、只上传 `apply` 内的文件、不做 OTA，**不受影响** |
| 6 | App 替身闹钟新建时没有 `lastRing` 键、`/events` 没有 `reset` 键、没有 `GET /memory/extract` | 替身缺字段 | 真设备都有；App 解析时都是可选读取，**不受影响** |

**App 1.0.2 不读、可忽略的 r4.1 新增**：`calendar.remind` 事件、日程 `lastRemind`、`GET /dreams` 的 `autoPaused`、`GET /memory/extract`、`/info.health`。

未做：App 1.0.2 的 Android 单元测试没有在本机重跑（沙箱里没有 JDK / Android SDK）；没有真机（手机 + Kobi）联调。
