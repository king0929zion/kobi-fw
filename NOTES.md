# Kobi OS 固件 r4.0 · 状态说明

## r4.0.1 热修（2026-12-09）：r4.0 在真板上开不了机（PSRAM XIP 放不下）

> 只改了内存配置与版本号，界面、协议、数据格式、分区表与 r4.0 完全相同。**仍未真机验证**。

**问题（读 IDF 源码 + 链接产物核实，未上板）**：`sdkconfig.defaults` 从 r1 起开着 `CONFIG_SPIRAM_XIP_FROM_PSRAM`（它 select `SPIRAM_FETCH_INSTRUCTIONS` 和 `SPIRAM_RODATA`）。开机时 `esp_psram.c` 的 `s_xip_psram_placement()` 先把 Flash 里的 `.rodata`、再把 `.text` 按 64 KiB 页整段拷进 PSRAM；`mmu_psram_flash_v2.c` 的 `mmu_config_psram_text_segment()` 发现 `起始页 + 段长 > PSRAM 容量` 就返回 `ESP_ERR_NO_MEM`，随后打印 `No enough psram memory for instructon!` 并 `abort()`。

| r4.0 ELF（`_rodata_reserved_*` / `_instruction_reserved_*`） | 字节 |
|---|---|
| .rodata 页对齐（含 WakeNet 模型、字库） | 6,881,280 |
| .text 页对齐 | 2,555,904 |
| 合计 / PSRAM（N32R8 = 8 MiB） | **9,437,184 / 8,388,608 → 超 1,048,576，开机 abort** |

后果：用数据线（`upgrade-to-r4.0` 或合并镜像）刷 r4.0 的板子会反复重启；从 r3.x 经 OTA 推到 r4.0 的，因为新固件没能标记有效，bootloader 会回滚到旧版本。r3.2 / r4 语音分支的代码+只读数据约 7.5 MB，还放得下，但 PSRAM 堆只剩约 0.8 MB（这也是本修复的额外收益）。

**修复**：关闭 XIP，代码与只读数据经 cache 直接从 Flash 执行（ESP32 系列默认方式）。
- `sdkconfig.defaults` / `sdkconfig`：去掉 `SPIRAM_FETCH_INSTRUCTIONS / SPIRAM_RODATA / SPIRAM_XIP_FROM_PSRAM`（`SPIRAM_FLASH_LOAD_TO_PSRAM` 随之消失）。
- `main/main.c`：若再有人打开这三项，编译直接 `#error`。
- `tools/check_xip.py`：按 ELF 段大小核算「启动时要拷进 PSRAM 的字节」与内部 SRAM 静态余量；`make_dist.py` 出包前必跑，放不下即拒绝出包。

**修后（目标板干净编译，IDF v5.5.4）**：app 0x914E70 = **9,522,800 B**（10 MiB 分区 90.81%，比 r4.0 少 4,768 B：原来为 Flash→PSRAM 搬运放进 IRAM 的 MMU/LDO 代码不再需要）；启动拷入 PSRAM 0 B，**PSRAM 8 MiB 全部进堆**；内部 SRAM 静态余量 33,136 → **42,112 B**（IRAM 段 143,616 → 137,856 B）。

**代价与已核对的风险**（Flash 擦写期间 cache 关闭，单核 C5 上非 IRAM 代码全部暂停）：
- 任务栈：所有 `xTaskCreate` 栈都在内部 RAM；LVGL 适配层 `stack_in_psram=false`；没有任务把栈放在 PSRAM（PSRAM 栈的任务在 cache 关闭时做 Flash 操作会触发 `esp_task_stack_is_sane_cache_disabled` 断言）。
- 中断：LCD SPI 总线 `intr_flags=0`、触摸 GPIO 中断服务 `gpio_install_isr_service(0)` 都不是 IRAM 中断，擦写期间被屏蔽、结束后补处理；LVGL 适配层的回调本身是 `IRAM_ATTR`。I2S（ES8311）中断不在 IRAM：写 Flash 时放音可能有短暂卡顿。
- 长擦除：`SPI_FLASH_YIELD_DURING_ERASE=y`（每 20 ms 让出一次），界面在写便签、存画、OTA 时可能有可见卡顿，但不会触发看门狗（任务看门狗 5 秒）。
- Wi-Fi/LWIP 缓冲与 NimBLE 主机内存放 PSRAM（`SPIRAM_TRY_ALLOCATE_WIFI_LWIP`、`BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL`）是 IDF 支持的组合。

