# Kobi OS 固件 r4.3.1 烧录说明

> **r4.3.1 热修**（2026-12-12）：修复首次上板的 Wi-Fi 驱动起不来、字库降级、卡顿、冷启动黑屏、版本号不对；配网收尾。详见 NOTES.md「r4.3.1」、`CHANGES-r4.3.1.md`。
> **r4.3.1 未经真机验证。**

## r4.3.1 必读：只能 USB 全新安装（erase-flash + merged.bin）

**分区表变了**（`kobi-pt-r431`）：r4.2 / r4.3 的资源分区 res 在 0xE20000–0x1420000，跨过了 16 MiB，ESP32-C5 的 Flash cache 只能映射 16 MiB 以内，所以字库永远映射不上。r4.3.1 把 ota_0 / ota_1 / res 都挪到 16 MiB 以下：

| 分区 | 偏移 | 大小 | 与 r4.3 |
|---|---|---|---|
| nvs | 0x9000 | 24 KB | 相同 |
| otadata | 0xF000 | 8 KB | 相同 |
| phy_init | 0x11000 | 4 KB | 相同 |
| coredump | 0x12000 | 56 KB | 相同 |
| ota_0 | 0x20000 | **0x520000（5,373,952 B）** | 原 7 MB |
| ota_1 | **0x540000** | **0x520000** | 原 0x720000 / 7 MB |
| res | **0xA60000** | **0x5A0000（5,898,240 B）**，止于 16 MiB | 原 0xE20000 / 6 MB |
| storage（/data） | 0x1420000 | 11.875 MB | 相同 |

因此：**不能 OTA 到 r4.3.1**（旧固件核对分区表会拒绝），**不能只刷 app**，旧的 `upgrade-to-r4.x` 保数据脚本**不适用**。唯一做法是全擦后从 0x0 写合并镜像——**设置、Wi-Fi、配对、便签、日程、画作、聊天全部清空**。r4.3.1 之后同分区表的版本可以再走 OTA。

### 方法一：Windows 一键脚本（推荐）

1. 装 Python 3.8+（安装时勾选 *Add python.exe to PATH*），再在命令行执行：`python -m pip install -U "esptool>=5" pyserial`（脚本也会检查并提示）。
2. 解压 `kobi-os-fw-r4.3.1-flash.zip`，在解压目录运行：`flash-and-log.bat COM3`（端口号看 设备管理器 › 端口；不带参数运行会询问）。
3. 脚本依次：`erase-flash` → `write-flash 0x0 kobi-os-fw-r4.3.1-merged.bin` → 复位 → 抓 60 秒串口启动日志，存为 `boot-log-日期-时间.txt`。
4. 按提示在设备「设置 › 诊断」打开「**串口性能日志**」，回车后再抓 60 秒（期间桌面静置 10 秒、拖动 Kobi 10 秒、连续进出 3 个应用），存为 `perf-log-日期-时间.txt`。
5. 可选：拔插 USB 后屏幕不亮时，按提示抓冷启动日志 `coldboot-log-日期-时间.txt`。
6. 把这几个 txt 发回来。

macOS / Linux 同一个辅助脚本：`python3 flash_and_log.py /dev/cu.usbmodemXXXX`（只抓日志：加 `--log-only --name perf-log`）。

### 方法二：手动 esptool（v5 写法）

```bat
python -m esptool --chip esp32c5 -p COM3 erase-flash
python -m esptool --chip esp32c5 -p COM3 -b 460800 write-flash --flash-mode dio --flash-freq 80m --flash-size 32MB 0x0 kobi-os-fw-r4.3.1-merged.bin
```

esptool v4 把子命令写成 `erase_flash` / `write_flash`、参数写成 `--flash_mode` / `--flash_freq` / `--flash_size`，其余相同。连不上时：按住 BOOT → 按一下 RESET（或按住 BOOT 再插 USB）→ 松开 BOOT。合并镜像从 0x0 写到资源包末尾，中间空隙填 0xFF。

### 刷完开机应看到（串口）

