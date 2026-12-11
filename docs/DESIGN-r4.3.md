# Kobi OS r4.3 设计文档

> 状态：设计草案 D1（2026-12-12 CST）。分支 `r4.3-wip`，基于 tag `r4.2`（`a8e8149`）。协议草案见 `protocol/CHANGES-r4.3.md`（v1.3，D1）。
> 本期范围（皇上圈选第二批建议）：①息屏与夜间模式；③对话记忆与上下文压缩；④人设与称呼；⑤对话记录同步到 App；⑧情绪状态机；⑯崩溃转储回传。
> 不变的规则：无阴影 / 发光 / 焦点框；导航（左拖 AI、右拖应用中心、上推控制中心、顶边下拉通知）不变；Kobi 配色（浅色墨身 #17203A 白眼 #F9F9F9，深色白身 #FFFFFF 眼 #17151C）不变；
> 未配置 AI 不生成、不编造；Key / 密码 / 令牌不进仓库、日志、报告、转储；旧 App 1.0.2（协议 1.1）与 1.2 客户端行为不变。

---

## 0. 预算

| 项 | r4.2 实测 | r4.3 目标 |
|---|---|---|
| app（7 MiB 分区，上限 92% = 6,752,829 B） | 4,370,864 B（59.55%） | 新增估计 45–70 KB（§0.1），≤ 62% |
| 内部 SRAM 静态余量（下限 32 KB） | 38,080 B | 新增 .bss/.data ≤ 1.5 KB；运行时缓冲全部 `kui_big_alloc` / PSRAM |
| PSRAM XIP | 关 | 关（`tools/check_xip.py` 继续守门） |
| 分区表 | `kobi-pt-r42` | **不变** → r4.2 → r4.3 **可 OTA**（不用 USB） |

### 0.1 新增代码估算

| 模块 | 镜像估计 |
|---|---|
| `kpower`（暗屏 / 夜间状态机，纯逻辑）+ app.c 接入 | 3–4 KB |
| `kctx`（上下文组装、摘要触发与校验、星星召回，纯逻辑） | 6–8 KB |
| `kpersona`（人设 / 说话风格 / 称呼 → 系统提示片段） | 2–3 KB |
| 对话记录：分页、搜索、导出、轮转（chatlog 扩展 + kapi） | 8–10 KB |
| `kmood`（情绪状态机，纯逻辑）+ 桌面接入 + 气泡联动 | 4–6 KB |
| 崩溃转储：摘要、脱敏、下载接口 | 4–5 KB |
| kapi 1.3 新接口与设置字段、设置页（人设、息屏与夜间、情绪、对话记录） | 14–20 KB |
| 中文字符串 | 4–6 KB |

字库：新界面文字先核对是否全在 res 字库（GB2312 全字 + 原型用字）内；不新增字库，res 分区不变。

---

## 1. 息屏与夜间模式（①）

### 1.1 行为

- **全部可选，默认关**：新设置 `power.dimAfterMin = 0`（不暗屏）、`power.nightMode = false`。关着时行为与 r4.2 完全一致。
- **暗屏**：无人触摸 N 分钟（1/2/5/10）→ 背光降到 `max(4%, 亮度 × 20%)`，界面不变、动画照常（Kobi 待机小动作保留）。之后若 `display.screenOffSec` 先到则按原逻辑息屏；`dimAfterMin ≥ screenOffSec` 时不暗屏直接息屏（两者不冲突，息屏优先）。
- **夜间模式**：时段复用 `kobi.nightFrom / kobi.nightTo`（**不改作息设置**：这两个值和 `kobi.nightSleep` 的含义、默认值都不动）。时段内闲置 60 秒后进入「夜间」：背光降到 `power.nightLevel`（默认 3%，1..10），桌面 Kobi 闭眼睡觉（表情 `ferme` + 慢呼吸，不游动、不张望、不冒气泡、不播声音）。
  - 与 r4.2 `kobi.nightSleep`（时段内熄屏）的关系：`nightMode = true` 时用「极暗 + 睡觉」代替熄屏；`nightMode = false` 时 r4.2 行为照旧。
  - 气泡：沿用 r4.2 `bubble.quietNight` 的同一个时段判定函数（`kapi_in_window(nightFrom, nightTo)`），两处不会出现「一个说夜间、一个说白天」。r4.2 的 quietNight 只在 `nightSleep` 开时生效，r4.3 改为 `nightSleep || nightMode` 任一开启即生效（这是对 r4.2 的修正，见 §1.4）。
