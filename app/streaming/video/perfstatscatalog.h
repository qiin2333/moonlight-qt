#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlEngine>
#include "settings/streamingpreferences.h"
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <vector>

// 性能统计条的字段目录：字段顺序、各语言默认名称与说明。
// 用户在设置页里的覆盖值存于偏好 JSON（perfStatsNames），这里只提供默认值
// 和解析工具。字段顺序与现有性能覆盖层（stringifyVideoStats）的取数一致。
namespace PerfStatsCatalog {

struct LocalNames
{
    const char* lang;
    const char* full;
    const char* shortName;
};

// Descriptions follow the language order of the corresponding LocalNames table.
struct MetricDef
{
    const char* id;
    const LocalNames* names;
    int nameCount;
    const char* const* descriptions;
    int descriptionCount;
};

// 设置与统计条共享默认顺序，用户保存的顺序优先。
constexpr const char* kMetricIds[] = { "spec",      "codec",     "enhance",  "rx",
                                       "decodeFps", "renderFps", "rtt",      "loss",
                                       "bitrate",   "hostMs",    "decodeMs", "renderMs" };
constexpr int kMetricCount = 12;

// clang-format off
constexpr LocalNames kRxNames[] = {
    {"en", "Received FPS", "Receive"}, {"bg", "Получени FPS", "Получено"},
    {"ckb", "FPS وەرگیراوە", "وەرگیراوە"}, {"cs", "Přijaté FPS", "Přijato"},
    {"de", "Empfangene FPS", "Empfang"}, {"el", "Ληφθέντα FPS", "Λήψη"},
    {"eo", "Ricevitaj FPS", "Ricevo"}, {"es", "FPS recibidos", "Recibido"},
    {"et", "Vastuvõetud FPS", "Vastu"}, {"fr", "FPS reçus", "Reçus"},
    {"he", "FPS שהתקבלו", "קבלה"}, {"hi", "प्राप्त FPS", "प्राप्त"},
    {"hu", "Fogadott FPS", "Fogadás"}, {"it", "FPS ricevuti", "Ricezione"},
    {"ja", "受信FPS", "受信"}, {"ko", "수신 FPS", "수신"},
    {"lt", "Gauti FPS", "Gauta"}, {"nb-NO", "Mottatte FPS", "Mottatt"},
    {"nl", "Ontvangen FPS", "Ontvangen"}, {"pl", "Odebrane FPS", "Odebrane"},
    {"pt", "FPS recebidos", "Recebidos"}, {"pt-BR", "FPS recebidos", "Recebidos"},
    {"ru", "Получено FPS", "Приём"}, {"sv", "Mottagna FPS", "Mottagna"},
    {"ta", "பெறப்பட்ட FPS", "பெறப்பட்டது"}, {"th", "FPS ที่รับ", "รับ"},
    {"tr", "Alınan FPS", "Alım"}, {"uk", "Отримано FPS", "Приймання"},
    {"vi", "FPS đã nhận", "Nhận"}, {"zh-CN", "接收帧率", "接收"},
    {"zh-TW", "接收影格率", "接收"},
};
constexpr LocalNames kRttNames[] = {
    {"en", "Round-trip time", "RTT"}, {"bg", "Мрежово закъснение", "Закъснение"},
    {"ckb", "دواخستنی تۆڕ", "دواخستن"}, {"cs", "Síťová latence", "Latence"},
    {"de", "Netzwerklatenz", "Latenz"}, {"el", "Καθυστέρηση δικτύου", "Καθυστέρηση"},
    {"eo", "Retra prokrasto", "Prokrasto"}, {"es", "Latencia de red", "Latencia"},
    {"et", "Võrgu latentsus", "Latentsus"}, {"fr", "Latence réseau", "Latence"},
    {"he", "השהיה ברשת", "השהיה"}, {"hi", "नेटवर्क लेटेंस", "लेटेंस"},
    {"hu", "Hálózati késleltetés", "Késleltetés"}, {"it", "Latenza di rete", "Latenza"},
    {"ja", "ネットワーク遅延", "遅延"}, {"ko", "네트워크 지연", "지연"},
    {"lt", "Tinklo vėlavimas", "Vėlavimas"}, {"nb-NO", "Nettverksforsinkelse", "Forsinkelse"},
    {"nl", "Netwerklatentie", "Latentie"}, {"pl", "Opóźnienie sieci", "Opóźnienie"},
    {"pt", "Latência da rede", "Latência"}, {"pt-BR", "Latência da rede", "Latência"},
    {"ru", "Задержка сети", "Задержка"}, {"sv", "Nätverksfördröjning", "Fördröjning"},
    {"ta", "நெட்வொர்க் தாமதம்", "தாமதம்"}, {"th", "ความหน่วงเครือข่าย", "หน่วง"},
    {"tr", "Ağ gecikmesi", "Gecikme"}, {"uk", "Затримка мережі", "Затримка"},
    {"vi", "Độ trễ mạng", "Trễ"}, {"zh-CN", "往返时延 (RTT)", "往返时延"},
    {"zh-TW", "網路延遲", "延遲"},
};
constexpr LocalNames kLossNames[] = {
    {"en", "Network frame loss", "Frame loss"}, {"bg", "Загуба на кадри", "Загуба"},
    {"ckb", "لەدەستدانی چوارچێوە", "لەدەستدان"}, {"cs", "Ztráta snímků", "Ztráta"},
    {"de", "Bildverlust", "Verlust"}, {"el", "Απώλεια καρέ", "Απώλεια"},
    {"eo", "Perdo de kadroj", "Perdo"}, {"es", "Pérdida de fotogramas", "Pérdida"},
    {"et", "Kaadri kadu", "Kadu"}, {"fr", "Perte d'images", "Perte"},
    {"he", "אובדן פריימים", "אובדן"}, {"hi", "फ़्रेम हानि", "हानि"},
    {"hu", "Képkidobás", "Kidobás"}, {"it", "Perdita di fotogrammi", "Perdita"},
    {"ja", "フレームロス", "ロス"}, {"ko", "프레임 손실", "손실"},
    {"lt", "Kadrų praradimas", "Praradimas"}, {"nb-NO", "Tapsrammer", "Tap"},
    {"nl", "Frameverlies", "Verlies"}, {"pl", "Utrata klatek", "Utrata"},
    {"pt", "Perda de fotogramas", "Perda"}, {"pt-BR", "Perda de quadros", "Perda"},
    {"ru", "Потеря кадров", "Потеря"}, {"sv", "Förlorade bildrutor", "Förlust"},
    {"ta", "இழப்பு", "இழப்பு"}, {"th", "เฟรมสูญหาย", "สูญหาย"},
    {"tr", "Kare kaybı", "Kayıp"}, {"uk", "Втрата кадрів", "Втрата"},
    {"vi", "Mất khung hình", "Mất"}, {"zh-CN", "网络丢帧率", "网络丢帧"},
    {"zh-TW", "丟影格比例", "丟格"},
};
constexpr LocalNames kBitrateNames[] = {
    {"en", "Video receive rate", "Rate"}, {"bg", "Скорост на предаване", "Скорост"},
    {"ckb", "ڕێژەی بیت ڕاستەوخۆ", "ڕێژەی بیت"}, {"cs", "Aktuální bitová rychlost", "Bitová rychlost"},
    {"de", "Aktuelle Bitrate", "Bitrate"}, {"el", "Τρέχων ρυθμός bit", "Ρυθμός bit"},
    {"eo", "Nuna bitrate", "Bitrate"}, {"es", "Tasa de bits actual", "Tasa de bits"},
    {"et", "Aktuaalne bitikiirus", "Bitikiirus"}, {"fr", "Débit actuel", "Débit"},
    {"he", "קצב סיביות נוכחי", "קצב סיביות"}, {"hi", "वर्तमान बिटरेट", "बिटरेट"},
    {"hu", "Aktuális bitráta", "Bitráta"}, {"it", "Velocità in bit attuale", "Bit"},
    {"ja", "現在のビットレート", "ビットレート"}, {"ko", "현재 비트레이트", "비트레이트"},
    {"lt", "Dabartinė bitų sparta", "Bitų sparta"}, {"nb-NO", "Gjeldende bitrate", "Bitrate"},
    {"nl", "Huidige bitsnelheid", "Bitsnelheid"}, {"pl", "Bieżąca szybkość transmisji", "Transmisja"},
    {"pt", "Taxa de bits atual", "Taxa de bits"}, {"pt-BR", "Taxa de bits atual", "Taxa de bits"},
    {"ru", "Текущий битрейт", "Битрейт"}, {"sv", "Aktuell bithastighet", "Bithastighet"},
    {"ta", "தற்போதைய பிட்ரேட்", "பிட்ரேட்"}, {"th", "บิตเรตปัจจุบัน", "บิตเรต"},
    {"tr", "Güncel bit hızı", "Bit hızı"}, {"uk", "Поточний бітрейт", "Бітрейт"},
    {"vi", "Tốc độ bit hiện tại", "Tốc độ bit"}, {"zh-CN", "视频接收速率", "接收速率"},
    {"zh-TW", "即時位元率", "位元率"},
};
constexpr LocalNames kDecodeFpsNames[] = {
    {"en", "Decoded FPS", "Decode"}, {"bg", "Декодирани FPS", "Декодирано"},
    {"ckb", "FPS دەکۆدکرێت", "کۆد"}, {"cs", "Dekódované FPS", "Dekódování"},
    {"de", "Dekodierte FPS", "Dekodierung"}, {"el", "Αποκωδικοποιημένα FPS", "Αποκωδ."},
    {"eo", "Malcodeitaj FPS", "Malkodado"}, {"es", "FPS decodificados", "Decodificado"},
    {"et", "Dekodeeritud FPS", "Dekodeerimine"}, {"fr", "FPS décodés", "Décodage"},
    {"he", "FPS מפוענחים", "פענוח"}, {"hi", "डिकोड किए गए FPS", "डिकोड"},
    {"hu", "Dekódolt FPS", "Dekódolás"}, {"it", "FPS decodificati", "Decodifica"},
    {"ja", "デコード済みFPS", "デコード"}, {"ko", "디코딩된 FPS", "디코딩"},
    {"lt", "Iškoduoti FPS", "Iškodavimas"}, {"nb-NO", "Dekodede FPS", "Dekoding"},
    {"nl", "Gedecodeerde FPS", "Decodering"}, {"pl", "Zdekodowane FPS", "Dekodowanie"},
    {"pt", "FPS descodificados", "Descodificação"}, {"pt-BR", "FPS decodificados", "Decodificação"},
    {"ru", "Декодировано FPS", "Декодирование"}, {"sv", "Avkodade FPS", "Avkodning"},
    {"ta", "டிகோட் செய்யப்பட்ட FPS", "டிகோட்"}, {"th", "FPS ที่ถอดรหัส", "ถอดรหัส"},
    {"tr", "Kod çözülen FPS", "Kod çözme"}, {"uk", "Декодовано FPS", "Декодування"},
    {"vi", "FPS đã giải mã", "Giải mã"}, {"zh-CN", "解码帧率", "解码"},
    {"zh-TW", "解碼影格率", "解碼"},
};
constexpr LocalNames kRenderFpsNames[] = {
    {"en", "Rendered FPS", "Render"}, {"bg", "Рендерирани FPS", "Рендер"},
    {"ckb", "FPS ڕەندەرکراو", "ڕەندەر"}, {"cs", "Vykreslené FPS", "Vykreslení"},
    {"de", "Gerenderte FPS", "Rendering"}, {"el", "Παρουσιασμένα FPS", "Απόδοση"},
    {"eo", "Redonitaj FPS", "Redonado"}, {"es", "FPS renderizados", "Render"},
    {"et", "Renderdatud FPS", "Renderdamine"}, {"fr", "FPS rendus", "Rendu"},
    {"he", "FPS מעובדים", "עיבוד"}, {"hi", "रेंडर किए गए FPS", "रेंडर"},
    {"hu", "Megjelenített FPS", "Megjelenítés"}, {"it", "FPS renderizzati", "Render"},
    {"ja", "レンダリングFPS", "レンダー"}, {"ko", "렌더링된 FPS", "렌더링"},
    {"lt", "Atvaizduoti FPS", "Atvaizdavimas"}, {"nb-NO", "Viste FPS", "Visning"},
    {"nl", "Gerenderde FPS", "Rendering"}, {"pl", "Wyrenderowane FPS", "Renderowanie"},
    {"pt", "FPS renderizados", "Renderização"}, {"pt-BR", "FPS renderizados", "Renderização"},
    {"ru", "Отрисовано FPS", "Отрисовка"}, {"sv", "Renderade FPS", "Rendering"},
    {"ta", "ரெண்டர் செய்யப்பட்ட FPS", "ரெண்டர்"}, {"th", "FPS ที่เรนเดอร์", "เรนเดอร์"},
    {"tr", "Oluşturulan FPS", "Oluşturma"}, {"uk", "Відображено FPS", "Відображення"},
    {"vi", "FPS đã kết xuất", "Kết xuất"}, {"zh-CN", "渲染帧率", "渲染"},
    {"zh-TW", "渲染影格率", "渲染"},
};
constexpr LocalNames kSpecNames[] = {
    {"en", "Resolution and frame rate", "Format"}, {"bg", "Видео формат", "Формат"},
    {"ckb", "فۆرماتی ڤیدیۆ", "فۆرمات"}, {"cs", "Video formát", "Formát"},
    {"de", "Videoformat", "Format"}, {"el", "Μορφή βίντεο", "Μορφή"},
    {"eo", "Videoformato", "Formato"}, {"es", "Formato de vídeo", "Formato"},
    {"et", "Videoformaat", "Formaat"}, {"fr", "Format vidéo", "Format"},
    {"he", "פורמט וידאו", "פורמט"}, {"hi", "वीडियो फ़ॉर्मैट", "फ़ॉर्मैट"},
    {"hu", "Videóformátum", "Formátum"}, {"it", "Formato video", "Formato"},
    {"ja", "動画フォーマット", "フォーマット"}, {"ko", "비디오 포맷", "포맷"},
    {"lt", "Vaizdo formatas", "Formatas"}, {"nb-NO", "Videoformat", "Format"},
    {"nl", "Videoformaat", "Formaat"}, {"pl", "Format wideo", "Format"},
    {"pt", "Formato de vídeo", "Formato"}, {"pt-BR", "Formato de vídeo", "Formato"},
    {"ru", "Формат видео", "Формат"}, {"sv", "Videoformat", "Format"},
    {"ta", "வீடியோ வடிவம்", "வடிவம்"}, {"th", "รูปแบบวิดีโอ", "รูปแบบ"},
    {"tr", "Video biçimi", "Biçim"}, {"uk", "Формат відео", "Формат"},
    {"vi", "Định dạng video", "Định dạng"}, {"zh-CN", "分辨率@帧率", "分辨率"},
    {"zh-TW", "解析度@幀率", "解析度"},
};
constexpr LocalNames kCodecNames[] = {
    {"en", "Video codec", "Codec"}, {"bg", "Метод на кодиране", "Кодиране"},
    {"ckb", "کۆدێکی ڤیدیۆیی", "کۆدێک"}, {"cs", "Video kodek", "Kodek"},
    {"de", "Video-Codec", "Codec"}, {"el", "Κωδικοποιητής βίντεο", "Codec"},
    {"eo", "Videokodeko", "Kodeko"}, {"es", "Códec de vídeo", "Códec"},
    {"et", "Videokodek", "Kodek"}, {"fr", "Codec vidéo", "Codec"},
    {"he", "Codec וידאו", "Codec"}, {"hi", "वीडियो कोडेक", "कोडेक"},
    {"hu", "Videokodek", "Kodek"}, {"it", "Codec video", "Codec"},
    {"ja", "ビデオコーデック", "コーデック"}, {"ko", "비디오 코덱", "코덱"},
    {"lt", "Vaizdo kodekas", "Kodekas"}, {"nb-NO", "Videokodek", "Kodek"},
    {"nl", "Video codec", "Codec"}, {"pl", "Kodek wideo", "Kodek"},
    {"pt", "Codec de vídeo", "Codec"}, {"pt-BR", "Codec de vídeo", "Codec"},
    {"ru", "Видеокодек", "Кодек"}, {"sv", "Videokodek", "Kodek"},
    {"ta", "வீடியோ கோடெக்", "கோடெக்"}, {"th", "ตัวแปลงสัญญาณวิดีโอ", "โคเดก"},
    {"tr", "Video codec", "Codec"}, {"uk", "Відео кодек", "Кодек"},
    // 精简模式下编码格式不带名字，直接显示 "HEVC 10-bit HDR"。
    {"vi", "Codec video", "Codec"}, {"zh-CN", "编码格式", ""},
    {"zh-TW", "編碼格式", ""},
};
constexpr LocalNames kEnhanceNames[] = {
    {"en", "Video enhancement", "Enhance"}, {"bg", "Подобрение на видео", "Подобрение"},
    {"ckb", "باشکردنی ڤیدیۆ", "باشکردن"}, {"cs", "Vylepšení videa", "Vylepšení"},
    {"de", "Videoverbesserung", "Verbesserung"}, {"el", "Βελτίωση βίντεο", "Βελτίωση"},
    {"eo", "Vido-plibonigo", "Plibonigo"}, {"es", "Mejora de vídeo", "Mejora"},
    {"et", "Video täiustus", "Täiustus"}, {"fr", "Amélioration vidéo", "Amélioration"},
    {"he", "שיפור וידאו", "שיפור"}, {"hi", "वीडियो एन्हांसमेंट", "एन्हांस"},
    {"hu", "Videójavítás", "Javítás"}, {"it", "Miglioramento video", "Miglioram."},
    {"ja", "動画エンハンス", "エンハンス"}, {"ko", "비디오 향상", "향상"},
    {"lt", "Vaizdo patobulinimas", "Patobulinimas"}, {"nb-NO", "Videoforbedring", "Forbedring"},
    {"nl", "Videoverbetering", "Verbetering"}, {"pl", "Ulepszanie wideo", "Ulepszanie"},
    {"pt", "Melhoria de vídeo", "Melhoria"}, {"pt-BR", "Aprimoramento de vídeo", "Aprimoramento"},
    {"ru", "Улучшение видео", "Улучшение"}, {"sv", "Videoförbättring", "Förbättring"},
    {"ta", "மேம்படுத்தல்", "மேம்படுத்தல்"}, {"th", "การเพิ่มประสิทธิภาพวิดีโอ", "เพิ่มประสิทธิภาพ"},
    {"tr", "Video iyileştirme", "İyileştirme"}, {"uk", "Покращення відео", "Покращення"},
    {"vi", "Cải thiện video", "Cải thiện"}, {"zh-CN", "视频增强", "增强"},
    {"zh-TW", "視訊增強", "增強"},
};
constexpr LocalNames kDecodeMsNames[] = {
    {"en", "Decode time", "Decode"}, {"bg", "Време за декодиране", "Декодиране"},
    {"ckb", "کاتی کۆدکردن", "کۆد"}, {"cs", "Čas dekódování", "Dekódování"},
    {"de", "Dekodierzeit", "Dekodierung"}, {"el", "Χρόνος αποκωδικοποίησης", "Αποκωδ."},
    {"eo", "Malkoda tempo", "Malkodado"}, {"es", "Tiempo de decodificación", "Decodif."},
    {"et", "Dekodeerimise aeg", "Dekodeerimine"}, {"fr", "Temps de décodage", "Décodage"},
    {"he", "זמן פענוח", "פענוח"}, {"hi", "डिकोड समय", "डिकोड"},
    {"hu", "Dekódolási idő", "Dekódolás"}, {"it", "Tempo di decodifica", "Decodifica"},
    {"ja", "デコード時間", "デコード"}, {"ko", "디코딩 시간", "디코딩"},
    {"lt", "Iškodavimo laikas", "Iškodavimas"}, {"nb-NO", "Dekoderingstid", "Dekoding"},
    {"nl", "Decoderingstijd", "Decodering"}, {"pl", "Czas dekodowania", "Dekodowanie"},
    {"pt", "Tempo de descodificação", "Descodificação"}, {"pt-BR", "Tempo de decodificação", "Decodificação"},
    {"ru", "Время декодирования", "Декодирование"}, {"sv", "Avkodningstid", "Avkodning"},
    {"ta", "டிகோட் நேரம்", "டிகோட்"}, {"th", "เวลาถอดรหัส", "ถอดรหัส"},
    {"tr", "Kod çözme süresi", "Kod çözme"}, {"uk", "Час декодування", "Декодування"},
    {"vi", "Thời gian giải mã", "Giải mã"}, {"zh-CN", "解码耗时", "解码"},
    {"zh-TW", "解碼耗時", "解碼"},
};
constexpr LocalNames kRenderMsNames[] = {
    {"en", "Render time", "Render"}, {"bg", "Време за рендериране", "Рендериране"},
    {"ckb", "کاتی ڕەندەرکردن", "ڕەندەر"}, {"cs", "Čas vykreslení", "Vykreslení"},
    {"de", "Renderzeit", "Rendering"}, {"el", "Χρόνος απόδοσης", "Απόδοση"},
    {"eo", "Redona tempo", "Redonado"}, {"es", "Tiempo de renderizado", "Render"},
    {"et", "Renderdamise aeg", "Renderdamine"}, {"fr", "Temps de rendu", "Rendu"},
    {"he", "זמן עיבוד", "עיבוד"}, {"hi", "रेंडर समय", "रेंडर"},
    {"hu", "Megjelenítési idő", "Megjelenítés"}, {"it", "Tempo di rendering", "Rendering"},
    {"ja", "レンダリング時間", "レンダー"}, {"ko", "렌더링 시간", "렌더링"},
    {"lt", "Atvaizdavimo laikas", "Atvaizdavimas"}, {"nb-NO", "Visningstid", "Visning"},
    {"nl", "Renderingstijd", "Rendering"}, {"pl", "Czas renderowania", "Renderowanie"},
    {"pt", "Tempo de renderização", "Renderização"}, {"pt-BR", "Tempo de renderização", "Renderização"},
    {"ru", "Время отрисовки", "Отрисовка"}, {"sv", "Renderingstid", "Rendering"},
    {"ta", "ரெண்டர் நேரம்", "ரெண்டர்"}, {"th", "เวลาเรนเดอร์", "เรนเดอร์"},
    {"tr", "Oluşturma süresi", "Oluşturma"}, {"uk", "Час відображення", "Відображення"},
    {"vi", "Thời gian kết xuất", "Kết xuất"}, {"zh-CN", "渲染耗时", "渲染"},
    {"zh-TW", "渲染耗時", "渲染"},
};
constexpr LocalNames kHostMsNames[] = {
    {"en", "Host processing time", "Host"}, {"bg", "Време за кодиране", "Кодиране"},
    {"ckb", "کاتی کۆدکردن", "کۆدکردن"}, {"cs", "Čas kódování", "Kódování"},
    {"de", "Kodierzeit", "Kodierung"}, {"el", "Χρόνος κωδικοποίησης", "Κωδικοποίηση"},
    {"eo", "Kodada tempo", "Kodado"}, {"es", "Tiempo de codificación", "Codificación"},
    {"et", "Kodeerimise aeg", "Kodeerimine"}, {"fr", "Temps d'encodage", "Encodage"},
    {"he", "זמן קידוד", "קידוד"}, {"hi", "एन्कोड समय", "एन्कोड"},
    {"hu", "Kódolási idő", "Kódolás"}, {"it", "Tempo di codifica", "Codifica"},
    {"ja", "エンコード時間", "エンコード"}, {"ko", "인코딩 시간", "인코딩"},
    {"lt", "Kodavimo laikas", "Kodavimas"}, {"nb-NO", "Kodingstid", "Koding"},
    {"nl", "Codeertijd", "Codeer"}, {"pl", "Czas kodowania", "Kodowanie"},
    {"pt", "Tempo de codificação", "Codificação"}, {"pt-BR", "Tempo de codificação", "Codificação"},
    {"ru", "Время кодирования", "Кодирование"}, {"sv", "Kodningstid", "Kodning"},
    {"ta", "குறியாக்க நேரம்", "குறியாக்கம்"}, {"th", "เวลาเข้ารหัส", "เข้ารหัส"},
    {"tr", "Kodlama süresi", "Kodlama"}, {"uk", "Час кодування", "Кодування"},
    {"vi", "Thời gian mã hóa", "Mã hóa"}, {"zh-CN", "主机处理耗时", "主机"},
    {"zh-TW", "編碼耗時", "編碼"},
};
constexpr const char* kRxDescriptions[] = {
    "Video frames actually received.", "Действително получени видео кадри.",
    "چوارچێوە ڤیدیۆییە وەرگیراوە ڕاستەقینەکان.", "Skutečně přijaté video snímky.",
    "Tatsächlich empfangene Videobilder.", "Τα βίντεο καρέ που λήφθηκαν πραγματικά.",
    "Efektive ricevitaj videokadroj.", "Fotogramas de vídeo recibidos realmente.",
    "Tegelikult vastu võetud videokaadrid.", "Images vidéo réellement reçues.",
    "פריימי וידאו שהתקבלו בפועל.", "वास्तव में प्राप्त वीडियो फ़्रेम।",
    "Ténylegesen fogadott videoképkockák.", "Fotogrammi video effettivamente ricevuti.",
    "実際に受信したビデオフレーム数。", "실제로 수신한 비디오 프레임 수.",
    "Faktiškai gauti vaizdo kadrai.", "Faktisk mottatte videorammer.",
    "Daadwerkelijk ontvangen videoframes.", "Rzeczywiście odebrane klatki wideo.",
    "Fotogramas de vídeo efetivamente recebidos.", "Quadros de vídeo realmente recebidos.",
    "Фактически полученные видеокадры.", "Faktiskt mottagna videobildrutor.",
    "உண்மையில் பெறப்பட்ட வீடியோ பிரேம்கள்.", "เฟรมวิดีโอที่ได้รับจริง",
    "Gerçekte alınan video kareleri.", "Фактично отримані відеокадри.",
    "Số khung hình video thực sự nhận được.", "每秒实际接收的视频帧数。",
    "實際接收的視訊影格。",
};
constexpr const char* kRttDescriptions[] = {
    "Estimated round-trip time to the host.", "Последно време за двупосочно закъснение и трептене.",
    "دواکەوتنی گەڕانەوەی دواهەم و جیتر.", "Poslední doba odezvy tam a zpět a její kolísání.",
    "Zuletzt gemessene Umlaufzeit und Jitter.", "Τελευταίος χρόνος μετάβασης μετ’ επιστροφής και διακύμανση.",
    "Lasta rondvetura tempo kaj tremo.", "Última latencia de ida y vuelta y fluctuación.",
    "Viimane edasi-tagasi viiteaeg ja värin.", "Dernier temps aller-retour et gigue.",
    "זמן הלוך־ושוב אחרון ותנודת השהיה.", "नवीनतम राउंड-ट्रिप समय और जिटर।",
    "Legutóbbi oda-vissza késleltetés és ingadozás.", "Ultima latenza di andata e ritorno e jitter.",
    "最新の往復遅延時間とジッター。", "최근 왕복 지연 시간과 지터.",
    "Naujausias delsos pirmyn ir atgal laikas bei svyravimas.", "Siste tur-retur-tid og variasjon.",
    "Recentste retourvertraging en jitter.", "Ostatnie opóźnienie w obie strony i jego wahania.",
    "Última latência de ida e volta e variação.", "Latência de ida e volta mais recente e jitter.",
    "Последнее время кругового обхода и джиттер.", "Senaste tur-och-retur-tid och jitter.",
    "சமீபத்திய சுற்றுப் பயண நேரம் மற்றும் ஜிட்டர்.", "เวลาไป-กลับล่าสุดและความแปรปรวนของความหน่วง",
    "En son gidiş-dönüş gecikmesi ve jitter.", "Останній час проходження туди й назад та джитер.",
    "Độ trễ khứ hồi gần nhất và độ dao động.", "通过控制连接估算的网络往返时延。",
    "最近的往返延遲和抖動。",
};
constexpr const char* kLossDescriptions[] = {
    "Missing video frames in the sample window.", "Липсващи видео кадри в прозореца за измерване.",
    "چوارچێوە ڤیدیۆییە ونبووەکان لە ماوەی نموونەدا.", "Chybějící video snímky ve vzorkovacím okně.",
    "Fehlende Videobilder im Messzeitraum.", "Καρέ βίντεο που λείπουν στο διάστημα δειγματοληψίας.",
    "Mankantaj videokadroj en la mezurfenestro.", "Fotogramas de vídeo perdidos durante el intervalo de muestreo.",
    "Mõõteaknas puuduvad videokaadrid.", "Images vidéo manquantes pendant la fenêtre d’échantillonnage.",
    "פריימי וידאו חסרים בחלון הדגימה.", "सैंपल विंडो में छूटे हुए वीडियो फ़्रेम।",
    "A mintavételi időablakban hiányzó videoképkockák.", "Fotogrammi video mancanti nell’intervallo di campionamento.",
    "サンプリング区間内で欠落したビデオフレーム数。", "샘플링 구간에서 누락된 비디오 프레임 수.",
    "Mėginių ėmimo lange trūkstami vaizdo kadrai.", "Manglende videorammer i målevinduet.",
    "Ontbrekende videoframes in het meetvenster.", "Brakujące klatki wideo w oknie pomiarowym.",
    "Fotogramas de vídeo em falta na janela de amostragem.", "Quadros de vídeo ausentes na janela de amostragem.",
    "Пропущенные видеокадры за период измерения.", "Saknade videobildrutor under mätintervallet.",
    "மாதிரி எடுப்பு காலத்தில் விடுபட்ட வீடியோ பிரேம்கள்.", "เฟรมวิดีโอที่ขาดหายไปในช่วงการสุ่มตัวอย่าง",
    "Örnekleme aralığında eksik video kareleri.", "Відсутні відеокадри у вікні вимірювання.",
    "Khung hình video bị thiếu trong khoảng đo mẫu.", "统计窗口内缺失的视频帧占总帧数的比例。",
    "統計視窗內缺失的視訊影格。",
};
constexpr const char* kBitrateDescriptions[] = {
    "Actual video receive rate, including FEC.", "Действителна скорост на приемане на видео, включително FEC.",
    "ڕێژەی ڕاستەقینەی وەرگرتنی ڤیدیۆ، لەگەڵ FEC.", "Skutečná rychlost příjmu videa včetně FEC.",
    "Tatsächliche Videoempfangsrate einschließlich FEC.", "Πραγματικός ρυθμός λήψης βίντεο, συμπεριλαμβανομένου του FEC.",
    "Efektiva ricevrapideco de video, inkluzive FEC.", "Tasa real de recepción de vídeo, incluido FEC.",
    "Video tegelik vastuvõtukiirus koos FEC-iga.", "Débit réel de réception vidéo, FEC compris.",
    "קצב קליטת הווידאו בפועל, כולל FEC.", "FEC सहित वीडियो प्राप्ति की वास्तविक दर।",
    "A tényleges videofogadási sebesség, FEC-kel együtt.", "Velocità effettiva di ricezione video, FEC incluso.",
    "FECを含む実際のビデオ受信レート。", "FEC를 포함한 실제 비디오 수신 속도.",
    "Faktinis vaizdo priėmimo greitis, įskaitant FEC.", "Faktisk bithastighet for videomottak, inkludert FEC.",
    "Werkelijke ontvangstbitsnelheid van video, inclusief FEC.", "Rzeczywista szybkość odbioru wideo, z uwzględnieniem FEC.",
    "Taxa real de receção de vídeo, incluindo FEC.", "Taxa real de recebimento de vídeo, incluindo FEC.",
    "Фактическая скорость приёма видео, включая FEC.", "Faktisk bithastighet för videomottagning, inklusive FEC.",
    "FEC உட்பட வீடியோ பெறுதலின் உண்மையான வீதம்.", "อัตราการรับวิดีโอจริง รวม FEC",
    "FEC dâhil gerçek video alma hızı.", "Фактична швидкість приймання відео, включно з FEC.",
    "Tốc độ nhận video thực tế, bao gồm FEC.", "实际接收的视频速率，含 FEC。",
    "實際接收的視訊速率，含 FEC。",
};
constexpr const char* kDecodeFpsDescriptions[] = {
    "Video frames decoded per second.", "Декодирани видео кадри в секунда.",
    "ژمارەی چوارچێوە ڤیدیۆییە دیکۆدکراوەکان لە هەر چرکەیەکدا.", "Počet dekódovaných video snímků za sekundu.",
    "Pro Sekunde dekodierte Videobilder.", "Καρέ βίντεο που αποκωδικοποιούνται ανά δευτερόλεπτο.",
    "Videokadroj dekoditaj sekunde.", "Fotogramas de vídeo decodificados por segundo.",
    "Sekundis dekodeeritud videokaadrite arv.", "Images vidéo décodées par seconde.",
    "מספר פריימי הווידאו שפוענחו בשנייה.", "प्रति सेकंड डिकोड किए गए वीडियो फ़्रेम।",
    "Másodpercenként dekódolt videoképkockák.", "Fotogrammi video decodificati al secondo.",
    "1秒あたりにデコードされたビデオフレーム数。", "초당 디코딩된 비디오 프레임 수.",
    "Per sekundę iškoduojamų vaizdo kadrų skaičius.", "Antall videorammer dekodet per sekund.",
    "Gedecodeerde videoframes per seconde.", "Liczba zdekodowanych klatek wideo na sekundę.",
    "Fotogramas de vídeo descodificados por segundo.", "Quadros de vídeo decodificados por segundo.",
    "Количество декодированных видеокадров в секунду.", "Antal avkodade videobildrutor per sekund.",
    "ஒரு வினாடிக்கு டிகோட் செய்யப்பட்ட வீடியோ பிரேம்கள்.", "จำนวนเฟรมวิดีโอที่ถอดรหัสได้ต่อวินาที",
    "Saniyede kodu çözülen video karelerinin sayısı.", "Кількість декодованих відеокадрів за секунду.",
    "Số khung hình video được giải mã mỗi giây.", "每秒成功解码的视频帧。",
    "每秒成功解碼的視訊影格。",
};
constexpr const char* kRenderFpsDescriptions[] = {
    "Render calls completed per second.", "Завършени извиквания за рендериране в секунда.",
    "بانگکردنە تەواوبووەکانی ڕەندەرکردن لە هەر چرکەیەکدا.", "Počet dokončených volání vykreslování za sekundu.",
    "Abgeschlossene Renderaufrufe pro Sekunde.", "Ολοκληρωμένες κλήσεις απόδοσης ανά δευτερόλεπτο.",
    "Kompletigitaj redonaj vokoj sekunde.", "Llamadas de renderizado completadas por segundo.",
    "Sekundis lõpetatud renderduskutsete arv.", "Appels de rendu terminés par seconde.",
    "מספר קריאות הרינדור שהושלמו בשנייה.", "प्रति सेकंड पूरी हुई रेंडर कॉल।",
    "Másodpercenként befejezett renderhívások.", "Chiamate di rendering completate al secondo.",
    "1秒あたりに完了したレンダリング呼び出し数。", "초당 완료된 렌더링 호출 수.",
    "Per sekundę užbaigtų atvaizdavimo iškvietimų skaičius.", "Antall fullførte rendringskall per sekund.",
    "Voltooide renderaanroepen per seconde.", "Liczba zakończonych wywołań renderowania na sekundę.",
    "Chamadas de renderização concluídas por segundo.", "Chamadas de renderização concluídas por segundo.",
    "Количество завершённых вызовов рендеринга в секунду.", "Antal slutförda renderingsanrop per sekund.",
    "ஒரு வினாடிக்கு நிறைவடைந்த ரெண்டர் அழைப்புகள்.", "จำนวนการเรียกเรนเดอร์ที่เสร็จสมบูรณ์ต่อวินาที",
    "Saniyede tamamlanan işleme çağrısı sayısı.", "Кількість завершених викликів рендерингу за секунду.",
    "Số lần gọi kết xuất hoàn tất mỗi giây.", "每秒完成渲染调用的帧数。",
    "每秒完成渲染呼叫的影格數。",
};
constexpr const char* kSpecDescriptions[] = {
    "Decoded resolution and total FPS.", "Декодирана резолюция и общ FPS.",
    "قەبارەی ڤیدیۆی دیکۆدکراو و کۆی FPS.", "Dekódované rozlišení a celkový počet FPS.",
    "Dekodierte Auflösung und Gesamt-FPS.", "Αποκωδικοποιημένη ανάλυση και συνολικά FPS.",
    "Dekodita distingivo kaj totala FPS.", "Resolución decodificada y FPS totales.",
    "Dekodeeritud eraldusvõime ja FPS kokku.", "Résolution décodée et FPS totaux.",
    "הרזולוציה שפוענחה וסך ה-FPS.", "डिकोड किया गया रिज़ॉल्यूशन और कुल FPS।",
    "Dekódolt felbontás és összesített FPS.", "Risoluzione decodificata e FPS totali.",
    "デコード解像度と合計FPS。", "디코딩 해상도와 총 FPS.",
    "Iškoduota raiška ir bendras FPS.", "Dekodert oppløsning og samlet FPS.",
    "Gedecodeerde resolutie en totale FPS.", "Zdekodowana rozdzielczość i łączna liczba FPS.",
    "Resolução descodificada e FPS total.", "Resolução decodificada e FPS total.",
    "Декодированное разрешение и общий FPS.", "Avkodad upplösning och totalt FPS.",
    "டிகோட் செய்யப்பட்ட தெளிவுத்திறன் மற்றும் மொத்த FPS.", "ความละเอียดที่ถอดรหัสและ FPS รวม",
    "Kod çözülmüş çözünürlük ve toplam FPS.", "Декодована роздільна здатність і загальний FPS.",
    "Độ phân giải đã giải mã và tổng FPS.", "当前解码分辨率和总帧率。",
    "目前解碼解析度和總影格率。",
};
constexpr const char* kCodecDescriptions[] = {
    "Codec, bit depth and dynamic range.", "Кодек, битова дълбочина и динамичен диапазон.",
    "کۆدێک، قووڵایی بیت و مەودای داینامیکی.", "Kodek, bitová hloubka a dynamický rozsah.",
    "Codec, Bittiefe und Dynamikumfang.", "Κωδικοποιητής, βάθος bit και δυναμικό εύρος.",
    "Kodeko, bitprofundo kaj dinamika intervalo.", "Códec, profundidad de bits y rango dinámico.",
    "Koodek, bitisügavus ja dünaamiline ulatus.", "Codec, profondeur de bits et plage dynamique.",
    "קודק, עומק סיביות וטווח דינמי.", "कोडेक, बिट डेप्थ और डायनामिक रेंज।",
    "Kodek, bitmélység és dinamikatartomány.", "Codec, profondità in bit e gamma dinamica.",
    "コーデック、ビット深度、ダイナミックレンジ。", "코덱, 비트 심도 및 다이내믹 레인지.",
    "Kodekas, bitų gylis ir dinaminis diapazonas.", "Kodek, bitdybde og dynamisk omfang.",
    "Codec, bitdiepte en dynamisch bereik.", "Kodek, głębia bitowa i zakres dynamiki.",
    "Codec, profundidade de bits e gama dinâmica.", "Codec, profundidade de bits e faixa dinâmica.",
    "Кодек, глубина цвета и динамический диапазон.", "Kodek, bitdjup och dynamiskt omfång.",
    "கோடெக், பிட் ஆழம் மற்றும் இயக்க வரம்பு.", "โคเดก ความลึกบิต และช่วงไดนามิก",
    "Codec, bit derinliği ve dinamik aralık.", "Кодек, глибина кольору та динамічний діапазон.",
    "Codec, độ sâu bit và dải tương phản động.", "编码格式、位深和动态范围。",
    "編碼格式、位元深度和動態範圍。",
};
constexpr const char* kEnhanceDescriptions[] = {
    "Whether video enhancement is active.", "Показва дали видео подобрението е активно.",
    "دەردەخات کە باشکردنی ڤیدیۆ چالاکە یان نا.", "Zda je vylepšení videa aktivní.",
    "Zeigt an, ob die Videoverbesserung aktiv ist.", "Δείχνει αν η βελτίωση βίντεο είναι ενεργή.",
    "Ĉu la video-plibonigo estas aktiva.", "Indica si la mejora de vídeo está activa.",
    "Kas video täiustus on aktiivne.", "Indique si l’amélioration vidéo est active.",
    "האם שיפור הווידאו פעיל.", "वीडियो एन्हांसमेंट सक्रिय है या नहीं।",
    "A videójavítás aktív állapotát jelzi.", "Indica se il miglioramento video è attivo.",
    "動画エンハンスが有効かどうか。", "비디오 향상 기능의 활성화 여부.",
    "Ar vaizdo patobulinimas įjungtas.", "Om videoforbedring er aktivert.",
    "Of videoverbetering actief is.", "Informacja, czy ulepszanie wideo jest aktywne.",
    "Indica se a melhoria de vídeo está ativa.", "Indica se o aprimoramento de vídeo está ativo.",
    "Показывает, включено ли улучшение видео.", "Om videoförbättring är aktiv.",
    "வீடியோ மேம்படுத்தல் செயல்பாட்டில் உள்ளதா என்பதைக் காட்டும்.", "แสดงว่าการเพิ่มประสิทธิภาพวิดีโอเปิดใช้งานอยู่หรือไม่",
    "Video iyileştirmenin etkin olup olmadığını gösterir.", "Показує, чи ввімкнено покращення відео.",
    "Cho biết tính năng cải thiện video có đang hoạt động hay không.", "当前视频增强是否启用。",
    "目前視訊增強是否啟用。",
};
constexpr const char* kDecodeMsDescriptions[] = {
    "Average decoding time per output frame.", "Средно време за декодиране на изходен кадър.",
    "تێکڕای کاتی دیکۆدکردن بۆ هەر چوارچێوەیەکی دەرچوو.", "Průměrná doba dekódování na výstupní snímek.",
    "Durchschnittliche Dekodierzeit pro ausgegebenem Bild.", "Μέσος χρόνος αποκωδικοποίησης ανά καρέ εξόδου.",
    "Averaĝa malkoda tempo por eligita kadro.", "Tiempo medio de decodificación por fotograma de salida.",
    "Keskmine dekodeerimisaeg väljundkaadri kohta.", "Temps moyen de décodage par image de sortie.",
    "זמן הפענוח הממוצע לכל פריים פלט.", "आउटपुट फ़्रेम को डिकोड करने का औसत समय।",
    "Átlagos dekódolási idő kimeneti képkockánként.", "Tempo medio di decodifica per fotogramma in uscita.",
    "出力フレームあたりの平均デコード時間。", "출력 프레임당 평균 디코딩 시간.",
    "Vidutinis vieno išvesties kadro iškodavimo laikas.", "Gjennomsnittlig dekoderingstid per utgående videoramme.",
    "Gemiddelde decoderingstijd per uitvoerframe.", "Średni czas dekodowania jednej klatki wyjściowej.",
    "Tempo médio de descodificação por fotograma de saída.", "Tempo médio de decodificação por quadro de saída.",
    "Среднее время декодирования одного выходного кадра.", "Genomsnittlig avkodningstid per utgående bildruta.",
    "ஒவ்வொரு வெளியீட்டு பிரேமையும் டிகோட் செய்வதற்கான சராசரி நேரம்.", "เวลาเฉลี่ยในการถอดรหัสต่อเฟรมเอาต์พุต",
    "Çıkış karesi başına ortalama kod çözme süresi.", "Середній час декодування одного вихідного кадру.",
    "Thời gian giải mã trung bình cho mỗi khung hình đầu ra.", "按输出帧统计的平均解码耗时。",
    "按輸出影格統計的平均解碼耗時。",
};
constexpr const char* kRenderMsDescriptions[] = {
    "Average time per render call.", "Средно време за едно извикване на рендериране.",
    "تێکڕای کات بۆ هەر بانگکردنێکی ڕەندەر.", "Průměrná doba jednoho volání vykreslování.",
    "Durchschnittliche Zeit pro Renderaufruf.", "Μέσος χρόνος ανά κλήση απόδοσης.",
    "Averaĝa tempo por redona voko.", "Tiempo medio por llamada de renderizado.",
    "Keskmine aeg renderduskutse kohta.", "Temps moyen par appel de rendu.",
    "זמן ממוצע לכל קריאת רינדור.", "प्रति रेंडर कॉल औसत समय।",
    "Átlagos idő renderhívásonként.", "Tempo medio per chiamata di rendering.",
    "レンダリング呼び出しあたりの平均時間。", "렌더링 호출당 평균 시간.",
    "Vidutinis vieno atvaizdavimo iškvietimo laikas.", "Gjennomsnittlig tid per rendringskall.",
    "Gemiddelde tijd per renderaanroep.", "Średni czas jednego wywołania renderowania.",
    "Tempo médio por chamada de renderização.", "Tempo médio por chamada de renderização.",
    "Среднее время одного вызова рендеринга.", "Genomsnittlig tid per renderingsanrop.",
    "ஒவ்வொரு ரெண்டர் அழைப்பிற்குமான சராசரி நேரம்.", "เวลาเฉลี่ยต่อการเรียกเรนเดอร์",
    "İşleme çağrısı başına ortalama süre.", "Середній час одного виклику рендерингу.",
    "Thời gian trung bình cho mỗi lần gọi kết xuất.", "按渲染调用统计的平均耗时。",
    "按渲染呼叫統計的平均耗時。",
};
constexpr const char* kHostMsDescriptions[] = {
    "Average time the host spends processing each frame.", "Средно време за обработка на всеки кадър от хост компютъра.",
    "تێکڕای کاتی کارکردنی ڕاژەکار بۆ هەر چوارچێوەیەک.", "Průměrná doba, kterou hostitel zpracovává každý snímek.",
    "Durchschnittliche Verarbeitungszeit des Hosts pro Bild.", "Μέσος χρόνος επεξεργασίας κάθε καρέ από τον κεντρικό υπολογιστή.",
    "Averaĝa tempo, kiun la gastiganto uzas por prilabori ĉiun kadron.", "Tiempo medio que tarda el host en procesar cada fotograma.",
    "Aeg, mille hostarvuti keskmiselt ühe kaadri töötlemiseks kulutab.", "Temps moyen consacré par l’hôte au traitement de chaque image.",
    "הזמן הממוצע שהמארח מקדיש לעיבוד כל פריים.", "होस्ट द्वारा हर फ़्रेम को प्रोसेस करने में लगने वाला औसत समय।",
    "A gazdagép által egy képkocka feldolgozására fordított átlagos idő.", "Tempo medio impiegato dall’host per elaborare ogni fotogramma.",
    "ホストが各フレームの処理にかける平均時間。", "호스트가 각 프레임을 처리하는 데 걸리는 평균 시간.",
    "Vidutinis laikas, kurį pagrindinis kompiuteris skiria kiekvienam kadrui apdoroti.", "Gjennomsnittlig tid verten bruker på å behandle hver ramme.",
    "Gemiddelde tijd die de host nodig heeft om elk frame te verwerken.", "Średni czas przetwarzania każdej klatki przez hosta.",
    "Tempo médio que o anfitrião demora a processar cada fotograma.", "Tempo médio que o host leva para processar cada quadro.",
    "Среднее время обработки каждого кадра на хосте.", "Genomsnittlig tid som värddatorn lägger på att behandla varje bildruta.",
    "ஒவ்வொரு பிரேமையும் செயலாக்க ஹோஸ்ட் எடுத்துக்கொள்ளும் சராசரி நேரம்.", "เวลาเฉลี่ยที่โฮสต์ใช้ประมวลผลแต่ละเฟรม",
    "Ana makinenin her kareyi işlemek için harcadığı ortalama süre.", "Середній час обробки кожного кадру на хості.",
    "Thời gian trung bình máy chủ xử lý mỗi khung hình.", "主机上报的每帧平均处理耗时。",
    "主機端每影格的平均編碼處理耗時。",
};
// clang-format on

constexpr MetricDef kMetrics[kMetricCount] = {
    { "rx", kRxNames, 31, kRxDescriptions, 31 },
    { "rtt", kRttNames, 31, kRttDescriptions, 31 },
    { "loss", kLossNames, 31, kLossDescriptions, 31 },
    { "bitrate", kBitrateNames, 31, kBitrateDescriptions, 31 },
    { "decodeFps", kDecodeFpsNames, 31, kDecodeFpsDescriptions, 31 },
    { "renderFps", kRenderFpsNames, 31, kRenderFpsDescriptions, 31 },
    { "spec", kSpecNames, 31, kSpecDescriptions, 31 },
    { "codec", kCodecNames, 31, kCodecDescriptions, 31 },
    { "enhance", kEnhanceNames, 31, kEnhanceDescriptions, 31 },
    { "decodeMs", kDecodeMsNames, 31, kDecodeMsDescriptions, 31 },
    { "renderMs", kRenderMsNames, 31, kRenderMsDescriptions, 31 },
    { "hostMs", kHostMsNames, 31, kHostMsDescriptions, 31 },
};

inline const MetricDef* findMetric(const QString& id)
{
    for (int i = 0; i < kMetricCount; ++i) {
        if (id == QLatin1String(kMetrics[i].id)) {
            return &kMetrics[i];
        }
    }
    return nullptr;
}

inline QStringList defaultOrder()
{
    QStringList order;
    for (int i = 0; i < kMetricCount; ++i) {
        order << QLatin1String(kMetricIds[i]);
    }
    return order;
}

inline const LocalNames* findNames(const MetricDef* metric, const QString& lang)
{
    if (metric == nullptr) {
        return nullptr;
    }
    for (int i = 0; i < metric->nameCount; ++i) {
        if (lang == QLatin1String(metric->names[i].lang)) {
            return &metric->names[i];
        }
    }
    // AUTO locale may include a territory (de-DE, en-US). Fall back to the
    // base language when the exact locale is not one of our catalog entries.
    const int separator = lang.indexOf(QLatin1Char('-'));
    if (separator > 0) {
        QString base = lang.left(separator);
        if (base == QLatin1String("zh")) {
            base = QStringLiteral("zh-CN");
        } else if (base == QLatin1String("nb")) {
            base = QStringLiteral("nb-NO");
        }
        for (int i = 0; i < metric->nameCount; ++i) {
            if (base == QLatin1String(metric->names[i].lang)) {
                return &metric->names[i];
            }
        }
    }
    return nullptr;
}

// 名称解析：用户覆盖 > 当前语言默认 > 英文默认。
// overrides 的结构：{"zh-CN": {"rtt": {"full": "...", "short": "..."}}}
// 键存在就是明确覆盖，值可以是空串（统计条只显示数值、不显示名字）；
// 没有键才回落到默认名。
inline QString resolveLabel(const QString& id, const QString& lang, bool compact,
                            const QJsonObject& overrides, bool* overridden = nullptr)
{
    if (overridden)
        *overridden = false;
    const MetricDef* metric = findMetric(id);
    if (metric == nullptr) {
        return id;
    }
    const LocalNames* names = findNames(metric, lang);
    if (names == nullptr) {
        names = findNames(metric, QStringLiteral("en"));
    }
    if (names == nullptr) {
        return id;
    }
    const QString canonicalLang = QLatin1String(names->lang);
    const QString field = compact ? QStringLiteral("short") : QStringLiteral("full");
    const QJsonObject langOverrides = overrides.value(canonicalLang).toObject();
    const QJsonObject metricOverrides = langOverrides.value(id).toObject();
    if (metricOverrides.value(field).isString()) {
        if (overridden)
            *overridden = true;
        return metricOverrides.value(field).toString();
    }
    return QString::fromUtf8(compact ? names->shortName : names->full);
}

inline QJsonObject parseOverrides(const QString& json)
{
    if (json.isEmpty()) {
        return QJsonObject();
    }
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    return doc.isObject() ? doc.object() : QJsonObject();
}

inline QStringList parseIdList(const QString& json)
{
    QStringList ids;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (doc.isArray()) {
        const QJsonArray array = doc.array();
        for (const QJsonValue& value : array) {
            const QString id = value.toString();
            if (!id.isEmpty() && findMetric(id) != nullptr && !ids.contains(id)) {
                ids << id;
            }
        }
    }
    return ids;
}

// 顺序与显隐的最终解析：order 为空或缺失的 id 按默认顺序补齐，未知 id 丢弃。
inline QStringList resolveOrder(const QString& orderJson)
{
    QStringList order = parseIdList(orderJson);
    const QStringList defaults = defaultOrder();
    for (const QString& id : defaults) {
        if (!order.contains(id)) {
            order << id;
        }
    }
    return order;
}

inline QStringList resolveHidden(const QString& hiddenJson)
{
    QStringList hidden = parseIdList(hiddenJson);
    return hidden;
}

inline QString description(const QString& id, const QString& lang)
{
    const MetricDef* metric = findMetric(id);
    if (metric == nullptr) {
        return QString();
    }

    QString normalizedLang = lang;
    normalizedLang.replace(QLatin1Char('_'), QLatin1Char('-'));
    const LocalNames* names = findNames(metric, normalizedLang);
    if (names == nullptr) {
        names = findNames(metric, QStringLiteral("en"));
    }
    if (names != nullptr) {
        const int index = static_cast<int>(names - metric->names);
        if (index >= 0 && index < metric->descriptionCount) {
            return QString::fromUtf8(metric->descriptions[index]);
        }
    }

    const LocalNames* englishNames = findNames(metric, QStringLiteral("en"));
    if (englishNames != nullptr) {
        const int englishIndex = static_cast<int>(englishNames - metric->names);
        if (englishIndex >= 0 && englishIndex < metric->descriptionCount) {
            return QString::fromUtf8(metric->descriptions[englishIndex]);
        }
    }
    return QString();
}

// 应用的语言代码用下划线（zh_CN、nb_NO），目录统一用连字符，这里归一化。
inline QString normalizeLanguage(QString code)
{
    return code.replace(QLatin1Char('_'), QLatin1Char('-'));
}

// 统计条当前应使用的语言：跟随应用语言设置，AUTO 时取系统 locale。
inline QString appLanguage()
{
    const QString requested = normalizeLanguage(
        StreamingPreferences::getSuffixFromLanguage(StreamingPreferences::get()->language));
    const LocalNames* names = findNames(&kMetrics[0], requested);
    return names != nullptr ? QLatin1String(names->lang) : QStringLiteral("en");
}

// 统计条实际使用的语言：设置为 "auto" 跟随客户端语言；指定了目录里没有的语言就落回英文。
inline QString resolveBarLanguage(const QString& setting)
{
    const QString normalized = normalizeLanguage(setting);
    if (normalized.isEmpty() || normalized == QLatin1String("auto")) {
        return appLanguage();
    }
    const LocalNames* names = findNames(&kMetrics[0], normalized);
    return names != nullptr ? QLatin1String(names->lang) : QStringLiteral("en");
}

// QML 桥：设置页通过它读取字段顺序、默认名称和说明。
class Bridge : public QObject
{
    Q_OBJECT
public:
    static QObject* create(QQmlEngine* engine, QJSEngine* jsEngine)
    {
        Q_UNUSED(engine)
        Q_UNUSED(jsEngine)
        return new Bridge();
    }

    Q_INVOKABLE QVariantList metricIds() const
    {
        QVariantList ids;
        for (int i = 0; i < kMetricCount; ++i) {
            ids << QLatin1String(kMetricIds[i]);
        }
        return ids;
    }

    Q_INVOKABLE QString appLanguage() const { return PerfStatsCatalog::appLanguage(); }

    Q_INVOKABLE QString resolveLanguage(const QString& setting) const
    {
        return PerfStatsCatalog::resolveBarLanguage(setting);
    }

    Q_INVOKABLE QString defaultName(const QString& id, const QString& lang, bool compact) const
    {
        const MetricDef* metric = findMetric(id);
        const LocalNames* names = findNames(metric, lang);
        if (names == nullptr) {
            names = findNames(metric, QStringLiteral("en"));
        }
        if (names == nullptr) {
            return id;
        }
        return QString::fromUtf8(compact ? names->shortName : names->full);
    }

    Q_INVOKABLE QString description(const QString& id, const QString& lang) const
    {
        return PerfStatsCatalog::description(id, lang);
    }
};

} // namespace PerfStatsCatalog