- `res 分区 0xa60000（5898240 B）已映射`，以及「Kobi OS r4.3.1 已启动 · 字库 ok（16 个）」；
- 启动阶段 Wi-Fi 驱动之后**没有** `esf_buf_setup_static: alloc eb fail`；各阶段一行内部堆（空闲 / 最大块 / DMA / 最低水位）与 PSRAM 空闲；
- `App version: r4.3.1`。

### r4.3.1 产物

| 文件 | 说明 |
|---|---|
| `kobi-os-fw-r4.3.1-merged.bin` | 合并镜像，0x0 全新安装用（本版唯一烧录方式） |
| `bootloader.bin` @0x2000、`partition-table.bin` @0x8000、`ota_data_initial.bin` @0xF000、`kobi-os-fw-r4.3.1-app.bin` @0x20000、`kobi-res.bin` @0xA60000 | 分开的 bin（与合并镜像逐字节一致，供 Flash Download Tool 等工具；仍须先全擦） |
| `flash-and-log.bat` + `flash_and_log.py` | 一键全新安装 + 抓日志 |
| `kobi_os_fw.bin` + `kobi-ota.json` | OTA 包与正式签名清单（ptab `kobi-pt-r431`，仅供 r4.3.1 之后的版本互升；旧版本会拒绝） |
| `kobi_os_fw.elf` | 与本次 app 同一次构建，解析崩溃转储用 |
| `SHA256SUMS.txt` | 校验值（`sha256sum -c SHA256SUMS.txt`，Windows：`certutil -hashfile 文件 SHA256`） |

---

以下是 r4.3 及更早的说明（**历史**；其中分区表、升级脚本、OTA、只刷 app 的内容**不适用于 r4.3.1**，进入下载模式、首次开机配置、配对、BOOT 键等仍适用）。


> **r4.3**（2026-12-12）：息屏与夜间（可选）、对话记忆与摘要、人设与称呼、对话记录同步到 App、情绪状态机、崩溃转储回传；设备管理协议 v1.3（`protoMinor:3`，App 1.0.2 照常可用）。改动详见 NOTES.md「r4.3」。
>
> **分区表与 r4.2 完全相同**（资源包 `kobi-res.bin` 也与 r4.2 字节相同）：
> - **已是 r4.2 → r4.3 可 OTA**（设备「设置 › 系统更新」或 App，清单 `kobi-ota.json` + `kobi_os_fw.bin`，正式 RSA-3072 签名；注意默认更新源是私有仓库，设备匿名读不到，见 `docs/OTA.md` §1），**或 USB 只刷 app**（下面 §3 C，数据全保留）。
> - **r4.1 及更早 → r4.3 仍须 USB 刷一次**，做法与 r4.1 → r4.2 相同（下面 §3 B，`upgrade-to-r4.3.sh` / `.bat`，保数据，**千万不要 `erase_flash`**）。
> **r4.3 未经真机验证**（第 7 节列出第一次上板要确认的项）。

以下 r4.2 说明仍适用（r4.3 沿用同一分区表）：

> **r4.2**（2026-12-12）：AI 工具（内置应用 function calling）、温湿度应用、桌面消息气泡、供应商抽象层（LLM 11 个预设 + 语音 ASR/TTS 各 3 家）、资源分区（中文大字库移出应用镜像）、正式 OTA（设备拉取，RSA-3072 正式签名 + 开发 ECDSA 双公钥过渡）、诊断页、交互还原，ESP-IDF 升到 v5.5.6；设备管理协议 v1.2（`protoMinor:2`，App 1.0.2 照常可用）。改动详见 NOTES.md「r4.2」。
>
> **分区表变了**：ota_0 / ota_1 各 10 MiB → 7 MiB，腾出的 6 MiB 放资源分区 `res`（0xE20000）。nvs、otadata、phy_init、coredump、storage(/data) 的偏移和大小**完全没变**。
> **因此 r4.1（及更早）→ r4.2 / r4.3 必须用 USB 刷一次**（OTA 不能跨分区表），按下面 B 用 `upgrade-to-r4.3.sh` / `.bat`：**设置、Wi-Fi、配对（NVS）和 /data 里的便签、日程、画作、聊天都保留。千万不要 `erase_flash`（全擦会清空全部数据）。**
> r4.2 之后的版本可以在设备「设置 › 系统更新」或 App 里走 OTA（见 `docs/OTA.md`）。
> **r4.2 未经真机验证**（第 7 节列出第一次上板要确认的项）。

