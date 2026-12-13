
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

{{APP_LOCAL}}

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
