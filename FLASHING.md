# Kobi OS 固件 r4.1 烧录说明

> **r4.1**（2026-12-09）：评审修复 + 设备管理协议 v1.1（配 App 1.0.2）。分区表与 r4.0 / r4.0.1 相同，已含 r4.0.1 的 XIP 热修。
> **从 r2 / r3 / r3.1 / r3.2 / r4.0 / r4.0.1 升级都按 B 用 `upgrade-to-r4.1.sh` / `.bat`，设置、Wi-Fi、配对和 /data 数据保留**；全新安装按 A 用 `kobi-os-fw-r4.1-merged.bin`。下文的 `r4.0` / `r4.0.1` 文件名一律换成 `r4.1`。
> 升级后：已配对的手机照常可用；**再配第二部手机**需要先在 Kobi「设置 › 手机 App › 配对新手机」打开 3 分钟窗口；App 1.0.1 的恢复出厂 / 清空记忆会被设备拒绝（428，请在设备上操作或升级到 App 1.0.2）。


> **r4.0.1 热修**：r4.0 打开了 PSRAM XIP，开机要把约 9.4 MB 代码与只读数据拷进 8 MB PSRAM，放不下会 `abort()` 反复重启（详见 NOTES.md「r4.0.1 热修」）。r4.0.1 只关掉 XIP、改从 Flash 执行，其余与 r4.0 相同。**已经刷了 r4.0 的板子（包括正在反复重启的）直接按 B 用 `upgrade-to-r4.0.1.sh` / `.bat` 升级，设置和数据都保留**；下文的 `r4.0` 文件名一律换成 `r4.0.1`。

> **r4.0** = r3.2 界面 + r4 语音对话 + **设备管理协议 v1**（手机 App 在局域网里配对、改设置、管理闹钟 / 便签 / 日程 / 记忆、推 OTA）+ 五项设置真正生效（字号、NTP、语速、提醒方式、°F）。本轮还修了「App 新建的日程被设备隔离、到点不提醒」，mDNS 补了 `paired` 标记。改动详见 NOTES.md「r4.0」各节。
> **分区表、bootloader 配置与 r3 / r3.1 / r3.2 相同**；从 **r2、r3、r3.1、r3.2 升级**都用下面 B 的 `upgrade-to-r4.0.sh` / `.bat`，设置、Wi-Fi、蓝牙配对和 /data 里的便签、日程、画作、聊天都保留（第 3 节「升级保数据」）。
> **r4.0 未经真机验证**（第 7 节列出第一次上板要确认的项）。**OTA 签名用的是开发密钥，Flash 加密与 Secure Boot 都没开**（第 10 节）。

适用硬件：微雪（Waveshare）**ESP32-C5-Touch-LCD-2.8**（模组 ESP32-C5-WROOM-1-N32R8：32 MB Flash、8 MB PSRAM）。
固件基于 ESP-IDF v5.5.4 编译，目标芯片 esp32c5。

> 重要：本固件**尚未在真机上验证过**。显示/触摸方向、音频、传感器、Wi-Fi/BLE 都只在电脑上的模拟器和主机测试里验证过。第一次上机请按第 7 节逐项确认，也可以用 r3 新增的「设置 › 关于设备 › 硬件自检」。

## 0. 先选用法（两种）

| 你的板子现在是 | 用法 | 会不会清数据 |
|---|---|---|
| 出厂固件、r1、或想彻底重装 | **A. 全新安装**：`erase_flash` 后从 **0x0** 烧 `kobi-os-fw-r4.0-merged.bin` | 清空全部（设置、Wi-Fi、配对、便签、日程、画作、聊天） |
| 已经是 r2、r3、r3.1 或 r3.2 | **B. 升级到 r4.0**：运行 `upgrade-to-r4.0.sh` / `.bat` | **保留** NVS（设置、Wi-Fi、蓝牙配对）和 /data（便签、日程、画作、聊天） |

**为什么 r2 升级不能直接烧合并镜像**：合并镜像从 0x0 一直写到应用末尾（0x936110），中间空隙填 0xFF，**NVS 分区（0x9000–0xEFFF）正好在这段里，会被抹成空白**（`tools/make_dist.py` 每次构建都会核实并打印这一点）。/data（FAT，0x1420000 起）不在合并镜像范围内，但全新安装前的 `erase_flash` 会把它一起擦掉。

**为什么 r2→r3 要重烧 bootloader**：r3 开启了应用回滚（`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`），r2 的 bootloader 不支持；只烧 app 会导致 OTA 回滚逻辑失效。分区表也要重烧（r3 在 phy_init 与 ota_0 之间原本空着的 0x12000 处加了 56 KiB coredump 分区；nvs、otadata、ota_0、ota_1、storage 的偏移和大小与 r2 完全相同，所以数据能保留）。

## 1. 产物一览（发布目录 `kobi-fw-r4.0/`，烧录包 `kobi-os-fw-r4.0-flash.zip` 里是烧录用的同一批文件）