适用硬件：微雪（Waveshare）**ESP32-C5-Touch-LCD-2.8**（模组 ESP32-C5-WROOM-1-N32R8：32 MB Flash、8 MB PSRAM）。
固件基于 ESP-IDF **v5.5.6** 编译，目标芯片 esp32c5。

## 0. 先选用法（两种）

| 你的板子现在是 | 用法 | 会不会清数据 |
|---|---|---|
| 出厂固件、r1、或想彻底重装 | **A. 全新安装**：`erase_flash` 后从 **0x0** 烧 `kobi-os-fw-r4.3-merged.bin` | 清空全部（设置、Wi-Fi、配对、便签、日程、画作、聊天） |
| 已经是 r2、r3.x、r4.0、r4.0.1 或 r4.1 | **B. USB 升级到 r4.3**：运行 `upgrade-to-r4.3.sh` / `.bat` | **保留** NVS（设置、Wi-Fi、蓝牙与手机配对）和 /data（便签、日程、画作、聊天） |
| 已经是 r4.2 | **OTA**，或 **C. USB 只刷 app**（`ota_data_initial.bin` + app），B 也可以 | **保留**全部数据 |

**为什么升级不能直接烧合并镜像**：合并镜像从 0x0 一直写到资源包末尾，中间空隙填 0xFF，**NVS 分区（0x9000–0xEFFF）在这段里，会被抹成空白**。/data（FAT，0x1420000 起）不在合并镜像范围内，但全新安装前的 `erase_flash` 会把它一起擦掉。

**为什么必须写 ota_data_initial.bin**：如果板子之前通过 OTA 跑在旧的 ota_1（0xA20000）上，otadata 会指向 ota_1；新分区表里 ota_1 在 0x720000，内容不对。升级脚本会把 otadata 重置为「从 ota_0 启动」。

**为什么必须写 kobi-res.bin**（B / 全新安装）：r4.2 起的 16 个中文大字库放在资源分区里（开机 mmap 就地使用，不占内存）。缺了或损坏时固件用内置小字库降级显示，并在开机时提示，不会无法开机。

## 1. 产物一览（发布目录 `kobi-fw-r4.3/`；烧录包 `kobi-os-fw-r4.3-flash.zip` 里是烧录用的同一批文件）

| 文件 | 烧录地址 | 说明 |
|---|---|---|
| `kobi-os-fw-r4.3-merged.bin` | **0x0** | 合并镜像，全新安装用（会覆盖 NVS） |
| `bootloader.bin` | 0x2000 | 二级引导（ESP32-C5 的引导程序在 0x2000，不是 0x0），开着应用回滚 |
| `partition-table.bin` | 0x8000 | 分区表（r4.2 起，r4.3 未变） |
| `ota_data_initial.bin` | 0xF000 | OTA 选择数据（让设备从 ota_0 启动） |
| `coredump-blank.bin` | 0x12000 | 56 KiB 的 0xFF，升级时把 coredump 分区写成空白 |
| `kobi-os-fw-r4.3-app.bin` | 0x20000 | 应用程序（4,407,136 B，占 7 MiB 应用分区 60.04%） |
| `kobi-res.bin` | **0xE20000** | 资源包（KRES v1，16 个中文大字库，5,409,557 B，占 6 MiB 资源分区 86.0%） |
| `upgrade-to-r4.3.sh` / `.bat` | — | 保数据 USB 升级脚本（r2 … r4.2 均可用） |
| `README-flash.txt` | — | 两种用法速查 |
| `SHA256SUMS.txt` | — | 校验值 |

