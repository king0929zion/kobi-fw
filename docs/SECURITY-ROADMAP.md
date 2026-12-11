# Kobi 安全路线图（固件 r4.1 起草，2026-12-09；r4.2 修订，2026-12-11）

> **r4.2 修订**：第 2 项 Secure Boot v2 的签名算法由 ECDSA-P256 改为 **RSA-3072**（原因见 §2「为什么不用 ECDSA」），第 4 项正式 OTA 签名迁移同步调整；本期依旧**不开启** Secure Boot / Flash 加密，**不更换** OTA 开发密钥。
> 本文只是路线图：**r4.1 一项都没有实施**（r4.1 做的是评审第 5 节前两行的「配对窗口 / 管理码限次 / 机身确认 / 令牌不进 URL / 撤销即时生效」）。
> 每项写清：现状 → 目标 → 做法 → 对已出货板子和 App 的兼容 → 验收。顺序按「先堵能被同网的人直接利用的，再做一旦开启不可逆的」。

## 0. 现状（r4.1，按代码核实）

| 项 | 现状 | 风险 |
|---|---|---|
| 局域网传输 | 明文 HTTP + WebSocket，端口 80；令牌放 `Authorization: Bearer` | 同一 Wi-Fi 下抓包即可拿到令牌，之后冒充 App 读写便签、记忆、通知转发 |
| 配对 | 屏幕 6 位码；`K = PBKDF2-SHA256(码, nonce, 4096)`，`proof = HMAC(K, clientId)`；令牌和 sealKey 用 `ks1` 封装返回 | 抓到一次配对（nonce + proof）就能**离线**穷举 10⁶ 个码（普通电脑几秒到几分钟），解出 K → 解开令牌和 sealKey。在线尝试已限次（会话 5 次、全局 10 次/10 分钟），离线不受限 |
| 秘密字段 | `ks1`：HMAC-SHA256 派生流密码 + HMAC 截断 16 字节标签（先加密后认证） | 算法本身可用，但密钥来自上面的配对，弱点在配对 |
| 设备身份 | 没有设备密钥；App 靠 mDNS 名称 / `deviceId` 认设备 | 同网设备可冒充 Kobi，诱导 App 把 AI Key 等 sealed 字段发给它（需要先拿到 sealKey 才能解，但能收集请求） |
| OTA 签名 | 应用层 ECDSA-P256，签 `board|version|size|sha256`；固件内置公钥 `main/ota_pub.pem` = **开发密钥**（私钥 `tools/ota_keys/dev_private.pem`，不进 git） | 开发私钥若外泄，任何人可推送「合法」固件；没有版本单调检查（可降级到有漏洞的旧版） |
| 启动 | `BOOTLOADER_APP_ROLLBACK_ENABLE=y`（只用于坏版本回滚）；**Secure Boot 关**；`APP_ANTI_ROLLBACK` 关 | 有 USB 物理接触即可刷任意固件 |
| 存储 | **Flash 加密关、NVS 加密关**；NVS 里有配对令牌哈希、sealKey、Wi-Fi 密码、AI Key；/data（FAT）里有聊天、记忆、便签 | 拆机读 Flash 即可拿到全部数据与凭据 |
| Wi-Fi | STA：有密码时 `threshold.authmode = WIFI_AUTH_WPA_PSK`（接受 WPA1/TKIP），无密码可连开放网络；SoftAP 配网 WPA2-PSK（每次随机 8 位数字密码）；`ESP_WIFI_ENABLE_WPA3_SAE=y` 已编进 | 可被降级到 WPA/TKIP；开放网络下以上明文问题直接暴露给所有人 |

## 1. 配对改 PAKE + 传输改 AEAD（协议 v2，优先级最高）

**目标**：同网旁观者既不能离线猜配对码，也看不到令牌和内容；App 能确认连的是配对时那台 Kobi。

