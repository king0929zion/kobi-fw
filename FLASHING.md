# Kobi OS 固件 r2 烧录说明

适用硬件：微雪（Waveshare）**ESP32-C5-Touch-LCD-2.8**（模组 ESP32-C5-WROOM-1-N32R8：32 MB Flash、8 MB PSRAM）。
固件基于 ESP-IDF v5.5.4 编译，目标芯片 esp32c5。

> **r2 分区表变了（应用分区 7 MB → 10 MB）：从 r1 或出厂固件升级到 r2 必须整片烧录**（先 erase_flash，再从 0x0 烧合并镜像，或四个分开的 bin 一起烧）。只烧 app.bin 会因为分区表不匹配而无法启动。整片烧录会清掉之前的便签、日程、画作、聊天记录和设置。

> 重要：本固件**尚未在真机上验证过**。显示/触摸方向、音频、传感器等都是按官方 BSP 和原理图写的，只在电脑上的模拟器里看过界面。第一次上机请按下面的「首次上机自查」逐项确认。

## 1. 产物一览（`dist/` 目录）

| 文件 | 烧录地址 | 说明 |
|---|---|---|
| `kobi-os-fw-r2-merged.bin` | **0x0** | 合并镜像（推荐，一个文件搞定） |
| `bootloader.bin` | 0x2000 | 二级引导（ESP32-C5 的引导程序在 0x2000，不是 0x0） |
| `partition-table.bin` | 0x8000 | 分区表 |
| `ota_data_initial.bin` | 0xF000 | OTA 选择数据（让设备从 ota_0 启动） |
| `kobi-os-fw-r2-app.bin` | 0x20000 | 应用程序 |
| `SHA256SUMS.txt` | — | 校验值 |

Flash 参数：SPI 模式 DIO（引导程序启动后自动切换 QIO）、80 MHz、32 MB。

分区表（`partitions.csv`，r2）：

| 分区 | 类型 | 偏移 | 大小 |
|---|---|---|---|
| nvs | data/nvs | 0x9000 | 24 KB |
| otadata | data/ota | 0xF000 | 8 KB |
| phy_init | data/phy | 0x11000 | 4 KB |
| ota_0 | app | 0x20000 | 10 MB（r1 为 7 MB） |
| ota_1 | app | 0xA20000 | 10 MB |
| storage | data/fat | 0x1420000 | 11.875 MB（挂载为 `/data`，存便签/日历/画作/聊天记录/模型配置，首次开机自动格式化） |

r2 应用 6.56 MB（0x68F000），占 10 MB 应用分区约 66%。字库与拼音词库编译在应用里（XIP 直接从 Flash 读），不需要单独写数据分区。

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

**首次烧录 / 从 r1 升级（必须先整片擦除，会清掉板子上原来的固件和数据）：**

Windows（把 COM5 换成你的端口）：
```bat
esptool.py --chip esp32c5 -p COM5 erase_flash
esptool.py --chip esp32c5 -p COM5 -b 460800 write_flash 0x0 kobi-os-fw-r2-merged.bin
```

macOS（把端口换成 `ls /dev/cu.usbmodem*` 看到的那个）：
```bash
esptool.py --chip esp32c5 -p /dev/cu.usbmodem1101 erase_flash
esptool.py --chip esp32c5 -p /dev/cu.usbmodem1101 -b 460800 write_flash 0x0 kobi-os-fw-r2-merged.bin
```

> 新版 esptool（v5）命令名也可写成 `esptool --chip esp32c5 -p ... write-flash 0x0 ...`。

**用分开的 bin 烧录（效果相同）：**
```bash
esptool.py --chip esp32c5 -p <端口> -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 32MB \
  0x2000 bootloader.bin 0x8000 partition-table.bin 0xF000 ota_data_initial.bin 0x20000 kobi-os-fw-r2-app.bin
```