发布目录另有：`RELEASE-r4.3.json`（版本、git 提交、配置摘要、分区占比、测试结果、是否真机验证）、`kobi-fw-r4.3-src.zip`（源码，不含私钥与构建目录）、`API.md` 与 `CHANGES-r4.3.md`（协议 v1.3）、`OTA.md`、`COREDUMP.md`、`SECURITY-ROADMAP.md`、`NOTES.md`、本文件；OTA 包 `kobi_os_fw.bin`（与 `kobi-os-fw-r4.3-app.bin` 同字节）+ 清单 `kobi-ota.json`；`kobi_os_fw.elf`（与本次 app 同一次构建，解析崩溃转储用，见 COREDUMP.md）。

Flash 参数：SPI 模式 DIO（引导程序启动后自动切换 QIO）、80 MHz、32 MB。

分区表（`partitions.csv`，r4.2 起，r4.3 相同）：

| 分区 | 类型 | 偏移 | 大小 | 与 r4.1 |
|---|---|---|---|---|
| nvs | data/nvs | 0x9000 | 24 KB | 相同 |
| otadata | data/ota | 0xF000 | 8 KB | 相同 |
| phy_init | data/phy | 0x11000 | 4 KB | 相同 |
| coredump | data/coredump | 0x12000 | 56 KB | 相同 |
| ota_0 | app | 0x20000 | **7 MB** | 10 MB → 7 MB |
| ota_1 | app | **0x720000** | **7 MB** | 原 0xA20000 / 10 MB |
| res | data/0x40 | **0xE20000** | **6 MB** | **新增**（资源包） |
| storage | data/fat | 0x1420000 | 11.875 MB | 相同（挂载为 `/data`，数据保留） |

## 2. 进入下载模式

板子 Type-C 口直连 ESP32-C5 的 USB 串口/JTAG，一般插上就能被识别，不需要额外驱动。
如果烧录工具连不上：**按住 BOOT 键 → 按一下 RESET（或者按住 BOOT 再插 USB 线）→ 松开 BOOT**，再重试。

- Windows：设备管理器 › 端口 里会出现 `USB 串行设备 (COMx)`。
- macOS：终端执行 `ls /dev/cu.usbmodem*` 能看到设备。

## 3. 方法 A：esptool（Windows / macOS 通用，推荐）

需要 Python 3.8+。esptool 需较新版本才认识 ESP32-C5（本工程用 v4.14.0 生成，建议 ≥ 4.9）。

```bash
pip install --upgrade esptool
```

### A. 全新安装（清空全部数据）

```bash
esptool.py --chip esp32c5 -p <端口> erase_flash
esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash 0x0 kobi-os-fw-r4.3-merged.bin
```

Windows 端口写 `COM5` 这类，macOS 写 `/dev/cu.usbmodem1101` 这类。也可以用分开的 bin（效果相同）：

```bash
esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 32MB \
  0x2000 bootloader.bin 0x8000 partition-table.bin 0xF000 ota_data_initial.bin 0x20000 kobi-os-fw-r4.3-app.bin 0xE20000 kobi-res.bin
```

### B. 从 r2 / r3.x / r4.0 / r4.0.1 / r4.1（或 r4.2）升级（USB，保留设置和数据，**不要** erase_flash）

```bash
# macOS / Linux
sh upgrade-to-r4.3.sh /dev/cu.usbmodem1101
```
```bat
REM Windows
upgrade-to-r4.3.bat COM5
```

脚本等价于：

```bash
esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 32MB \
  0x2000 bootloader.bin 0x8000 partition-table.bin 0xf000 ota_data_initial.bin 0x12000 coredump-blank.bin 0x20000 kobi-os-fw-r4.3-app.bin 0xe20000 kobi-res.bin
```

只写 bootloader、分区表、ota_data、coredump（空白）、app 和资源包；NVS（0x9000）与 /data（0x1420000 起）不动。

