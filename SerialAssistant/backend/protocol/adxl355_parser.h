/** @file adxl355_parser.h
 * @brief ADXL355 ASCII分段解析；独立实现，不依赖终端显示模式。
 */
#pragma once
#include <QByteArray>
#include <QList>
#include <QString>
#include <array>

struct AccelSample {
    quint32 sequence=0, milliseconds=0;
    std::array<qint32,3> raw{};
    std::array<double,3> mg{};
    double seconds=0;
    bool gap=false;
    bool binary=false;
    quint32 microseconds=0;
    qint16 tenthsC=0;
    quint8 inclinationMask=0;
    std::array<qint16,3> angleCdeg{}, accelerationDeciMg{};
    qint16 temperatureCenti=0;

    /** @brief 读取绘图选中的工程量，通道 0 保持振动版原有显示。 */
    double plotValue(int axis, bool rawCounts, int channel) const {
        if (channel == 1) return angleCdeg[axis] / 100.0;
        if (channel == 2) return accelerationDeciMg[axis] / 10.0;
        return rawCounts ? raw[axis] : mg[axis];
    }
};
struct AccelFrame {
    enum Kind { Sample, Ready, DeviceError, Invalid } kind=Invalid;
    AccelSample sample;
    QString text;
};
/** @brief 按LF重组任意拆包/粘包；单行最多512字节，超长整行丢弃。 */
class Adxl355Parser {
public:
    QList<AccelFrame> feed(const QByteArray &bytes);
    void reset();
    static QList<AccelFrame> parseLine(const QByteArray &line);
private:
    QByteArray m_partial;
    bool m_discarding=false;
};
