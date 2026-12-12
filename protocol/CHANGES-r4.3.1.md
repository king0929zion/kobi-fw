# Kobi r4.3.1 变更（热修）· 协议与对接说明

> 协议版本**不变**：仍是 v1.3（`proto:1`、`protoMinor:3`）。本版只有**纯增量**：App 1.0.2 不调新接口也能照常工作（兼容对照 32 项：OK 29 / MINOR 3 / INCOMPAT 0，与 r4.3 相同）。
> 固件改动的根因与细节见 `NOTES.md`「r4.3.1」；烧录见 `FLASHING.md` §0（**必须 USB 全新安装**）。

## 1. 新增接口：`POST /api/v1/wifi/prov/done`（配网收尾）

- 鉴权：设备令牌（同其他 `/api/v1/*`）；只认 `POST`（其他方法 `405 method_not_allowed`）；请求体可空或 `{}`。
- 作用：App 已经从 `POST /api/v1/wifi/connect` 的任务回执里拿到结果（新网络 `ssid` / `ip` / `rssi`）后调用，设备 **3 秒后**关闭配网热点（留出这次响应的发送时间）。
- 响应：`200 {"ok":true,"apOpen":bool}`，`apOpen` 是调用时热点是否开着；重复调用幂等（第二次 `apOpen:false`）。
- 为什么需要：ESP32-C5 单射频。设备连上家里路由器后，热点跟着换到路由器的信道（可能是 5 GHz），连在热点上的手机可能短暂掉线。所以 r4.3.1 起热点**不会**因为连上路由器自动关闭，而是保持到 App 调本接口或 10 分钟配网窗口到期；App 掉线后可重连热点再读回执，或回到家里网络用 mDNS（`_kobi._tcp`）/ 回执里的 IP 找设备。
- 模拟器与 `mock_server.py` 没有真实热点，固定返回 `apOpen:false`；主机 kapi 同样（三方一致性记录逐条相同）。

## 2. 设备内置配网网页（`/api/prov`，WPA2 热点上的浏览器表单）

- `GET /api/status` 结果新增 `wifiOk`（Wi-Fi 步骤通过且已连上）以及 `ssid` / `ip`（`wifiOk` 时）。
- 新增 `POST /api/prov/ack`：网页（或 App）读到结果后调用，设备 3 秒后关热点，返回 `{"ok":true}`。内置网页在结果出来后显示「已连上 xx，新地址 http://ip」与「完成，关闭热点」按钮，按下即调用它。
- `POST /api/prov` 表单错误除 `err` 文案外另带 `code`：`ssid_length` / `pass_length` / `need_input` / `bad_base` / `need_model` / `need_key`。

## 3. 已有接口的行为变化（兼容）

- `POST /api/v1/wifi/connect`：密码长度不是 8–64 字节时 `400`、`code:"bad_value"`、`field:"pass"`，文案「Wi-Fi 密码须为 8–64 字节（开放网络不传 pass）」（不新增错误码，App 1.0.2 按 `field=="pass"` 判断即可）。任务完成时 `result` 带 `state:"connected"` 与 `ssid` / `ip` / `rssi`，同一结果推 `wifi.changed`。
- 设备 Wi-Fi 驱动不可用时（例如内部内存不足初始化失败）开配网热点直接报错，不再假装成功。
- 配网热点开着时暂停「已存网络」自动重连轮换（STA 换信道会把手机踢下热点），关热点后恢复。
- `GET /api/v1/hello` / `info` 的固件版本为 `r4.3.1`。

## 4. 固件改动摘要（不影响协议）

- 分区表 `kobi-pt-r431`：ota_0 0x20000、ota_1 0x540000（各 0x520000）；res 0xA60000（0x5A0000），全部在 16 MiB 以内（r4.2/r4.3 的 res 跨 16 MiB，映射失败导致字库降级）。nvs / otadata / phy_init / coredump / storage 不变。旧版本不能 OTA 到 r4.3.1。
- Wi-Fi 驱动初始化失败（`esf_buf_setup_static: alloc eb fail`）：应用组件与 Wi-Fi/LWIP 的 .bss 进 PSRAM、Wi-Fi 静态缓冲 16→8、IRAM_OPT 关、Wi-Fi 提前到显示与音频之前初始化、各启动阶段打印内部堆。
- 卡顿：Kobi 光栅化改 Q16 定点、装饰贴纸定点步进、亮屏时持 CPU 满频锁、绘制缓冲 20→40 行。
- 串口性能日志（诊断页开关，默认关）；冷启动 CH32V003 初始化重试与背光 / DISPON 重发。

## 5. App 侧建议（可选，不改也能用）

1. 配网：`wifi/connect` 的任务完成后，先把回执里的 `ip` 存下，再调 `POST /api/v1/wifi/prov/done`，然后切回家里 Wi-Fi 用该 IP 或 mDNS 重连。
2. 掉线容错：调 `prov/done` 前若与热点断开，重连热点（同一 SSID / 密码）后重读任务回执即可，热点最长保持 10 分钟。
