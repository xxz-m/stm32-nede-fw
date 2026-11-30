/** @file inclinometer_protocol.h
 * @brief SCL3300 倾角仪的 RS485 命令、回复和定长样本布局。
 */
#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QList>
#include <array>

namespace InclinometerProtocol {
constexpr std::array baudRates{9600, 115200, 256000, 460800};
constexpr std::array modeCodes{0x00, 0x02, 0x04, 0x08};
constexpr std::array cutoffs{0, 5, 10, 15, 20, 30, 40};
constexpr int maxGroups = 13;
constexpr int maxRate = 2000;
enum class Register : quint16 { Baud = 0x1001, Mode = 0x1002, LowPass = 0x1003 };

struct Config {
    quint8 address = 0, baud = 0, mode = 0, lowPass = 0;
    bool operator==(const Config &) const = default;
};

struct Request {
    quint8 mode = 0;
    quint16 hz = 0;
    quint32 total = 0;
    quint8 groups = 0, mask = 0, trigger = 0, axes = 0;
    quint16 threshold = 0;
    quint8 hits = 0;
};

struct Sample {
    std::array<qint16, 3> angleCdeg{};
    std::array<qint16, 3> accelerationDeciMg{};
    qint16 temperatureCenti = 0;
    quint32 timestampUs = 0;
};

enum class Kind { None, Discovery, Info, Echo, Error, Status, Samples };
struct Frame {
    Kind kind = Kind::None;
    QByteArray bytes;
};

/** @brief 按掩码计算每组字节数，保留位或缺少轴数据时返回 0。 */
int sampleBytes(int mask);
/** @brief 按 8N1、85% 预算和协议上限计算允许的采样率。 */
int rateLimit(int baud, int groups, int mask);
/** @brief 返回目标低通是否落在当前模式允许范围。 */
bool validLowPass(int mode, int lowPass);
/** @brief 编码 19 字节采集请求。 */
QByteArray start(quint8 address, const Request &request);
/** @brief 编码 5 字节停止请求。 */
QByteArray stop(quint8 address);
/** @brief 编码写入倾角仪配置寄存器的 7 字节请求。 */
QByteArray write(quint8 address, Register reg, quint16 value);
/** @brief 解析通过 CRC 的 43 信息帧。 */
Config readInfo(QByteArrayView frame);
/** @brief 解码前 count 个有效组，补零槽位由会话按请求总数排除。 */
QList<Sample> decodeSamples(QByteArrayView frame, int count);
/** @brief 从字节流消费一帧，保留未收齐的头或尾。0 表示尚未知设备地址。 */
Frame take(QByteArray &buffer, quint8 address, bool discovery, QByteArrayView echo,
           int expectedMask = 0, int expectedGroups = 0, int *badCrc = nullptr);
}
