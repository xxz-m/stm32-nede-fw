/** @file vibration_protocol.h
 * @brief V0.4 振动设备线协议，处理小端字段、CRC 与串口流重组。
 */
#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QList>
#include <array>

namespace VibrationProtocol {

constexpr std::array baudRates{9600, 115200, 256000, 460800};
constexpr std::array sampleRates{2000, 1000, 500, 250, 125, 63, 31, 16, 8, 4};
constexpr int maxGroups = 13;
constexpr int streamProbeBytes = 3 * (5 + 18 * maxGroups); // 半帧前缀及随后两帧的有界观察区。

enum class Register : quint16 {
    Baud = 0x1001,  ///< 波特率档，提交后复位。
    Range = 0x1002, ///< 加速度量程，单位 g。
    Hpf = 0x1003,   ///< 芯片高通档位。
    Reset = 0x1004  ///< 写 1 请求普通复位，已保存的参数继续有效。
};

struct Config {
    quint8 address = 0;
    quint8 baud = 0;
    quint8 range = 0;
    quint8 hpf = 0;
    bool operator==(const Config &) const = default;
};

struct Sample {
    std::array<float, 3> g{};
    qint16 tenthsC = 0;
    quint32 us = 0;
};

struct StreamLayout {
    quint8 address = 0; ///< 从波形帧头确认的设备地址。
    int groups = 0; ///< 两个连续波形帧共同的组数。
};

enum class Kind {
    None,      ///< 等待更多字节。
    Discovery, ///< 单机发现回复。
    Config,    ///< 定向回复或上电报告。
    Echo,      ///< 当前写请求的原样回填。
    Error,     ///< 采集准入错误。
    Monitor,   ///< 监听布防确认或定时采样发送完成。
    Samples    ///< 当前组数的波形帧。
};

struct Frame {
    Kind kind = Kind::None;
    QByteArray payload;
};

/** @brief 当前波特率档和每帧组数的带宽上限，单位 Hz；非法输入返回 0。 */
int rateLimit(int baudCode, int groups);
/** @brief 返回请求档位的名义周期，单位 µs；不支持返回 0。 */
int periodUs(int hz);
/** @brief 生成带 CRC 的发现或定向查询请求，address=0 为发现。 */
QByteArray query(quint8 address = 0);
/** @brief 生成带 CRC 的单机改地址请求。 */
QByteArray setAddress(quint8 address);
/** @brief 生成带 CRC 的定向寄存器写入。 */
QByteArray write(quint8 address, Register reg, quint16 value);
/** @brief 生成采集命令，total=0 表示持续上报。 */
QByteArray start(quint8 address, quint16 hz, quint32 total, quint8 groups);
/** @brief 生成 14 字节监听请求，thresholdMg 为 mg，durationSeconds 为触发后的采样秒数。 */
QByteArray arm(quint8 address, quint16 hz, quint8 groups, quint8 axes,
               quint16 thresholdMg, quint8 hits, quint16 durationSeconds);
/** @brief 解码已通过 CRC 的 43 帧。 */
Config config(QByteArrayView frame);
/** @brief 解码波形帧内的前 count 组；调用方按请求总数截去补零。 */
QList<Sample> samples(QByteArrayView frame, int count);
/** @brief 追加 CRC16/MODBUS，低字节先写。 */
QByteArray withCrc(QByteArray payload);
/** @brief 校验末尾两个字节的 CRC16/MODBUS。 */
bool validCrc(QByteArrayView frame);
/** @brief 从最近的字节中寻找连续两个同地址、同长度且 CRC 正确的波形帧。 */
StreamLayout detectStream(QByteArrayView data);
/** @brief 识别一帧，消费已处理字节并保留不完整帧；groups=0 时关闭波形解析。 */
Frame take(QByteArray &buffer, quint8 address, int groups, bool discovery, QByteArrayView echo);
}
