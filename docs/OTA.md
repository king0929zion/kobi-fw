# Kobi OS 正式 OTA（r4.2 起）

> 状态：r4.2 已实现并通过主机测试（`tests/test_ota.c` 46/0、`tests/test_kres.c` 21/0），**未真机验证**。
> 代码：`components/kobi_core/src/kota.c`（纯逻辑 + mbedtls，主机可测）、`main/hal_esp_net.c`（设备拉取与写入）、
> `components/kobi_core/src/kapi_r42.inc`（协议 `/api/v1/ota/source|check|install`）、`components/kobi_ui/src/page_settings.c`（系统更新页）。
> 发布工具：`tools/make_ota_release.py`。正式公钥 `main/ota_pub_release.pem`（RSA-3072，指纹 SHA-256 `5992bff3…68da`），开发公钥 `main/ota_pub.pem`（ECDSA-P256，未换）。

## 1. 更新源（待皇上定）

| 项 | 值 |
|---|---|
| 默认（占位） | 发布页 `https://github.com/king0929zion/kobi-fw/releases`，设备实际请求 `…/releases/latest/download/kobi-ota.json` |
| 问题 | `king0929zion/kobi-fw` 是**私有仓库**，设备匿名请求得到 404，检查更新必然失败（更新页如实显示「更新源不可读（HTTP 404）：私有仓库设备无法匿名读取」） |
| 修改 | 设备：设置 › 系统更新 › 更改更新源（必须 `https://`，留空恢复默认）；App：`PUT /api/v1/ota/source {"url": "https://…"}`，`{"url": null}` 恢复默认 |

可选方案（只列出，不擅自执行）：
- A. 另建**公开**仓库只放发布附件（如 `kobi-fw-releases`），源码仍私有；默认地址改为它的 `releases/latest/download/kobi-ota.json`。成本最低。
- B. 自有域名的 HTTPS 静态托管（对象存储 / Pages），清单与镜像放同一目录。
- C. 保持私有：只用 App 局域网直推（`/api/v1/ota/begin…`）或 USB。

无论哪种，**安全性不依赖托管方**：设备只认签名，托管方或中间人改了清单或镜像都会被拒绝；最多能做到「不给更新」。

## 2. 清单 v2（`kobi-ota.json`）

```json
{
 "sigv": 2,
 "board": "esp32c5-touch-lcd-2.8",
 "version": "r4.3",
 "secureVersion": 1,
 "channel": "stable",
 "ptab": "kobi-pt-r42",
 "size": 4365920,
 "sha256": "…64 位十六进制…",
 "url": "https://…/kobi_os_fw.bin",
 "notes": "可选，≤159 字节",
 "res": {"version": 1, "size": 5409557, "sha256": "…", "url": "…", "ota": false},
 "sigs": [
  {"alg": "rsa-pss-3072", "kid": "5992bff3…", "sig": "Base64"},
  {"alg": "ecdsa-p256",   "kid": "dev-…",     "sig": "Base64"}
 ]
}
```

- **签名内容**（UTF-8，竖线分隔，`kota_message()` 与 `make_ota_release.py message()` 逐字节相同）：
  `board|version|secureVersion|size|sha256|channel|ptab`
- `rsa-pss-3072`：RSA-3072，PSS，MGF1-SHA256，salt 32，消息摘要 SHA-256。公钥位数不是 3072 一律拒绝。
- `ecdsa-p256`：开发密钥，DER 签名。
- `url` 不在签名里：它只决定从哪下载，镜像内容由已签名的 `size` + `sha256` 绑定；下载地址仍必须是 HTTPS（见 §3）。
- `res`：资源分区信息。r4.2 资源分区**不走 OTA**（只能 USB 刷写），设备只比较版本、不下载。

## 3. 设备判定顺序（任何一步失败即停，不写 Flash）

