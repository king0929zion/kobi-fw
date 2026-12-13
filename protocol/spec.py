"""Kobi 设备管理协议 v1 —— 设置字段的唯一定义（API.md 表格、openapi.json、mock_server.py 都从这里生成/读取）。
固件侧 components/kobi_core/src/kapi.c 的字段表与这里一一对应，tests/api_conformance.py 负责核对。"""

PROTO = 1

TZS = [  # id, 标准偏移（分钟）, POSIX TZ（固件用，含夏令时）
    ("Asia/Shanghai", 480, "CST-8"),
    ("Asia/Tokyo", 540, "JST-9"),
    ("Asia/Seoul", 540, "KST-9"),
    ("Asia/Bangkok", 420, "<+07>-7"),
    ("Asia/Kolkata", 330, "IST-5:30"),
    ("Europe/London", 0, "GMT0BST,M3.5.0/1,M10.5.0"),
    ("Europe/Paris", 60, "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("America/New_York", -300, "EST5EDT,M3.2.0,M11.1.0"),
    ("America/Los_Angeles", -480, "PST8PDT,M3.2.0,M11.1.0"),
    ("UTC", 0, "UTC0"),
]
AI_PRESETS = ["qwen", "deepseek", "custom", "openai", "moonshot"]
STT_MODELS = ["paraformer-realtime-v2"]
TTS_MODELS = ["cosyvoice-v3-flash"]
TTS_VOICES = ["longxiaochun_v3", "longanhuan_v3", "longhuhu_v3", "longanyun_v3", "longwan_v3", "longanlang_v3"]
RT_MODELS = ["qwen3.5-omni-flash-realtime", "qwen3.5-omni-plus-realtime"]
RT_VOICES = ["Tina", "Serena", "Momo", "Maia", "Raymond", "Evan"]
EXPRS = ["calm", "happy", "curious", "confused", "aggrieved", "surprised", "sleepy", "shy"]  # 八种基础表情
FWD_APPS = ["wechat", "qq", "sms", "phone", "dingtalk", "cal", "mail"]

# 字段：(键, 类型, 约束, 默认, 说明)
#   类型：bool | int | str | enum | time(HH:MM) | obj
#   约束：int → (min,max) 或 [允许值]；enum → [允许值]；str → 最大长度（字符）
S = {
 "device": [
  ("name", "str", (1, 12), "Kobi", "Kobi 的名字（设备桌面、AI 人设里用）"),
  ("uiLang", "enum", ["zh", "en"], "zh", "设备界面语言"),
  ("replyLang", "enum", ["zh", "en", "auto"], "zh", "AI 回复语言"),
  ("bt", "bool", None, False, "蓝牙开关"),
  ("btAutoReconnect", "bool", None, True, "开机后自动重连已配对设备"),
 ],
 "display": [
  ("brightness", "int", (8, 100), 100, "屏幕亮度 %（最低 8，防止全黑）"),
  ("volume", "int", (0, 100), 60, "音量 %"),
  ("theme", "enum", ["light", "dark"], "light", "深浅色，手动选择，不随昼夜自动切换（总纲 2.1）"),
  ("screenOffSec", "int", [30, 60, 120, 300, 0], 120, "闲置自动息屏秒数，0 = 从不"),
  ("wallpaper", "enum", ["solid", "grad", "art"], "solid", "桌面背景：纯色 / 渐变 / 最近一幅画板作品"),
  ("wallLift", "int", (0, 100), 30, "壁纸提亮 %（向背景色混合，只调背景，不加阴影）"),
  ("fontSize", "enum", ["s", "m", "l", "xl"], "m", "正文字号（便签、AI 对话正文）"),
  ("keepOnTimer", "bool", None, False, "计时器/番茄钟运行时保持亮屏"),
 ],
 "kobi": [
  ("personality", "enum", ["gentle", "lively", "quiet", "cheeky"], "lively", "性格：温柔 / 活泼 / 平静 / 调皮"),
  ("expression", "enum", ["calm", "happy", "curious", "sleepy", "shy"], "calm", "桌面默认表情"),
  ("animSpeed", "int", [75, 100, 125], 100, "动画速度 %"),
  ("idleLife", "bool", None, True, "待机小动作（眨眼、张望、游动）"),
  ("deco", "int", (0, 15), 0, "角色装饰，0 无，1..15 见 capabilities.labels 的 kobi.deco"),
  ("shape", "int", (0, 5), 0, "身体形状（设备本地设置，App 可不显示）"),
  ("sleepIdleMin", "int", [5, 10, 30, 0], 10, "桌面闲置多少分钟后 Kobi 打盹，0 = 从不"),
  ("nightSleep", "bool", None, False, "夜间休眠：时段内自动息屏（设备行为，不改变 Kobi 白天/夜晚的性格和活跃度）"),
  ("nightFrom", "time", None, "23:00", "夜间休眠开始"),
  ("nightTo", "time", None, "07:00", "夜间休眠结束（可跨零点）"),
 ],
 "clock": [
  ("face", "enum", ["digital"], "digital", "表盘。设备只有数字时钟（用户 12-06 决定）；以 capabilities.clockFaces 为准"),
  ("hourFormat", "enum", ["24", "12"], "24", "12/24 小时制"),
  ("showSeconds", "bool", None, False, "显示秒"),
  ("showDate", "bool", None, True, "显示日期"),
  ("showWeekday", "bool", None, True, "显示星期"),
  ("ntp", "bool", None, True, "联网自动校时（SNTP）；关掉后只用 RTC"),
  ("tz", "enum", [t[0] for t in TZS], "Asia/Shanghai", "时区（含夏令时规则）"),
  ("aod", "bool", None, False, "息屏时钟：息屏时显示低亮度时钟而不是全黑"),
 ],
 "ai": [
  ("provider", "enum", AI_PRESETS + [""], "", "默认对话服务商；\"\" = 未配置。只能选已保存的服务商"),
  ("persona", "str", (0, 800), "", "人设提示词，\"\" = 用内置人设"),
  ("ctxBudget", "int", [2000, 6000, 12000, 24000], 6000, "上下文预算（字）"),
  ("maxTokens", "int", [0, 256, 512, 1024], 0, "单次回复上限，0 = 不限"),
  ("useMemory", "bool", None, True, "对话时带上长期记忆（已保留的星星）"),
 ],
 "voice": [
  ("mode", "enum", ["pipeline", "realtime"], "pipeline", "三段式（识别→对话→合成）或实时模式（Qwen-Omni Realtime）"),
  ("sttModel", "enum", STT_MODELS, STT_MODELS[0], "语音识别模型（DashScope）"),
  ("ttsModel", "enum", TTS_MODELS, TTS_MODELS[0], "语音合成模型（DashScope）"),
  ("ttsVoice", "enum", TTS_VOICES, TTS_VOICES[0], "合成音色"),
  ("ttsSpeed", "int", (0, 100), 50, "语速：0 → 0.5 倍，50 → 1 倍，100 → 2 倍"),
  ("rtModel", "enum", RT_MODELS, RT_MODELS[0], "实时模式模型"),
  ("rtVoice", "enum", RT_VOICES, RT_VOICES[0], "实时模式音色"),
  ("wake", "bool", None, False, "唤醒词开关"),
  ("wakeWord", "enum", ["xiaozhi"], "xiaozhi", "唤醒词。ESP32-C5 只支持现成的「你好小智」（不能自定义 Kobi）"),
  ("continuous", "bool", None, True, "连续对话：回答完自动再听一轮，6 秒没说话回到空闲"),
 ],
 "memory": [
  ("autoExtract", "bool", None, True, "自动从对话里提炼星星（进入待审核）"),
  ("extractFreq", "enum", ["after_chat", "daily", "weekly"], "after_chat", "提炼频率"),
  ("daydreamFreq", "enum", ["off", "some", "often"], "some", "白日梦频率：关 / 偶尔（2~3 天最多 1 段）/ 经常（每天最多 1 段）"),
 ],
 "notify": [
  ("forward", "bool", None, True, "接收手机转发的通知"),
  ("forwardApps", "obj", FWD_APPS, {"wechat": True, "qq": False, "sms": True, "phone": True, "dingtalk": False, "cal": True, "mail": False}, "转发哪些应用（App 端过滤用，设备保存并同步）"),
  ("dnd", "bool", None, False, "勿扰（手动，控制中心同一开关）"),
  ("dndScheduled", "bool", None, False, "定时勿扰"),
  ("dndFrom", "time", None, "22:30", "定时勿扰开始"),
  ("dndTo", "time", None, "07:30", "定时勿扰结束（可跨零点）"),
  ("dndAllowAlarm", "bool", None, True, "勿扰时闹钟/计时/日程提醒仍响"),
 ],
 "sched": [
  ("remindLead", "int", [0, 5, 10, 15, 30, 60], 10, "新建日程打开提醒时的默认提前分钟"),
  ("remindWay", "enum", ["both", "face", "sound"], "both", "到点提醒方式：表情+提示音 / 只表情 / 只提示音"),
  ("phoneCal", "bool", None, False, "同步手机日历（由 App 读取手机日历后写入 /calendar，设备只保存开关）"),
 ],
 "weather": [
  ("source", "enum", ["openmeteo"], "openmeteo", "天气来源；以 capabilities.weatherSources 为准"),
  ("city", "obj", "city", {"name": "上海", "lat": 31.2222, "lon": 121.4581}, "城市（不自动定位）：name ≤ 24 字，lat -90..90，lon -180..180"),
  ("unit", "enum", ["c", "f"], "c", "温度单位"),
 ],
}

# 只在 App 本地保存、不进设备的设置（为了 11 组对齐，在 API.md 中列出）
APP_LOCAL = [
 ("数据", "autoBackup / backupFreq(daily|weekly)", "App 定时调用 /backup 拉取备份，备份文件存手机"),
 ("应用", "language(9 种) / appearance(system|light|dark) / usageStats / crashReport", "App 自身外观与语言"),
 ("固件", "autoCheck / channel(stable|beta)", "App 检查发布源，再走 /ota 推送"),
]

# r4.2 协议 v1.2（CHANGES-r4.2.md §6.1）：只对 X-Kobi-Proto: 1.2 客户端可见的新字段 / 新组；旧客户端看不到，PATCH 报 unknown_field
AI_PRESETS12 = ["zhipu", "doubao", "siliconflow", "openrouter", "anthropic", "gemini"]
S12 = {
 "device": [("perfStats", "bool", None, False, "性能统计调试开关（GET /info 的 perf）")],
 "ai": [("tools", "bool", None, True, "AI 工具总开关")],
 "voice": [("asrProvider", "enum", ["dashscope", "openai", "volc", "deepseek"], "deepseek", "语音识别供应商"),
           ("ttsProvider", "enum", ["dashscope", "openai", "volc", "deepseek"], "deepseek", "语音合成供应商")],
 "bubble": [("enabled", "bool", None, True, "桌面气泡总开关"),
            ("freq", "enum", ["low", "normal", "high"], "normal", "频率档（每小时 1/3/6，日上限 12/30/60）"),
            ("quietNight", "bool", None, True, "夜间时段不冒气泡"),
            ("srcSched", "bool", None, True, "来源：日程/闹钟软提示"), ("srcEnv", "bool", None, True, "来源：温湿度"),
            ("srcWeather", "bool", None, True, "来源：天气"), ("srcThought", "bool", None, True, "来源：AI 小念头"),
            ("srcApp", "bool", None, True, "来源：App 推送")],
 "env": [("offset", "dec1", (-5.0, 2.0), -1.5, "温度基础偏移 °C（步 0.1）"), ("alerts", "bool", None, True, "温湿度越界冒气泡")],
}

# r4.3 协议 v1.3（CHANGES-r4.3.md §2/§3/§4/§5/§6）：只对 X-Kobi-Proto: 1.3 客户端可见
S13 = {
 "power": [("dimAfterMin", "int", [0, 1, 2, 5, 10], 0, "无人触摸 N 分钟后暗屏（背光 = max(4%, 亮度×20%)），0 = 不暗屏；≥ display.screenOffSec 时直接息屏"),
           ("nightMode", "bool", None, False, "夜间模式：kobi.nightFrom–nightTo 时段闲置 60 秒后 Kobi 睡着、屏幕极暗（代替 nightSleep 的熄屏）"),
           ("nightLevel", "int", (1, 10), 3, "夜间背光 %"),
           ("nightWakeSec", "int", [15, 30, 60], 30, "夜间被触摸唤醒后，闲置多少秒回到极暗")],
 "kobi": [("callUser", "call", (0, 12), "", "Kobi 对用户的称呼，0..12 字，不得含换行、控制字符、{ }；\"\" = 不刻意称呼"),
          ("speechStyle", "enum", ["natural", "brief", "playful", "formal", "classical"], "natural", "说话风格：自然 / 简短 / 俏皮 / 正式 / 古风宫廷"),
          ("emoji", "bool", None, False, "回复里允许 emoji（设备只显示字库内符号）"),
          ("mood", "bool", None, True, "情绪状态机总开关；关 = r4.2 行为（默认表情 + 打盹）"),
          ("moodLevel", "enum", ["low", "normal", "high"], "normal", "情绪灵敏度；low 不出情绪气泡")],
 "bubble": [("srcMood", "bool", None, True, "来源：情绪（重逢问候、无聊、早安）")],
 "ai": [("autoSummary", "bool", None, True, "长对话自动摘要（需已配置 AI 且联网）"),
        ("memoryTopK", "int", (0, 12), 6, "每轮最多带入几颗相关星星")],
 "memory": [("saveChats", "bool", None, True, "保存对话记录（关掉后新对话不落盘）")],
}

def _lv(v12, v13=False):
    """可见级别：0 = 1.0/1.1，2 = 1.2，3 = 1.3。v12 也可以直接传级别整数（mock 用）"""
    if v13: return 3
    if v12 is True: return 2
    if not v12: return 0
    return int(v12)

def groups(v12=False, v13=False):
    lv = _lv(v12, v13); o = list(S)
    if lv >= 2: o += [g for g in S12 if g not in o]
    if lv >= 3: o += [g for g in S13 if g not in o]
    return o

def fields(group, v12=False, v13=False):
    lv = _lv(v12, v13)
    return S.get(group, []) + (S12.get(group, []) if lv >= 2 else []) + (S13.get(group, []) if lv >= 3 else [])

def default_settings(v12=False, v13=False):
    import copy
    return {g: {k: copy.deepcopy(d) for (k, t, c, d, _) in fields(g, v12, v13)} for g in groups(v12, v13)}

def field(group, key, v12=False, v13=False):
    for f in fields(group, v12, v13):
        if f[0] == key:
            if _lv(v12, v13) >= 2 and group == "ai" and key == "provider":
                return (f[0], f[1], AI_PRESETS + [""] + AI_PRESETS12, f[3], f[4])
            return f
    return None

TIME_RE = r"^([01]\d|2[0-3]):[0-5]\d$"

def check(group, key, v, v12=False, v13=False):
    """返回 (ok, 规范化值, 错误说明)。与固件 kapi.c 的 kf_check 一致。"""
    import re
    f = field(group, key, v12, v13)
    if not f:
        return False, None, "unknown_field"
    _, t, c, d, _ = f
    if t == "bool":
        return (isinstance(v, bool), v, "需要 true/false")
    if t == "int":
        if isinstance(v, bool) or not isinstance(v, int):
            return False, None, "需要整数"
        if isinstance(c, tuple):
            return (c[0] <= v <= c[1], v, f"范围 {c[0]}..{c[1]}")
        return (v in c, v, f"只能是 {c}")
    if t == "enum":
        return (isinstance(v, str) and v in c, v, f"只能是 {c}")
    if t == "dec1":   # r4.2：一位小数（固件存 0.1 单位整数）
        if isinstance(v, bool) or not isinstance(v, (int, float)):
            return False, None, "需要数字"
        d = v * 10; r = round(d)
        return (c[0] * 10 - 1e-6 <= d <= c[1] * 10 + 1e-6 and abs(d - r) <= 1e-6, r / 10, f"范围 {c[0]}..{c[1]}，步 0.1")
    if t == "str":
        if not isinstance(v, str):
            return False, None, "需要字符串"
        v2 = v.strip()
        return (c[0] <= len(v2) <= c[1] and "\n" not in v2 if key == "name" else c[0] <= len(v2) <= c[1], v2, f"长度 {c[0]}..{c[1]}")
    if t == "call":   # r4.3 称呼：去首尾空格/制表/全角空格，0..12 码点，不含控制字符、{ }、U+2028/2029、C1（与 kpersona_call_valid 一致）
        if not isinstance(v, str):
            return False, None, "需要字符串"
        v2 = v.strip(" \t\u3000")
        bad = any(ord(ch) < 0x20 or ord(ch) == 0x7F or ch in "{}" or ch in "\u2028\u2029" or 0x80 <= ord(ch) < 0xA0 for ch in v2)
        return (not bad and c[0] <= len(v2) <= c[1], v2, "称呼 0..12 字，不能有换行、控制字符或花括号")
    if t == "time":
        return (isinstance(v, str) and re.match(TIME_RE, v) is not None, v, "格式 HH:MM")
    if t == "obj" and c == "city":
        try:
            n, la, lo = v["name"], float(v["lat"]), float(v["lon"])
            ok = isinstance(n, str) and 1 <= len(n.strip()) <= 24 and -90 <= la <= 90 and -180 <= lo <= 180 and set(v) <= {"name", "lat", "lon"}
            return ok, {"name": n.strip(), "lat": round(la, 4), "lon": round(lo, 4)}, "name 1..24 字，lat/lon 范围"
        except Exception:
            return False, None, "需要 {name,lat,lon}"
    if t == "obj":
        if not isinstance(v, dict) or not set(v) <= set(c) or not all(isinstance(x, bool) for x in v.values()):
            return False, None, f"键只能是 {c}，值为 true/false"
        return True, v, ""
    return False, None, "?"

# 集合的限制（固件同值）
LIMITS = {"alarms": 16, "notes": 64, "calendar": 64, "stars": 200, "dreams": 60, "bodyMax": 524288, "chunkMax": 65536,
          "noteText": 2000, "alarmLabel": 20, "starSummary": 80, "eventTitle": 40, "clients": 4, "eventsBuffer": 64}

# App 原型里出现过、但本设备不支持的取值：提交时返回 400 unsupported（而不是 bad_value），App 据此隐藏选项
KNOWN_UNSUPPORTED = {
    "display.theme": ["auto"],          # 总纲 2.1：深浅色手动选择
    "clock.face": ["analog"],           # 用户 12-06：设备时钟只保留数字时钟
    "weather.source": ["qweather"],     # 和风需要另配 Key，固件未接
    "voice.wakeWord": ["hi", "hey", "kk"],  # C5 不能自定义唤醒词
}

DECOS = ["无", "消防帽", "辣椒", "竹蜻蜓", "牛仔帽", "小黄鸭", "水花", "铅笔", "小白猫", "围巾", "圣诞帽", "冬青夹", "铃铛围巾", "小巫帽", "南瓜胸针", "蝙蝠发夹"]