**仍需上板确认**：串口启动日志不再有 `.text xip on psram`，`esp_psram: Adding pool of 8192K of PSRAM memory to heap allocator`；「关于设备」PSRAM 总量约 8 MB；写便签 / 存画 / OTA 推送时界面与录放音的卡顿程度；BLE 与 Wi-Fi 在频繁写盘时不断连。

**怎么装**：r4.0（开不了机的也一样）、r3.x、r2 → 用 `upgrade-to-r4.0.1.sh/.bat`（保留 NVS 与 /data）；全新安装用合并镜像。产物：`/workspace/projects-out/kobi-fw-r4.0.1/`。


> **未真机验证。** r4.0 的全部结论来自主机单元测试、无头模拟器和本地 mock 服务器；没有上过板，没有和真实 DashScope / DeepSeek / 手机 App 联调。

## r4.0 是什么

r4.0 = r3.2（对照原型逐页修界面）+ r4 语音（voice 分支）+ **设备管理协议 v1**（手机 App `bond.zzion.kobi` 通过局域网管理设备）。

- **协议**（`protocol/API.md`，冻结副本 `/workspace/kobi-protocol/`）：mDNS `_kobi._tcp` 发现；屏幕 6 位码配对换令牌（PBKDF2 + HMAC，令牌与 Key 都不以明文上网）；11 组设置、闹钟、便签、日程、星星（记忆）、白日梦、通知转发、天气、Wi-Fi / 蓝牙、备份恢复、OTA 推送、自检、事件通道（HTTP 轮询 + WebSocket）。同一套用例 `protocol/api_conformance.py` 打 mock、主机端 kapi、模拟器三份，记录逐条相同。
- **设备侧生效**（`components/kobi_ui/src/kapi_dev.c`）：App 改设置立即作用到设备（亮度、主题、壁纸、时区、时钟样式、勿扰时段、息屏时钟、装饰、语音……），设备上改的也推回 App（`settings.changed`，source=device）。
- **五项设置真正生效**：字号 s/m/l/xl（正文 12/13/15/16，l/xl 用 r15/r16 + 回退字库 r15x/r16x，r13 的 6917 字一个不缺；m 与 r3 逐像素相同）；NTP 开关（关掉只用 RTC，打开立即校时一次）；语速 rate = 2^((speed−50)/50)；日程提醒方式 both/face/sound（勿扰且不放行提醒时都不出）；温度单位 °F（先换算再四舍五入，API 里的天气数据仍是摄氏）。
- **闹钟页**（新）、配对码浮层、闹钟响铃浮层、12 小时制时钟、息屏时钟。
- **NVS 迁移** `kapi_migrate`：读 `x_schema`；旧 `tz`（分钟偏移）换算成协议时区 `x_tz`；熄屏秒数、maxTokens 对齐协议档位；读入越界一律回默认。r2 / r3 / r3.1 / r3.2 四份真实键集 fixture（`tests/data/nvs/`）逐键核对：旧键全保留、值不变（档位对齐除外）、二次迁移不动。

## r4.0 本轮修复（2026-12-08）

1. **App 新建的日程被设备隔离、到点不提醒**（真 bug）：kapi 往 `events.json` 写 `{y,m,d,hh,mm}`，设备 `sch_parse` 只认 `date` / `time` 字符串，整条进隔离区（`_bad`）。现在文件统一存设备格式 `{id,title,date,time,remind,repeat(0..3),fired}`；`mk_cal` 的变更比较按 date/time/remind/repeat；兼容旧写法：kapi 读档和设备 `sch_parse` 都认旧数字格式与协议写法的 repeat 字符串，因此被隔离过的条目能恢复；真正坏的条目继续隔离，并且不给 App 看（404）。
2. **版本号不再被设备整档保存打乱**：条目内容 hash 改为与键顺序无关，设备 `sch_to_json` 重写日程（键顺序与 kapi 不同）、写 `fired` 都不改 `ver`、不推 `calendar.changed`。
3. **mDNS TXT 补 `paired=0|1`**（协议 §1 写了，设备漏了）：配对 / 解除时更新。
4. **测试脚本退出码**：`tests/run_api.sh` 改用 `run1`，失败打印全量输出并以非 0 退出（之前 `| tail -1` 吞掉退出码）。改完暴露出 mock_server 在请求体超限时不读完请求体就关连接（客户端偶发 Broken pipe），已修，与设备、模拟器一致。
5. **°F 端到端**：先打开天气页触发拉取，等 API 有数据再取基准值。
6. **应用描述版本**：`CMakeLists.txt` 固定 `PROJECT_VER "r4.0"`（之前取构建时的 git describe，会写进「<提交>-dirty」）；`run_tests.sh` 的 EXIT trap 在 `set -e` 下让全部通过也返回 1，已修。