**升级保数据（从 r4.1 及更早升级时第一次开机自动做，不用手动操作）**：
- 设置、Wi-Fi、蓝牙与手机配对都在 NVS 里，原样保留；已配对的手机照常连接。
- 供应商迁移（幂等，`x_schema` 4 → 5）：`/data/ai.json` 里每个服务商的 API Key 搬进 NVS，再把 ai.json 原子重写为不含 Key 的版本；写 NVS 失败则保留原文件、下次开机重试。语音沿用通义（dashscope）。
- /data 里的便签、日程、画作、聊天、记忆原样保留；温湿度 24 小时趋势第一次开机开始记录（`/data/env24.bin`）。
- 以上迁移在主机测试里用 r4.1 的真实文件格式逐项核对过（test_r42），**没有拿真实旧板升级过**。
- **回退到 r4.1**：用 r4.1 的 `upgrade-to-r4.1.sh`（会写回 r4.1 分区表，同样保数据）；r4.2 存进 NVS 的 Key 旧版读不到，AI 会显示「未配置」，在 App 里重填即可。

### C. 从 r4.2 升级到 r4.3（USB 只刷 app，保留全部数据）

分区表、引导程序、资源包都与 r4.2 相同，只需写 ota_data 和 app：

```bash
esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 32MB \
  0xf000 ota_data_initial.bin 0x20000 kobi-os-fw-r4.3-app.bin
```

`ota_data_initial.bin` 必须一起写：r4.2 若曾 OTA 跑在 ota_1 上，不重置 otadata 会继续从 ota_1 启动旧版。也可以不接线，走 OTA（`docs/OTA.md`；默认更新源是私有仓库，需先改更新源或用 App 局域网直推）。
r4.3 第一次开机：新增设置取默认值（息屏与夜间默认关、情绪默认开），对话记录文件读入时自动补序号与时间，无须迁移。**回退到 r4.2**：同样按 C 刷 r4.2 的 app，新字段被忽略。

> 新版 esptool（v5）命令名也可写成 `esptool --chip esp32c5 -p ... write-flash ...`。

烧完按一下 RESET 或重新插拔 USB。

## 4. 方法 B：乐鑫 Flash Download Tool（仅 Windows）

1. 从乐鑫官网下载**最新版** Flash Download Tool（旧版本的芯片列表里没有 ESP32-C5，选不到就说明版本太旧）。
2. 打开后 ChipType 选 **ESP32-C5**，WorkMode 选 Develop，LoadMode 选 USB。
3. **全新安装**：第一行勾选 `kobi-os-fw-r4.3-merged.bin`，地址 **0x0**，其它行不勾；先点 **ERASE**，再点 **START**。
   **从 r4.2 升级**：**不要点 ERASE**，只勾两行：`ota_data_initial.bin` @0xF000、`kobi-os-fw-r4.3-app.bin` @0x20000，点 START。
   **从更早版本升级（含 r4.1）**：**不要点 ERASE**，勾选六行：`bootloader.bin` @0x2000、`partition-table.bin` @0x8000、`ota_data_initial.bin` @0xF000、`coredump-blank.bin` @0x12000、`kobi-os-fw-r4.3-app.bin` @0x20000、`kobi-res.bin` @0xE20000，点 START。
4. SPI SPEED 选 80MHz，SPI MODE 选 **DIO**，FLASH SIZE 选 32MB（若无此项选 256Mbit）。
5. COM 选设备端口，BAUD 选 460800。显示「完成」后按 RESET。

## 5. 首次开机配置

开机后是 Kobi 桌面。桌面手势：**上滑 = 控制中心，右滑 = 应用中心，左滑 = AI 对话，从顶部边缘下拉 = 通知**。

1. **Wi-Fi**：上滑打开控制中心 › 点「设置」› 网络与连接 › Wi-Fi › 打开开关 › 选择网络 › 在屏幕键盘输入密码 › 确定。连上后会自动网络对时（NTP）。
2. **AI Key**：设置 › AI 服务 › 模型服务商 › 添加：填名称、Base URL（任何 OpenAI 兼容接口）、API Key、模型（可点按从服务商拉取模型列表），保存前会自动测试连接。最多 8 个服务商，在「默认模型」里选用哪一个。语音识别（STT）与语音合成（TTS）在「语音服务」里设置，可沿用默认服务商的 Key，也可单独填。
   未填 Key 时，AI 页和设置页都会显示「未配置」，**不会生成任何假回复**。
