/* 语音对话相关界面文案：9 语种（简体中文、繁體中文、English、日本語、한국어、Español、Français、Deutsch、Русский）。
 * 顺序与 kv_str_id_t 一致；lang 越界回退简体中文。 */
#include "kobi_voice.h"

const char *const KV_LANG_NAMES[KV_LANG_N] = {"简体中文", "繁體中文", "English", "日本語", "한국어", "Español", "Français", "Deutsch", "Русский"};

static const char *const S[KV_LANG_N][KS__N] = {
/* 简体中文 */ {
 "语音对话", "模式", "三段式", "实时", "语音识别", "语音合成", "音色", "对话模型", "实时模型", "实时音色",
 "唤醒词", "开启后说「你好小智」唤醒；Kobi 说话时只能点屏或按键打断", "播放测试", "测试中…", "正常", "未配置", "错误", "百炼 Key", "已配置", "服务地址",
 "聆听中", "思考中", "说话中", "点 Kobi 说话", "点 Kobi 停止", "没听清，请再说一次", "半双工：说话时不能语音打断", "连续对话",
 "跟随默认服务商", "固件未带唤醒模型"},
/* 繁體中文 */ {
 "語音對話", "模式", "三段式", "即時", "語音辨識", "語音合成", "音色", "對話模型", "即時模型", "即時音色",
 "喚醒詞", "開啟後說「你好小智」喚醒；Kobi 說話時只能點螢幕或按鍵打斷", "播放測試", "測試中…", "正常", "未設定", "錯誤", "百煉 Key", "已設定", "服務位址",
 "聆聽中", "思考中", "說話中", "點 Kobi 說話", "點 Kobi 停止", "沒聽清楚，請再說一次", "半雙工：說話時不能語音打斷", "連續對話",
 "跟隨預設服務商", "韌體未帶喚醒模型"},
/* English */ {
 "Voice chat", "Mode", "Pipeline", "Realtime", "Speech to text", "Text to speech", "Voice", "Chat model", "Realtime model", "Realtime voice",
 "Wake word", "Say \"Ni hao Xiao Zhi\" to wake; while Kobi talks, tap or press a key to interrupt", "Test playback", "Testing…", "OK", "Not set", "Error", "DashScope key", "Set", "Endpoint",
 "Listening", "Thinking", "Speaking", "Tap Kobi to talk", "Tap Kobi to stop", "Didn't catch that, try again", "Half duplex: no voice barge-in", "Keep listening",
 "Follow default provider", "No wake model in firmware"},
/* 日本語 */ {
 "音声会話", "モード", "3段階", "リアルタイム", "音声認識", "音声合成", "声", "会話モデル", "リアルタイムモデル", "リアルタイムの声",
 "ウェイクワード", "「你好小智」で起動。Kobi が話している間はタップかボタンで中断", "再生テスト", "テスト中…", "正常", "未設定", "エラー", "DashScope キー", "設定済み", "接続先",
 "聞いています", "考え中", "話しています", "Kobi をタップして話す", "Kobi をタップして停止", "聞き取れませんでした", "半二重：音声で割り込めません", "続けて会話",
 "既定のサービスに従う", "ウェイクモデルなし"},
/* 한국어 */ {
 "음성 대화", "모드", "3단계", "실시간", "음성 인식", "음성 합성", "음색", "대화 모델", "실시간 모델", "실시간 음색",
 "호출어", "「你好小智」라고 말하면 깨어남; Kobi가 말할 때는 탭이나 버튼으로만 중단", "재생 테스트", "테스트 중…", "정상", "미설정", "오류", "DashScope 키", "설정됨", "주소",
 "듣는 중", "생각 중", "말하는 중", "Kobi를 탭하여 말하기", "Kobi를 탭하여 중지", "잘 못 들었어요", "반이중: 음성으로 끼어들 수 없음", "연속 대화",
 "기본 서비스 따름", "호출어 모델 없음"},
/* Español */ {
 "Chat de voz", "Modo", "En 3 pasos", "Tiempo real", "Voz a texto", "Texto a voz", "Voz", "Modelo de chat", "Modelo en tiempo real", "Voz en tiempo real",
 "Palabra de activación", "Di \"Ni hao Xiao Zhi\" para activar; mientras Kobi habla, toca o pulsa para interrumpir", "Probar audio", "Probando…", "Correcto", "Sin configurar", "Error", "Clave DashScope", "Configurada", "Servidor",
 "Escuchando", "Pensando", "Hablando", "Toca a Kobi para hablar", "Toca a Kobi para parar", "No te entendí, repite", "Semidúplex: sin interrupción por voz", "Seguir escuchando",
 "Usar proveedor predeterminado", "Sin modelo de activación"},
/* Français */ {
 "Chat vocal", "Mode", "En 3 étapes", "Temps réel", "Reconnaissance", "Synthèse vocale", "Voix", "Modèle de chat", "Modèle temps réel", "Voix temps réel",
 "Mot d'éveil", "Dites « Ni hao Xiao Zhi » pour réveiller ; quand Kobi parle, touchez ou appuyez pour interrompre", "Tester la lecture", "Test…", "OK", "Non configuré", "Erreur", "Clé DashScope", "Configurée", "Serveur",
 "Écoute", "Réflexion", "Parle", "Touchez Kobi pour parler", "Touchez Kobi pour arrêter", "Je n'ai pas compris", "Semi-duplex : pas d'interruption vocale", "Écoute continue",
 "Fournisseur par défaut", "Pas de modèle d'éveil"},
/* Deutsch */ {
 "Sprachchat", "Modus", "3-stufig", "Echtzeit", "Spracherkennung", "Sprachausgabe", "Stimme", "Chatmodell", "Echtzeitmodell", "Echtzeitstimme",
 "Aktivierungswort", "„Ni hao Xiao Zhi“ zum Aufwecken; spricht Kobi, nur per Tippen oder Taste unterbrechen", "Wiedergabetest", "Teste…", "OK", "Nicht eingerichtet", "Fehler", "DashScope-Schlüssel", "Eingerichtet", "Server",
 "Hört zu", "Denkt nach", "Spricht", "Kobi antippen zum Sprechen", "Kobi antippen zum Stoppen", "Nicht verstanden", "Halbduplex: keine Sprachunterbrechung", "Weiter zuhören",
 "Standardanbieter", "Kein Weckmodell"},
/* Русский */ {
 "Голосовой чат", "Режим", "3 этапа", "Реальное время", "Распознавание", "Синтез речи", "Голос", "Модель чата", "Модель реального времени", "Голос реального времени",
 "Слово активации", "Скажите «Ni hao Xiao Zhi»; пока Kobi говорит, прервать можно только касанием или кнопкой", "Проверить звук", "Проверка…", "Норма", "Не настроено", "Ошибка", "Ключ DashScope", "Задан", "Сервер",
 "Слушаю", "Думаю", "Говорю", "Коснитесь Kobi, чтобы говорить", "Коснитесь Kobi, чтобы остановить", "Не расслышал", "Полудуплекс: голосом не прервать", "Слушать дальше",
 "Провайдер по умолчанию", "Нет модели активации"},
};

const char *kv_str(kv_str_id_t id, int lang)
{
    if (id < 0 || id >= KS__N) return "";
    if (lang < 0 || lang >= KV_LANG_N) lang = 0;
    const char *s = S[lang][id];
    return s ? s : S[0][id];
}
