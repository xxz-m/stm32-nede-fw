/** @file accel_controller.cpp
 * @brief ADXL355 曲线缓存与离线日志，界面按约 30 Hz 合并刷新。
 */
#include "accel_controller.h"
#include <QFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextStream>
#include <QLocale>

namespace {
constexpr int asciiPointLimit = 6000;
constexpr quint64 binaryHistoryUs = AccelController::binaryHistorySeconds * 1000000ULL;
constexpr int binaryPointLimit = AccelController::binaryHistorySeconds *
                                 VibrationProtocol::sampleRates.front() + 1;
}

AccelController::AccelController(QObject *parent):QObject(parent)
{
    m_refresh.setInterval(33); m_refresh.setSingleShot(true);
    connect(&m_refresh,&QTimer::timeout,this,&AccelController::changed);
}
double AccelController::bufferSeconds() const
{
    return m_samples.empty() ? 0.0 : m_samples.back().seconds - m_samples.front().seconds;
}

void AccelController::notify() { if (!m_refresh.isActive()) m_refresh.start(); }
void AccelController::setPaused(bool value)
{
    if (m_paused==value) return;
    m_paused=value; emit pausedChanged(); emit changed();
}
void AccelController::resetInput() { m_parser.reset(); m_started=false; }
void AccelController::clear()
{
    resetInput(); m_samples.clear(); m_received=m_missing=m_invalid=m_duplicates=m_elapsed=0;
    m_resets=0; m_deviceError=false; m_status=QStringLiteral("已清空，等待新数据"); emit changed();
}
void AccelController::ingest(const QByteArray &bytes)
{
    const auto frames=m_parser.feed(bytes);
    for (const auto &frame:frames) accept(frame);
    if (!frames.empty()) notify();
}

void AccelController::ingestBinary(const QList<VibrationProtocol::Sample> &samples, int range, bool first)
{
    if (samples.isEmpty()) {
        return;
    }
    const bool temperatureChanged = first || m_samples.empty() ||
                                    m_samples.back().tenthsC != samples.back().tenthsC;
    if (first || m_samples.empty()) {
        m_samples.clear();
        m_received = m_missing = m_invalid = m_duplicates = m_elapsed = 0;
        m_started = false;
    }
    const int countsPerG = 512000 / range;
    for (const auto &record : samples) {
        AccelSample sample;
        if (!m_samples.empty()) {
            m_elapsed += quint32(record.us - m_lastUs);
        }
        m_lastUs = record.us;
        sample.sequence = quint32(++m_received);
        sample.seconds = double(m_elapsed) / 1000000.0;
        sample.milliseconds = record.us / 1000U;
        sample.microseconds = record.us;
        sample.tenthsC = record.tenthsC;
        sample.binary = true;
        for (int axis = 0; axis < 3; ++axis) {
            sample.mg[axis] = double(record.g[axis]) * 1000.0;
            sample.raw[axis] = qRound(double(record.g[axis]) * countsPerG);
        }
        m_samples.push_back(sample);
    }
    // 按设备时间回收窗口以外的数据，另设点数上限以防异常时间戳占满内存。
    const double oldest = m_elapsed > binaryHistoryUs ? double(m_elapsed - binaryHistoryUs) / 1000000.0 : 0.0;
    while (m_samples.size() > binaryPointLimit || m_samples.front().seconds < oldest) {
        m_samples.pop_front();
    }
    m_deviceError = false;
    if (temperatureChanged) {
        m_status = QStringLiteral("V0.4 · 最新芯片温度 %1 °C")
                       .arg(samples.back().tenthsC / 10.0, 0, 'f', 1);
    }
    notify();
}
void AccelController::noteBadFrames(int count)
{
    if (count > 0) {
        m_invalid += count;
        notify();
    }
}

