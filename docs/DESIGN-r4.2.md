# Kobi OS r4.2 设计文档

> 状态：设计定稿草案（2026-12-11）。分支 `r4.2-wip`，基于本地 master `9f301da`（r4.1）。协议草案见 `protocol/CHANGES-r4.2.md`（v1.2，D1）。
> 本期范围（皇上原话归并）：①内置应用 AI 工具接口；②温湿度应用；③桌面 Kobi 大圆角消息气泡；④供应商抽象层；
> ⑤ESP-IDF 5.5.4 → 5.5.6；⑥安全路线图改 RSA-3072；⑦还原原型交互/跟手/流畅度（另见 `docs/INTERACTION-PARITY-r4.2.md`）。
> 不变的规则：无阴影 / 发光 / 焦点框；导航（左拖 AI、右拖应用中心、上推控制中心、顶边下拉通知）；不 push；不换 OTA 开发密钥；Key/密码不进仓库、日志、报告。

---

## 0. 体积预算（先量化）

| 项 | 字节 |
|---|---|
| 分区 10 MiB 的 92% 上限 | 9,646,899 |
| r4.1 app（IDF 5.5.4） | 9,560,480 |
| 余量 | **86,419** |

### 0.1 新增代码估算（RISC-V -O2，按 r4.1 同类模块「源码字节 → 镜像字节」≈ 0.55–0.7 推算）

| 模块 | 源码估计 | 镜像估计 |
|---|---|---|
| `ktools`（注册表、参数校验、权限/确认、Schema 生成、降级解析、执行器） | 28 KB | 16–20 KB |
| `kprov`（预设表、OpenAI/Anthropic/Gemini 请求与流解析、错误/重试、Key 存储与迁移） | 30 KB | 17–21 KB |
| 语音 ASR/TTS 适配（OpenAI 兼容、火山引擎 HTTP）与管线改造 | 14 KB | 8–10 KB |
| `kenv`（采样、补偿、舒适度、24h 环形、落盘）+ 温湿度页 | 16 KB | 9–11 KB |
| `kbub`（气泡调度、频率、静默）+ 桌面气泡 UI | 16 KB | 9–11 KB |
| kapi 新接口（tools/env/bubbles/providers）+ 设置项 | 20 KB | 11–14 KB |
| 设置页（供应商、语音供应商、气泡、温湿度） | 18 KB | 10–12 KB |
| 帧率/触摸延迟统计、交互对齐修正 | 6 KB | 3–4 KB |
| 新字符串（中文 UTF-8，含工具描述） | — | 6–8 KB |
| **合计** | | **≈ 89–111 KB** |
| 去重抵消（语音 `kv_chat_body`/`kv_sse` 改用 `kprov`，旧 `TOOLS` 常量 JSON 删除） | | −4–6 KB |
| IDF 5.5.6 自身变化 | | 实测（§8） |

结论：**净增 ≈ 85–105 KB，超出或贴着 86 KB 余量，必须先瘦身。**

### 0.2 瘦身方案（代码内，不改分区表、不外移字库）

1. **FatFs 代码页 CP936 → CP437**（`sdkconfig(.defaults)` 的 `CONFIG_FATFS_CODEPAGE_437`）。r4.1 map：`ffunicode.c.obj` 只读数据 175,030 B（GBK↔Unicode 双向表），CP437 表约 0.5 KB。**预计 −174 KB。**
   - 为什么安全：API 编码是 UTF-8 且开着长文件名（LFN）。长文件名在 FAT 目录项里本来就是 UTF-16，与代码页无关；代码页只用于「只有 8.3 短名、没有 LFN 的条目」和短名生成。
   - 设备自己创建的文件全部是 ASCII 名（`notes.json`、`events.json`、`arts.json`、`chats/s<id>.json`、`vmemo/*.wav`、备份目录 `kobi-backup/<时间戳>`、`kobi-coredump-*.elf`……，已 grep 全部 `fopen/snprintf` 路径核对），/data 上不存在受影响条目，**升级不需要任何数据迁移**。
   - 唯一影响：用户自己在电脑上往 SD 卡写的、**只有 GBK 短名而没有 LFN** 的中文文件名，在「备份恢复」列表里会显示成乱码字符（仍可选择、可读）。Windows/macOS 新建的中文名都会写 LFN，实际几乎碰不到。写进 NOTES。