- **唤醒**：
  - 触摸：暗屏 / 夜间状态下第一次触摸**只唤醒、不传给界面**（防误触），亮度恢复；夜间被唤醒后 Kobi 揉眼（`somnolent` 2 秒）再回睡意表情，闲置 `power.nightWakeSec`（默认 30 秒）后回到夜间极暗。
  - 闹钟 / 计时结束 / 日程到点：立即恢复全亮度并显示响铃界面；停止后按当前时段回到夜间或正常。
  - BOOT 键短按：与 r4.2 相同（息屏 / 亮屏切换）。
  - App 推送重要气泡、横幅：夜间不点亮（排队，与 r4.2 相同）。
- **状态机**（`components/kobi_core/src/kpower.c`，纯函数，主机可测）：
  `ACTIVE → DIM → OFF`、`ACTIVE → NIGHT`、`NIGHT ⇄ NIGHT_WAKE`、任意 → `RING`（闹钟）→ 回到按时段计算的状态。
  输入：`now_ms`、`last_touch_ms`、本地分钟、设置、`ringing`、`keep_on`（计时常亮）；输出：状态 + 目标背光 % + Kobi 姿态（normal / sleep / groggy）+ 是否吞掉下一次触摸。
- 计时器常亮（`display.keepOnTimer`）优先：运行中不暗屏、不进夜间极暗。

### 1.2 设置与界面

- 设置 › 显示与声音 › **息屏与夜间**（新子页）：暗屏（关/1/2/5/10 分钟）、夜间模式开关、夜间亮度滑杆（1–10%，拖动时预览）、夜间唤醒保持（15/30/60 秒），以及只读一行「夜间时段 23:00–07:00 · 在 设置 › Kobi › 作息 修改」。
- 协议：设置组 `power`（只对 1.3 客户端可见），事件 `power.state`。

### 1.3 主机测试 / 模拟器

- `tests/test_r43.c`：状态转移全表（含跨零点时段、keepOn、闹钟打断、nightWakeSec 回落、dimAfter ≥ screenOff、关闭时与 r4.2 等价）。
- 模拟器：夜间极暗桌面（截图按背光 % 叠暗模拟）、暗屏、夜间被触摸唤醒。

### 1.4 对 r4.2 的修正

r4.2 气泡夜间静默依赖 `kapi_night_now()`，而它只在 `kobi.nightSleep = true` 时为真。r4.3 拆成 `kapi_night_window()`（只看时段）与 `kapi_night_now()`（`nightSleep || nightMode`），气泡、情绪、夜间模式统一用后者。

---

## 2. 对话记忆与上下文压缩（③）

### 2.1 现状（r4.2）

会话存 `/data/chats/s<id>.json`（≤ 24 会话 × 60 条，单条 ≤ 8 KiB），请求时按 `ai.ctxBudget`（字）从新往旧截断；`ai.useMemory` 时带上全部已保留星星。长对话早期内容直接丢失。

### 2.2 方案（`components/kobi_core/src/kctx.c`，纯逻辑）

- **组装顺序**：系统提示（人设 §3）→ 记忆片段（星星，≤ 预算 15%）→ 会话摘要（≤ 预算 20%）→ 最近消息（剩余预算，从新往旧，至少保留最近 2 轮）。全部按 UTF-8 码点计数（与 ctxBudget 单位一致）。
- **自动摘要**：当「未被摘要覆盖的消息」总长 > 预算 60% 或条数 > 24 时，在本轮回复**完成后**（不阻塞用户）后台把最旧的一段（直到剩余 ≤ 预算 35%，且不拆开一问一答）连同旧摘要一起发给当前 LLM 压缩，生成新摘要（≤ 400 字）。
  - 提示词：只概括对话里出现过的内容（人物、事实、约定、用户偏好、未完成的事），不推测、不补充；用第三人称；无内容时返回空。
  - 校验：空、> 600 字、含链接或「作为 AI」类套话 → 丢弃，保持旧摘要，下一轮再试（同一会话失败 3 次后本会话停止尝试，`sumState = failed`）。
  - **未配置 AI / 离线 / `ai.autoSummary = false`**：不生成摘要，退回 r4.2 的截断；绝不用规则拼出「假摘要」。
  - 摘要存进会话文件（`"sum":{"text","upto","at","v":1}`；`upto` = 被覆盖的最后一条消息序号）。旧固件读到未知字段忽略。会话被删除时摘要一并删除。