| 文件 | 烧录地址 | 说明 |
|---|---|---|
| `kobi-os-fw-r4.0-merged.bin` | **0x0** | 合并镜像，全新安装用（会覆盖 NVS） |
| `bootloader.bin` | 0x2000 | 二级引导（ESP32-C5 的引导程序在 0x2000，不是 0x0）；r3 开了回滚，需要重烧 |
| `partition-table.bin` | 0x8000 | 分区表（r3 加 coredump） |
| `ota_data_initial.bin` | 0xF000 | OTA 选择数据（让设备从 ota_0 启动） |
| `coredump-blank.bin` | 0x12000 | 56 KiB 的 0xFF，升级时把新 coredump 分区写成空白 |
| `kobi-os-fw-r4.0-app.bin` | 0x20000 | 应用程序（9.09 MiB，0x916110 = 9,527,568 B，占 10 MiB 应用分区 90.86%） |
| `upgrade-to-r4.0.sh` / `.bat` | — | r2 / r3 / r3.1 / r3.2 → r4.0 保数据升级脚本 |
| `README-flash.txt` | — | 两种用法速查 |
| `SHA256SUMS.txt` | — | 校验值 |
| `RELEASE-r4.0.json` | — | 发布记录：版本、板型、git 提交、sdkconfig/分区表摘要、应用分区占比、测试结果、是否真机验证、合并镜像覆盖范围、签名密钥说明 |
| `kobi-fw-r4.0-src.zip` | — | 源码（git archive；不含私钥、构建目录） |
| `API.md` | — | 设备管理协议 v1（App 对接用） |
| `compare-r4.0.png` / `compare-r4.0-dark.png` | — | 对照图：每组左原型右固件，右上角 r4.0 分数（括号里是 r3.2） |

Flash 参数：SPI 模式 DIO（引导程序启动后自动切换 QIO）、80 MHz、32 MB。

分区表（`partitions.csv`，r3）：

| 分区 | 类型 | 偏移 | 大小 | 与 r2 |
|---|---|---|---|---|
| nvs | data/nvs | 0x9000 | 24 KB | 相同 |
| otadata | data/ota | 0xF000 | 8 KB | 相同 |
| phy_init | data/phy | 0x11000 | 4 KB | 相同 |
| coredump | data/coredump | 0x12000 | 56 KB | **新增**（原空隙） |
| ota_0 | app | 0x20000 | 10 MB | 相同 |
| ota_1 | app | 0xA20000 | 10 MB | 相同 |
| storage | data/fat | 0x1420000 | 11.875 MB | 相同（挂载为 `/data`）。r3 起**挂载失败不再自动格式化**：首次开机的空卷会初始化，已有数据的卷出错时停写并提示 |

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
esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash 0x0 kobi-os-fw-r4.0-merged.bin
```

Windows 端口写 `COM5` 这类，macOS 写 `/dev/cu.usbmodem1101` 这类。也可以用分开的 bin（效果相同）：

```bash
esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 32MB \
  0x2000 bootloader.bin 0x8000 partition-table.bin 0xF000 ota_data_initial.bin 0x20000 kobi-os-fw-r4.0-app.bin
```

### B. 从 r2 / r3 / r3.1 / r3.2 升级（保留设置和数据，**不要** erase_flash）

```bash
# macOS / Linux
sh upgrade-to-r4.0.sh /dev/cu.usbmodem1101
```
```bat
REM Windows
upgrade-to-r4.0.bat COM5
```

脚本等价于：

```bash
esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 32MB \
  0x2000 bootloader.bin 0x8000 partition-table.bin 0xf000 ota_data_initial.bin 0x12000 coredump-blank.bin 0x20000 kobi-os-fw-r4.0-app.bin