## r4.0 验证结果（2026-12-08，HEAD 见 `tests/last_run.txt`）

- 目标板干净重编（`idf.py -B <新目录> reconfigure build`，IDF v5.5.4，esp32c5）：**app 0x916110 = 9,527,568 B，占 10 MiB 应用分区 90.86%**（上限 92%），余 958,192 B；bootloader 0x5B00（余 5%）。比修日程 / mDNS 前（9,525,440 B，90.84%）多 2,128 B。r3.2 为 7,614,560 B（73%）；增量主要是语音（ESP-SR/esp-dl + WakeNet 模型）与 r15x/r16x 回退字库。编译告警只有第三方 `pedrominatel__shtc3` 一处 unused variable（历来如此）。
- 主机测试（`sh tests/run_tests.sh`，退出码 0，且确认退出码真实反映结果，见下）：
  - test_core 171 项 0 失败；r3 回归 40 个用例 453 项检查 0 失败（新增 `t40_sched_legacy_kapi_format`）；test_voice 151 项 0 失败（连本地 mock 端到端）。
  - 协议：`test_api unit` 78 项；日程文件格式（主机 kapi + 设备 `sch_parse`）19 项；一致性 `api_conformance.py` 打 mock / 主机 kapi / 模拟器各 226 项 0 失败，三份记录逐条相同；模拟器端到端 77 项 0 失败（含日程 10 项、°F 6 项、mDNS paired 3 项）。
  - 退出码：`run_api.sh` 用 `run1` 包每个检查（失败打印全量并 `exit 1`），故意让检查失败时脚本返回 1（已验证）；`run_tests.sh` 原先的 `trap 'kill $MOCK' EXIT` 在 `set -e` 下会让全部通过时也返回 1，已改为 `|| true`，现在通过返回 0、失败返回非 0。
  - 一次在机器满载（同时有 APK 构建）时，test_voice 前两个场景超时失败（状态 C→E）；空载下单独连跑 3 次、全量 2 次都 0 失败，判断是负载下 mock 响应慢触发设备侧 6 秒超时，不是代码问题。
- 无阴影审计（`sim/audit.py`）：**134 个界面状态，6023 个对象，阴影 / 光晕 / 描边违规 0 处**；自检（故意插入阴影 + 聚焦描边）能查出。
- 对照分数（公平对照，`sim/scores/r4.0.json`，44 页 × 浅深）：**浅色平均 9.06（r3.2 9.07）、深色平均 10.06（r3.2 10.06）；超过 18 分 0 页；与 r3.2 逐页比无一页回退**（关于设备 15.96→15.76 / 15.85→15.66 略降，其余相同）；最高 16.58 / 17.70（存储）。对照图 `compare-r4.0.png`、`compare-r4.0-dark.png`（右上角括号为 r3.2 分数）。

## 已知未做 / 待用户决定

- **`sched.remindLead` 暂不接**：协议里有这个设置（新建日程打开提醒时的默认提前分钟，默认 10），设备能存能读，但设备上新建日程时还没用它做默认值；提醒按每条日程自己的 `remind`。
- 深色模式 Kobi 颜色仍未定（问过三次）；桌面提亮方案 B、BOOT 长按翻转、铅笔装饰是否挡眼、日程重复规则边界，仍待用户决定。
- 日程隔离区里真正坏的条目没有界面可以查看 / 修复，只保留在档里不丢。

## r4.0 未真机验证的部分（第一次上板逐项确认）