2. 删除被新抽象层取代的重复代码（语音模块自带的 chat 请求体与 SSE 解析、静态 TOOLS JSON），工具 Schema 由紧凑描述在运行时生成，不存整段 JSON。
3. 新页面不加新图片资源：温湿度图标复用已有线性图标 `drop`；趋势图用 `lv_line` 画，不用 chart 控件、不用画布。

若 1–3 之后仍超限：**不改分区表、不外移字库**，停下向皇上汇报备选（见 §0.3），其余不依赖体积的部分照常完成并提交。

### 0.3 备选（仅在仍超限时提交皇上决断，不擅自执行）

- A. 应用分区 10 MiB → 12 MiB（ota_0/ota_1 各 +2 MiB，storage 0xBE0000 → 0x7E0000，即 /data 从 11.9 MiB 降到 7.9 MiB）：需要整片重刷或「先备份 /data 到 SD/手机 → 写新分区表 → 格式化 /data → 恢复」，OTA 无法跨分区表升级。
- B. 字库外移到 /data 或独立 `fonts` 分区（LVGL `lv_binfont` 从文件系统加载）：省约 5 MB，但首次升级要额外写字库文件、启动多 200–400 ms、渲染时 FAT 读放大，并且也要改分区表或占用 /data。

### 0.4 内存

内部 SRAM 静态余量 r4.1 = 39,208 B（下限 32 KB）。本期新增全部运行时缓冲（工具结果、请求体、24h 采样、气泡队列）走 `malloc`（PSRAM 优先，>1 KB 用 `heap_caps_malloc(MALLOC_CAP_SPIRAM)` 包装 `kui_big_alloc`），**新增 .bss 目标 < 2 KB**。帧统计只用几个计数器。

---

## 1. AI 工具接口（内置应用 function calling）

### 1.1 结构

```
components/kobi_core/
  include/ktools.h   src/ktools.c     ← 注册表 + 校验 + 权限 + 确认 + Schema + 降级解析（纯逻辑，主机可测）
  src/ktools_exec.c                   ← 数据类工具执行器：通过 kapi 内部调用复用现有集合校验/版本/事件
components/kobi_ui/src/tools_host.c   ← 设备类工具执行器（音量、亮度、计时器、番茄钟、打开页面、装饰、气泡、天气刷新）
```

- **统一注册表** `ktool_def_t { name, app, desc, params, perm, flags }`：
  - `params` 是紧凑参数描述（每个参数 `名:类型:必填:范围或枚举:说明`），运行时生成 OpenAI tools 风格 JSON Schema（`{"type":"function","function":{"name","description","parameters":{type:object,properties,required}}}`）。不在固件里存整段 JSON。
  - `perm`：`R` 只读 / `W` 写 / `D` 破坏性。
  - `flags`：`CONFIRM`（须机身确认）、`NO_AI`（不下发给模型）、`NO_APP`（不对 App 开放）。
- **调用入口** `ktools_call(caller, name, args_json, &result)`：`caller ∈ {AI, VOICE, APP}`。
  1. 找工具（未知 → `unknown_tool`）；
  2. 调用方是否允许（`NO_AI` / `NO_APP` → `forbidden`）；
  3. 参数校验：类型、必填、整数范围、字符串长度、枚举、未知字段拒绝（→ `bad_args` + 字段名）；
  4. 破坏性：`CONFIRM` 工具不直接执行，宿主弹机身确认框（复用 r4.1 `confirm_request` 浮层），返回 `{"status":"awaiting_confirm","task":…}`；用户点「确认」后才执行并刷新界面，点「取消」或 60 秒超时记为 `cancelled`。AI 拿到的工具结果写明「已请用户在 Kobi 屏幕上确认，尚未执行」，模型不得声称已删除；
  5. 执行 → 结果 JSON（`{"ok":true,...}` 或 `{"ok":false,"error":code,"message":…}`）；结果超过 1 KB 截断（保留合法 JSON：列表类工具自带 `limit`，执行器保证不超）。