**做法**
1. **配对用 PAKE**：首选 **SRP-6a（RFC 5054，3072 位组）**——ESP-IDF 已自带（`protocomm` Security 2 / `esp_srp`，mbedTLS 大数在 C5 上有硬件加速），不用引入新库；备选 CPace / SPAKE2+（更省算力，但要自带实现）。口令 = 屏幕 6 位码（每次配对窗口重新生成），salt 每次随机。PAKE 下抓包无法离线验证候选码，攻击者只能在线猜，而在线次数已被 r4.1 的限次卡住（窗口 3 分钟、5 次错码关窗、全局锁定）。
2. **会话密钥**：PAKE 共享秘密 → HKDF-SHA256 派生 `k_c2d`、`k_d2c`（各 32 字节）和会话 ID。
3. **AEAD**：**AES-256-GCM**（C5 有 AES/SHA 硬件，mbedTLS 直接用），每个方向 96 位 nonce = 4 字节方向/会话前缀 + 8 字节递增计数；收到计数回退或重复 → 丢弃并断开。HTTP 请求体与响应体整体加密（`Content-Type: application/kobi-aead`），方法和路径也放进密文（明文只留 `/api/v2/s`）；WebSocket 每帧加密。附加数据（AAD）= 会话 ID + 方向 + 计数。
4. **设备身份**：首次开机生成 **P-256 设备身份密钥**（存 NVS，第 3 项之后由 NVS 加密保护）；PAKE 完成后设备用它对握手记录签名，App 保存公钥（TOFU，经 PAKE 认证的信道里拿到，所以不是盲信）。之后每次连接先做「身份签名 + 令牌派生的会话密钥」，公钥对不上就拒绝并提示「这台不是你配对的 Kobi」。屏幕「关于设备」显示公钥指纹前 8 位，App 设备页同样显示，便于核对。
5. **令牌轮换**：长期凭据 = 设备为每台手机存的 32 字节随机秘密；每次连接用它 + 双方随机数派生会话密钥（不再在每个请求里传令牌）。App 每 30 天或设备重启后首次连接时轮换一次；解除配对 / 撤销即删除该秘密（r4.1 的撤销即时生效沿用）。
6. **优先保护的数据**：通知转发正文、AI / 语音服务 Key、Wi-Fi 密码、星星与白日梦、聊天记录、备份与恢复流。v2 上线后这几类接口**只走加密通道**。

**兼容**：v1/v1.1 明文接口保留一个过渡期——设备设置里加「仅允许加密连接」，出厂默认关；App 支持 v2 的版本发布并普及后，固件下一大版本把默认改成开，再下一版删除 v1 明文写接口。旧 App 在开关打开后得到 `426 upgrade_required`（新错误码，带中文提示）。mDNS TXT 增加 `pv=2` 表示支持 v2。

**验收**：抓一次完整配对的包，用离线字典跑全部 10⁶ 码，**不能**区分正确码；抓包里看不到令牌、路径和正文；重放任一密文请求被拒；把另一台 Kobi 换上同 IP / 同名，App 拒绝并提示；ESP32-C5 上 SRP-3072 一次握手耗时与内存峰值记录（目标 < 3 秒、内部 RAM < 24 KiB）。

## 2. Secure Boot v2

**目标**：设备只运行我们签名的 bootloader 和应用；物理接触也刷不进别的固件。

**做法**：ESP32-C5 支持 Secure Boot v2 的 RSA-PSS（RSA-3072）与 ECDSA 两种方案（3 个密钥摘要槽、可吊销）。**选 RSA-3072**（`CONFIG_SECURE_BOOT_V2_RSA_ENABLED`，`CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME`）。