- **星星召回**：`ai.useMemory` 时，从已保留星星里按「与最近一条用户消息的字符二元组重合度（≤5）× 4 + 重要度（1..3）+ 新近度（7 天内 1、30 天内 0.5）」打分，取前 `ai.memoryTopK`（默认 6，0..12）条且不超 15% 预算；用户问「你还记得…」时重合度项自然升高。没有星星时这一段为空。
- **RAM / 存储**：组装缓冲在 PSRAM（`kui_big_alloc`，上限 = 预算 × 3 字节 + 4 KB）；摘要 ≤ 1.2 KB / 会话，只常驻当前会话；落盘随会话文件原子写。最坏 24 会话 × 1.2 KB ≈ 29 KB /data。
- 新设置（1.3）：`ai.autoSummary`（bool，默认 true）、`ai.memoryTopK`（int 0..12，默认 6）。
- 协议：`GET /api/v1/chats/{id}` 返回 `summary`；`DELETE /api/v1/chats/{id}/summary` 清掉摘要（下轮重新生成）。

### 2.3 测试

组装预算分配（各段上限、至少保留 2 轮、码点计数、超长单条截断）、摘要触发阈值与切分点（不拆问答）、摘要校验（空/超长/链接/套话）、失败计数、未配置不触发、星星召回排序与预算、会话文件含 / 不含 `sum` 的读写往返、r4.2 文件读入。

---

## 3. 人设与称呼（④）

- 已有：`kobi.personality`（gentle/lively/quiet/cheeky）、`ai.persona`（自定义人设 ≤ 800 字）、`device.name`（Kobi 名字）。
- 新增（1.3）：
  - `kobi.callUser`：Kobi 对用户的称呼，0..12 字（码点），默认 `""`（不刻意称呼，与 r4.2 相同）。例：「皇上」「主人」「小郭」。
  - `kobi.speechStyle`：`natural`（自然，默认）| `brief`（简短）| `playful`（俏皮）| `formal`（正式）| `classical`（古风宫廷）。
  - `kobi.emoji`：bool，默认 false（回复里是否允许 emoji；设备字库不含彩色 emoji，开启时只允许字库内符号，默认关）。
- `kpersona_build()`（纯函数）：`名字 + 性格 + 说话风格 + 称呼 + 自定义人设` → 系统提示片段（≤ 600 字 + 自定义人设）。自定义人设非空时性格 / 风格作为补充（不覆盖用户文本）。称呼注入规则：「称呼用户为『X』，自然地使用，不要每句都叫」。
- 用到的地方：AI 文字对话、语音三段式、实时模式 instructions、AI 小念头气泡、情绪气泡问候语（§5 模板里的 `{call}`；称呼为空时模板省掉称呼部分，不用默认词）、摘要提示（摘要里用「用户」，不用称呼）。
- 校验：`callUser` 去首尾空白、不得含换行 / 控制字符 / `{` `}`；超长 400 `bad_value`。
- 设置页：设置 › 个性化 › **人设与称呼**（性格、说话风格、称呼（屏幕键盘）、自定义人设（只读预览前 40 字，长文本建议在 App 编辑）、emoji 开关）。旧位置的「性格」入口保留，跳到同一页。
- App：`GET/PATCH /settings` 的 `kobi.callUser / speechStyle / emoji`；`GET /api/v1/persona/preview` 返回设备实际拼出的系统提示片段（不含星星和对话），便于 App 预览。

---

## 4. 对话记录同步到 App（⑤）

### 4.1 存储与轮转