```

只写 bootloader、分区表、ota_data、coredump（空白）和 app；NVS（0x9000）与 /data（0x1420000 起）不动。

**升级保数据（r4.0 第一次开机自动做，不用手动操作）**：
- NVS 迁移（`kapi_migrate`，写 `x_schema` 标记，只做一次）：旧的所有设置键原样保留；时区从旧的分钟偏移换算成协议时区（如 UTC+9 → Asia/Tokyo，r2 没有时区则为北京）；自动熄屏秒数、maxTokens 对齐到协议档位（如 45 秒 → 60 秒、1000 → 1024）；r4.0 新增的设置（字号、NTP、语速、提醒方式、温度单位等）取默认值；读到越界值一律回默认。
- 旧版放在 NVS 里的 API Key 迁移到 `/data/ai.json` 并从 NVS 删除（服务商配置不变）。
- /data 里的便签、日程、画作、聊天、长期记忆原样保留；r4.0 新增的闹钟、星星、白日梦文件第一次用到时创建。
- 以上在主机上用 r2 / r3 / r3.1 / r3.2 四份真实 NVS 键集逐键核对过，**没有拿真实旧板升级过**。
- 从 r4.0 降级回旧版没有测试过；如需降级，建议走 A 全新安装。

> 新版 esptool（v5）命令名也可写成 `esptool --chip esp32c5 -p ... write-flash ...`。

烧完按一下 RESET 或重新插拔 USB。

## 4. 方法 B：乐鑫 Flash Download Tool（仅 Windows）

1. 从乐鑫官网下载**最新版** Flash Download Tool（旧版本的芯片列表里没有 ESP32-C5，选不到就说明版本太旧）。
2. 打开后 ChipType 选 **ESP32-C5**，WorkMode 选 Develop，LoadMode 选 USB。
3. **全新安装**：第一行勾选 `kobi-os-fw-r4.0-merged.bin`，地址 **0x0**，其它行不勾；先点 **ERASE**，再点 **START**。
   **从 r2 / r3 / r3.1 / r3.2 升级**：不要点 ERASE，勾选五行：`bootloader.bin` @0x2000、`partition-table.bin` @0x8000、`ota_data_initial.bin` @0xF000、`coredump-blank.bin` @0x12000、`kobi-os-fw-r4.0-app.bin` @0x20000，点 START。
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

r4.0 新增需要确认的：mDNS 能被手机发现（TXT 里 `paired` 配对前 0、配对后 1）；配对码浮层出现、输入后配对成功；App 改亮度 / 主题 / 字号 / 时区等在设备上立即生效；App 新建的日程在设备日历里出现并按时提醒；闹钟响铃与点屏停止；NTP 开关；°F 显示；OTA 推送（签名为开发密钥）；语音对话（DashScope / DeepSeek / Qwen-Omni）。

- 屏幕是否横屏 320×240、方向正确；触摸点和手指位置是否一致。若触摸左右/上下反了，可在 `idf.py menuconfig › Kobi OS` 里调整 `KOBI_TOUCH_MIRROR_X/Y`、`KOBI_LCD_MIRROR_X/Y` 后重新编译。
- 背光是否亮、亮度滑杆是否有效。
- Wi-Fi 扫描/连接、天气是否能拉到数据。
- 喇叭提示音、麦克风录音（AI 语音输入）。
- 蓝牙配对（BLE）：设置 › 网络 › 蓝牙，扫描后点按设备配对。
- 存储空间页的容量读数、关于设备页的温湿度。
- 串口日志：`idf.py -p <端口> monitor` 或任意串口工具 115200 查看启动日志，开机成功会打印 `Kobi OS 已启动`。

## 8. 自己编译

```bash
. /path/to/esp-idf/export.sh          # ESP-IDF v5.5.4
cd kobi-fw
idf.py set-target esp32c5             # 第一次
idf.py reconfigure build              # 新增/删除源文件或字体后必须 reconfigure（用 GLOB 收集）
KOBI_DIST=<输出目录> python tools/make_dist.py <构建目录>    # 分开 bin、合并镜像、偏移校验、升级脚本、flash/src zip、API.md、对照图、RELEASE-r4.0.json（不设 KOBI_DIST 则输出到 dist/r4/）
idf.py -p <端口> flash monitor
```

## 9. 校验

`SHA256SUMS.txt` 列出各 bin 的 SHA-256：`sha256sum -c SHA256SUMS.txt`（macOS：`shasum -a 256 -c SHA256SUMS.txt`；Windows：`certutil -hashfile <文件> SHA256` 逐个对照）。
合并镜像在 0x2000 / 0x8000 / 0xF000 / 0x20000 处的内容已逐字节核对，与分开的 bin 完全一致，其余空隙为 0xFF。

## 10. 安全相关（正式发布前必须处理）

- **OTA 签名用的是开发密钥**：固件里内置的公钥 `main/ota_pub.pem` 对应开发私钥 **`tools/ota_keys/dev_private.pem`**（不进 git，也不在源码包里）。r4.0 的 App 推送 OTA（`/api/v1/ota/*`）同样用它校验。任何拿到这把开发私钥的人都能签出被设备接受的更新。正式发布前：生成自己的 ECDSA-P256 密钥对 → 替换 `main/ota_pub.pem` → 重新编译 → 用 `python tools/ota_sign.py <app.bin> <版本> <URL> <你的私钥>` 生成更新元数据。
- **未开启 Flash 加密和 NVS 加密，未开启 Secure Boot**：拿到板子的人可以用 esptool 读出 Flash，包括 `/data/ai.json` 里的 API Key 和 NVS 里的 Wi-Fi 密码。开启加密是一次性的 eFuse 操作，需要上板确认流程后再做，r3 到 r4.0 都没有动。
- **bootloader 需重烧**：r3 开启了应用回滚，r2→r3 升级时 bootloader 必须一起烧（升级脚本已包含）。只烧 app 的话新固件能跑，但 OTA 失败后无法自动回滚到旧版。
- 系统更新页目前没有更新服务器；签名校验、回滚和「健康检查通过才确认新版」的逻辑在主机测试里验证过，未上板。
