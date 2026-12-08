# Kobi OS r4 · 语音对话（voice 分支）

状态：WIP，**未真机验证，未和真实 DashScope / DeepSeek 联调**。只在主机单元测试、模拟器和本地 mock 服务器里验证过。

## 方案（用户 2026-12-07 15:56–16:01 确认）

- 保留整个 Kobi OS（界面、桌宠、设置、数据都不动），只把语音对话能力加进来。
- 不接小智服务端。设备用用户自己的 Key 直连：
  - 三段式（默认）：通义 Paraformer 实时识别（WebSocket）→ 默认模型对话（OpenAI 兼容 `chat/completions` 流式，带 tools；DeepSeek / Qwen 在「设置 › AI 服务 › 默认模型」切换，不擅自自动切换）→ 通义 CosyVoice 流式合成（WebSocket），边收边播。
  - 实时（可选）：Qwen-Omni Realtime（WebSocket，Manual 轮次 + function calling）。
  - 百炼 DashScope Key 取自「模型与 API」里的通义千问服务商（preset=qwen 或地址含 dashscope / maas.aliyuncs）；DeepSeek 没有语音接口。
- 唤醒：ESP-SR WakeNet9s「你好小智」（ESP32-C5 只有无 AFE 版本：半双工，Kobi 说话时不能用语音打断）。默认关闭。模型 `model/srmodels.bin` 约 123 KiB，嵌进 app 镜像，**不改分区表**。
- 小智 AI（78/xiaozhi-esp32，MIT）只借鉴唤醒、录放音和对话状态机的思路，未复制源码，署名见 `components/kobi_voice/NOTICE.md`。

## 交互

- AI 页：
  - **按住麦克风** = 按住说话（流式识别，松开发送，上滑取消）。
  - 唤醒词命中 = 免提开始一轮（本地 VAD 判断说完）。「连续对话」开启时说完自动再听一轮，6 秒没说话回到空闲。
  - **打断**：语音会话进行中点屏幕（左侧 Kobi 区域或右侧文字区）、按住麦克风或短按 BOOT 键。
  - AI 页 Kobi 不接受触摸互动（设计总纲 2.2 / 第 12 节）：r4 WIP 里「点 Kobi 开始说话」已去掉，点屏只用于打断，Kobi 不做触摸反应。
  - BOOT 短按：语音会话中 = 打断；其他时候仍是熄屏 / 亮屏（不改原规则）。
  - 左下状态：聆听中 / 思考中 / 说话中 / 错误；AI 已配置但语音没配好时只显示「语音对话 · 未配置」。
  - 出错时只显示「未配置」或「错误 · 一句原因」，绝不编造回复。
- 设置 › AI 服务 › 语音服务 › 语音对话（第 3 张卡在首屏之下，上滑可见）：模式（三段式 / 实时）、百炼 Key（已配置 / 未配置 → 跳「模型与 API」）、语音识别、对话模型（→ 跳「默认模型」）、语音合成、音色；实时模式下是实时模型与实时音色；唤醒词开关、连续对话开关、测试按钮。
- 9 种界面语言（kv_i18n.c）。

## 凭据

Key 只在内存里拼进请求头，用完即清（`cfg_wipe`）；任何日志、事件、错误文本都不含 Key（主机测试与模拟器联调都检查）。Key 不进 git、不进备份导出。

## 测试与联调

- 主机：`sh tests/run_tests.sh`（test_core、r3 回归、test_voice；test_voice 会自动起 `tests/mock_voice_server.py`）。
- mock 服务器回放的事件结构按阿里云百炼、DeepSeek 官方文档示例编写，同时校验客户端请求（缺字段、未掩码、缺鉴权头），违规写 VIOLATION，测试断言为 0。
- 模拟器联调：`KV_SIM_MOCK=1 build-sim/kobi_sim <脚本> <输出目录>`，脚本命令 `vmock <端口> <场景Key>`、`vmic`、`vstart`、`vwait <ICLTSE> <毫秒>`、`vdump`、`vlogchk`；此时语音模块用 `tests/kv_port_posix.c` 的真线程 + TCP 连本地 mock，UI 投递走加锁队列。
- 截图注入：`vev <事件类型> <状态>`（不联网，只给界面截图用）。

## 待真机 / 待用户

- ES8311 录放音、唤醒率、半双工切换、PSRAM 下 TLS + WebSocket 的内存峰值。
- 和真实 DashScope、DeepSeek、Qwen-Omni 联调（需要用户的 Key）。
- 音色与模型 ID 按 2026-12 文档列出，上线前用真 Key 再核对一次。