1. 更新源地址必须是 `https://`。
2. 下载清单（≤ 响应预算；跟随跳转时丢弃跳转响应正文）；非 200：401/403/404 报「更新源不可读」。
3. `kota_parse`：必须有 board / version / sha256 / url / size。
4. `kota_check`：
   - `sigv == 2`（v1 清单不再从拉取通道接受）；
   - 板型 = `KOBI_BOARD_ID`；
   - **分区表**：清单 `ptab` 必须等于设备**实际分区表**的核对结果。`hal_ptab_id()` 枚举 `esp_partition`，与 r4.2 期望布局（nvs、otadata、ota_0 0x20000/7M、ota_1 0x720000/7M、res 0xE20000/6M、storage 0x1420000/0xBE0000）逐项比对，全部一致才是 `kobi-pt-r42`，否则 `unknown`（清单永远对不上 → 提示 USB 刷写）；
   - **防降级**：`secureVersion` < 本机 `KOBI_SECURE_VERSION`（r4.2 = 1）→ 拒绝；版本号 ≤ 当前 → 「已是最新」；
   - 大小 0 或超过下一个 OTA 分区 → 拒绝；哈希必须 64 位十六进制；至少一个签名；
   - 下载地址必须 `https://`（`allow_http` 设备上固定为 false，只供主机测试）。
5. `kota_verify`：先用正式公钥验所有 `rsa-pss-3072` 签名，再用开发公钥验 `ecdsa-p256`。结果 1 = 正式、2 = 开发（界面与 `/ota/check` 结果 `signedBy` 标出），0 = 拒绝。
6. 用户在设备上点「下载并安装」，或 App `POST /ota/install` 后**在机身确认**。
7. 下载：手动跟随跳转（最多 5 跳），**每一跳都必须仍是 https://**；`kota_dl_feed` 边收边算 SHA-256，超过清单大小立即停；`esp_ota_begin(OTA_WITH_SEQUENTIAL_WRITES)` 边写边擦。
8. `kota_dl_end`：长度与 SHA-256 都必须等于清单 → `esp_ota_end`（IDF 镜像格式与校验和）→ 新镜像应用描述里的版本必须等于清单 `version` → `esp_ota_set_boot_partition` → 重启。

## 4. 回滚

沿用 r4.1 的健康确认（`ota_health_decide`）：新版本以 `pending_verify` 启动，界面心跳正常 + 数据分区可读写才 `esp_ota_mark_app_valid_cancel_rollback()`；
界面 5 秒无响应 → 不确认并重启（引导程序回到旧版本）；数据分区不可用 → 不确认（下次复位回滚）；可选传感器缺失只降级。主机测试覆盖三种判定，**真机上的回滚未验证**。

## 5. 双公钥过渡方案

| 阶段 | 拉取通道（`/ota/check`、设备更新页） | App 直推（`/ota/begin…`，App 1.0.2 在用） |
|---|---|---|
| r4.1 及以前 | v1 清单，开发 ECDSA | v1，开发 ECDSA |
| **r4.2（本版）** | v2 清单；**正式 RSA-3072 或开发 ECDSA 任一通过即可**，界面标出「开发签名」 | 不变（v1，开发 ECDSA，机身确认） |
| **r4.3（本版，评估后定）** | **仍双认**（与 r4.2 相同，开发签名在界面标出）；「只认正式」做成编译开关 `CONFIG_KOBI_OTA_PULL_RELEASE_ONLY`（默认关），逻辑 `kota_key_policy()` 有主机测试 | 不变（v1，开发 ECDSA，机身确认）；`sigv:2` + RSA 字段推迟（App 1.0.2 仍在用 v1） |
| 之后 | 与 Secure Boot v2（RSA-3072，见 SECURITY-ROADMAP）同一把或同一信任链 | 同左 |

**r4.3 为什么没有关掉开发签名（评估结论）**：r4.2 计划 r4.3 拉取通道只认正式签名。评估后不在本版默认打开，原因：
1. 还没有任何一块板子真机跑过 r4.2/r4.3 的拉取 OTA（RSA 验签、HTTPS 跳转、回滚都未验证）。第一次上板调试时要反复发 r4.3.x 测试包，用开发密钥签最方便；若默认只认正式，每个测试包都得动用离线正式私钥，等于把正式私钥变成日常开发工具，反而增加泄露面。
2. 一旦把只认正式的固件刷进板子，再想用开发包调试拉取通道就只能 USB 刷回，「不擅自断开发通道」。
3. 关掉开发签名换来的收益有限：改更新源本来就要已配对令牌或机身操作，安装还要机身确认（风险第 1 条）。
**做法**：机制做好、测好，默认关。第一次真机验证完拉取 OTA 后，在 `sdkconfig.defaults` 加 `CONFIG_KOBI_OTA_PULL_RELEASE_ONLY=y` 出下一版即可收口（一行，不动分区）。打开后拒绝提示「开发签名的更新已拒绝（本固件只认正式签名）」。

