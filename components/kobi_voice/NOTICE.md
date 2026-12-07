# kobi_voice 第三方署名

## 小智 AI（xiaozhi-esp32）

- 项目：https://github.com/78/xiaozhi-esp32 （参考提交 64fce18）
- 许可：MIT License
- 借鉴范围（只借鉴思路，未复制源码）：
  - 对话状态机的划分：空闲 → 连接中 → 聆听 → 思考 → 说话 → 错误，以及「说完自动再听一轮」的连续对话
  - 录音 / 播放分离、边收边播的流式播放缓冲思路
  - ESP32-C5 上用 ESP-SR WakeNet（无 AFE）做「你好小智」唤醒、半双工、点屏或按键打断
- 未借鉴：小智服务端协议与 OTA/激活流程。Kobi 不连接小智服务端，设备用用户自己的 Key 直连通义（DashScope）与 OpenAI 兼容对话服务。
- `components/kobi_voice` 下的全部 C 代码是 Kobi OS 重新编写的实现。

小智 AI 的许可原文如下：

```
MIT License

Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd.
Copyright (c) 2025 Project Contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## ESP-SR（WakeNet 唤醒模型）

- `model/srmodels.bin` 由 espressif/esp-sr 2.6.2 的 `pack_model.py` 打包（wn9s_nihaoxiaozhi），通过组件管理器依赖引入。
- ESP-SR 使用 ESPRESSIF MIT License，模型和库只能用在乐鑫芯片上，详见 esp-sr 仓库的 LICENSE。