- **界面同步**：数据类工具走 `kapi` 内部请求（与 App 改数据同一条路径），提交后触发宿主 `changed()` → 当前页面重载；设置类工具走 settings patch（`apply()` 立即生效并推 `settings.changed source=ai`）；设备类工具直接调页面接口。每次调用推事件 `tool.called {name, by, ok}`。
- **不开放**：恢复出厂、清空全部便签/日程/记忆、OTA、配对/撤销、Wi-Fi 密码、Key 读写。删除单条（闹钟/便签/日程）开放但必须机身确认。

### 1.2 工具清单（r4.2 首批 35 个）

| 应用 | 工具 | 权限 | 确认 | 说明 |
|---|---|---|---|---|
| 时钟/闹钟 | `alarm_list` | R | | 列出闹钟（id、时间、标签、重复、开关、下次响铃） |
| | `alarm_add` | W | | `time` HH:MM，`label` ≤20 字，`repeat` once/daily/wd/we |
| | `alarm_set_enabled` | W | | `id`, `on` |
| | `alarm_delete` | D | ✔ | |
| | `alarm_stop` | W | | 停止正在响的闹钟 |
| 天气 | `weather_get` | R | | 当前、今日高低、未来 3 天、降雨窗口；无数据 `no_data` |
| | `weather_refresh` | W | | |
| 便签 | `note_list` | R | | `query?`、`limit` 1..20，返回 id/标题/摘要/置顶 |
| | `note_get` | R | | 正文（≤800 字截断标记） |
| | `note_add` | W | | `text` 1..2000 字，`pinned?` |
| | `note_append` | W | | 在末尾追加一段或一个勾选项 `check?` |
| | `note_delete` | D | ✔ | |
| 计时器 | `timer_start` / `timer_stop` / `timer_status` | W/W/R | | 分钟 1..180 / 秒 10..10800 |
| 番茄钟 | `pomo_start` / `pomo_stop` / `pomo_status` | W/W/R | | |
| 日历 | `event_list` | R | | `from`/`to` 日期（默认今天起 7 天），≤20 条 |
| | `event_add` | W | | `title`、`date`、`time?`、`remind?`（分钟 0..1440）、`repeat?` |
| | `event_delete` | D | ✔ | |
| 计算器 | `calc_eval` | R | | 高一范围表达式，返回精确值+小数，DEG |
| 画板 | `draw_list` | R | | 只读：作品数量、最近 10 幅的时间（不提供删除） |
| 语音备忘 | `vmemo_list` | R | | 只读：条数、时长、转写摘要 |
| 控制中心 | `device_status` | R | | 音量、亮度、主题、勿扰、Wi-Fi、电量（无电池则 null） |
| | `set_volume` / `set_brightness` | W | | 0..100 / 8..100 |
| | `set_theme` | W | | light/dark |
| | `set_dnd` | W | | `on` |
| | `set_wifi` | W | ✔（关闭时） | 关 Wi-Fi 会切断 AI 本身，所以关须确认，开不需要 |
| Kobi | `set_decoration` | W | | 10 种（含 none） |
| | `kobi_bubble` | W | | 让 Kobi 在桌面冒一个气泡（≤40 字，受频率上限） |
| 系统 | `open_page` | W | | clock/weather/notes/timer/calendar/calc/pomo/draw/vmemo/env/alarms/settings |
| 温湿度 | `env_get` | R | | 当前温湿度（补偿后与原始）、舒适度、24h 最高最低与趋势；无传感器 `sensor_missing` |

（共 35 个；`NO_APP`：`kobi_bubble` 对 App 用专门的 `/bubbles` 接口，`open_page` 只给 AI。）

### 1.3 下发给模型与降级

- 支持 tools 的供应商：请求体带 `tools`（OpenAI 兼容）/ `tools`（Anthropic `input_schema`）/ `functionDeclarations`（Gemini），工具结果回填为 `role:tool`（OpenAI）/ `tool_result`（Anthropic）/ `functionResponse`（Gemini）。每轮最多 4 个调用，最多 3 轮，之后强制要求模型直接回答。
- **降级**（供应商 `tools=off`，或 `auto` 时首次请求返回 400 且错误文本提到 tools/function 时自动降级并记住）：系统提示附「工具清单」（名称 + 一行说明 + 参数名），要求模型需要时单独输出一行 `<<tool 名称 {JSON参数}>>`；设备解析该行（不显示给用户），执行后把结果作为一条 `[工具结果] …` 用户消息再问一轮。解析器只认完整一行、JSON 合法、工具已注册，否则当普通文字显示。
- 文字聊天（AI 页键盘）与语音三段式都走同一套；实时模式（Qwen-Omni）沿用其原生 function calling，工具清单同源。
- 设置项 `ai.tools`：`true`（默认）/`false` 总开关；关掉后不下发也不解析。