为什么 r4.2 还认开发密钥：r4.2 是第一个带正式公钥的版本，开发板与测试流程仍需要开发签名；一刀切会让「r4.2 → r4.2.x 开发测试」无法进行。

**风险（如实列出）**
1. 开发私钥（`tools/ota_keys/dev_private.pem`，`.gitignore` 排除、从未入库）一旦泄露，r4.2 设备会接受任何用它签的拉取更新——前提是攻击者还能让设备访问到他的清单（改更新源需要已配对 App 令牌或机身操作）。r4.3 关闭开发密钥后消除。
2. App 直推通道 r4.2 仍只用开发密钥（为兼容 App 1.0.2），但需要已配对令牌 + 机身确认。
3. 防降级只是软件检查：`KOBI_SECURE_VERSION` 编译在固件里，没有写 eFuse（ESP-IDF 的 `secure_version` 防回滚需要 Secure Boot，路线图未开启）。USB 刷写任何版本始终可行。
4. 没有 Secure Boot / Flash 加密：能物理接触板子的人可以刷任意固件。OTA 签名只防网络侧。
5. 资源分区（字库）不在 OTA 范围：将来若字库要变，必须 USB 刷写或在 r4.3 设计 res 分区 OTA（含 A/B 或校验后切换）。
6. 正式私钥丢失 = 以后无法发布被 r4.2+ 设备接受的拉取更新（只能 USB）。务必离线备份（见 §7）。

## 6. 发布流程

```sh
# 0) 干净构建（IDF 5.5.6），确认版本号 = 要发布的版本（CMakeLists PROJECT_VER 与 kobi_r3.h KOBI_FW_VERSION 一致）
tools/build556.sh
# 1) 生成清单（在发布机上；私钥只在这里）
/workspace/kobi-sdk-556/tools/python_env/idf5.5_py3.12_env/bin/python tools/make_ota_release.py \
    --app /workspace/kobi-build-r42/kobi_os_fw.bin --version r4.3 \
    --url https://<更新源>/kobi_os_fw.bin \
    --key /path/to/release_private.pem \
    --res /workspace/kobi-build-r42/kobi-res.bin --res-url https://<更新源>/kobi-res.bin \
    --secure-version 1 --ptab kobi-pt-r42 --notes "…" -o kobi-ota.json
#    stderr 打印正式公钥指纹，必须是 5992bff3…68da
# 2) 上传 kobi_os_fw.bin 与 kobi-ota.json 到更新源（清单文件名固定 kobi-ota.json）
# 3) 用一块开发板：系统更新 › 重新检查 → 应显示「发现新版本 r4.3」且不带「开发签名」字样 → 安装 → 重启后 90 秒内确认
```

- 改分区表的版本（如 r4.1 → r4.2）**不能**发 OTA：换新的 `ptab` 值，旧设备核对不过，提示 USB 刷写。
- `secureVersion` 只在修复了「旧版本可被利用」的安全问题时 +1，同时改固件 `KOBI_SECURE_VERSION`。

## 7. 私钥保管

- 正式私钥（RSA-3072）只存在发布机 `/workspace/work/kobi-release-keys/release_private.pem`（权限 600），**不进仓库、不进产物、不进报告与日志**。出包与推送前跑密钥扫描（`make_dist.py` / 推送脚本检查 `PRIVATE KEY` 字样）。
- 建议皇上另做一份离线备份（加密 U 盘或密码管理器附件）；丢失后只能换新公钥并经 USB 刷写所有设备。

## 8. 测试

`sh tests/run_ota.sh`（也在 `tests/run_tests.sh` 末尾）：
- `test_ota`（46 项）：正式/开发/双签名通过；其它 RSA 密钥、无签名、签名被改、算法名冒充、签名后改 version/sha256/size/channel/ptab 均拒绝；真正式公钥不认测试密钥；RSA-2048 当正式密钥拒绝；
  旧版本 / 同版本 → 已是最新，secureVersion 低 → 拒绝；http/ftp 拒绝；分区表 ptab 不符拒绝、r4.2 布局识别、r4.1 布局与偏 4 KB 的 res 识别为 unknown；板型、超大、v1 清单、坏 JSON；
  流式哈希（变长分块）通过、翻 1 位不符、超长立即拒绝、短 1 字节中断、哈希格式错误；回滚判定三种；正式公钥指纹 = `5992bff3…68da`。夹具（一次性测试密钥）每次运行新生成。
- `test_kres`（21 项）：见 `tests/test_kres.c` 头注释。
