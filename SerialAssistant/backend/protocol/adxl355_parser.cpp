/** @file adxl355_parser.cpp
 * @brief 校验三轴有符号计数、有限mg和32位时间/序号；不解析为字符串指针。
 */
#include "adxl355_parser.h"
#include <QRegularExpression>
#include <cmath>
#include <limits>

void Adxl355Parser::reset() { m_partial.clear(); m_discarding=false; }
QList<AccelFrame> Adxl355Parser::feed(const QByteArray &bytes)
{
    QList<AccelFrame> frames;
    for (char c:bytes) {
        if (c=='\n') {
            if (m_discarding) frames.append({AccelFrame::Invalid,{},QStringLiteral("接收行超过512字节，已丢弃")});
            else frames.append(parseLine(m_partial));
            reset();
        } else if (!m_discarding && c!='\r') {
            if (m_partial.size()<512) m_partial.append(c);
            else { m_partial.clear(); m_discarding=true; }
        }
    }
    return frames;
}
QList<AccelFrame> Adxl355Parser::parseLine(const QByteArray &line)
{
    const QString text=QString::fromLatin1(line).trimmed();
    if (!text.startsWith(QStringLiteral("ADXL355"))) return {};
    if (text.startsWith(QStringLiteral("ADXL355 READY")) || text.startsWith(QStringLiteral("ADXL355READY")))
        return {{AccelFrame::Ready,{},text}};
    if (text.startsWith(QStringLiteral("ADXL355 ERROR")) || text.startsWith(QStringLiteral("ADXL355ERROR")))
        return {{AccelFrame::DeviceError,{},text}};
    static const QRegularExpression format(QStringLiteral(
        R"(^ADXL355\s*seq=(\d+)\s*ms=(\d+)\s*raw=(-?\d+),(-?\d+),(-?\d+)\s*mg=(-?\d+(?:\.\d+)?),(-?\d+(?:\.\d+)?),(-?\d+(?:\.\d+)?)$)"));
    const auto match=format.match(text);
    const AccelFrame bad{AccelFrame::Invalid,{},QStringLiteral("ADXL355 数据格式或数值无效")};
    if (!match.hasMatch()) return {bad};
    AccelFrame frame; frame.kind=AccelFrame::Sample;
    for (int i=1;i<=2;++i) {
        bool ok=false; quint64 value=match.captured(i).toULongLong(&ok);
        if (!ok || value>std::numeric_limits<quint32>::max()) return {bad};
        if (i==1) frame.sample.sequence=quint32(value); else frame.sample.milliseconds=quint32(value);
    }
    for (int i=0;i<3;++i) {
        bool ok=false; const qint64 raw=match.captured(i+3).toLongLong(&ok);
        if (!ok || raw < -524288 || raw > 524287) return {bad};
        const double mg=match.captured(i+6).toDouble(&ok);
        if (!ok || !std::isfinite(mg) || std::abs(mg)>9000.0) return {bad};
        frame.sample.raw[i]=qint32(raw); frame.sample.mg[i]=mg;
    }
    return {frame};
}
