/** @file vibration_protocol.cpp
 * @brief V0.4 命令编解码与按当前会话状态定长解析。
 */
#include "vibration_protocol.h"

#include <QtEndian>
#include <algorithm>
#include <bit>
#include <cmath>

namespace VibrationProtocol {
namespace {
constexpr int sampleBytes = 18;

/** @brief 按字节写入，避免宿主字节序或结构体对齐影响协议。 */
template<class T>
void appendLe(QByteArray &data, T value)
{
    char bytes[sizeof(T)];
    qToLittleEndian(value, bytes);
    data.append(bytes, sizeof(bytes));
}

/** @brief CRC 覆盖头及载荷，不含末尾 CRC 本身。 */
quint16 crc16(QByteArrayView data)
{
    quint16 crc = 0xffff;
    for (const char value : data) {
        crc ^= quint8(value);
        for (int i = 0; i < 8; ++i) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
        }
    }
    return crc;
}

}

/** @brief 检查调用方已确定长度的完整帧。 */
bool validCrc(QByteArrayView packet)
{
    if (packet.size() < 2) {
        return false;
    }
    const auto bodySize = packet.size() - 2;
    return crc16(packet.first(bodySize)) == qFromLittleEndian<quint16>(packet.data() + bodySize);
}

int rateLimit(int baudCode, int groups)
{
    constexpr std::array caps{40, 500, 1000, 2000};
    if (baudCode < 0 || baudCode >= int(baudRates.size()) || groups < 1 || groups > maxGroups) {
        return 0;
    }
    const int frameBits = 10 * (5 + sampleBytes * groups);
    return std::min(caps[baudCode], 85 * baudRates[baudCode] * groups / (100 * frameBits));
}

int periodUs(int hz)
{
    const auto rate = std::find(sampleRates.begin(), sampleRates.end(), hz);
    return rate == sampleRates.end() ? 0 : 500 << (rate - sampleRates.begin());
}

QByteArray withCrc(QByteArray payload)
{
    appendLe(payload, crc16(payload));
    return payload;
}

QByteArray query(quint8 address)
{
    QByteArray data = QByteArray::fromHex("02020000");
    data.append(char(address));
    return withCrc(data);
}

QByteArray setAddress(quint8 address)
{
    QByteArray data = QByteArray::fromHex("01020000");
    data.append(char(address));
    return withCrc(data);
}

QByteArray write(quint8 address, Register reg, quint16 value)
{
    QByteArray data(1, char(address));
    appendLe(data, quint16(reg));
    appendLe(data, value);
    return withCrc(data);
}

QByteArray start(quint8 address, quint16 hz, quint32 total, quint8 groups)
{
    QByteArray data(1, char(address));
    data.append("\x03\x00", 2);
    appendLe(data, hz);
    appendLe(data, total);
    data.append(char(groups));
    return withCrc(data);
}

QByteArray arm(quint8 address, quint16 hz, quint8 groups, quint8 axes,
               quint16 thresholdMg, quint8 hits, quint16 durationSeconds)
{
    QByteArray data(1, char(address));
    data.append("\x03\x04", 2);
    appendLe(data, hz);
    data.append(char(groups));
    data.append(char(axes));
    appendLe(data, thresholdMg);
    data.append(char(hits));
    appendLe(data, durationSeconds);
    return withCrc(data);
}

Config config(QByteArrayView frame)
{
    const Config cfg{quint8(frame[0]), quint8(frame[2]), quint8(frame[3]), quint8(frame[4])};
    if (cfg.address && cfg.baud < baudRates.size() && cfg.hpf <= 6 &&
        (cfg.range == 2 || cfg.range == 4 || cfg.range == 8)) {
        return cfg;
    }
    return {};
}

QList<Sample> samples(QByteArrayView frame, int count)
{
    QList<Sample> result;
    result.reserve(count);
    const char *data = frame.data() + 3;
    for (int group = 0; group < count; ++group, data += sampleBytes) {
        Sample sample;
        for (int axis = 0; axis < 3; ++axis) {
            sample.g[axis] = std::bit_cast<float>(qFromLittleEndian<quint32>(data + axis * 4));
            if (!std::isfinite(sample.g[axis]) || std::abs(sample.g[axis]) > 16.0f) {
                return {};
            }
        }
        sample.tenthsC = qFromLittleEndian<qint16>(data + 12);
        sample.us = qFromLittleEndian<quint32>(data + 14);
        result.append(sample);
    }
    return result;
}

StreamLayout detectStream(QByteArrayView data)
{
    for (qsizetype offset = 0; offset + 2 * (5 + sampleBytes) <= data.size(); ++offset) {
        const auto tail = data.sliced(offset);
        if (!quint8(tail[0]) || tail[1] != '\x03' || tail[2] != '\x01') {
            continue;
        }
        for (int groups = 1; groups <= maxGroups; ++groups) {
            const int size = 5 + sampleBytes * groups;
            if (tail.size() < 2 * size) {
                break;
            }
            const auto second = tail.sliced(size, size);
            if (tail.first(3) == second.first(3) && validCrc(tail.first(size)) && validCrc(second)) {
                return {quint8(tail[0]), groups};
            }
        }
    }
    return {};
}

Frame take(QByteArray &buffer, quint8 address, int groups, bool discovery, QByteArrayView echo)
{
    qsizetype offset = 0;
    while (buffer.size() - offset >= 2) {
        const auto tail = QByteArrayView(buffer).sliced(offset);
        const quint8 target = quint8(tail[0]);
        Kind kind = Kind::None;
        int size = 7;
        if (target && (!address || target == address) && tail[1] == '\x43') {
            kind = Kind::Config;
        } else if (discovery && target == 2 && tail[1] == '\x02') {
            kind = Kind::Discovery;
        } else if (!echo.isEmpty() && tail.first(std::min(tail.size(), echo.size())) ==
                                         echo.first(std::min(tail.size(), echo.size()))) {
            kind = Kind::Echo;
        } else if (groups && target == address && tail[1] == '\x03') {
            if (tail.size() < 3) {
                break;
            }
            if (tail[2] == '\x01') {
                kind = Kind::Samples;
                size = 5 + sampleBytes * groups;
            } else if (tail[2] == '\x02') {
                kind = Kind::Error;
                size = 8;
            } else if (tail[2] == '\x05') {
                kind = Kind::Monitor;
                size = 6;
            }
        }
        if (kind != Kind::None) {
            if (tail.size() < size) {
                break;
            }
            const auto packet = tail.first(size);
            if (validCrc(packet)) {
                Frame result{kind, packet.toByteArray()};
                buffer.remove(0, offset + size);
                return result;
            }
        }
        ++offset;
    }
    buffer.remove(0, offset);
    return {};
}
}