### 1.4 App 侧

`GET /api/v1/tools`、`POST /api/v1/tools/call`（详见协议草案 §2）。App 调用与 AI 调用同一执行器、同一确认规则（`D` 级 App 调用同样要机身确认，返回 202 + 任务）。

---

## 2. 温湿度应用

- **数据**：`hal_env_read()`（SHTC3，`bsp_environment_get_data`）。采样任务每 30 秒读一次（UI 定时器，读 I2C 约 15 ms，不阻塞拖动：拖动/转场进行时推迟到结束后再读）。
- **板子自身发热补偿**：传感器在主板上，紧挨 ESP32-C5、背光和 LDO，读数系统性偏高。补偿模型：`T = T_raw − (offset_base + k_bl × 亮度% + k_up × 开机后升温系数)`，r4.2 默认 `offset_base = 1.5 °C`、`k_bl = 0.01 °C/%`（亮度 100% 时再减 1.0 °C）、开机 20 分钟内按指数逼近（刚开机发热未稳定）；湿度按绝对湿度不变换算：`RH = RH_raw × Psat(T_raw)/Psat(T)`（Magnus 公式），限制在 0..100。**这些系数未在真机上标定**，NOTES 写明不确定性（预计误差 ±1.5 °C / ±8 %RH），设置里可手动调整偏移（−5.0..+2.0 °C，步 0.1，协议 `env.offset`）。
- **舒适度**（参照 GB/T 18883-2022 室内温湿度舒适范围做简化）：温度 <16 冷 / 16–20 偏凉 / 20–26 舒适 / 26–28 偏暖 / >28 热；湿度 <30 干燥 / 30–70 适中 / >70 潮湿；两者合成一句（如「舒适」「偏暖 · 干燥」）。
- **24 小时趋势**：内存里 10 分钟一个点（该时段平均），144 点环形（温度 int16 ×10、湿度 uint8），约 0.6 KB。
- **写盘与 Flash 寿命**：每 60 分钟把 144 点整体写 `/data/env24.bin`（原子写：临时文件 + rename，约 600 B）；一天 24 次，FAT 在 wear-levelling 层之上，扇区 4 KB，按 r4.1 storage 11.9 MiB 计算，每天写入量 < 200 KB，对 Flash 10 万次擦写寿命可忽略（估算 > 100 年）。开机读回时丢弃 24 小时之前的点。不在拖动中写（推迟）。
- **传感器缺失**：连续 3 次读失败 → `missing`（不是 0 值）；页面显示「没有检测到温湿度传感器」+ 原因说明，不画图；工具与接口返回 `sensor_missing`；恢复读数后自动转回正常。读数越界（T<−40 或 >85，RH<0 或 >100）计为一次失败。
- **页面**（应用中心新图标「温湿度」，图标复用 `drop`，形状 `cookie12`，第二色）：顶栏返回 + 标题；大号温度（`kobi_font_d46` 数字）+ 湿度；舒适度胶囊；24h 双折线（温度主色、湿度第三色，`lv_line` 两条，坐标轴只标 0/12/24 小时前与最高最低）；底部「已补偿板载发热 · 偏移 −1.5°」小字，点击进设置调偏移。无阴影。进入用应用容器变换（与其他应用一致）。
- **应用中心排序**：新应用补到末尾（`apps_order.txt` 已有补尾逻辑，旧顺序不乱）。
- **温湿度提醒 → 气泡**：湿度 <30% 或 >75%、温度 >30 °C 或 <14 °C 持续 30 分钟，冒一个气泡（同一类 6 小时最多一次），受气泡总开关与静默约束。
- 协议：`GET /api/v1/env`、`GET /api/v1/env/history`；设置组 `env`（offset、alerts）。工具 `env_get`。

---

## 3. 桌面消息气泡

