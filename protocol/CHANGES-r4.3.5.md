# Kobi OS r4.3.5

适用微雪 ESP32-C5-Touch-LCD-2.8，32 MB Flash / 8 MB PSRAM，配套 Android 1.1.3。升级前先导出重要数据，保持供电。

- 天气城市支持离线中文、拼音、行政区组合和同名区县区分。未命中时再联网检索。离线选择城市仍需联网刷新天气。内置地名经简化、拼音索引及坐标舍入，来自 [GeoNames](https://download.geonames.org/export/dump/CN.zip)，采用 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)，并非实时行政区划。
- 拖动桌宠时可连续改向，松手按最后方向进入，拖回中心取消。进入距离 54 像素。
- 识别、合成固定 DeepSeek，保留对话模型选择。旧语音服务的密钥不会转给 DeepSeek。请设置 DeepSeek 语音密钥，或沿用官方端点的 DeepSeek 对话密钥。保留「你好小智」，唤醒进入聊天自动开始聆听。
- 修正双声道 I²S 与单声道语音转换、功放开启和播放收尾。息屏维持 Wi-Fi，可能增加待机功耗。
- OTA 默认清单为 https://cdn.jsdelivr.net/gh/king0929zion/kobi-fw@ota/cdn.json 。旧软件可手动设置此地址，保留自定义源。使用安装包时请看 FLASHING.md，全量烧录会擦除数据。

已通过目标构建、主机及模拟器检查。尚未实机验证扬声器、麦克风、唤醒、息屏联网与 OTA 重启。