3. **城市**：右滑进入应用中心 › 天气 › 点左上角城市名 › 从常用城市里选，或点右上角放大镜输入城市名搜索（需要联网，数据来自 open-meteo）。**没有自动定位**，城市需要手动选，选好后会记住。

## 5b. 和手机 App 配对（r4.0 新增）

1. 设备先连上家里 Wi-Fi（上面第 1 步）。连上后设备的管理接口常开，并通过 mDNS 广播 `_kobi._tcp`（实例名 = 设备名-MAC 后 4 位十六进制，如 `Kobi-23F7`）。还没有 Wi-Fi 时，也可以在设备「设置 › 网络与连接 › 手机配网」开热点（`Kobi-XXXX`，WPA2，8 位数字密码只显示在设备屏幕上），由 App 连热点后再下发家里 Wi-Fi。
2. 手机和设备在同一个局域网里，在 App 里添加设备：App 自动发现局域网里的 Kobi；找不到时在设备「设置 › 关于设备」看 IP，在 App 里手动输入。
3. App 发起配对后，**设备屏幕弹出 6 位配对码**（120 秒有效）。在 App 里输入这 6 位码。
4. 配对成功，设备提示「已配对 〈手机名〉」，App 拿到设备令牌。之后 App 改的设置立即在设备上生效，设备上改的也会同步回 App。
- 配对码和令牌都不以明文出现在网络上；API Key、Wi-Fi 密码只加密传给设备，设备不回传，也不进备份。
- 最多 4 台手机；满了挤掉最久没用的那台。输错 5 次配对窗口关闭，需要在 App 里重新发起。
- 解除：App 里「解除配对」，或设备「恢复出厂设置」清空全部令牌。
- 协议细节见随包的 `API.md`。**整个配对流程没有在真机和真手机上走过。**

## 6. BOOT 键：熄屏 / 屏幕方向翻转

- **短按 BOOT**：熄屏 / 唤醒。
- **开机后长按 BOOT**：屏幕上出现进度「继续按住翻转屏幕 · 松手取消」，按满约 2 秒屏幕方向旋转 180°（显示和触摸一起转），设备自动重启后生效，设置会被记住；中途松手取消。

> 不要在按 RESET 或插电的那一刻按住 BOOT：BOOT（GPIO28）同时是芯片的下载模式引脚，那样会进入烧录模式、屏幕不亮。万一进了下载模式，松开 BOOT 再按一下 RESET 即可。

## 7. 首次上机自查（未经真机验证的部分）

r4.3 新增需要确认的：暗屏（设置 › 显示与声音 › 息屏与夜间）与夜间极暗的背光是否看得清、触摸第一下只唤醒不误点；夜间 Kobi 睡觉、闹钟能点亮；情绪表情切换与问候气泡频率是否打扰；人设与称呼在 AI 回复里生效；App 里对话记录同步、搜索、导出；r4.2 → r4.3 OTA（验签、写入、重启后 90 秒内确认、回滚）；真实崩溃后（诊断页「触发测试崩溃」只在开发构建里有）App 下载转储，按 `COREDUMP.md` 用同版本 `kobi_os_fw.elf` 解析。

r4.2 起需要确认的：升级后开机不报「资源包缺失」、中文大字（时钟、天气、温湿度）显示正常；r4.1 的设置、配对、便签等都在，AI 服务商 Key 迁移后仍可用（App「AI 服务」显示 `hasKey`）；温湿度页读数与补偿是否合理（系数未标定，可在设置里调偏移）；桌面气泡显示、轻点跳转、横滑关闭，且不影响左拖进 AI / 右拖进应用中心 / 上推控制中心 / 顶边下拉通知；AI 用工具改亮度 / 新建便签，删除类操作弹机身确认；「设置 › 系统更新」检查更新与更改更新源（默认源是私有仓库，设备匿名读不到，会如实报 404）；「启动与诊断」页的帧率、渲染耗时、内存低水位读数（作为真机基线记下来）；各家供应商的「测试连接」。

r4.0 / r4.1 起需要确认的项仍然有效：mDNS 能被手机发现；配对码浮层；App 改设置即时生效；闹钟与日程提醒；OTA 健康确认与回滚；语音对话。