- **外观**：Kobi 右上方，大圆角（半径 16，单行时为胶囊），背景 `surface-container-high`，正文 `on-surface`，最多两行 18 字/行，超出显示「…」点开看全文；左下角一个小圆点尾巴指向 Kobi（两个实心圆，不是阴影）。**无阴影、无描边、无发光**。进出动画：缩放 0.85→1 + 透明度，`SPR.def`（k700 ζ0.78 的弹簧曲线，与原型按钮同款）。
- **位置与手势不冲突**：气泡框限定在 x 180..312、y 30..96（避开顶边 24 px 下拉区和 Kobi 命中圆 r+14）。按压落在气泡内才归气泡：轻点 = 展开/跳转；横向拖动 ≥ 16 px = 跟手滑走，松手超过 60 px 或速度够快即关闭，否则弹回；**按压不在气泡上时一切与原来相同**；开始拖动 Kobi、跟手转场、打开通知时气泡立即淡出（记为已展示）。
- **来源**（每条带 `source`）：`sched`（日程开始前 lead 分钟、闹钟前 10 分钟的软提示——真正的到点提醒仍走横幅/响铃，不变）、`env`（§2）、`weather`（今日降雨窗口、高温，早上首次亮屏）、`thought`（AI 小念头）、`app`（协议推送）、`ai`（工具 `kobi_bubble`）。
- **AI 小念头**：只有默认 LLM 已配置且联网才生成；提示词给时间段、天气摘要、室内温湿度，要求一句 ≤24 字、不编造事实（未知数据不提）；结果不合格（空、超长、含链接）丢弃。**未配置 AI 时不生成、不用模板编造。**
- **频率**（设置 `bubble.freq`）：`low` 每小时 ≤1、间隔 ≥30 分钟；`normal` 每小时 ≤3、间隔 ≥10 分钟；`high` 每小时 ≤6、间隔 ≥5 分钟；每天另有上限 12/30/60。AI 念头额外限制：low 6 小时/条、normal 3 小时/条、high 1 小时/条。
- **静默**：勿扰中、`display.nightSleep` 夜间时段、息屏、不在桌面、开机后 10 秒内 → 不显示；`sched`/`app` 中「重要」的进入待显示队列（最多 3 条，过期丢弃），其余直接丢弃。`bubble.quietNight` 默认开。
- **存续**：默认显示 8 秒（`app` 可指定 4..30 秒），屏幕上同时只有 1 个；最近 20 条留在内存供协议查询。
- **设置**（设置 › 个性化 › 桌面气泡）：总开关、频率、各来源开关、夜间静默。协议设置组 `bubble`。
- 协议：`POST /api/v1/bubbles`、`GET /api/v1/bubbles`、`DELETE /api/v1/bubbles/{id}`；事件 `bubble.shown` / `bubble.dismissed`。

---

## 4. 供应商抽象层

### 4.1 结构

```
components/kobi_core/include/kprov.h  src/kprov.c        预设表、配置、Key 存储、迁移、错误分类、重试策略
                               src/kprov_llm.c           LLM 适配器：openai（兼容）/ anthropic / gemini —— 请求构造 + 流解析
                               src/kprov_speech.c        ASR/TTS 适配器：dashscope（保留原 WebSocket 流式）/ openai（兼容）/ volc（火山引擎）
```

- **三类各自独立选择**：`llm.active`、`asr.active`、`tts.active`。
- **统一请求描述** `kp_http_t { method, url, headers[], body, body_len, stream_kind }`，由适配器生成；两个 HTTP 栈（设备文字聊天的 `esp_http_client`、语音模块自己的 TLS 客户端）都只负责「发 + 把字节喂给解析器」，不再各自拼 OpenAI 格式。
- **统一流解析** `kp_stream_t`：输入任意分块字节，输出 `on_text(delta)`、`on_reasoning()`、工具调用（id/名称/参数）、`finish`、`error{code,msg}`。三种格式：OpenAI SSE（`choices[].delta.content/tool_calls`）、Anthropic SSE（`content_block_start/delta`、`input_json_delta`、`message_delta.stop_reason`、`error`）、Gemini SSE（`candidates[].content.parts[].text/functionCall`、`finishReason`）。
- **统一错误码** `kp_err_t`：`ok / nocfg / auth(401/403) / quota(429 或余额不足) / bad_request(400) / not_found(404 模型不存在) / server(5xx) / net / timeout / cut(中断) / too_long`，UI 只显示「未配置」或「错误 · 一句原因」，绝不编造回复（与 r4 规则一致）。
- **超时**：连接 10 s、首字节 30 s（推理模型 60 s）、流内两次数据间隔 45 s、总时长 180 s。
- **重试**：仅在「还没收到任何正文」时重试 1 次（429 等 2 s、5xx/超时等 0.8 s）；收到正文后断开不重试（避免重复）。纯函数 `kp_retry_delay(err, attempt, started)` 主机测试。
- **Key 存储**：只存 NVS（命名空间 `kobi`，键 `pk_<类>_<id>`，≤ 15 字符），**不再写 /data/ai.json**；设备内部读取，协议只返回掩码（`sk-…abcd`，前 3 后 4）与 `hasKey`，任何接口都不回读明文；日志、事件、错误文本、备份都不含 Key。NVS 本身未加密（见 SECURITY-ROADMAP）。