**为什么不用 ECDSA（r4.2 修订）**：乐鑫安全公告 **AR2026-006**（V1.0 2026-06-24，V1.1 2026-07-28）——ESP32-H2/C5/C61/P4/S31 的 ROM 在做 ECDSA 安全启动验签时，没有检查签名分量 r、s 是否在 [1, n−1] 内；**ESP32-C5 的 ROM 还在验签前没有正确初始化 ECDSA 外设（ECC 外设处于掉电状态）**，两种情况都可能把无效签名判为有效，能改写外部 Flash 的攻击者可以绕过安全启动。受影响的是 **ESP32-C5 芯片版本 v1.2 及以下**；公告明确「目前尚无软件修复方案」，建议**新设备改用 RSA 签名**（RSA 安全启动不受影响），并同时开 Flash 加密（XTS-AES）与安全 UART 下载模式提高门槛。ESP-IDF 自 v5.5.5 起在 C5 等量产芯片上**默认禁用 ECDSA Secure Boot V2**，要用必须显式打开 `CONFIG_SECURE_BOOT_INSECURE` + `CONFIG_SECURE_BOOT_V2_FORCE_ENABLE_ECDSA`；C5 的 Secure Boot v2 文档也写明 ECDSA 方案「not recommended，请使用 RSA」。公告同时说明：**应用层**用 ECDSA 驱动做的验签（会正确初始化外设并检查 r、s）**不受影响**，所以我们现有的应用层 OTA ECDSA-P256 验签不是漏洞，但正式方案统一迁到 RSA（见 §4）。
- 来源：乐鑫公告 AR2026-006（中文版 https://documentation.espressif.com/AR2026-006_Security_Advisory_Concerning_ECDSA_Secure_Boot_Issue_in_ESP32-H2_ESP32-C5_ESP32-C61_ESP32-P4_ESP32-S31_CN.pdf ；公告列表 https://www.espressif.com/en/support/documents/advisories ）；ESP-IDF v5.5.5 发布说明 https://github.com/espressif/esp-idf/releases/tag/v5.5.5 （「Disabled ECDSA Secure Boot V2 for ESP32-H2, ESP32-C5, and ESP32-P4」）；ESP32-C5 Secure Boot v2 文档 https://docs.espressif.com/projects/esp-idf/en/stable/esp32c5/security/secure-boot-v2.html 。
- 代价：RSA-3072 签名块比 ECDSA 大（每个签名块 1216 B，与 ECDSA 相同的签名扇区 4 KiB 对齐，bootloader 与 app 末尾各多 1 个 4 KiB 扇区，app 分区占用 +≤4 KiB，可接受）；启动验签约 12 ms@48 MHz（ECDSA-P256 约 5.6 ms，见上述文档表格），可忽略。
- 等乐鑫出带 ROM 修复的芯片版本（> v1.2）后也**不回切** ECDSA：RSA 在所有版本上都可用，一套方案覆盖新老批次。
- 开发板：保持关闭，或用「开发模式」（不烧 `DIS_DOWNLOAD_MODE` 等，可重刷）。
- 正式量产：Release 模式，烧入密钥摘要 + 吊销其余槽位策略 + 关闭 JTAG / ROM 下载模式的不安全功能。**eFuse 不可逆**，先在 3 块以上样板上走完整流程。
- 签名私钥离线保管（硬件密钥或离线机），CI 只拿到签名服务，不拿私钥。
- 打开 `BOOTLOADER_APP_ANTI_ROLLBACK`，应用头写 `secure_version`，修安全漏洞时递增，eFuse 记录最低版本，防降级。

**兼容**：已出货、未开 Secure Boot 的板子可以通过 OTA 升到「带签名 bootloader 的版本」，但 **bootloader 不能 OTA 更新**，所以存量板子要么保持关闭，要么用户线刷一次新 bootloader 后在首次启动时烧 eFuse（不可逆，要明确提示）。分区表需给 bootloader 留出签名块空间（现 bootloader 区 0x2000–0x8000 = 24 KiB，签名后需复核大小）。

**验收**：未签名 / 错签名的 app、bootloader 都启动失败并留在可恢复状态；`secure_version` 低于 eFuse 的 OTA 被拒；吊销一个摘要槽后旧签名失效。

