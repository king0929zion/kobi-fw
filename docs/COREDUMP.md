# Kobi OS 崩溃转储（coredump）：上交、脱敏与解析

> 适用固件：r4.3 起（协议 1.3）。设计见 `docs/DESIGN-r4.3.md` §6，协议见 `protocol/CHANGES-r4.3.md` §7。
> **真机未验证**：以下流程在主机测试与模拟器里走通（含 CRC 重算），第一次真实崩溃时请按本文逐步核对。

## 1. 设备上发生了什么

1. 崩溃（panic / 看门狗 / 断言）时，ESP-IDF 把转储写进 `coredump` 分区（0x12000 起，56 KiB），然后重启。
   - 格式：ELF（`CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF`），最多 16 个任务（`MAX_TASKS_NUM=16`），**只有任务栈与 TCB，不含 PSRAM 堆**。
   - 校验：CRC32（`CONFIG_ESP_COREDUMP_CHECKSUM_CRC32`，与 r4.2 相同）。为什么不用 SHA-256 见 DESIGN §6.1。
   - 写不下（任务太多 / 栈太深）时 IDF 放弃写入，下次开机 `state = "overflow"`，只能看摘要。
2. 开机后设备读分区：
   - `state`：`none` 无转储 / `ok` 完整且 CRC 正确 / `overflow` 写不下 / `corrupt` CRC 不对或读失败。
   - 摘要（`esp_core_dump_get_summary`）：崩溃任务名、PC、`mcause` 原因、RA（RISC-V 设备端没有完整回溯，`backtrace` 只有 PC 与 RA 两项）、`mtval`、崩溃固件的 ELF SHA-256 前 16 字节（`elfSha256`），以及崩溃的是否就是当前版本（`fw`：当前版本号或 `unknown`）。
   - 摘要**不含任何内存内容**。
3. App 拉事件（`GET /api/v1/events` 或 WebSocket）时，设备推一次 `coredump.available {state, at, fw, size}`；每次开机 / 每次擦除后最多一次。
4. 「设置 › 关于 › 启动与诊断 › 导出到 SD」导出的也是同一份脱敏文件（r4.3 起导出后不再自动擦除）。

## 2. App 上交流程（协议 1.3，需要配对令牌）

```
GET    /api/v1/coredump        → 摘要（1.3 客户端：state/size/at/fw/elfSha256/summary；旧客户端只有 present/reason）
GET    /api/v1/coredump/file   → 脱敏后的转储文件（二进制）
DELETE /api/v1/coredump        → 204，擦除分区（上传成功后再调）
```

`/coredump/file` 的响应头：

| 头 | 含义 |
|---|---|
| `X-Kobi-Sha256` | 下载文件（脱敏后）整份的 SHA-256。App 上传后用它核对完整性 |
| `X-Kobi-Redacted` | 覆盖了几处秘密 |
| `X-Kobi-Elf-Sha256` | 崩溃固件 ELF 的 SHA-256 前 16 字节（hex），用来找对应版本的 `kobi_os_fw.elf` |
| `X-Kobi-Format` | `idf-raw-crc32`（正常）/ `idf-raw-badcrc`（分区里的 CRC 本来就不对，设备未重算）/ `elf`（不是闪存布局，按裸 ELF 处理） |
| `Content-Disposition` | `attachment; filename="kobi-coredump-r4.3-<时间>.elf"`（扩展名沿用 D1 的 `.elf`，内容实际是闪存原样，见下） |

`state = overflow / corrupt` 时 `/coredump/file` 返回 `409 corrupt`（摘要仍可读）；没有转储返回 `404 not_found`。

## 3. 文件格式与脱敏

下载的是 **ESP-IDF 闪存转储原样**，不是裸 ELF：

```
[0..24)          core_dump_header_t：data_len(=文件总长) / version / tasks_num / tcb_sz / mem_segs_num / chip_rev（各 4 字节，小端）
[24..len-4)      ELF core 文件（以 7F 45 4C 46 开头）
[len-4..len)     CRC32（小端），覆盖前面的头 + ELF；算法同 zlib crc32 / esp_rom_crc32_le(0, …)
```

脱敏（`kcrash_redact_image`，`components/kobi_core/src/kr43.c`）：

1. 只在 ELF 区内查找、覆盖，**不碰 24 字节头和最后 4 字节校验字**。
2. 覆盖对象（`kapi_dev.c` 的 `secrets()` 实际提供的，长度 ≥ 6 才查，避免误伤）：全部 LLM 供应商 Key、语音（ASR / TTS）Key、当前连接的 Wi-Fi 密码、手机配网热点密码；以及 ASCII 片段 `Bearer ` / `Authorization:` / `x-api-key:` / `api-key=` 之后到行尾。覆盖成 `*`。
   - 配对令牌：设备只存令牌的哈希，不存明文；明文只会以 `Authorization: Bearer …` 头的形式短暂出现在栈上，由上面的头规则覆盖。
   - **没有覆盖**（如实说明）：其他已保存但当前未连接的 Wi-Fi 网络的密码（ESP-IDF 只在连接时把当前网络密码读进内存，其余在 NVS 里，不会出现在栈上）；配对会话密钥（32 字节二进制，无法按字串识别）；OTA 更新源 URL（不含秘密，r4.2 起只接受公开 https 地址）。DESIGN §6.3 / CHANGES §7 草案里写的「令牌、会话密钥」以本条为准。