- 沿用 `/data/chats/index.json` + `s<id>.json`。上限：会话 ≤ 24（不变）、每会话 ≤ 60 条（不变，更早的由摘要覆盖）、**全部会话文件总量 ≤ 1.5 MiB**（新增）。超出时按会话「最后更新时间」从旧到新整会话轮转删除（当前打开的会话不删），推 `chats.changed {op:"rotated"}`。
- 每条消息新增序号 `q`（会话内单调递增，删除不复用）与时间 `t`（Unix 秒）；r4.2 旧文件读入时按顺序补 `q`、`t` 用会话时间。写回为新格式；r4.2 固件读新格式忽略这两个字段（已核对 `cl_from_json` 只读 `a`/`x`）。
- 新设置 `memory.saveChats`（bool，默认 true）：关掉后新对话不落盘（只在内存，重启即丢），已有记录不动。

### 4.2 协议（1.3）

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/chats?limit=20&cursor=` | 会话列表（新的在前），分页游标 |
| GET | `/api/v1/chats/{id}` | 会话元数据 + 摘要 |
| GET | `/api/v1/chats/{id}/messages?before=&limit=50` | 消息分页（从新往旧取，结果按时间升序） |
| GET | `/api/v1/chats/search?q=&limit=20` | 全文搜索（不区分大小写，子串匹配，≤ 50 条，带片段） |
| GET | `/api/v1/chats/{id}/export?format=md|json` | 导出单个会话；`/api/v1/chats/export?format=json` 导出全部（流式分块，不整份进内存） |
| DELETE | `/api/v1/chats/{id}` | 删除会话（含摘要） |
| DELETE | `/api/v1/chats/{id}/messages/{q}` | 删除单条 |
| DELETE | `/api/v1/chats` | 清空，必须带 `X-Kobi-Confirm: clear-all` |

- 搜索在设备上逐会话流式读文件，单次请求最多扫描 1.5 MiB，命中满 `limit` 提前停；返回 `truncated`。
- 所有写操作推 `chats.changed`；设备 AI 页正在显示被删会话时回到会话列表。
- 备份（`/backup`）已含 chats，格式随之升级（恢复时新旧格式都认）。

---

## 5. 情绪状态机（⑧）

### 5.1 状态

| 状态 | 表情（引擎 id） | 进入条件（默认参数） | 退出 |
|---|---|---|---|
| `calm` 平静 | 用户设的默认表情 | 基线 | — |
| `happy` 开心 | `heureux` / `excite` | 触摸、摸头、和 Kobi 对话；**久别重逢**（离开 ≥ 4 小时后第一次触摸）→ `excite` + 问候气泡 | 2 分钟衰减回基线 |
| `curious` 好奇 | `curieux` | 有新通知 / 气泡 / App 刚连上（某台已配对手机本次开机后第一次带令牌请求，或距它上次请求 ≥ 600 秒；`host.app_connected`） | 1 分钟 |
| `bored` 无聊 | `blase` | 桌面闲置 ≥ 6 分钟（low 12 / high 3；≥ 打盹阈值时跳过，直接犯困） | 有互动 → `happy` |
| `sleepy` 犯困 | `somnolent` | 闲置达 `kobi.sleepIdleMin`（r4.0 逻辑并入） | 互动 |
| `sleeping` 睡着 | `ferme` | 夜间模式 §1 | 时段结束 / 唤醒（短暂 `somnolent`） |
| `shy` 害羞 | `timide` | 5 秒内连戳 ≥ 6 次 | 20 秒 |

- 纯逻辑 `components/kobi_core/src/kmood.c`：`kmood_tick(now, ctx)` / `kmood_event(ev)` → 当前状态、建议表情、可选气泡键。确定性（随机数由调用方注入种子），主机可测。
- **强度** `kobi.moodLevel`：`low`（阈值 ×2、衰减 ×0.5、不出情绪气泡）| `normal` | `high`（阈值 ×0.5）。`kobi.mood = false`（总开关，默认值见 §5.3）时完全回到 r4.2：只有默认表情 + 打盹。
- **气泡联动**：新气泡来源 `mood`（`bubble.srcMood`，默认 true），只在「久别重逢」「无聊」「早安（当天首次亮屏，6–10 点）」三个时机，用固定短句模板（不涉及事实，不需要 AI）：如「{call}，你来啦！」「好无聊呀…陪我玩一下？」。模板里称呼为空时省略。受 r4.2 气泡频率上限与 `bubble.enabled` 约束；同类 6 小时最多一次。
- **尊重勿扰 / 夜间**：勿扰中只变表情不冒气泡；夜间固定 `sleeping`，除唤醒外不转换；息屏 / 暗屏时状态机暂停计时（`bored` 不在暗屏里累积）。
- 不影响 AI 回复内容（情绪不注入提示词，避免模型表演）；`GET /api/v1/kobi/mood` 只读。

### 5.2 协议

设置 `kobi.mood`、`kobi.moodLevel`、`bubble.srcMood`（1.3）；`GET /api/v1/kobi/mood`；事件 `mood.changed {state, prev, cause}`（节流：同一状态 10 秒内不重复推）。

### 5.3 默认值

皇上要求「可调或关闭」，未要求默认关；本期 `kobi.mood` 默认 **开**、`moodLevel = normal`，情绪气泡受 `bubble.srcMood` 控制（默认开）。若皇上希望默认关，改一处默认值即可（D2 定稿前可改）。

---

## 6. 崩溃转储回传（⑯）

### 6.1 分区评估

- r4.2 已启用 ELF 格式 coredump 写 Flash（`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH`、`DATA_FORMAT_ELF`、`MAX_TASKS_NUM=16`），分区 `coredump` 0x12000、**0xE000 = 56 KiB** 已存在。
- ELF 转储只写每个任务**已用**的栈（`sp → 栈顶`）+ TCB + 注释段。Kobi 约 12–14 个任务，典型已用栈 1–4 KB，估计 30–50 KB，56 KiB 够用；极端（16 任务 × 深栈）可能写不下，IDF 会报 `not enough space` 并放弃（不会损坏其他分区）。
- 结论：**不改分区表**（改的话 ota_0 起点要后移，等于再强制 USB 一次）。缓解：`CONFIG_ESP_COREDUMP_MAX_TASKS_NUM` 保持 16；**校验和保持 CRC32**（`CONFIG_ESP_COREDUMP_CHECKSUM_CRC32`，与 r4.2 相同；实现时定稿，D1 原写 SHA-256）。理由：① 脱敏会改转储内容，内置校验和必须在设备上重算才能被 `esp-coredump` 接受，CRC32 用现成的 `crc32_buf` 即可，不需要在下载路径上再起一次 SHA-256 上下文；② App 核对文件用的是响应头 `X-Kobi-Sha256`（脱敏后整份文件的 SHA-256），与内置校验和无关；③ 改 SHA-256 会让崩溃路径多做哈希、转储多 28 字节，没有收益；④ 不改 sdkconfig 也就不影响 r4.2 → r4.3 OTA 后旧转储的读取；转储写不下时下次开机记 `coredump.state = "overflow"`，仍上报重启原因与摘要（摘要来自 RTC 保留的 panic 信息，若可用）。
- `nvs` / `storage` 不动，OTA 升级保数据。

### 6.2 上交流程

1. 崩溃 → IDF 写 coredump 分区 → 重启；r4.2 已有的启动记录 `crash_streak`、`reset_reason` 照旧。
2. 开机：`esp_core_dump_image_check()` + `esp_core_dump_get_summary()`（任务名、异常 PC、原因、回溯地址 ≤ 16、`app_elf_sha256` 前 16 字节），摘要写 `/data/crash/last.json`（小文件；不含内存内容）。
3. App 连上并订阅事件时，若有未上交转储，推一次 `coredump.available`。
4. App：`GET /api/v1/coredump`（摘要）→ `GET /api/v1/coredump/file`（**脱敏后**的 ELF，二进制，≤ 56 KiB，带 `X-Kobi-Sha256`、`X-Kobi-Redacted: <替换次数>`）→ 上传到皇上自己的地方后 `DELETE /api/v1/coredump`（擦除分区，删 last.json）。下载默认需要配对令牌，不需要机身确认（只读，已脱敏）。
5. 设备诊断页保留 r4.2 的「导出到 SD」（导出的也是脱敏版本）。

### 6.3 脱敏

- 转储里只有任务栈和 TCB，不含 PSRAM 堆；但栈上可能短暂出现 Key、Wi-Fi 密码、配对令牌、HTTP 头。
- 下载前在 PSRAM 里复制一份，对以下**已知秘密的明文**逐一做字节串查找并用 `*` 覆盖（长度 ≥ 6 才查，避免误伤）：所有 NVS 里的供应商 Key（`pk_*`）、语音 Key、Wi-Fi 密码（已保存的全部网络）、配对令牌、ks1 会话密钥、OTA 更新源 URL 中的查询串。
- 另把 ASCII 片段 `Bearer ` / `Authorization:` / `x-api-key:` / `api-key=` 之后到行尾的字符覆盖。
- 下载的是 IDF 闪存转储原样：24 字节头（`data_len` 等）+ ELF + 4 字节 CRC32（覆盖头 + ELF，与 zlib `crc32` 相同）。`esp-coredump` 解析前会核对这个 CRC（`Invalid core dump CRC`），所以 `kcrash_redact_image` **只在 ELF 区内覆盖、不碰头和校验字，覆盖后重算 CRC32 写回**；原 CRC 就不对的转储照样脱敏但不重算（不替坏数据「洗白」，响应头 `X-Kobi-Format: idf-raw-badcrc`）。被覆盖处的内存在解析结果里显示为 `*`。
- 摘要接口永不返回内存内容。

### 6.4 解析说明（写入 `docs/COREDUMP.md`）

- 每个发布附带 `kobi_os_fw.elf` 与其 SHA-256；转储摘要的 `elfSha256` 必须与之前缀一致，才能用它解析。
- 命令：`esp-coredump info_corefile --core kobi-coredump.elf --core-format raw kobi_os_fw.elf`（文件是闪存原样，格式选 raw）（IDF 5.5.6 环境，`/workspace/kobi-sdk-556/env.sh`）；`dbg_corefile` 进 GDB。
- 不匹配时只能看摘要里的地址，用 `riscv32-esp-elf-addr2line -pfiaC -e <对应版本 elf> <地址…>`。

### 6.5 测试

脱敏（多个秘密、重叠、跨边界、短秘密不处理、Bearer 规则）、摘要 JSON、`/coredump*` 接口在 mock / 主机 kapi / 模拟器三方一致（模拟器用 fixture 转储文件）、无转储时 404。真机崩溃写入与 `esp-coredump` 解析需上板验证（可用诊断页隐藏的「触发测试崩溃」——仅开发构建，发布构建不含）。

---

## 7. 协议 1.3 总则

- 请求头 `X-Kobi-Proto: 1.3`；`hello.protoMinor = 3`；`fw: "r4.3"`。
- 只加不改。1.3 新设置组 `power` 与新字段、新事件枚举、新接口只对 1.3 客户端完整可见；1.2 / 1.1 / 1.0 客户端看到的 `GET /settings`、`/capabilities` 与 r4.2 相同（新接口路径对旧客户端也可调用，但旧 App 不会调用）。
- 实现：`kf_t` 的 `v12` 标志扩成 `minor`（0/1/2/3 = 首次出现的协议次版本），可见性 `minor ≤ 客户端次版本`。

## 8. 测试与验收

| 层 | 内容 |
|---|---|
| 主机 `tests/test_r43.c` | kpower、kctx、kpersona、chatlog 扩展（q/t/轮转/搜索/导出/分页）、kmood、coredump 脱敏与摘要 |
| 三方一致 | mock_server / 主机 kapi / 模拟器：1.3 新接口与设置（chats、persona/preview、kobi/mood、coredump、power 组），旧客户端视图不变 |
| 模拟器 `tests/sim_r43.py` | 夜间极暗 + 触摸唤醒、暗屏、人设与称呼页、息屏与夜间页、情绪（无聊 / 重逢问候气泡）、对话记录分页接口 |
| 回归 | `tests/run_tests.sh` 全量 0 失败；App 1.0.2 兼容对照 INCOMPAT 0；无阴影审计 0 违规；44 页分数不劣化 |
| 目标板 | IDF 5.5.6 干净重编，app ≤ 92%、SRAM 余量 ≥ 32 KB、check_xip 通过 |

## 9. 升级方式

- r4.2 → r4.3：分区表不变，**可 OTA**（正式 RSA-3072 签名包，拉取通道或 USB 均可）；res 资源分区不变。
- r4.1 及更早 → r4.3：仍须 USB（跨分区表），同 FLASHING「r4.1 → r4.2」。
- 数据：设置新字段取默认值；会话文件读入时自动补 `q`/`t`；无须迁移脚本。降级回 r4.2：新字段被忽略，功能退回 r4.2。