## 3. Flash 加密 + NVS 加密

**目标**：拆机读 Flash 拿不到凭据和用户数据。

**做法**
- **Flash 加密**（XTS-AES）：Release 模式；分区表把 `nvs_keys`（若用）、app、ota_data、`coredump`、**FAT /data** 标 `encrypted`（wear-levelling FAT 支持在加密分区上工作）。
- **NVS 加密**：用 **基于 HMAC 外设的 NVS 加密方案**（密钥由 eFuse 里的 HMAC key 派生，不需要单独的 `nvs_keys` 分区，也不怕 Flash 被整块读出）；若 C5 的 HMAC 方案在 IDF 5.5 上有限制，退回 `nvs_keys` 分区（Flash 加密保护）。
- coredump 里可能有内存中的 Key：开 Flash 加密后 coredump 分区一并加密；网页 / API 导出 coredump 只给摘要（现状已如此）。

**兼容（最难的一项）**：存量板子的 NVS 是明文，开 NVS 加密后读不出来。迁移方案：迁移版固件启动时先把明文 NVS 的必要键（配对、Wi-Fi、设置）导出到内存 → 擦除 NVS → 以加密方式写回；只在首次启用时执行一次，失败则保持明文并上报 `health.reason`。开启 Flash 加密的那次启动由 bootloader 原地加密各分区，**耗时数十秒且不能断电**，界面需提示。开了 Release 模式 Flash 加密后，`upgrade-to-*.sh` 这类串口线刷**不再可用**，之后只能 OTA（所以第 4 项必须先做完）。

**验收**：读出整块 Flash，搜不到 Wi-Fi 密码、AI Key、便签原文；迁移过程中拔电，重启后仍能回到可用状态（明文或加密之一，不丢配对）。

## 4. 正式 OTA 签名迁移

**目标**：线上固件只认正式密钥签名；开发密钥退役；不能降级。

**做法**
1. 离线生成**正式 RSA-3072 密钥对**（硬件密钥保管，与第 2 项 Secure Boot 签名密钥**可以是同一把**：Secure Boot v2 开启后 IDF 的 OTA 写入流程会用 bootloader 同一套 RSA-PSS 公钥摘要校验新 app 的签名块，这是乐鑫推荐的路径）；私钥绝不进仓库和 CI 机器。
2. **过渡版 rN**（Secure Boot 尚未开启的阶段）：固件内置「开发 ECDSA 公钥 + 正式 RSA-3072 公钥」，应用层验签（`mbedtls_pk_verify`，ECDSA 与 RSA-PSS 都走 mbedtls，代码改动只是多认一种密钥类型）任一通过即可；rN 本身用**正式 RSA 密钥**签名发布，同时把 app 镜像按 Secure Boot v2 格式附 RSA 签名块（`espsecure.py sign_data --version 2`），为第 2 项做准备。
3. **rN+1**：删除开发公钥，只认正式 RSA 密钥；签名内容加入 `secureVersion`（单调递增），设备拒绝低于已安装版本的包（与第 2 项的 eFuse `secure_version` 对齐）。
4. **开启 Secure Boot v2（量产）之后**：应用层验签保留作为第二道检查（元数据：板型、版本、渠道），镜像本身由 bootloader / `esp_ota_ops` 按 Secure Boot v2 RSA-PSS 签名块校验；不再需要单独的应用层公钥。
5. 预留**第二、第三个 Secure Boot 摘要槽**用于以后轮换（C5 有 3 个槽，可吊销）；应用层预留第二把正式公钥槽。
6. 签名格式加版本号（`sigv=2`，算法字段 `alg:"rsa-pss-3072"`），签名内容扩展为 `board|version|secureVersion|size|sha256|channel`；`tools/ota_sign.py` 增加 RSA-PSS 签名（cryptography 库 `padding.PSS(MGF1(SHA256), salt_length=32)`，与 Secure Boot v2 一致）。
7. 发布流程：构建 → 主机测试 → 离线签名 → 发布记录（RELEASE-*.json 记录签名公钥指纹与算法）。