- 协议链路：mDNS 广播（含 `paired` TXT）、HTTP 常开 + WebSocket、配对码浮层、手机配网热点（WPA2）、超限请求体由 esp_http_server 丢弃后回 413。
- OTA 推送：签名校验、写分区、回滚与健康检查确认；**签名用开发密钥**（`tools/ota_keys/dev_private.pem`，不进 git），正式发布前必须换。
- 五项设置在真机上的效果：r15/r16 字号的排版与刷屏、SNTP 开关、TTS 语速（服务端 rate）、提示音、°F 显示。
- 语音全链路（DashScope / DeepSeek / Qwen-Omni）、唤醒词、录放音（ES8311）。
- NVS 迁移只用四份 fixture 在主机上验证，没有拿真实旧版本板子升级过。
- 未开 Flash 加密、NVS 加密、Secure Boot。

---

## r4 语音分支（已合并进 r4.0）

- **未真机验证，未和真实 DashScope / DeepSeek 联调。** 详见 `docs/VOICE-r4.md`。
- 目标板编译通过（IDF v5.5.4，esp32c5）：app 0x7563F0 = 7,693,296 B（7.34 MiB），占 10 MB 应用分区 73%，余 27%；比 r3.1（0x6E30E0）多 471,824 B（ESP-SR/esp-dl + WakeNet 模型 + 语音模块）。**分区表未改**，从 r2/r3 升级保留 NVS 与 /data。
- 主机测试：test_core 171 / r3 回归 447 / test_voice 133 全过；无阴影审计 124 个界面状态 0 违规（含语音设置页 3 态 + AI 页语音 4 态，浅深两套）。
- 模拟器 + mock 联调：免提一轮 识别→对话→合成（状态 C→L→T→S→I）、说话中点屏打断（回复标「中断」、合成任务 cancel）、按住说话、401 显示「错误 · Key 无效或无权限」，端口日志无 Key，mock 协议违规 0。
- 与 r3.1 的交互差异：AI 页 Kobi 仍不接受触摸（点屏只打断语音）；BOOT 短按在语音会话中打断，其余仍是熄屏/亮屏。

---

# Kobi OS 固件 r3.2 · 状态说明

- 硬件：微雪 ESP32-C5-Touch-LCD-2.8（ESP32-C5-WROOM-1-N32R8，32 MB Flash / 8 MB PSRAM，ST7789 SPI 屏 + CST3530 触摸）
- 软件：ESP-IDF v5.5.4，LVGL 9.5.0，横屏 320×240
- 编译：`. kobi-sdk/env.sh && idf.py -B <构建目录> reconfigure build` 通过（新增源文件必须 reconfigure）；r3.2 应用 7.26 MB（0x743060 = 7,614,560 B），占 10 MB 应用分区 73%（72.6%），余 27%；bootloader 0x5B00（余 5%）。
- 产物：`python tools/make_dist.py <构建目录>` → `dist/r3/`（合并镜像、分开 bin、`upgrade-to-r3.2.sh/.bat`、flash/src zip、SHA256SUMS、RELEASE-r3.2.json、对照图）。
- 升级：**从 r2、r3、r3.1 升级到 r3.2 都保留数据**，用 `upgrade-to-r3.2.sh/.bat`（只写 bootloader、分区表、ota_data、coredump、app，不碰 NVS 和 /data）；r3.2 只改界面，分区表与数据格式与 r3/r3.1 相同。合并镜像会覆盖 NVS，只用于全新安装。详见 FLASHING.md。
- 验证范围：**只在电脑上做过，没有上过真机（r3.2 同样未真机验证）**。主机单元测试 test_core 171 项 + r3 回归 39 个用例 447 项检查全部通过（2026-12-07 r3.2）；模拟器 47 个页面浅色、深色全量截图，44 个有原型的页面逐页评分；无阴影审计 110 个界面状态 0 违规。
- 审查报告逐条处理：`docs/REVIEW-r3.md`（53 项：已修 30、部分 15、待板测 5、用户暂缓 3）。

## 与原型的差异分数（越低越接近）

分数 = RGB 平均绝对差 + 100×(1−SSIM)，原型 640×480 缩到 320×240 对比固件模拟器截图（`sim/score.py`）。