3. 覆盖后**重算 CRC32 写回**。这一步是必须的：`esp-coredump` 解析前会核对 CRC（`Invalid core dump CRC …`），不重算就打不开。
4. 原 CRC 就不对的转储：照样脱敏，但不重算（不替坏数据「洗白」），`X-Kobi-Format: idf-raw-badcrc`。这种文件 `esp-coredump` 会拒绝，只能看摘要。
5. 脱敏在 PSRAM 副本上进行，分区里的原始转储不动；擦除只能由 `DELETE /coredump` 触发。

被覆盖的内存在解析结果里显示为 `*`（0x2A）。栈上的局部变量若恰好是秘密，会看到一串 `*`，这是预期行为。

## 4. 解析（开发机）

需要：ESP-IDF 5.5.6 环境（`. /workspace/kobi-sdk-556/env.sh`，自带 `esp-coredump` 与 `riscv32-esp-elf-gdb`），以及**与崩溃固件同一次构建**的 `kobi_os_fw.elf`（每个 Release 都附带，SHA256SUMS 里有它的哈希）。

### 4.1 先确认 ELF 对得上

```sh
sha256sum kobi_os_fw.elf | cut -c1-32     # 应等于摘要的 elfSha256 / 响应头 X-Kobi-Elf-Sha256
```

对不上就别用它解析（符号会全错），只能看摘要地址（§4.4）。

### 4.2 看崩溃现场

```sh
esp-coredump info_corefile --core kobi-coredump-r4.3-XXXX.elf --core-format raw kobi_os_fw.elf
```

注意 **`--core-format raw`**（文件是闪存原样，带 24 字节头和 CRC）。D1 草案写的 `elf` 不对，会报格式错误。
若一定要用 `--core-format elf`，先剥掉头和校验字：`dd if=dump.elf of=core.elf bs=1 skip=24 count=$(( $(stat -c%s dump.elf) - 28 ))`。

输出包括：崩溃任务、寄存器、每个任务的回溯（主机端用 ELF 的调试信息展开，比设备摘要完整）。

### 4.3 进 GDB

```sh
esp-coredump dbg_corefile --core kobi-coredump-r4.3-XXXX.elf --core-format raw kobi_os_fw.elf
(gdb) info threads
(gdb) thread 3
(gdb) bt
```

### 4.4 只有摘要时

```sh
riscv32-esp-elf-addr2line -pfiaC -e kobi_os_fw.elf 0x4200abcd 0x42001234
```

地址取摘要里的 `pc` 与 `backtrace`（PC、RA）。`cause` 是 `mcause` 的文字（如 `Load access fault`），`mtval` 是出错的访存地址或指令。

### 4.5 常见原因速查

| `cause` | 常见于 |
|---|---|
| `Load access fault` / `Store access fault`，`mtval` 很小（< 0x1000） | 空指针解引用 |
| `Illegal instruction` | 栈被踩坏后跳到了数据区；或函数指针为垃圾值 |
| `Instruction access fault` | 回调指针指向已释放的内存 |
| 任务名 `IDLE` + 看门狗 | 某任务长时间占用 CPU（没有让出），看其他任务的回溯 |

## 5. 隐私说明

- 转储只有栈与 TCB，不含 PSRAM 里的聊天记录、便签等大块数据；但栈上可能短暂有用户正在输入或 AI 正在回复的文字片段。
- 已知秘密全部覆盖；未知格式的敏感内容（例如用户在便签里写的密码）无法识别，**请只把转储上传到你自己控制的地方**。
- 摘要接口永不返回内存内容。

## 6. 测试覆盖

- `tests/test_r43.c`：`kcrash_redact` 各种边界、`kcrash_redact_image` 闪存布局（CRC 重算正确、头和 ELF 魔数不动、原 CRC 坏时不洗白、裸 ELF 整块脱敏）、摘要 JSON。
- `tests/test_r43_api.c`：`/coredump` 新旧客户端视图、`/coredump/file` 脱敏与响应头、闪存布局下载件 CRC 有效、`409 corrupt`、擦除、`coredump.available` 只推一次 / 擦除后再推。
- 未真机验证：真实 panic 写入、`esp_core_dump_get_summary` 在 C5 上的字段、`esp-coredump` 对真实文件的解析。
