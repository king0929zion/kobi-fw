# Kobi OS r4.3.5

适用微雪 ESP32-C5-Touch-LCD-2.8，32 MB Flash / 8 MB PSRAM，配套 Android 1.1.3。升级前先导出重要数据，保持供电。

- 天气城市支持离线中文、拼音、行政区组合和同名区县区分。未命中时再联网检索。离线选择城市仍需联网刷新天气。内置地名经简化、拼音索引及坐标舍入，来自 [GeoNames](https://download.geonames.org/export/dump/CN.zip)，采用 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)，并非实时行政区划。
- 拖动桌宠时可连续改向，松手按最后方向进入，拖回中心取消。进入距离 54 像素。
- 识别、合成固定 DeepSeek，保留对话模型选择。旧语音服务的密钥不会转给 DeepSeek。请设置 DeepSeek 语音密钥，或沿用官方端点的 DeepSeek 对话密钥。保留「你好小智」，唤醒进入聊天自动开始聆听。
- 修正双声道 I²S 与单声道语音转换、功放开启和播放收尾。息屏维持 Wi-Fi，可能增加待机功耗。
- OTA 默认清单为 https://cdn.jsdelivr.net/gh/king0929zion/kobi-fw@ota/cdn.json 。旧软件可手动设置此地址，保留自定义源。使用安装包时请看 FLASHING.md，全量烧录会擦除数据。

已通过目标构建、主机及模拟器检查。尚未实机验证扬声器、麦克风、唤醒、息屏联网与 OTA 重启。

# r4.3.4 固件交接

基于 r4.3.3 的 06a3d94，目标为微雪 ESP32-C5-Touch-LCD-2.8。App 协议保持 1.3，设置字段、动画速度单位、语音服务配置和分区表不变。未发布新版 Android 安装包。

## 天气与交互

- 预报请求、解析和缓存读写在后台完成。转场、拖动和逐小时列表滚动期间暂缓替换控件。换城市后忽略旧响应。
- 预报面板首次上拉时创建，按距离和速度决定展开或收起。触摸被中断时复位并等待松手。刷新时销毁旧面板，保留逐小时列表偏移。
- 原有 wx_cache.json 路径保留，新版写入带版本标识和 CRC 的二进制缓存。可读取旧格式。缓存损坏时重新获取，回退旧固件可清理临时缓存后重新联网。
- 页面弹簧单步最多推进 48 ms 再按用户速度缩放，消除亚像素尾段对触控的占用。天气页取消全屏渐变位图和入页快照，其他页面根据 PSRAM 总余量及最大连续块决定是否生成快照。

## 资源预算

| 项目 | r4.3.3 | r4.3.4 |
| --- | ---: | ---: |
| 应用镜像 | 4,414,672 B | 4,056,400 B |
| 链接期内部 SRAM 静态占用 | 169,536 B | 159,440 B |
| 空闲语音播放环形缓冲 | 576,000 B | 0 B |
| 会话期间播放环形缓冲 | 576,000 B | 192,000 B |

体积优先编译，角色、光栅和导航热点保留速度优化。分区大小不变，文件区没有扩容。上表前两行来自构建，后两行按采样率和缓冲长度计算。录音备忘和自检的 WAV 直接移交给保存或上传方，取消与超时后由最终持有者释放。不同阶段节省量不能相加推算整机峰值。

## 验证与安装

在源码目录运行 sh tests/run_tests.sh 和 python sim/build_sim.py，再运行 python tests/sim_r434.py、python tests/motion.py 和 python tests/rec_lifecycle.py。录音测试依赖可用的 C 编译器及地址和未定义行为检查器。在不支持 LeakSanitizer 的环境下可设置 ASAN_OPTIONS=detect_leaks=0，脚本仍逐次核验分配和释放。结果见 tests/last_run.txt。

未实机验证。首轮上板请打开设置中的串口性能日志，分别记录冷启动、反复进入天气、语音播放和录音取消后的内部堆、PSRAM、最大连续块及触控表现，确认长回复不欠载。离线、弱网和低内存均需检查。USB 升级条件见 FLASHING.md。签名清单的下载路径尚未部署。

---

# r4.3.3 更新与交接

微雪 ESP32-C5-Touch-LCD-2.8。基于 88cba0f，协议 1.3，分区与字库保持 r4.3.1 布局。Android 1.1.2 连接后使用设备设置与服务商列表。本次没有发布新版 APK。

## 语音与设置

- 三段式语音的 voice.asrProvider 和 voice.ttsProvider 增加 deepseek。原有 dashscope、openai、volc 的存储序号保持不变。新机默认均为 deepseek。首次升级仅将没有可用百炼密钥的旧 DashScope 默认项迁移，保留其他选择。实时一体模式和聊天模型保持原选项。
- 官方地址的 DeepSeek 对话密钥可供识别和合成沿用，语音专用密钥优先。设置页和 App 都使用同一个当前项。Android 1.1.2 回传的固定 model 值 asr / tts 用于表单兼容，不发给服务端。音色为 stella 或 tide，默认 stella。服务端不支持语速参数。
- 识别向 /v1/tools/asr 上传完整 WAV。合成向 /v1/tools/tts 发送 text、voice_id 和 format=pcm，按 24 kHz 单声道 16 位接收。官方说明见 [识别](https://api-docs.deepseek.com/zh-cn/guides/asr/) 和 [合成](https://api-docs.deepseek.com/zh-cn/guides/tts/)。
- 键盘回复完成后自动读出，手动播放使用同一合成路径。麦克风语音继续分句播放。文字朗读跳过静音，允许打断，合成需要有效密钥并可能计费。空音频和播放写入失败会报告错误。

## 显示与验收

拖动时合并能放进一块缓冲的前后位置，双缓冲从 40 行增到 52 行，内部 DMA 用量增加 11520 字节。进出 AI 页直接平移缩放角色缓存。装饰只刷新角落，空聊天区跳过无效刷新，识别中间结果只更新当前标签。应用切页临时使用 RGB565 快照，PSRAM 最大空闲块不足时跳过。屏幕不带本次可验证的同步信号，模拟器不能判定实屏撕裂。

运行 python tests/motion.py 验证快速折返、取消与回弹。与同样插桩的 r4.3.2 相比，空对话滑入 29 帧传输像素由 2158056 降至 738254，刷新调用由 225 降至 140。快速拖动 50 帧调用 123 降至 109，像素由 713245 增至 726367。测试不代表真机帧率。

实机待测：启用 Wi-Fi 后检查 DMA 余量、长对话滑动与反向取消、亮暗主题快速拖动、App 双向设置与重启保存、语音测试、按住说话、键盘回复、静音和打断。未连接实物或使用真实云端密钥，未部署 OTA。安装方法见 FLASHING.md。
# Kobi OS r4.3.2 · 2026-12-12

从 3269229 继续开发。桌宠拖动平移裁剪缓存，边界外阻尼，取消与松手恢复弹簧。应用、控制中心平移复用缓存，AI 缩放保留动态渲染。全局导航按实际经过时间及动画速度推进，滑块不再反复下发相同值。SHTC3 独立采样，UI 只消费新结果。温湿度页主读数与历史分开，右上保留补偿入口。

语音服务商和就绪状态、麦克风错误分类、计算器栈隔离、城市搜索沿用交接分支修复。同步与 OTA 修正见 protocol/CHANGES-r4.3.2.md。测试见 tests/last_run.txt。安装只参考当前 FLASHING.md，历史烧录说明单独归档。固件未上板，未部署在线更新。

---

# Kobi OS 固件 r4.3.1 · 状态说明

## r4.3.1 热修（2026-12-12）：首次上板问题——Wi-Fi 驱动起不来、字库降级、卡顿、冷启动黑屏、版本号

> 依据：皇上真机报告与启动日志（esptool v5.7.0，erase-flash + merged.bin @0x0，3/3 复现）。**分区表变了，r4.3.1 只支持 USB 全新安装**（FLASHING 第一节）。**仍未真机验证**。

### 根因（确定 = 读日志 + IDF 源码 / 链接产物核实；推测 = 需要回传日志确认）

| # | 现象 | 根因 | 依据 |
|---|---|---|---|
| P0 | `wifi:esf_buf_setup_static: alloc eb fail(1)`，`esp_wifi_init` 失败 | **确定**：内部 SRAM 不够。开机内部堆只有 92 + 11 KiB；静态 .bss 113 KB 里应用自己的 `kobi_ui` 占 65.7 KB、`kobi_core` 7.8 KB；Wi-Fi 初始化排在显示（2 块 DMA 绘制缓冲、LVGL 10 KB 栈）、音频（I2S DMA）之后；Wi-Fi 还要 16 个静态 RX + 16 个静态 TX 缓冲（每个约 1.6 KB）。具体是哪一笔分配失败（eb 类型 1）没有内部日志，但内部堆不足是唯一能让这一步失败的原因 | 启动日志 heap_init、`idf.py size`、map 文件逐符号 |
| P1 | `flash_mmap: Address 0x00e20000 is out of range for 24bit flash mapping` | **确定**：res 分区 0xE20000–0x1420000 跨 16 MiB；IDF `spi_flash_mmap()` 在没开 `CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` 时拒绝任何超过 24 位地址的映射。该选项在 IDF 5.5.6 Kconfig 里 `depends on ... && IDF_EXPERIMENTAL_FEATURES`，说明写着「不能保证所有 Flash 芯片稳定」→ 不用。资源包本身没问题：merged.bin 0xE20000 起 5,409,557 B 与 kobi-res.bin 逐字节相同，KRES 头（魔数 / fmt 1 / 16 字库 / SHA-256）全部校验通过 | `components/spi_flash/flash_mmap.c:268`、`bootloader/Kconfig.projbuild:111` |
| 卡顿 ① | 动画、手势、转场「卡成 PPT」 | **确定（代码层面）**：ESP32-C5 是 rv32imac，**没有 FPU**（工具链 `rv32imac_zicsr_zifencei/ilp32`，链接了 `__addsf3/__mulsf3/__divsf3`）。Kobi 光栅化每帧对整块画布（桌面 Kobi 约 200×200）逐像素做浮点累积、取绝对值、比较、乘不透明度，身体 + 两只眼睛共 3 遍 ≈ 12 万像素次 × 4–5 次软件浮点运算；装饰贴纸还有逐像素双线性浮点。估算每帧 2,000–3,000 万周期 ≈ **80 MHz 下 300 ms+、240 MHz 下 100 ms+** | 反汇编符号、raster.c / kobi.c 循环结构；估算按软件浮点每次 40–80 周期 |
| 卡顿 ② | 同上 | **确定**：r3 起开着动态调频（240/80 MHz），但**全工程没有任何地方持有 `ESP_PM_CPU_FREQ_MAX` 锁**，LVGL 绘制与光栅化大部分时间跑在 80 MHz（SPI 驱动只持 APB 锁） | `grep esp_pm_lock` 为空；启动日志 `pm: CPU_MAX 240 … APB_MIN 80` |
| 卡顿 ③ | 同上 | **确定**：绘制缓冲只有 240×20 像素（横屏 320 宽时 15 行），整屏重绘要分 16 块，每块都要把覆盖它的对象再走一遍 | 日志「2 x 9600-byte internal DMA buffers」 |
| 卡顿 ④ | 日志 `rotation=90 … adapter will not apply rotation` | **不是根因**：适配器按 90° 建 320×240 的 LVGL 显示，像素不做软件旋转；方向由面板 MADCTL 完成（main.c `esp_lcd_panel_swap_xy/mirror`），这条警告只是提示 | `display_manager.c:592–612` |
| 卡顿 ⑤ | — | 不是主因：SPI 80 MHz（整屏 320×240×2 B = 153,600 B，传输 15.4 ms，理论上限 65 fps）；转场已经是位移 + 同色遮罩（r4.0 起就不做整页 opacity、不生成离屏图层）；编译 -O2 | 计算 |
| P2 | 拔插 USB 冷启动屏幕全无反应，但日志说背光 100% | **推测**（没有冷启动日志）：最可能是冷启动时 CH32V003（背光 PWM + LCD 复位都经它）与 C5 同时上电，扩展器第一次 I²C 初始化失败后 BSP 不重试，LCD 复位与背光都失效；热复位时 CH32 一直在电，所以正常 | BSP 代码；与微雪官方 factory BSP 对照，背光极性（PWM 0–255，255 最亮）与复位时序（200 ms / 200 ms）一致 |
| P3 | `App version: r4.2` | **确定**：CMakeLists `PROJECT_VER` 没跟着改 | — |

### 改了什么

- **分区表（kobi-pt-r431）**：ota_0 0x20000、ota_1 0x540000 各 **0x520000（5,373,952 B）**；res **0xA60000，0x5A0000（5,898,240 B）**，结束于正好 16 MiB；nvs / otadata / phy_init / coredump / storage(0x1420000, 0xBE0000) 不变；0x1000000–0x1420000 留空。app 上限按 92% 计 **4,943,035 B**（本版 app 见下）；res 余量约 480 KB。`kota.c` 分区核对表、`KOBI_PTAB_ID`、模拟器、`make_ota_release.py` 默认 ptab、`make_dist.py`、测试同步改。r4.2/r4.3 → r4.3.1 不能 OTA（清单 ptab 对不上，旧机自动拒绝）。
- **res 映射**：`hal_res_map` 先查「分区末尾 ≤ 16 MiB」，不满足时打印明确原因（旧分区表 → 重新全新安装）；成功时打印映射地址。kres 校验逻辑不变（本来就是对的）。
- **内部 RAM（P0）**：`CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y` + `components/kobi_ui/linker.lf`、`components/kobi_core/linker.lf`（IDF 官方 `extram_bss` 机制）：两个组件的 .bss 进 PSRAM（只在任务里访问，无中断 / IRAM 代码）；同一开关让 IDF 把 Wi-Fi / LWIP 的 .bss 也放 PSRAM。Wi-Fi 静态 RX 16→8、静态 TX 16→8、RX BA 窗口 16→8（Kobi 流量是 HTTPS 文本与 24 kHz 语音）；`ESP_WIFI_IRAM_OPT / RX_IRAM_OPT / SLP_IRAM_OPT` 关（C5 上 IRAM/DRAM 共用，省下的就是堆）。Wi-Fi 驱动初始化提前到显示 / 音频之前。每个启动阶段打印内部堆（空闲 / 最大块 / DMA / 最低水位）与 PSRAM 空闲，启动完成再打一行总账。
- **卡顿**：① Kobi 光栅化改 Q16 定点（几何仍用浮点，每条边每行几次），填充只扫本轮写到的行列；装饰贴纸双线性改定点步进。与旧浮点版对照（300 个随机多边形、200×200 画布）：每通道最大差 2、清零正确。② 屏幕亮着（背光 > 0）持有 CPU 满频锁，熄屏释放，省电逻辑不变。③ 绘制缓冲 240×20 → **240×40**（横屏每块 30 行，整屏 8 块；两块内部 DMA 共 38,400 B），SPI 总线最大传输同步改。转场方式不变（已是位移 + 同色遮罩，无离屏图层、无阴影）。
- **性能日志（默认关）**：诊断页「串口性能日志」开关（存 NVS `perflog`，掉电保持），或编译开关 `CONFIG_KOBI_PERF_LOG`。开后每 2 秒串口一行 `I (…) perf: fps=… refr=平均/最长ms spiwait=…ms flush=块数 px=像素(折合几屏) touch=平均/最长ms(n=次数) kobi=平均/最长ms(n=帧数) cpu=…MHz int=内部空闲K(min 最低K) ps=PSRAM空闲K`。帧率统计只算真正重绘的刷新（以前空刷新也算进去，平均耗时被稀释）。
- **冷启动黑屏（P2，推测性加固）**：CH32V003 扩展器初始化失败重试 6 次、间隔 50 ms，每次失败打日志；背光 PWM 写失败 100 ms 后重试；亮屏时再发一次 DISPON；背光仍失败打 ERROR。
- **配网**：Wi-Fi 驱动不可用时开配网热点直接报失败（以前会继续往下走）；配网热点开着时暂停「已存网络」自动重连轮换（STA 换信道会把连在热点上的手机踢掉），关热点恢复。
- **配网收尾**：设备连上路由器后热点不再自动关（单射频换信道，手机可能短暂掉线），保持到 App 调新接口 `POST /api/v1/wifi/prov/done`（设备 3 秒后关热点，返回 `apOpen`）或内置网页调 `/api/prov/ack`，或 10 分钟到期；`wifi_connect` 回执与 `/api/status` 带新网络 `ssid` / `ip`；内置配网网页结果出来后显示新地址与「完成，关闭热点」按钮；Wi-Fi 密码 8–64 字节的明确错误。协议仍 v1.3（纯增量，见 `protocol/CHANGES-r4.3.1.md`）。
- **烧录**：只能 USB 全新安装（erase-flash + merged.bin @0x0）。新增 Windows 一键脚本 `flash-and-log.bat COM3`（+ `flash_and_log.py`，macOS/Linux 也能用）：全擦 → 烧 → 复位 → 抓 60 秒启动日志，再引导打开「串口性能日志」抓 perf 日志，可选冷启动日志。
- **版本**：`PROJECT_VER` 与 `KOBI_FW_VERSION` 都是 r4.3.1。

### 验证结果（2026-12-12，HEAD 见 `tests/last_run.txt`）

- 体积（目标板 IDF v5.5.6 干净重编）：app **4,409,936 B**（0x434A50），0x520000 分区 **82.06%**（92% 上限 4,944,035 B，余量 534,099 B）；res 5,409,557 B / 0x5A0000（91.7%，与 r4.3 字节相同）；内部 SRAM 静态余量 **151,552 B**（r4.3 37,712 B：应用与 Wi-Fi .bss 进 PSRAM）；IRAM 段 120,960 B；PSRAM XIP 关，check_xip 通过。
- 测试（`tests/last_run.txt`）：test_core 171/0、r3 453/0、r41 176/0、r42 878/0、r43 152/0、r43 协议 95/0（+6 配网收尾）、voice 212/0、api unit 78/0、日程格式 19/0、三方一致性 395×3/0（+3 步）、App 1.0.2 兼容 0 不兼容、e2e 77/0、sim_r41 65/0、sim_r42 32/0、sim_r43 29/0、ota 53/0、kres 21/0、raster 定点对照 0 失败、交互轨迹 10 场景 0 超阈值、无阴影审计 144 状态 6473 对象 0 违规、44 页浅 9.08 / 深 10.07（仅「关于」页因版本号字样 +0.5）。
- **全部未真机验证。**

### 每帧预算（理论估算，未实测）

| 项 | r4.3（80 MHz 实际运行） | r4.3.1（240 MHz） |
|---|---|---|
| Kobi 光栅化（桌面 Kobi，身体 + 两眼） | 约 300 ms+ | 约 2–4 ms（边界几何浮点约 1 万次 + 定点填充约 3 万像素） |
| 整屏 SPI 传输（153,600 B @80 MHz） | 15.4 ms（DMA，和下一块绘制并行） | 同左 |
| 整屏软件绘制（LVGL，取决于页面） | 约 3× r4.3.1 | 待 `perf` 日志 |
| 目标 | — | Kobi 动画 30 fps（33 ms 预算）、转场 ≥ 30 fps |

### 仍需真机确认 / 回传

1. 冷启动（拔插 USB、不开串口）是否亮屏；不亮时请接串口再拔插一次，回传前 3 秒日志（看 `CH32V003 初始化失败` / `背光` 行）。
2. 启动日志里各阶段「内部 … B（最大块 …）」——特别是「Wi-Fi 驱动」阶段之后与「运行中」之后的数值，以及 Wi-Fi 是否成功（没有 `esf_buf_setup_static`）。
3. 诊断页打开「串口性能日志」，在桌面静置 10 秒、拖动 Kobi 10 秒、连续进出 3 个应用，回传 `perf:` 行。
4. 字库：开机应看到 `res 分区 0xa60000（5898240 B）已映射` 与 `字库 ok（16 个）`。

---

# Kobi OS 固件 r4.3 · 状态说明（历史）

## r4.3（2026-12-12）：息屏与夜间、对话记忆、人设与称呼、对话记录同步、情绪状态机、崩溃转储回传 + 协议 v1.3

> 设计：`docs/DESIGN-r4.3.md`；协议：`protocol/CHANGES-r4.3.md`（v1.3）+ `API.md` §18；崩溃转储：`docs/COREDUMP.md`；OTA：`docs/OTA.md` §5。
> **分区表不变**（与 r4.2 相同：ota 7 MiB ×2 + res 6 MiB @0xE20000，资源包字节相同）。**r4.2 → r4.3 可 OTA**，或 USB 只刷 ota_data + app（FLASHING §3 C）；**r4.1 及更早须按 r4.2 的说明 USB 刷一次**（`upgrade-to-r4.3.sh/.bat`，保数据，勿全擦）。**仍未真机验证**。

- 功能：息屏与夜间（设置组 `power`：暗屏 1/2/5/10 分钟、夜间极暗 + Kobi 睡觉、触摸只唤醒；全部可选，默认关，关着与 r4.2 一致；气泡夜间静默改为 nightSleep 或 nightMode 任一开启即生效）；对话记忆与上下文摘要（kctx）；人设与称呼（`kobi.callUser` / `speechStyle` / `emoji`，`/persona/preview`）；对话记录同步到 App（`/chats` 列表游标、详情、消息分页、搜索、导出、删除、清空、摘要，轮转上限 24 会话 / 每会话 60 条 / 1.5 MiB）；情绪状态机（`kobi.mood` 默认开、`moodLevel` 可调可关，情绪气泡受 `bubble.srcMood` 控制）；崩溃转储回传（`/coredump` 摘要、`/coredump/file` 为 IDF 闪存转储原样，只在 ELF 区脱敏并重算 CRC32，`esp-coredump --core-format raw` 可直接解析，擦除）。
- OTA 拉取通道：**默认仍双认**（正式 RSA-3072 或开发 ECDSA 任一通过，界面标「开发签名」）；「只认正式」是编译开关 `CONFIG_KOBI_OTA_PULL_RELEASE_ONLY`（默认关），理由见 OTA.md §5。App 直推仍为 v1 开发 ECDSA。本版 OTA 清单 `kobi-ota.json` 只带正式签名（ptab `kobi-pt-r42`）。
- 体积（目标板 IDF v5.5.6 干净重编）：app **4,407,136 B**（0x433F60），7 MiB 分区 **60.04%**（92% 上限 6,752,829 B）；res 5,409,557 B / 6 MiB（与 r4.2 相同）；内部 SRAM 静态余量 **37,712 B**（r4.2 38,080 B，下限 32 KB）；PSRAM XIP 关闭，check_xip 通过。
- 测试（`tests/last_run.txt`）：test_core 171/0、r3 453/0、r41 176/0、r42 878/0、r43 152/0、r43 协议 89/0、voice 212/0、api unit 78/0、日程格式 19/0、三方一致性 392×3/0（含 1.3 新增 42 步）、App 1.0.2 兼容 0 不兼容、模拟器 e2e 77/0、sim_r41 65/0、sim_r42 32/0、sim_r43 29/0、ota 52/0、kres 21/0、交互轨迹 10 场景 0 超阈值、无阴影审计 144 状态 6473 对象 0 违规、44 页对照浅 9.07 / 深 10.06 不劣化。
- 随包：`kobi_os_fw.elf`（与本次 app 同一次构建，解析崩溃转储必须用它）、`COREDUMP.md`、OTA 包（`kobi_os_fw.bin` + `kobi-ota.json`）。

### 未真机验证（第一次上板逐项确认，FLASHING §7）

全部。尤其：暗屏 / 夜间极暗的背光级别与触摸唤醒不误触、情绪切换与问候气泡的频率、对话摘要在真实模型上的效果、真实崩溃写入与 `esp-coredump` 解析、r4.2 → r4.3 OTA 拉取（RSA 验签、HTTPS 跳转、写入与回滚）。

### 已知未做 / 待决定

- 默认更新源仍是私有仓库发布页，设备匿名读不到（docs/OTA.md §1 三个方案待定）；在此之前 OTA 需改更新源、App 局域网直推或 USB。
- Flash / NVS 加密与 Secure Boot v2（RSA-3072）只在路线图。
- 火山引擎流式 ASR/TTS 未做。

---

# Kobi OS 固件 r4.2 · 状态说明（历史）

## r4.2（2026-12-12）：AI 工具、温湿度、桌面气泡、供应商抽象层、资源分区、正式 OTA、诊断页、交互还原 + 协议 v1.2

> 设计：`docs/DESIGN-r4.2.md`（§9 发布前实测）；交互还原：`docs/INTERACTION-PARITY-r4.2.md`；OTA：`docs/OTA.md`；协议：`protocol/CHANGES-r4.2.md`（v1.2 D3）+ `API.md` §17。
> **分区表变了（ota 7 MiB ×2 + res 6 MiB @0xE20000，nvs/storage 不动），r4.1 → r4.2 必须 USB 刷一次**，用 `upgrade-to-r4.2.sh/.bat` 保数据，勿全擦（FLASHING.md）。**仍未真机验证**。

- 功能：内置应用 AI 工具 35 个（App 也可调，破坏性操作机身确认）；温湿度应用（板载发热补偿、舒适度、24 h 趋势）；桌面大圆角气泡（日程/温湿度/天气/AI 念头/App/工具，频率三档、夜间静默）；供应商抽象层（LLM 11 个预设：OpenAI 兼容 / Anthropic / Gemini；ASR、TTS 各 dashscope / OpenAI 兼容 / 火山）；Key 改存 NVS；16 个中文大字库移到资源分区（开机 mmap，缺失/损坏用内置字库降级并提示）；正式 OTA（设备拉取，清单 v2，RSA-3072 正式 + 开发 ECDSA 双认，防降级、分区表核对、全程 HTTPS）；ESP-IDF 5.5.4 → 5.5.6。
- 体积（目标板干净重编）：app **4,370,864 B**（0x42B1B0），7 MiB 分区 **59.55%**（92% 上限 6,752,829 B，余量 2,381,965 B）；res 5,409,557 B / 6 MiB；内部 SRAM 静态余量 **38,080 B**（r4.1 39,152 B，下限 32 KB）；PSRAM XIP 关闭，check_xip 通过。r4.1→r4.2 map 对比见 DESIGN §9。
- 测试（`tests/last_run.txt`）：test_core 171/0、r3 453/0、r41 176/0、r42 878/0、voice 212/0、api unit 78/0、日程格式 19/0、三方一致性 350×3/0（含 1.2 新增 84 步）、App 1.0.2 兼容 0 不兼容、模拟器 e2e 77/0、sim_r41 65/0、sim_r42 32/0、ota 46/0、kres 21/0、交互轨迹 10 场景 0 超阈值、无阴影审计 134 状态 6049 对象 0 违规、44 页对照浅 9.07 / 深 10.06 不劣化。
- 收尾修复：旧客户端（App 1.0.2）的 `GET /capabilities` 曾露出 1.2 新设置枚举与 6 个新 LLM 预设，改为与 `GET /settings` 一样按版本过滤（CHANGES-r4.2 D2）。

### 诊断页（设置 › 启动与诊断）

在 r3「启动与诊断」页（固件版本、上次启动停在、复位原因、连续异常、崩溃转储）之后追加（`components/kobi_ui/src/r42_diag.c`，模拟器命令 `go diag`）。分组：
1. **内存与帧率**：内部 RAM 当前 / 开机以来最低、内部最大块；帧率（当前 fps · 动画期间 fps）、单帧渲染平均 / 最长 ms（LVGL 刷新事件计时）。
2. **网络与存储**：Wi-Fi 状态、数据分区（/data，异常时标「停写」）、SD 卡。
3. **温湿度传感器**：读数 / 补偿中 / 未检测到。
4. **供应商连通性**：对话模型、语音识别、语音合成各一行，「点按测试」逐项发最小请求（LLM 1 token、ASR 1 秒静音 WAV、TTS「你好」），显示「通过 · 延迟」或「失败 · 原因」；同一时刻只测一项。
5. **固件分区与资源**：运行分区、应用镜像大小、资源包版本与状态。
6. **导出诊断包到 SD**：脱敏 JSON（无任何 Key / Token / 密码 / 配对密钥；SSID 只给 SHA-256 前 8 位与长度、IP 只给前两段、MAC 只给后 3 字节；不含便签 / 日程 / 聊天正文）；同一份内容经 `GET /api/v1/diag` 给 App。
截图（模拟器）：`sim/shots-r42/r42-diag-1.png` … `r42-diag-6.png`（浅色逐屏）、`r42-diag-dark.png`（深色）、`r42-update.png`（系统更新页）。帧率读数在模拟器上无意义，**真机基线待第一次上板记录**。

### 交互还原

`docs/INTERACTION-PARITY-r4.2.md`：基准 `kobi-os-m3e.html`；桌面三向转场、通知中心、速度估计、弹簧、惯性、长按、slop 逐项与原型一致；轨迹对比 10 场景跟手 0 px、松手后 ≤ 0.49 px；保留差异 2 处（拖 Kobi 本体预显 + 80 px 提交；顶边下拉区 24 px 仅桌面）；帧率未真机测量。

### App 需配合的接口（协议 v1.2，请求头 `X-Kobi-Proto: 1.2`）

`GET /tools`、`POST /tools/call`（202 + 机身确认任务 `kind:"tool"`）；`GET /env`、`GET /env/history`；`GET/PATCH /providers`、`PUT/DELETE /providers/{llm|asr|tts}/{id}`（Key 用 ks1 密封，只回 `keyMask`）、`POST /providers/test`；`POST/GET /bubbles`、`DELETE /bubbles/{id}`；设置新组 `bubble`、`env` 与 `ai.tools`、`voice.asrProvider/ttsProvider`、`device.perfStats`；事件 `tool.called`、`env.update`、`bubble.shown/dismissed`、`providers.changed`；`GET /diag`；`GET/PUT /ota/source`、`POST /ota/check`、`POST /ota/install`。旧 App 1.0.2 不需要改动。

### 未真机验证（第一次上板逐项确认，FLASHING §7）

全部。尤其：USB 升级后的数据保留与 Key 迁移、资源分区 mmap 与大字显示、SHTC3 读数与补偿系数（未标定，预计误差 ±1.5 °C / ±8 %RH）、气泡与桌面手势在真触摸屏上的手感、AI 工具在真实模型上的调用（录制响应回放之外）、火山 / OpenAI 兼容语音的真实接口、OTA 拉取（RSA 验签、HTTPS 跳转、写入与回滚）、诊断页帧率 / 渲染耗时 / 内存低水位、各家默认模型名。

### 已知未做 / 待决定

- 默认更新源是私有仓库发布页，设备匿名读不到（docs/OTA.md §1 三个方案待定）。
- App 直推 OTA 仍是开发 ECDSA 签名（r4.3 计划收口）；Flash / NVS 加密与 Secure Boot v2（RSA-3072）只在路线图。
- 火山引擎流式 ASR/TTS 未做（用整句 HTTP 接口，延迟高 0.5–1.5 s）。

---

# Kobi OS 固件 r4.1 · 状态说明（历史）

## r4.1（2026-12-09）：按评审《Kobi 需要修复与改进》修固件侧 + 协议 v1.1

> 分区表与 r4.0 / r4.0.1 相同，含 r4.0.1 的 XIP 热修（`hotfix-r4.0.1` 已正式合并）。r4.0 / r4.0.1 用 `upgrade-to-r4.1.sh/.bat` 保数据升级。**仍未真机验证**。

- 协议：设备管理协议 **v1.1**（`protoMinor:1`，客户端头 `X-Kobi-Proto: 1.1`），规范 `protocol/CHANGES-r4.1.md`（**D3 定稿**，含 §15 与 App 1.0.2 兼容性：0 处不兼容、3 处小差异），`API.md` §0.1 / §16 / CHANGELOG 与 `openapi.json`（1.1）已同步，`/workspace/kobi-protocol/` 已同步。
- 评审逐项结果见 `CHANGES-r4.1.md` 与本节下表；安全加固的后续计划见 `docs/SECURITY-ROADMAP.md`（PAKE+AEAD、Secure Boot、Flash/NVS 加密、正式 OTA 签名迁移、Wi-Fi 最低认证；r4.1 均未实施）。
- 测试：`tests/last_run.txt`。新增 `tests/test_r41.c`（主机 C，37 场景 176 项，可控时钟 + 单文件写失败注入）、`tests/sim_r41.py`（真实 LVGL 界面：手势三种取消、25 幅画、写盘失败）、`tests/app102_compat.py`（按 App 1.0.2 源码的真实请求打真实 kapi）。
- 体积：app 9,560,480 B（0x91E1A0，10 MiB 分区 91.18%，距 92% 上限 86,419 B）；相对 r4.0.1 +37,680 B（kobi_core +26,028、esp_app_format +4,548、kobi_ui +3,910、main +3,054）；内部 SRAM 静态余量 42,112 → 39,152 B（.bss +2,944）；PSRAM XIP 关闭，check_xip 通过。

| 评审项 | r4.1 结果 | 验证方式 |
|---|---|---|
| 1·恢复部分成功报完成 | 已修：暂存校验后按日志提交，任一失败全部回滚；任务回执列失败项；`apply` 只恢复所选；`plan` 先展示 | test_r41（第二项写失败、重启一致、只恢复便签星星仍在） |
| 1·损坏集合当空集合回写 | 已修：`source=file/backup/new`，损坏 / I/O 失败拒绝读写、原文件不动 | test_r41 三组 |
| 1·长便签截短、置顶丢勾选 | 已修：首行超 40 字余下进 `cont` 块、逐字读回；超 2000 字 `too_long`；旧 App 原样 text 保留勾选 | test_r41 + App 1.0.2 对照 |
| 1·白日梦存星重复 / 空关联 | 已修：`fromDreamId` 稳定关联，两写都成功才 201，失败回滚 | test_r41 两种失败次序 |
| 1·超时后排队任务用失效数据 | 已修：任务引用计数、超时取消排队、只回收一次 | test_r41（纯逻辑）；**板上未测** |
| 2·闹钟夏令时 | 已修：本地日历逐日构造 | test_r41 纽约春 / 秋 + 中国对照 |
| 2·勿扰与闹钟 | 已修：`alarm.muted`，一次性算消耗，四组合一致 | test_r41 |
| 2·日程 23 点新建 / 提前量 | 已修：完整时间 +1 小时；默认提前量读 `sched.remindLead` | test_r41 |
| 2·画板 25 幅 / 写盘失败 | 已修：最新在前、分批缩略图、超 200 幅显示最新 200；写盘成功才播探头，失败保留草稿 | test_r41 + sim_r41（真实界面） |
| 2·自动提炼跳过 | 已修：按「成功处理到第几条」记账，断网可重试 | test_r41 |
| 2·白日梦全收藏被删 | 已修：全收藏暂停自动生成，手动生成先告诉移除哪一项 | test_r41 |
| 2·恢复内存与过期会话 | 已修：分块直写临时文件，过期会话定时主动回收 | test_r41；峰值内存**板上未测** |
| 2·AI 自检终态 | 已修：每个出口落终态，识别 / 合成分步 | test_r41 |
| 2·开机与升级健康确认 | 已修：界面心跳 + 数据区读写探测，可选传感器只降级，失败回滚并报原因 | test_r41（判定逻辑）；**三种故障板上未测** |
| 2·桌面手势取消 | 已修：丢失按压 / 输入重置单独处理，复原形状、关预显、转场弹回 | sim_r41 三类六场景（退回 r4.0 写法时 5 项失败） |
| 4·read_body 无总时限 | 已修：总时限 15 秒、连续 3 次超时放弃 | test_r41（纯逻辑）；**板上未测** |
| 4·双端重连 / 序号回卷 | 设备侧已修：`boot`、`reset:true`、WS ping | test_r41 + 三方一致性 |
| 4·日程错过提醒 | 已修：60 分钟内补报、24 小时内记「错过」，`lastRemind` / `calendar.remind` | test_r41 |
| 4·边界与可维护性 | 已修：Base64 严格、UTF-8 边界截断、无随机源拒配对 | test_r41 |
| 4·固件资源 | 部分：体积与 map 已核（上表）；并发场景内存低水位、帧耗、重启原因需上板 | `/info` 已报 `internalMin/psramMin` |
| 5·配对窗口 / 管理码 / 机身确认 / 令牌不进 URL / 撤销 | 已修 | test_r41 + 三方一致性 |
| 5·下一版协议、正式发布加固 | 只出路线图 | `docs/SECURITY-ROADMAP.md` |
| 3·Android 各项 | App 1.0.2 负责（已发布）；固件侧配合项见 CHANGES §15 | — |

**未真机验证（第一次上板逐项确认）**：全部。尤其是 OTA 健康确认的三种故障（传感器缺失 / 数据区只读 / 界面无响应）与回滚、kcall 超时取消与 read_body 时限在真实 httpd 下的行为、WS 20 秒 ping 与 3 秒发送超时、恢复流式写入的内存峰值、错过提醒在真实 RTC / 睡眠下的表现、触摸屏上的手势取消频率、OTA 仍是**开发密钥**。


# Kobi OS 固件 r4.0 / r4.0.1 · 状态说明（历史）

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