**r3.2 起用「公平对照」条件**：模拟器冻结在与原型相同的时刻、使用与原型同一份天气/日程/便签模拟数据（`shoot` 模式），所以 r3.2 与同条件下重测的 r3.1 基线（`sim/scores/base_r31_fair.json`）比较，不和下面旧表直接比。结果在 `sim/scores/r3.2.json`；对照图 `compare-r3.2.png`（浅色）、`compare-r3.2-dark.png`（深色），每组左原型右固件，右上角标 r3.2 分数和括号里的 r3.1 同条件分数。

| 44 页（公平对照） | r3.1 平均 | r3.1 超过 18 分 | **r3.2 平均** | **r3.2 超过 18 分** | r3.2 最高 |
|---|---|---|---|---|---|
| 浅色 | 15.39 | 15 页 | **9.07** | **0 页** | 16.58（存储） |
| 深色 | 17.18 | 19 页 | **10.06** | **0 页** | 17.70（存储） |

降幅最大：天气 35.4→10.5 / 45.5→12.2，个性化 28.8→10.2 / 33.1→11.5，时长设置 24.3→6.4 / 29.6→7.3，计算器 24.8→10.0 / 29.9→9.3，存储 32.8→16.6 / 34.7→17.7，时钟 22.5→4.4 / 21.1→5.2。唯一变差的是外观页（+1.4 / +1.4，仍在 18 分以内）。键盘、密码键盘、城市选择 3 页原型没有对应画面，不评分。

旧条件（真实时刻、各自数据）下的历史分数，仅供参考：

| | r1 平均 | r2 平均 | r3 平均 |
|---|---|---|---|
| 浅色（44 页） | 28.35 | 15.53 | 15.44 |
| 深色（44 页） | 34.88 | 17.35 | 17.28 |

## 本轮（r3.2）改动

只改界面和模拟器，**分区表、bootloader 配置、NVS 与 /data 数据格式与 r3 / r3.1 相同**。

1. 字体：西文/数字改用 DejaVu Sans（对应原型 system-ui 的参考渲染），新增 b15/r15/d14/d32 字号；图标增加 11/12/14/26 尺寸，按钮图标 16px。
2. 按原型量尺逐页重排：天气、时钟、计时器 / 番茄钟 / 时长设置（滚轮复刻）/ 专注设置、计算器（逐键定位）、日历（列宽、行距、事件点）、便签列表与便签编辑（标题区 31、待办行 32、勾选框贴左并补勾）、控制中心磁贴、商店列表、存储（示意容量 + 量尺布局）、关于设备（两组间距、值右对齐、型号显示 KP-C5，开发板型号移到「硬件」）、蓝牙分区间距、Wi-Fi 标题与列表间距（去掉频段标注）、显示与声音滑条/分段、标题栏 ±1px 校正。
3. 默认模型未配置时只显示「未配置 · 去添加」，去掉说明文字。
4. 固件版本号 `KOBI_FW_VERSION` = r3.2；天气缓存增加 `kobi_simulated` 标记（模拟数据标注，旧缓存不受影响）。
5. 模拟器：公平对照（冻结时刻、与原型同一份模拟数据、`shoot` 模式）、可带页面参数、模拟 MAC、补全 yday/wday；`make_dist.py` / `compare.py` 改为 r3.2。

## r3 改动（历史）

1. 审查报告第 1–5 节的修复与新功能框架（逐条见 `docs/REVIEW-r3.md`）：原子写与启动恢复、Wi-Fi 退避与多网络、SSE 长事件、聊天按会话存储与迁移、请求序号与取消、录音独立音频块、BLE 单一终态与持久化绑定、日程校验与完整时间提醒、FAT 不自动格式化、回复中断标记、勿扰策略、计时器 RTC 恢复、计算器 ±/倒数、API Key 单一存储、启动记录与安全模式、coredump、OTA 签名与回滚、硬件自检、手机配网、SD 备份、网页管理、离线语音备忘、IMU 手势、降雨窗口。
2. 角色装饰：9 个贴纸（`tools/gen_deco.py` 从用户素材生成），按参考图比例放大并对齐（帽宽≈身体直径、帽檐高于眼睛上沿），无阴影无光晕；效果图 `deco-r3.png`；原型同步加了「角色装饰」页。
   **r3.1**：参考图角色眼睛朝左、Kobi 眼睛朝右，所以全部装饰以身体竖直中线左右镜像（贴纸图像水平翻转、锚点 x→1−x、水平偏移与旋转取反；`tools/gen_deco.py` 的 `MIRROR` 与参数表，原型 `kobi-os/src/deco.js` 由同一脚本同步写出）。铅笔从左上斜插、水花与小猫在头顶偏左、围巾尾巴在左下、辣椒蒂朝左、小黄鸭朝右。眼睛仍画在装饰之上。