void AccelController::ingestInclination(const QList<InclinometerProtocol::Sample> &samples,
                                        quint8 mask, quint32 nominalUs, bool first, bool newRound)
{
    if (samples.isEmpty()) {
        return;
    }
    if (first || m_samples.empty()) {
        m_samples.clear();
        m_received = m_missing = m_invalid = m_duplicates = m_elapsed = 0;
        m_started = false;
    }
    for (const auto &record : samples) {
        AccelSample sample;
        if (!m_samples.empty()) {
            const quint32 delta = (mask & 8) ? quint32(record.timestampUs - m_lastUs) : nominalUs;
            m_elapsed += delta;
            sample.gap = newRound;
            if ((mask & 8) && !newRound && nominalUs) {
                const quint64 periods = (quint64(delta) + nominalUs / 2U) / nominalUs;
                if (!periods && !delta) ++m_duplicates;
                if (periods > 1U) {
                    m_missing += periods - 1U;
                    sample.gap = true;
                }
            }
        }
        newRound = false;
        m_lastUs = record.timestampUs;
        sample.sequence = quint32(++m_received);
        sample.seconds = double(m_elapsed) / 1000000.0;
        sample.microseconds = record.timestampUs;
        sample.binary = true;
        sample.inclinationMask = mask;
        sample.angleCdeg = record.angleCdeg;
        sample.accelerationDeciMg = record.accelerationDeciMg;
        sample.temperatureCenti = record.temperatureCenti;
        m_samples.push_back(sample);
    }
    const double oldest = m_elapsed > binaryHistoryUs ? double(m_elapsed - binaryHistoryUs) / 1000000.0 : 0.0;
    while (m_samples.size() > binaryPointLimit || m_samples.front().seconds < oldest) {
        m_samples.pop_front();
    }
    m_deviceError = false;
    m_status = (mask & 4)
        ? QStringLiteral("芯片温度 %1 °C").arg(samples.back().temperatureCenti / 100.0, 0, 'f', 2)
        : QStringLiteral("本次未上报温度");
    if (!(mask & 8)) m_status += QStringLiteral(" · 横轴按请求周期");
    notify();
}