**兼容**：已装 r4.x 的板子只认开发公钥，所以 rN 这一版必须**用开发密钥额外签一份**给存量板子过渡（或要求线刷一次 rN）；rN 之后存量板子就迁到正式密钥。App 的 OTA 页（目前是演示）在接入更新源时只显示设备回报的结果，不自行判断签名。

**验收**：开发密钥签的 rN+1 包被拒；正式密钥签的低版本包被拒；正式密钥签的正常包通过并在健康确认后生效；拔电回滚路径不变（r4.1 已有健康确认）。

## 5. Wi-Fi 最低认证等级

**目标**：默认不连会被降级的网络；明文协议阶段尽量少暴露在开放网络里。

**做法**
- STA 默认 `threshold.authmode = WIFI_AUTH_WPA2_PSK`，开启 PMF capable；路由器是 WPA3 / WPA2-WPA3 过渡模式时优先 SAE（`ESP_WIFI_ENABLE_WPA3_SAE` 已编进，只需把阈值和 `sae_pwe_h2e` 配好）。
- 设置里加「兼容旧路由器（WPA/TKIP）」，默认关；打开时页面说明风险。
- **开放网络**：连接前要求机身确认；连在开放网络上时，在 v2 加密上线前**关闭局域网管理接口的写操作**（只保留 `hello` 和配对窗口外的只读状态），并在 App 显示原因。OWE（增强开放）网络按加密网络处理。
- SoftAP 配网：现状已是 WPA2-PSK + 每次重新生成的 8 位数字密码（只显示在屏幕上）+ PMF capable。8 位数字（10⁸）对抓握手后的离线破解偏弱：改为 12 位字母数字，配网完成立即关闭 SoftAP；C5 支持时改 WPA3-SAE（SAE 抗离线猜测）。

**兼容**：只连 WPA/TKIP 老路由的用户升级后会连不上 → 升级前若当前网络是 WPA/TKIP，自动把「兼容旧路由器」置为开并在屏幕提示一次。

**验收**：WPA/TKIP 测试网默认连不上、打开兼容开关后可连；WPA3 网络走 SAE；开放网络下 App 写操作得到明确拒绝。

## 6. 建议顺序与版本

| 阶段 | 内容 | 是否可逆 |
|---|---|---|
| r4.2 | 仅修订本路线图（Secure Boot / OTA 正式签名改 RSA-3072）；IDF 升到 5.5.6（含 Wi-Fi supplicant 上游安全修复）。第 5 项与第 4 项第 1–2 步顺延 | — |
| r4.3 | 第 5 项 Wi-Fi 阈值与开放网络限制；第 4 项第 1–2 步（正式 RSA-3072 密钥生成、ECDSA 开发 + RSA 正式双公钥过渡版） | 可逆 |
| r5.0 | 第 1 项协议 v2（PAKE + AEAD + 设备身份），v1.1 明文保留过渡；App 2.0 同步 | 可逆 |
| r5.1 | 第 4 项第 3–5 步（删除开发公钥、secureVersion）；「仅允许加密连接」默认开 | 可逆（靠新固件） |
| 量产 | 第 2、3 项 Secure Boot + Flash/NVS 加密 Release 模式（eFuse 烧写） | **不可逆**，先样板验证 |

## 7. 不在本路线图内 / 仍需决定

- 是否引入云端更新源（目前没有 OTA 服务器，App 固件页为演示）。
- 手机端凭据存储：App 已用 Android Keystore；v2 的长期秘密同样放 Keystore（App 侧另行跟踪）。
- 通知转发里的验证码等敏感内容：App 侧已默认遮蔽锁屏预览；设备端是否默认不显示验证码，需要皇上定。