- 屏幕是否横屏 320×240、方向正确；触摸点和手指位置是否一致。若触摸左右/上下反了，可在 `idf.py menuconfig › Kobi OS` 里调整 `KOBI_TOUCH_MIRROR_X/Y`、`KOBI_LCD_MIRROR_X/Y` 后重新编译。
- 背光是否亮、亮度滑杆是否有效。
- Wi-Fi 扫描/连接、天气是否能拉到数据。
- 喇叭提示音、麦克风录音（AI 语音输入）。
- 蓝牙配对（BLE）：设置 › 网络 › 蓝牙，扫描后点按设备配对。
- 存储空间页的容量读数、关于设备页的温湿度。
- 串口日志：`idf.py -p <端口> monitor` 或任意串口工具 115200 查看启动日志，开机成功会打印 `Kobi OS 已启动`。

## 8. 自己编译

```bash
. /path/to/esp-idf/export.sh          # ESP-IDF v5.5.6（本仓库用 tools/build556.sh，SDK 在 /workspace/kobi-sdk-556）
cd kobi-fw
idf.py set-target esp32c5             # 第一次
idf.py reconfigure build              # 新增/删除源文件或字体后必须 reconfigure（用 GLOB 收集）；构建同时打包 kobi-res.bin
KOBI_DIST=<输出目录> python tools/make_dist.py <构建目录>    # 分开 bin、合并镜像、偏移校验、升级脚本、flash/src zip、文档、RELEASE-<版本>.json、kobi_os_fw.elf；设 KOBI_OTA_MANIFEST=<kobi-ota.json> 时一并放入 OTA 包（不设 KOBI_DIST 则输出到 dist/r4/）
idf.py -p <端口> flash monitor        # 一并写 app 与 res 分区
```

## 9. 校验

`SHA256SUMS.txt` 列出各 bin 的 SHA-256：`sha256sum -c SHA256SUMS.txt`（macOS：`shasum -a 256 -c SHA256SUMS.txt`；Windows：`certutil -hashfile <文件> SHA256` 逐个对照）。
合并镜像在 0x2000 / 0x8000 / 0xF000 / 0x20000 / 0xE20000 处的内容已逐字节核对，与分开的 bin 完全一致，其余空隙为 0xFF。

## 10. 安全相关（正式发布前必须处理）

- **OTA 签名（r4.2 起）**：设备拉取的更新清单要求正式签名 **RSA-3072（RSA-PSS）**，公钥 `main/ota_pub_release.pem`（SHA-256 指纹 `5992bff3…68da`）；过渡期同时接受开发 ECDSA-P256 签名（公钥 `main/ota_pub.pem`）。两把私钥都**不进 git、不进源码包和任何发布产物**。另有防降级（`secureVersion`）、实际分区表核对、全程 HTTPS、流式 SHA-256。详见 `docs/OTA.md`（含双公钥过渡的风险与收口计划）。App 局域网直推（`/api/v1/ota/*`）仍按 r4.1 用开发密钥校验。**r4.3**：拉取通道默认仍双认；「只认正式」是编译开关 `CONFIG_KOBI_OTA_PULL_RELEASE_ONLY`（默认关，理由见 `docs/OTA.md` §5）。r4.3 的 `kobi-ota.json` 只带正式签名。
- **API Key 改存 NVS**（r4.2）：不再写 `/data/ai.json`，协议只回掩码。但**未开启 Flash 加密和 NVS 加密，未开启 Secure Boot**：拿到板子的人可以用 esptool 读出 Flash，包括 NVS 里的 Key 和 Wi-Fi 密码。Secure Boot 将用 v2 **RSA-3072**（ESP32-C5 ROM 的 ECDSA 安全启动校验可被绕过，见 `docs/SECURITY-ROADMAP.md`），开启是一次性的 eFuse 操作，需上板确认流程后再做，r4.2 没有动。
- **bootloader 需重烧**：开着应用回滚，升级脚本已包含 bootloader。
- 默认更新源是私有仓库的发布页，设备匿名读不到；在决定公开发布渠道之前，用 USB 或 App 局域网直推升级（`docs/OTA.md` §1）。
