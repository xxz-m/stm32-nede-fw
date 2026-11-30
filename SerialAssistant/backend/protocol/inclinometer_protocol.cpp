/** @file inclinometer_protocol.cpp
 * @brief 实现手册 03 10 至 03 14 的编码、CRC 核对和流式重组。
 */
#include "inclinometer_protocol.h"
#include "vibration_protocol.h"

#include <QtEndian>
#include <algorithm>

namespace InclinometerProtocol {
namespace {
template<class T>
void appendLe(QByteArray &out, T value)
{
    char bytes[sizeof(T)];
    qToLittleEndian(value, bytes);
    out.append(bytes, sizeof(bytes));
}
}

int sampleBytes(int mask)
{
    if (mask < 1 || mask > 15 || !(mask & 3)) {
        return 0;
    }
    return ((mask & 1) ? 6 : 0) + ((mask & 2) ? 6 : 0) +
           ((mask & 4) ? 2 : 0) + ((mask & 8) ? 4 : 0);
}

int rateLimit(int baud, int groups, int mask)
{
    const int sampleSize = sampleBytes(mask);
    if (baud < 0 || baud >= int(baudRates.size()) || groups < 1 || groups > maxGroups || !sampleSize) {
        return 0;
    }
    return std::min(maxRate, 85 * baudRates[baud] * groups / (1000 * (7 + groups * sampleSize)));
}

bool validLowPass(int mode, int lowPass)
{
    const auto found = std::find(modeCodes.begin(), modeCodes.end(), mode);
    if (found == modeCodes.end() || lowPass < 0 || lowPass >= int(cutoffs.size())) {
        return false;
    }
    constexpr std::array hardwareCutoff{40, 70, 10, 10};
    return cutoffs[lowPass] <= hardwareCutoff[found - modeCodes.begin()];
}

QByteArray start(quint8 address, const Request &request)
{
    QByteArray out(1, char(address));
    out.append("\x03\x10", 2);
    out.append(char(request.mode));
    appendLe(out, request.hz);
    appendLe(out, request.total);
    out.append(char(request.groups));
    out.append(char(request.mask));
    out.append(char(request.trigger));
    out.append(char(request.axes));
    appendLe(out, request.threshold);
    out.append(char(request.hits));
    return VibrationProtocol::withCrc(out);
}

QByteArray stop(quint8 address)
{
    QByteArray out(1, char(address));
    out.append("\x03\x14", 2);
    return VibrationProtocol::withCrc(out);
}

QByteArray write(quint8 address, Register reg, quint16 value)
{
    QByteArray out(1, char(address));
    appendLe(out, quint16(reg));
    appendLe(out, value);
    return VibrationProtocol::withCrc(out);
}

Config readInfo(QByteArrayView frame)
{
    if (frame.size() != 7 || frame[1] != '\x43') {
        return {};
    }
    const Config config{quint8(frame[0]), quint8(frame[2]), quint8(frame[3]), quint8(frame[4])};
    return config.address && config.baud < baudRates.size() && validLowPass(config.mode, config.lowPass)
        ? config : Config{};
}

QList<Sample> decodeSamples(QByteArrayView frame, int count)
{
    if (frame.size() < 7 || count < 1) {
        return {};
    }
    const auto mask = quint8(frame[3]);
    const int groups = quint8(frame[4]);
    const int width = sampleBytes(mask);
    if (!width || groups < count || groups > maxGroups || frame.size() != 7 + groups * width) {
        return {};
    }
    QList<Sample> samples;
    samples.reserve(count);
    const char *p = frame.data() + 5;
    for (int group = 0; group < count; ++group) {
        Sample sample;
        if (mask & 1) {
            for (auto &value : sample.angleCdeg) {
                value = qFromLittleEndian<qint16>(p);
                p += 2;
            }
        }
        if (mask & 2) {
            for (auto &value : sample.accelerationDeciMg) {
                value = qFromLittleEndian<qint16>(p);
                p += 2;
            }
        }
        if (mask & 4) {
            sample.temperatureCenti = qFromLittleEndian<qint16>(p);
            p += 2;
        }
        if (mask & 8) {
            sample.timestampUs = qFromLittleEndian<quint32>(p);
            p += 4;
        }
        samples.append(sample);
    }
    return samples;
}

Frame take(QByteArray &buffer, quint8 address, bool discovery, QByteArrayView echo,
           int expectedMask, int expectedGroups, int *badCrc)
{
    qsizetype offset = 0;
    while (buffer.size() - offset >= 2) {
        const auto tail = QByteArrayView(buffer).sliced(offset);
        const quint8 target = quint8(tail[0]);
        Kind kind = Kind::None;
        qsizetype length = 7;
        if (!echo.isEmpty() && tail.first(std::min(tail.size(), echo.size())) ==
                                 echo.first(std::min(tail.size(), echo.size()))) {
            kind = Kind::Echo;
            length = echo.size();
        } else if (discovery && tail[0] == '\x02' && tail[1] == '\x02') {
            kind = Kind::Discovery;
        } else if (target && tail[1] == '\x43') {
            kind = Kind::Info;
        } else if (target && (!address || target == address) && tail[1] == '\x03') {
            if (tail.size() < 3) {
                break;
            }
            switch (quint8(tail[2])) {
            case 0x11: {
                if (tail.size() < 5) {
                    buffer.remove(0, offset);
                    return {};
                }
                const int mask = quint8(tail[3]);
                const int groups = quint8(tail[4]);
                const int width = sampleBytes(mask);
                if (width && groups >= 1 && groups <= maxGroups &&
                    (!expectedMask || expectedMask == mask) && (!expectedGroups || expectedGroups == groups)) {
                    length = 7 + groups * width;
                    kind = Kind::Samples;
                }
                break;
            }
            case 0x12:
                kind = Kind::Error;
                length = 8;
                break;
            case 0x13:
                kind = Kind::Status;
                length = 6;
                break;
            default:
                break;
            }
        }
        if (kind != Kind::None) {
            if (tail.size() < length) {
                break;
            }
            const auto packet = tail.first(length);
            if (VibrationProtocol::validCrc(packet)) {
                const bool valid = (kind != Kind::Discovery ||
                                    (packet[2] == 0 && packet[3] == 0 && packet[4] != 0)) &&
                                   (kind != Kind::Info || readInfo(packet).address != 0);
                if (valid) {
                    Frame frame{kind, packet.toByteArray()};
                    buffer.remove(0, offset + length);
                    return frame;
                }
            } else if (kind == Kind::Samples && badCrc) {
                ++*badCrc;
            }
        }
        ++offset;
    }
    buffer.remove(0, offset);
    return {};
}
}
