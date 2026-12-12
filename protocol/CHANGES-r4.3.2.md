# r4.3.2 · 协议 1.3

- App 1.1.2 发送 X-Kobi-Proto 1.3。GET /api/v1/config 返回 settings、providers、voice、wifi、time、weather，支持按 rev 校对。settings 与 GET /api/v1/settings 的 settings 同形，providers 与 GET /api/v1/providers 同形。
- GET /api/v1/voice/status 和 voice.ready 统一就绪判断。语音服务商选择以 NVS 为准，speech.json 保留镜像。DashScope 模型、音色沿用设置枚举，写入后重新应用。
- GET 和 POST /api/v1/time 支持对时，发送 time.changed。时区分钟偏移先更新再保存。设备端保存差异时以最新协议写入为基线，避免调回旧值后重启反弹。
- 天气搜索区分请求错误、网络失败和无结果。OTA 直推只校验推送需要的元数据与签名，拉取继续校验地址。
- Android 1.1.2 源码 c78bfea 的 SettingsSync.PATHS 有 82 个通用映射。另有城市、AI 服务商、ASR/TTS 服务商走单独流程，身体形状按契约在设备调节，天气源与数字表盘各只有一个可选值。未修改 APK。