### 4.2 预设

**LLM**（`kind`：o=OpenAI 兼容、a=Anthropic 原生、g=Gemini 原生）

| id | 名称 | kind | baseUrl | 默认模型 |
|---|---|---|---|---|
| deepseek | DeepSeek | o | https://api.deepseek.com/v1 | deepseek-chat |
| qwen | 通义千问 | o | https://dashscope.aliyuncs.com/compatible-mode/v1 | qwen-plus |
| moonshot | Kimi（月之暗面） | o | https://api.moonshot.cn/v1 | moonshot-v1-8k |
| zhipu | 智谱 GLM | o | https://open.bigmodel.cn/api/paas/v4 | glm-4-flash |
| doubao | 豆包 · 火山方舟 | o | https://ark.cn-beijing.volces.com/api/v3 | （填接入点 ID 或模型 ID） |
| siliconflow | 硅基流动 | o | https://api.siliconflow.cn/v1 | Qwen/Qwen2.5-7B-Instruct |
| openrouter | OpenRouter | o | https://openrouter.ai/api/v1 | deepseek/deepseek-chat |
| openai | OpenAI | o | https://api.openai.com/v1 | gpt-4o-mini |
| anthropic | Anthropic | a | https://api.anthropic.com/v1 | claude-3-5-haiku-latest |
| gemini | Google Gemini | g | https://generativelanguage.googleapis.com/v1beta | gemini-2.0-flash |
| custom | 自定义（OpenAI 兼容） | o | 用户填 | 用户填 |

各家 DeepSeek/通义「关闭思考」等私有字段沿用 r4 的做法（按 baseUrl 判断，只在已知需要时加）。模型名会变，App 和设备都允许改；默认值上线前用真 Key 再核对一次。

**ASR**

| id | 名称 | 方式 | 说明 |
|---|---|---|---|
| dashscope | 通义 Paraformer（默认） | WebSocket 流式 | 原 r4 实现保留；Key 缺省时沿用「通义千问」LLM 的 Key（与 r4 相同） |
| openai | OpenAI 兼容 Whisper | HTTP multipart 整句上传 | `baseUrl`+`/audio/transcriptions`，适用于 OpenAI、硅基流动（SenseVoice）等 |
| volc | 火山引擎 · 豆包语音 | HTTP 整句（大模型录音文件极速版） | `appId` + `accessToken`，资源 `volc.bigasr.auc_turbo` |

**TTS**

| id | 名称 | 方式 | 说明 |
|---|---|---|---|
| dashscope | 通义 CosyVoice（默认） | WebSocket 流式 | 原实现保留 |
| openai | OpenAI 兼容 TTS | HTTP，按句请求，`response_format=pcm`（24 kHz）边收边播 | OpenAI、硅基流动（CosyVoice2）等 |
| volc | 火山引擎 · 豆包语音合成 | HTTP，按句请求，返回 base64 PCM 24 kHz | `appId` + `accessToken`，`cluster=volcano_tts` |

**取舍（体积与可行性）**：火山引擎的**流式** ASR/TTS 是自定义二进制 WebSocket 帧协议（带 gzip），实现约 +12 KB 且无 mock 可依，r4.2 不做，用 HTTP 整句接口替代（延迟高 0.5–1.5 s，在 NOTES 说明）。Anthropic / Gemini 原生 LLM 体积小（各约 3–4 KB），本期做；它们没有语音接口，语音仍选上表。Qwen-Omni 实时模式保留不变（只认 dashscope）。

