# Kobi OS r4.3.5 安装

仅适用于微雪 ESP32-C5-Touch-LCD-2.8，32 MB Flash、8 MB PSRAM。已完成目标芯片编译，尚未实机烧录。升级前先导出重要数据，操作时保持 USB 供电。两个包选一个，解压到独立目录。

## 已用原版 r4.3.1、r4.3.2、r4.3.3 或 r4.3.4，未通过 OTA 更新

1. 使用 Kobi-r4.3.5-USB-upgrade.zip。关闭串口监视器，通过 USB 数据线连接开发板。
2. Windows 安装 Python 3.10 或更新版本。在命令行运行 `py -3 -m pip install -U "esptool>=5" pyserial`。
3. 在解压目录运行 `upgrade.bat COM3`，端口按设备管理器实际显示替换。macOS / Linux 使用 `python3 upgrade.py /dev/ttyACM0`，端口以实际为准。
4. 脚本先核对本地应用哈希、板载分区表、OTA 记录及应用版本。只有原版布局、空 OTA 记录及 ota_0 为 r4.3.1、r4.3.2、r4.3.3 或 r4.3.4 时才允许确认。输入 y 后只写 0x20000 的应用，保留 NVS、配对和文件分区。不会保留旧应用副本。检查失败或取消时按 RESET 重新启动，勿跳过检查。
5. 在设备关于页核对 r4.3.5。若写入时断电，请保留串口报错，避免未经备份就全擦。

## 首次安装、r4.3 及更早版本或主动全新安装

**全量脚本会擦除整片 Flash，包括设置、Wi-Fi、配对、便签和聊天。** 备份后，解压 kobi-os-fw-r4.3.5-flash.zip，使用上面的 Python 环境，运行 `flash-and-log.bat COM3`。macOS / Linux 用 `python3 flash_and_log.py /dev/ttyACM0`。它会全擦并从地址 0 写入合并镜像，再采集启动日志。连接失败时按住 BOOT，点按 RESET，松开 BOOT 后重试。

## 语音

语音识别与合成固定为 DeepSeek。使用官方地址的 DeepSeek 对话密钥或单独设置两个语音密钥。先确认音量非零，在设备上测试，再用键盘发一句话检查播报。启用语音唤醒后说「你好小智」，检查进入聊天后自动录音。云服务按供应商规则计费。

## 验收

观察开机、Wi-Fi、字库、计算器、城市搜索和语音。用 App 1.1.3 调亮度、音量、时区、音色，再在设备改回原值，重启两端检查。打开设置中的诊断与串口性能日志，依次静置、拖动桌宠、滑动列表各 10 秒，连续打开和关闭三个应用。仅采日志可在全量包目录运行 `python flash_and_log.py COM3 --log-only --no-reset --seconds 90`，不会写入固件。

## OTA

原版 r4.3.2 至 r4.3.4 可在 App 的固件更新页设置 https://cdn.jsdelivr.net/gh/king0929zion/kobi-fw@ota/cdn.json 后检查并安装。设备须能直接访问互联网。若 CDN 缓存未刷新，可暂时使用 https://raw.githubusercontent.com/king0929zion/kobi-fw/ota/kobi-ota.json 。清单与应用由设备校验。升级中保持供电，等待自动重启。r4.3.1 建议先用 USB 升级。
