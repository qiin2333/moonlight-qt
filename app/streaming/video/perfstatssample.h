#pragma once

#include <QMetaType>
#include <QString>

// 一次性能统计采样，字段与现有性能覆盖层（stringifyVideoStats）对齐。
// 由 FFmpegVideoDecoder 在统计窗口翻转时构建（解码线程），经 Session
// 转投到 Qt 主线程的统计条窗口。
struct PerfStatsSample
{
    bool hasVideo = false; // 收到帧且解码器尺寸已知
    int videoWidth = 0;
    int videoHeight = 0;
    double totalFps = 0;
    QString codec;            // 例如 "HEVC 10-bit HDR"
    bool enhancement = false; // 现状里的 AI-Enhanced 标记
    double receivedFps = 0;
    double decodedFps = 0;
    double renderedFps = 0;
    bool processingStatsValid = false; // Decoded/rendered FPS and per-frame timings are available
    bool networkStatsValid = false;    // Network values are available for this decoder
    bool rttValid = false;             // RTT 为 0 视为无数据
    unsigned int rtt = 0;
    unsigned int rttVariance = 0;
    double lossPct = 0;
    bool bandwidthValid = false;
    double bandwidthMbps = 0;
    double decodeMs = 0;
    double renderMs = 0;
    bool decodeMsValid = false;
    bool renderMsValid = false;
    bool encodeValid = false; // 有主机处理延迟采样
    double encodeMs = 0;
};

Q_DECLARE_METATYPE(PerfStatsSample)
