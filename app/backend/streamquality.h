#pragma once

#include <QJsonObject>
#include <QVariantMap>
#include <array>
#include <cmath>

namespace StreamQuality {
constexpr int MaxBytes = 4 * 1024 * 1024;

struct Limits
{
    int minimum = 0;
    int maximum = 0;

    static Limits parse(const QJsonObject& response)
    {
        const auto probe = response.value("bandwidthProbe").toObject();
        const int low = probe.value("minBytes").toInt();
        const int high = probe.value("maxBytes").toInt();
        if (response.value("version").toInt() < 1 || probe.value("version").toInt() < 1 ||
            probe.value("endpoint").toString() != "/api/network/probe" || low <= 0 ||
            low > MaxBytes || high < low)
            return {};
        return { low, qMin(MaxBytes, high) };
    }

    int first() const { return qBound(minimum, 128 * 1024, maximum); }

    // Size a second sample for roughly a second, including the first round trip.
    int followUp(qint64 elapsedNs) const
    {
        constexpr qint64 second = 1000000000;
        if (elapsedNs <= 0 || elapsedNs >= second)
            return 0;
        const qint64 size = qMin<qint64>(first() * second / elapsedNs, maximum - first());
        return size >= minimum ? int(size) : 0;
    }
};

struct Transfers
{
    int timedBytes = 0;
    qint64 timedNs = 0;
    int totalBytes = 0;
    qint64 totalNs = 0;

    void add(int bytes, int firstChunk, qint64 firstNs, qint64 lastNs)
    {
        totalBytes += bytes;
        totalNs += lastNs;
        // The first readyRead can contain bytes buffered with the headers.
        // Exclude both that batch and the time spent waiting for it.
        if (bytes > firstChunk && lastNs - firstNs >= 1000000) {
            timedBytes += bytes - firstChunk;
            timedNs += lastNs - firstNs;
        }
    }

    // When all samples arrived in a single burst, use end-to-end goodput
    // rather than dividing by the time it took to drain a memory buffer.
    int bytes() const { return timedNs ? timedBytes : totalBytes; }
    qint64 durationNs() const { return timedNs ? timedNs : totalNs; }
};

inline QVariantMap measurement(const std::array<double, 4>& samples, int bytes, qint64 transferNs)
{
    if (bytes <= 0 || bytes > MaxBytes || transferNs <= 0)
        return {};
    // Exclude the initial TLS handshake from latency and jitter.
    const double latency = (samples[1] + samples[2] + samples[3]) / 3;
    const double jitter =
        (std::abs(samples[2] - samples[1]) + std::abs(samples[3] - samples[2])) / 2;
    const double mbps = bytes * 8000.0 / transferNs;
    const int grade = mbps >= 80 && latency < 20    ? 3
                      : mbps >= 35 && latency < 50  ? 2
                      : mbps >= 15 && latency < 100 ? 1
                                                    : 0;
    return { { "mbps", mbps }, { "latency", latency }, { "jitter", jitter }, { "grade", grade } };
}
}