### 4.3 迁移（r4.1 → r4.2，开机自动，幂等）

1. 读 `/data/ai.json`（r3 起的服务商列表）：每个服务商按 `preset` 映射到新 id（`qwen/deepseek/openai/moonshot/custom` 不变；未知 preset → `custom`）；Key 写入 NVS `pk_l_<id>`，然后把 ai.json **原子重写为不含 Key 的版本**（保留 baseUrl/model/default）；写 NVS 失败则保留原文件不动、下次开机重试。
2. 语音：r4.1 只有 dashscope，`asr.active=tts.active=dashscope`；`v_stt/v_tts/v_voice/v_host` 原样保留作为 dashscope 适配器参数。
3. 默认 LLM = ai.json 的 `default`（不变）。
4. `x_schema` 4 → 5。二次迁移无操作。主机测试用 r4.1 fixture（含 Key 的 ai.json + NVS 键集）逐项核对。
5. 降级回 r4.1：r4.1 读不到 ai.json 里的 Key → AI 显示「未配置」，需要在 App 里重填（写进 FLASHING 的回退说明）。

### 4.4 协议

新增 `/api/v1/providers` 一组接口（读、按类按 id 写、设当前、删、连接测试）。旧的 `/api/v1/ai`、`/api/v1/ai/providers/{preset}`（App 1.0.2 在用）保持原语义，内部转到新层；新预设在旧视图里不出现（`ai.provider` 若是新预设，对旧客户端报 `custom` 并在 `/ai` 里加 `"providerV12"` 真实 id），保证 App 1.0.2 不认识的值不会出现在它会校验的枚举里。详见协议草案 §4。

---

## 5. 交互还原与流畅度

单独文档 `docs/INTERACTION-PARITY-r4.2.md`：原型基准文件判定、逐项参数对照表、差异修正、帧耗/刷屏/触摸估算、帧率与触摸延迟统计（调试开关）、轨迹对比测试与误差。

---

## 6. 测试计划

| 层 | 内容 |
|---|---|
| 主机 C `tests/test_r42.c` | 工具注册表（35 个，名称唯一、Schema 生成合法 JSON、每个参数类型）、参数校验（缺必填、越界、错类型、未知字段、枚举）、权限（AI/APP/NO_AI/NO_APP）、确认流程（确认/取消/超时；确认前不执行）、执行后数据与事件（经 kapi）、降级提示与 `<<tool …>>` 解析（含畸形输入）；供应商：三种格式请求构造（URL/头/体）与录制响应回放（OpenAI/Anthropic/Gemini 的正文、工具调用、错误、截断）、火山/Whisper/OpenAI TTS 的请求与响应、错误码映射、重试策略、Key 掩码、迁移（fixture）；气泡调度（频率三档、间隔、日上限、勿扰、夜间、非桌面、念头限频、未配置 AI 不生成）；温湿度（补偿、湿度换算、舒适度边界、环形缓冲 24h、落盘/读回/过期、缺失判定与恢复、写盘节流） |
| 语音 mock | `tests/mock_voice_server.py` 加 OpenAI 兼容 `/audio/transcriptions`、`/audio/speech`（pcm 流）、火山 ASR/TTS HTTP；test_voice 跑三段式在三种 ASR × 三种 TTS 组合的关键路径 |
| 模拟器 `tests/sim_r42.py` | 气泡显示/轻点跳转/横滑关闭/不挡左拖进 AI、右拖进应用中心、上推控制中心、顶边下拉；温湿度页正常/缺传感器；AI 页文字聊天经工具改亮度后设置页数值同步；拖动轨迹采样 |
| 三方一致 | mock_server / 主机 kapi / 模拟器扩展 tools、env、bubbles、providers 用例，记录逐条相同 |
| 审计与对照 | 无阴影审计 0 违规（含新页面与气泡）；44 页对照分数不劣化（新页面附截图，无原型故不计分） |

## 7. 安全

- Key 改为只存 NVS、协议只给掩码；工具层不提供读 Key/改 Key/Wi-Fi 密码/恢复出厂；破坏性工具机身确认。
- `docs/SECURITY-ROADMAP.md` 改为 Secure Boot v2 **RSA-3072**（乐鑫 AR2026-006：ESP32-C5 ROM 的 ECDSA 安全启动校验可被绕过），OTA 正式签名同步调整。仍只写路线图，不开启。