3. 分区表：在原空隙 0x12000 加 56 KiB coredump，其余与 r2 相同。
4. 发布：`tools/make_dist.py` 增加合并镜像覆盖范围核实、r2→r3 升级脚本、README-flash、flash/src zip、RELEASE-r3.json。

## 待用户决定

- **深色模式 Kobi 颜色**：目前暂定白色身体 + 黑眼（`components/kobi_ui/src/theme.c`，主题 token，改一处即可）。浅色为墨色身体 + 白眼（用户 12-06 已定）。
- 用户暂缓：便签一键专注与今日待办、本地闹钟、桌宠陪伴与扩展整行。

## 已知风险

- **未经真机验证**：屏幕方向/触摸映射、SPI 刷屏帧率、ES8311 录放音、Wi-Fi/BLE 共存与重连时序、PSRAM 下 TLS + 流式回复的内存峰值、功耗（PM 已开）。
- OTA 签名为开发密钥；未开 Flash 加密、NVS 加密、Secure Boot（见 FLASHING.md 第 10 节）。
- 动画帧率只是模拟器数据；天气依赖 open-meteo，国内网络可能慢。

## 无阴影 / 无光晕审计

Kobi 和所有界面不使用阴影、光晕、聚焦描边。`sim/audit.py` 在模拟器里遍历浅色、深色两套主题下的全部页面 + 5 种浮层（确认框、菜单、对话框、Toast、横幅）+ 键盘（打开、拼音候选）+ 回到桌面，共 **110 个界面状态，阴影/光晕/描边违规 0 处**（`sim/scores/audit.txt`）。审计自检：故意插入 1 个阴影对象 + 1 个聚焦描边对象，能查出来（通过）。

## 动画帧率（仅模拟器）

弹簧动画 + 低成本转场。下面是模拟器里 LVGL 定时器每秒刷新的帧数，**不是真机帧率**；真机受 SPI 刷屏带宽限制（每帧整屏 76800 像素），实际会更低，需上机实测。

| 场景 | 模拟器 fps |
|---|---|
| 桌面待机 | 37 |
| 桌面 → 应用中心 | 28 |
| 进入子页 / 返回 | 33 / 48 |
| 键盘滑入 | 48 |
| 对话框弹出 / 菜单弹出 | 48 / 26 |
| 计时器运行 | 33 |
| 桌面 → AI | 47 |

## 模块状态

图例：✅ 已做（功能完整，模拟器验证） · 🟡 部分（主体可用，有明确缺口） · ⚪ 占位（只有界面，没有后端）。逐个按钮/开关/菜单项见 `docs/INTERACTIONS-r2.md`（166 项：可用 152，部分 8，不可用 6）。