void AccelController::accept(const AccelFrame &frame)
{
    if (frame.kind==AccelFrame::Ready) {
        m_started=false; m_status=frame.text; m_deviceError=false; return;
    }
    if (frame.kind==AccelFrame::DeviceError) { m_status=frame.text; m_deviceError=true; return; }
    if (frame.kind==AccelFrame::Invalid) { ++m_invalid; return; }
    AccelSample sample=frame.sample;
    const quint32 ds=sample.sequence-m_lastSeq,dt=sample.milliseconds-m_lastMs;
    // NOTE (会话)：复位后重开横轴；32位正常回绕用无符号差保持连续。
    if (m_started && (ds>0x7FFFFFFFU || dt>0x7FFFFFFFU)) { m_started=false; ++m_resets; }
    if (m_started && !ds) { ++m_duplicates; return; }
    if (!m_started) {
        m_samples.clear(); m_elapsed=0; m_started=true;
    } else {
        m_elapsed+=dt;
        if (ds>1) m_missing+=ds-1;
        sample.gap=ds>1 || dt>1000;
    }
    sample.seconds=double(m_elapsed)/1000.0;
    m_lastSeq=sample.sequence; m_lastMs=sample.milliseconds;
    m_samples.push_back(sample); if (m_samples.size()>asciiPointLimit) m_samples.pop_front();
    ++m_received; m_deviceError=false; m_status=QStringLiteral("正在接收 ADXL355 · 单位 mg（1000 mg = 1 g）");
}
bool AccelController::loadLog(const QUrl &url)
{
    if (m_live) { emit operationFinished(false,QStringLiteral("请先关闭串口，再导入日志")); return false; }
    QFile file(url.toLocalFile());
    if (!url.isLocalFile() || !file.open(QIODevice::ReadOnly) || file.size()>8*1024*1024) {
        emit operationFinished(false,QStringLiteral("无法读取日志，或文件大于8MiB")); return false;
    }
    QString text=QString::fromUtf8(file.readAll());
    // 导入时重组接收块；不按串口助手插入的换行/时间戳截断设备数值。
    static const QRegularExpression stamps(QStringLiteral(R"(\[(?:\d{4}-\d{2}-\d{2}\s+)?\d{2}:\d{2}:\d{2}\.\d{3}\]\s*Rx:\s*)"));
    text.remove(stamps); text.remove(QRegularExpression(QStringLiteral("\\s+")));
    const auto chunks=text.split(QStringLiteral("ADXL355"),Qt::SkipEmptyParts);
    QList<AccelFrame> frames; qsizetype count=0;
    for (const auto &chunk:chunks) {
        auto parsed=Adxl355Parser::parseLine((QStringLiteral("ADXL355")+chunk).toLatin1());
        for (const auto &frame:parsed) { if (frame.kind==AccelFrame::Sample) ++count; frames.append(frame); }
    }
    if (!count) { emit operationFinished(false,QStringLiteral("日志中没有完整的ADXL355三轴数据")); return false; }
    clear();
    for (const auto &frame:frames) accept(frame);
    m_status=QStringLiteral("日志已载入 %1 条有效数据，当前缓存 %2 点").arg(count).arg(pointCount());
    setPaused(false); emit changed(); emit operationFinished(true,m_status); return true;
}
bool AccelController::exportCsv(const QUrl &url)
{
    if (m_samples.empty() || !url.isLocalFile()) {
        emit operationFinished(false,QStringLiteral("没有可导出的曲线数据")); return false;
    }
    QSaveFile file(url.toLocalFile());
    if (!file.open(QIODevice::WriteOnly)) { emit operationFinished(false,file.errorString()); return false; }
    QTextStream out(&file); out.setLocale(QLocale::c());
    if (m_samples.back().inclinationMask) {
        out << "seq,elapsed_s,device_us,angle_x_deg,angle_y_deg,angle_z_deg,acc_x_mg,acc_y_mg,acc_z_mg,temperature_c\n";
        out.setRealNumberNotation(QTextStream::FixedNotation);
        for (const auto &s : m_samples) {
            out.setRealNumberPrecision(6);
            out << s.sequence << ',' << s.seconds << ',';
            if (s.inclinationMask & 8) out << s.microseconds;
            out.setRealNumberPrecision(2);
            for (qint16 value : s.angleCdeg) { out << ','; if (s.inclinationMask & 1) out << value / 100.0; }
            out.setRealNumberPrecision(1);
            for (qint16 value : s.accelerationDeciMg) { out << ','; if (s.inclinationMask & 2) out << value / 10.0; }
            out.setRealNumberPrecision(2);
            out << ',';
            if (s.inclinationMask & 4) out << s.temperatureCenti / 100.0;
            out << '\n';
        }
        out.flush();
        const bool ok = out.status() == QTextStream::Ok && file.commit();
        emit operationFinished(ok, ok ? QStringLiteral("已导出 %1 组").arg(pointCount()) : file.errorString());
        return ok;
    }
    out << "seq,device_ms,elapsed_s,raw_x,raw_y,raw_z,x_mg,y_mg,z_mg,gap";
    if (m_samples.back().binary) {
        out << ",device_us,temperature_c";
    }
    out << '\n';
    out.setRealNumberNotation(QTextStream::FixedNotation); out.setRealNumberPrecision(3);
    for (const auto &s:m_samples) {
        out.setRealNumberPrecision(s.binary ? 6 : 3);
        out<<s.sequence<<','<<s.milliseconds<<','<<s.seconds;
        out.setRealNumberPrecision(3);
        for (auto value:s.raw) out<<','<<value;
        for (auto value:s.mg) out<<','<<value;
        out<<','<<int(s.gap);
        if (s.binary) {
            out << ',' << s.microseconds << ',' << s.tenthsC / 10.0;
        }
        out << '\n';
    }
    out.flush();
    const bool ok=out.status()==QTextStream::Ok && file.commit();
    emit operationFinished(ok,ok?QStringLiteral("已导出%1点").arg(m_samples.size()):file.errorString()); return ok;
}