## 8. ESP-IDF 5.5.4 → 5.5.6

- 发布说明（https://github.com/espressif/esp-idf/releases/tag/v5.5.6，2026-10-16）与 C5 相关：Wi-Fi supplicant 上游安全修复（SAE/WPA3、PMKSA、EAP-TLS 证书解析）、ESP32-C5 移除 Key Manager 支持（Kobi 未使用）、ESP32-C5 `MAC_EXT` 字节序修正（只影响 802.15.4 EUI-64，Kobi 不用 Thread/Zigbee）、非 ESP32 芯片读 Flash 时不再关 cache（对 Kobi 是利好：读字库/文件期间中断不再被屏蔽）。中间版本 5.5.5 已含：ECDSA 安全启动在 C5 上默认禁用。
- 工具链 `esp-14.2.0_20260121` 与 5.5.4 相同，`esp-rom-elfs` 更新为 20260528。SDK 安装在 `/workspace/kobi-sdk-556/`（5.5.4 保留在 `/workspace/kobi-sdk/` 作对照）。
- 先用 r4.1 源码分别在 5.5.4/5.5.6 下编译，得到纯 SDK 的体积与内存差，再在其上做 r4.2。结果写入 NOTES §r4.2。

## 9. 发布前实测（2026-12-12，目标板干净重编）

构建：`rm -rf /workspace/kobi-build-r42 && RECONF= tools/build556.sh`（IDF v5.5.6，2544 步），收尾改动后增量重编；`tools/check_xip.py` 通过（PSRAM XIP 关闭，启动时拷入 PSRAM 0 B）。

| 项 | r4.1（IDF 5.5.4，发布版） | r4.2 | 变化 |
|---|---|---|---|
| app 镜像 | 9,560,480 B / 10 MiB 分区 91.18% | **4,370,864 B（0x42B1B0）/ 7 MiB 分区 59.55%** | −5,189,616 B |
| 92% 上限 | 9,646,899 B | 6,752,829 B | 余量 **2,381,965 B** |
| 资源分区 res | — | kobi-res.bin 5,409,557 B / 6 MiB（86.0%，16 个字库，KRES v1） | 新增 |
| 内部 SRAM 静态占用（check_xip） | 281,776 B | 282,848 B | +1,072 B |
| 内部 SRAM 静态余量（下限 32 KB） | 39,152 B | **38,080 B** | −1,072 B |
| IRAM 段 | 137,856 B | 142,592 B | +4,736 B |

map 对比（`esp_idf_size --archives --diff`，r4.1 map = `/workspace/kobi-build-r41`，全文随发布包 `size-r4.2-vs-r4.1.txt`）：

| 归档 | Flash .text | .rodata | DRAM .data/.bss | 原因 |
|---|---|---|---|---|
| libkobi_ui.a | +33,554 | **−5,199,740** | −768 / −4,477 | 16 个中文大字库移到 res 分区；24 KB 静音 WAV 与进度环暂存改堆（PSRAM） |
| libfatfs.a | +480 | **−173,945** | — | FatFs 代码页 CP936 → CP437（§0.2） |
| libkobi_core.a | +64,882 | +2,496 | +15 / +1,019 | 工具注册表 / 执行器、供应商适配层、气泡、温湿度、kota OTA 校验 |
| libbt.a | +26,962 | +2,690 | — | IDF 5.5.6 NimBLE 变化 |
| libesp_app_format.a | — | +18,484 | — | 应用描述 / 镜像格式（IDF 5.5.6） |
| libkobi_voice.a | +1,870 | −15 | — / +1,008 | OpenAI 兼容 / 火山 ASR·TTS 适配 |
| libmain.a | +4,096 | +769 | — / −518 | hal：OTA 拉取、资源分区装载 |
| IRAM .text（全体） | — | — | +4,668 | IDF 5.5.6（同一 r4.1 源码在 5.5.4 / 5.5.6 下 IRAM 差同为 +4,668） |
| 合计 | +155,302 | −5,348,824 | −1,052 / −2,616 | 镜像 −5,189,606 |

结论：体积与内部 SRAM 都在约束内（app ≤ 92%、静态余量 ≥ 32 KB）。资源分区留有 0.6 MiB 余量；字库再增需另评估。