**已经是 r2 之后再小版本升级（分区表不变时）**：可以只烧 `0x20000 kobi-os-fw-r2-app.bin`，保留设置和数据。
**从 r1 升到 r2 不能这样做**：r1 的分区表是 7 MB 应用分区，r2 应用放不进去，而且 storage 分区位置变了。请按上面的整片烧录。

烧完按一下 RESET 或重新插拔 USB。

## 4. 方法 B：乐鑫 Flash Download Tool（仅 Windows）

1. 从乐鑫官网下载**最新版** Flash Download Tool（旧版本的芯片列表里没有 ESP32-C5，选不到就说明版本太旧）。
2. 打开后 ChipType 选 **ESP32-C5**，WorkMode 选 Develop，LoadMode 选 USB。
3. 在第一行勾选 `kobi-os-fw-r2-merged.bin`，地址填 **0x0**；其它行全部不勾。
   （或者用四个分开的文件：0x2000 / 0x8000 / 0xF000 / 0x20000，见上表。）
4. SPI SPEED 选 80MHz，SPI MODE 选 **DIO**，FLASH SIZE 选 32MB（若无此项选 256Mbit）。
5. COM 选设备端口，BAUD 选 460800。
6. 第一次烧录或从 r1 升级，先点 **ERASE**，完成后再点 **START**。显示「完成」后按 RESET。

## 5. 首次开机配置

开机后是 Kobi 桌面。桌面手势：**上滑 = 控制中心，右滑 = 应用中心，左滑 = AI 对话，从顶部边缘下拉 = 通知**。

1. **Wi-Fi**：上滑打开控制中心 › 点「设置」› 网络与连接 › Wi-Fi › 打开开关 › 选择网络 › 在屏幕键盘输入密码 › 确定。连上后会自动网络对时（NTP）。
2. **AI Key**：设置 › AI 服务 › 模型服务商 › 添加：填名称、Base URL（任何 OpenAI 兼容接口）、API Key、模型（可点按从服务商拉取模型列表），保存前会自动测试连接。最多 8 个服务商，在「默认模型」里选用哪一个。语音识别（STT）与语音合成（TTS）在「语音服务」里设置，可沿用默认服务商的 Key，也可单独填。
   未填 Key 时，AI 页和设置页都会显示「未配置」，**不会生成任何假回复**。
3. **城市**：右滑进入应用中心 › 天气 › 点左上角城市名 › 从常用城市里选，或点右上角放大镜输入城市名搜索（需要联网，数据来自 open-meteo）。**没有自动定位**，城市需要手动选，选好后会记住。

## 6. BOOT 键：熄屏 / 屏幕方向翻转

- **短按 BOOT**：熄屏 / 唤醒。
- **开机后长按 BOOT 约 2 秒**：屏幕方向旋转 180°（显示和触摸一起转），设备自动重启后生效，设置会被记住；再长按一次转回来。

> 不要在按 RESET 或插电的那一刻按住 BOOT：BOOT（GPIO28）同时是芯片的下载模式引脚，那样会进入烧录模式、屏幕不亮。万一进了下载模式，松开 BOOT 再按一下 RESET 即可。

## 7. 首次上机自查（未经真机验证的部分）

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
idf.py build                          # 新增/删除字体文件后要 idf.py reconfigure（字体用 GLOB 收集）
python tools/make_dist.py <构建目录>    # 生成 dist/ 下的分开 bin、合并镜像并校验偏移
idf.py -p <端口> flash monitor
```

## 9. 校验

`SHA256SUMS.txt` 列出 dist 里五个 bin 的 SHA-256。Windows：`certutil -hashfile kobi-os-fw-r2-merged.bin SHA256`；macOS：`shasum -a 256 kobi-os-fw-r2-merged.bin`。
合并镜像在 0x2000 / 0x8000 / 0xF000 / 0x20000 处的内容已逐字节核对，与四个分开的 bin 完全一致，其余空隙为 0xFF。