| 模块 | 状态 | 说明 |
|---|---|---|
| 启动 / 桌面 Kobi | ✅ | 身体/眼睛/表情、触摸互动、待机行为；无阴影无光晕 |
| 手势导航 | ✅ | 上滑控制中心、右滑应用中心、左滑 AI、顶部下拉通知；弹簧转场 |
| 应用中心 | ✅ | 分页、长按菜单、拖动排序 |
| 控制中心 | ✅ | 亮度、音量、Wi-Fi、蓝牙、勿扰、深浅色、设置 |
| 通知中心 | 🟡 | 只有系统内部通知（计时、日程等），没有外部来源 |
| AI 对话 | 🟡 | 多服务商（最多 8 个，OpenAI 兼容，流式）、默认模型、拼音输入；无 Key 显示「未配置」，不生成假回复。语音输入/朗读代码完整，音频未上真机 |
| AI 服务配置 | ✅ | 服务商增删改、Key 掩码、拉取模型列表、保存前测连接；STT/TTS 可沿用默认服务商 |
| 聊天记录 / 长期记忆 | ✅ / 🟡 | 聊天记录持久化（查看、单条删除、清空）；长期记忆为本地规则提取，较简单 |
| 屏幕键盘 | ✅ | 中英、拼音候选（GB2312 全字库词库）、数字符号、密码模式 |
| 字库 | ✅ | GB2312 全部 6763 字 + 原型/固件用字；☐☑ 从 DejaVu 补；生僻字显示 □ |
| 时钟 | ✅ | 简约数字样式；NTP + RTC |
| 天气 | ✅ | open-meteo 实时数据、手选/搜索城市、3 天预报、30 分钟缓存；无自动定位 |
| 便签 | ✅ | 列表、搜索、置顶、勾选项、自动保存 |
| 计时器 / 番茄钟 | ✅ | 结束提示音未上真机 |
| 日历 / 日程 | ✅ | 月历、节日、日程、提醒、重复 |
| 计算器 | ✅ | 符号化：精确值（分数/根式/π）↔ 小数、科学函数、一元二次、DEG/RAD、Ans |
| 画板 | ✅ | 画笔/橡皮/颜色/粗细、撤销重做、作品管理 |
| 设置：个性化 | ✅ | 外观六形状、名称（改名后点保存）、性格、语言、音色（试听需 TTS） |
| 设置：Wi-Fi | ✅ | 扫描、连接、忽略网络（未上真机） |
| 设置：蓝牙 | ✅ | BLE 扫描、配对绑定（数字比较显示配对码）、取消配对；ESP32-C5 无经典蓝牙（未上真机） |
| 设置：显示与声音 | ✅ | |
| 设置：存储空间 | ✅ | 真实读数：应用、各类 /data 文件、SD 卡；清理临时缓存 |
| 设置：关于设备 | ✅ | 型号、版本、序列号、芯片、温湿度、恢复出厂设置（两次确认） |
| 系统更新（OTA） | 🟡 | r3：签名元数据校验、应用回滚、健康检查后确认（主机测试）；无更新服务器；签名为开发密钥，发布前必须替换 |
| Kobi Store | ⚪ | 示例目录、详情、搜索可用；下载/安装需要服务器和应用运行时，未实现 |
| BOOT 键 | ✅ | 短按熄屏（与 UI 熄屏状态同步）；长按显示进度，满 2 秒翻转 180°，松手取消（未上真机） |
| IMU（QMI8658） | 🟡 | r3：桌面拿起抬眼、平放回弹、持续倒置才建议旋转（未上真机） |
| 角色装饰 | ✅ | r3：9 个贴纸，设置 › 个性化 › 角色装饰；所有出现 Kobi 的地方同步，眼睛画在装饰之上 |
| 硬件自检 / 配网 / 备份 / 网页管理 / 语音备忘 | 🟡 | r3 新增，逻辑有主机测试，全部依赖真机验收 |

## 目录

- `main/`：入口、硬件抽象（Wi-Fi、HTTP、音频、存储、BLE、BOOT 键）
- `components/kobi_ui/`：页面、Kobi 引擎、主题、字体、图标
- `components/kobi_core/`：与硬件无关的逻辑（设置、天气、AI 配置与请求、聊天记录、拼音、计算器），主机测试覆盖
- `sim/`：无头模拟器（`build_sim.py`、`shots.py`、`score.py`、`compare.py`、`audit.py`）
- `tests/run_tests.sh`：主机测试全量（test_core、r3 回归、test_voice、`tests/run_api.sh`）；`tests/run_api.sh`：协议单测、日程文件格式、三方一致性、模拟器端到端
- `protocol/`：设备管理协议 v1（`API.md` 由 `gen_docs.py` 从 `API.head.md` + `spec.py` + `API.tail.md` 生成）、`mock_server.py`、`api_conformance.py`
- `tools/`：字体、图标、拼音、产物、交互清单生成脚本
- `docs/INTERACTIONS-r2.md`：逐页交互清单（r2）
- `docs/REVIEW-r3.md`：审查报告逐条处理表
- `dist/r3/`：r3.x 烧录产物记录（r3.2）；旧版在 `dist/r1/`、`dist/r2/`。r4.0 产物用 `KOBI_DIST=<目录> python tools/make_dist.py <构建目录>` 生成（发布记录 `dist/r4/RELEASE-r4.0.json`、`dist/r4/SHA256SUMS.txt` 入库）
