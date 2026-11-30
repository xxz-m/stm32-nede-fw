/** @file inclinometer_session.cpp
 * @brief 将倾角仪 RS485 的读写、回填、采集和停止接入异步串口。
 */
#include "inclinometer_session.h"
#include "vibration_protocol.h"
#include "../io/serial_port_controller.h"
#include "../plot/accel_controller.h"

#include <QtEndian>
#include <algorithm>
#include <limits>
#include <utility>

namespace Wire = InclinometerProtocol;
namespace {
constexpr int deadlineMs = 900;
constexpr int stopDeadlineMs = 3600;
constexpr quint8 defaultAddress = 0xFF;
constexpr qsizetype maxInput = 128 * 1024;
constexpr std::array stopIntervals{47, 61, 79, 51, 73, 59};

QString errorName(quint8 code, quint16 limit)
{
    switch (code) {
    case 1: return QObject::tr("采样率超限，设备允许 %1 Hz").arg(limit);
    case 2: return QObject::tr("采集参数无效");
    case 3: return QObject::tr("设备当前无法提供该采样率");
    case 4: return QObject::tr("当前低通档位要求更高的采样率");
    default: return QObject::tr("设备返回错误码 %1").arg(code);
    }
}
}

InclinometerSession::InclinometerSession(SerialPortController *serial, AccelController *plot)
    : InclinometerSession(Port{
          [this, serial] { return serial->beginTransfer(this, true); },
          [this, serial] { serial->endTransfer(this); },
          [this, serial](const QByteArray &data) { return serial->writeTransferBytes(this, data); },
          [serial] { return serial->baudRate(); },
          [this, serial](int baud) { return serial->setTransferBaudRate(this, baud); }}, plot)
{
    connect(serial, &SerialPortController::transferDataReceived, this, &InclinometerSession::ingest);
    connect(serial, &SerialPortController::isOpenChanged, this, [this, serial] {
        if (!serial->isOpen()) disconnected();
    });
}

InclinometerSession::InclinometerSession(Port port, AccelController *plot)
    : m_port(std::move(port)), m_plot(plot)
{
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &InclinometerSession::onTimeout);
}

InclinometerSession::~InclinometerSession()
{
    if (active()) m_port.release();
}

void InclinometerSession::transition(Phase phase, const QString &text)
{
    m_phase = phase;
    m_status = text;
    emit changed();
}

bool InclinometerSession::canStop() const
{
    return m_target && (m_phase == Phase::Capturing || m_phase == Phase::Uncertain ||
                        m_phase == Phase::Listening);
}

QVariantList InclinometerSession::baudChoices() const
{
    QVariantList values;
    for (int i = 0; i < int(Wire::baudRates.size()); ++i) {
        values.append(QVariantMap{{"text", QString::number(Wire::baudRates[i])}, {"value", i}});
    }
    return values;
}

QVariantList InclinometerSession::modeChoices() const
{
    QVariantList values;
    constexpr std::array hardware{40, 70, 10, 10};
    for (int i = 0; i < int(Wire::modeCodes.size()); ++i) {
        values.append(QVariantMap{{"text", tr("模式 %1 · %2 Hz").arg(i + 1).arg(hardware[i])},
                                  {"value", Wire::modeCodes[i]}});
    }
    return values;
}

QVariantList InclinometerSession::lowPassChoices(int mode) const
{
    QVariantList values;
    for (int i = 0; i < int(Wire::cutoffs.size()); ++i) {
        if (Wire::validLowPass(mode, i)) {
            values.append(QVariantMap{{"text", i ? tr("%1 Hz").arg(Wire::cutoffs[i]) : tr("关闭软件低通")},
                                      {"value", i}});
        }
    }
    return values;
}

void InclinometerSession::enable(int address)
{
    if (active() || address < 0 || address > 255 || !m_port.claim()) return;
    m_input.clear();
    m_findStartupAddress = address == 0;
    m_target = address ? quint8(address) : defaultAddress;
    beginStop(Phase::StartingStop);
}

void InclinometerSession::disable()
{
    if (canRead()) disconnected();
}

void InclinometerSession::disconnected()
{
    if (!active()) return;
    m_timer.stop();
    m_config = {};
    m_target = 0;
    m_findStartupAddress = false;
    m_request = {};
    m_input.clear();
    m_echo.clear();
    transition(Phase::Off, tr("串口会话已关闭"));
    m_port.release();
}

void InclinometerSession::readConfig(int address)
{
    if (!canRead() || address < 0 || address > 255) return;
    m_input.clear();
    requestConfig(quint8(address));
}

/** @brief 发送独立的配置请求，使固件能按串口空闲分隔上一条停止帧。 */
void InclinometerSession::requestConfig(quint8 address)
{
    m_target = address;
    const auto phase = address ? Phase::Reading : Phase::Discovering;
    if (m_port.send(VibrationProtocol::query(m_target))) {
        transition(phase, address ? tr("正在查询地址 %1").arg(address) : tr("正在发现单台设备"));
        m_timer.start(deadlineMs);
    } else {
        transition(Phase::Listening, tr("查询未发送，请检查连接"));
    }
}

void InclinometerSession::writeConfig(int field, int value)
{
    if (!ready()) return;
    using Reg = Wire::Register;
    m_requested = m_config;
    QByteArray frame;
    switch (field) {
    case 0:
        if (value < 1 || value > 255) return;
        m_requested.address = quint8(value);
        frame = VibrationProtocol::setAddress(m_requested.address);
        break;
    case 1:
        if (value < 0 || value >= int(Wire::baudRates.size())) return;
        m_requested.baud = quint8(value);
        frame = Wire::write(m_config.address, Reg::Baud, quint16(value));
        break;
    case 2:
        if (!Wire::validLowPass(value, m_config.lowPass)) {
            transition(Phase::Ready, tr("当前低通档位与目标模式不匹配"));
            return;
        }
        m_requested.mode = quint8(value);
        frame = Wire::write(m_config.address, Reg::Mode, quint16(value));
        break;
    case 3:
        if (!Wire::validLowPass(m_config.mode, value)) return;
        m_requested.lowPass = quint8(value);
        frame = Wire::write(m_config.address, Reg::LowPass, quint16(value));
        break;
    default:
        return;
    }
    if (m_requested == m_config) {
        transition(Phase::Ready, tr("当前值已生效"));
        return;
    }
    if (m_port.send(frame)) {
        m_echo = frame;
        transition(Phase::Echo, tr("正在保存配置，等待原样回填"));
        m_timer.start(1500);
    } else {
        transition(Phase::Ready, tr("配置请求未发送"));
    }
}

void InclinometerSession::beginConfirmation()
{
    m_probe = 0;
    m_echo.clear();
    const bool communication = m_config.baud != m_requested.baud || m_config.address != m_requested.address;
    if (m_config.baud != m_requested.baud) {
        m_input.clear();
        m_port.changeBaud(Wire::baudRates[m_requested.baud]);
    }
    transition(Phase::Confirming, communication ? tr("等待设备重启并读回") : tr("正在读回已保存配置"));
    m_timer.start(communication ? 300 : 10);
}

void InclinometerSession::sendProbe()
{
    if (m_probe >= 4) {
        m_port.changeBaud(Wire::baudRates[m_config.baud]);
        m_target = 0;
        m_config = {};
        transition(Phase::Listening, tr("未能确认配置，请按设备当前波特率重新读取"));
        return;
    }
    const auto &candidate = (m_probe++ % 2 == 0) ? m_requested : m_config;
    if (m_port.baud() == Wire::baudRates[candidate.baud] ||
        m_port.changeBaud(Wire::baudRates[candidate.baud])) {
        m_input.clear();
        m_port.send(VibrationProtocol::query(candidate.address));
    }
    m_timer.start(450);
}

int InclinometerSession::limit(int baud, int groups, int mask) const
{
    return Wire::rateLimit(baud, groups, mask);
}

void InclinometerSession::start(int mode, int hz, const QString &totalText, int groups, int mask,
                                int trigger, int axes, int threshold, int hits)
{
    if (!ready()) return;
    bool validCount = false;
    const auto total = totalText.toULongLong(&validCount);
    const bool countError = !validCount || total > std::numeric_limits<quint32>::max() ||
                            (mode == 0 && !total) || (mode == 1 && total);
    const bool triggerError = mode == 2 && (trigger < 1 || trigger > 2 || axes < 1 || axes > 7 ||
                              threshold < 1 || threshold > 65535 || hits < 0 || hits > 255);
    if (mode < 0 || mode > 2 || hz <= 2 * Wire::cutoffs[m_config.lowPass] ||
        hz > limit(m_config.baud, groups, mask) || countError || triggerError) {
        transition(Phase::Ready, tr("请检查采样率、掩码、组数和低通或触发参数"));
        return;
    }
    m_request = {quint8(mode), quint16(hz), quint32(total), quint8(groups), quint8(mask)};
    if (mode == 2) {
        m_request.trigger = quint8(trigger);
        m_request.axes = quint8(axes);
        m_request.threshold = quint16(threshold);
        m_request.hits = quint8(hits);
    }
    m_target = m_config.address;
    m_waitingTrigger = false;
    m_first = true;
    m_newRound = false;
    m_finiteFrameLost = false;
    m_roundReceived = 0;
    m_input.clear();
    if (m_port.send(Wire::start(m_target, m_request))) {
        transition(Phase::Capturing, mode == 2 ? tr("正在布防，请保持静止")
                                               : tr("等待采集数据"));
        setCaptureTimeout();
    } else {
        transition(Phase::Ready, tr("采集请求未发送"));
    }
}

void InclinometerSession::setCaptureTimeout()
{
    if (m_phase != Phase::Capturing || !m_request.hz) return;
    const int groups = m_request.mode == 2 && m_first ? std::max(8, int(m_request.groups))
                                                      : int(m_request.groups);
    m_timer.start(1200 + groups * 1000 / m_request.hz);
}

void InclinometerSession::stopCapture()
{
    if (!canStop()) return;
    beginStop(Phase::Stopping);
}

/** @brief 启动有界重试，在旧采集发送间隙投递停止帧。 */
void InclinometerSession::beginStop(Phase phase)
{
    transition(phase, phase == Phase::StartingStop
        ? tr("正在停止地址 %1 的旧采集，等待设备确认").arg(m_target)
        : tr("正在停止，等待设备回复状态 02"));
    m_stopAttempts = 0;
    m_stopElapsed.restart();
    sendStop();
}

void InclinometerSession::sendStop()
{
    if (m_stopElapsed.elapsed() > stopDeadlineMs) {
        if (m_phase == Phase::StartingStop) {
            if (std::exchange(m_findStartupAddress, false)) {
                // 地址留空时先试出厂地址。空闲设备可用单机发现补查实际地址。
                requestConfig(0);
            } else {
                transition(Phase::Listening, tr("未收到停止确认，请检查设备地址和波特率"));
            }
        } else {
            transition(Phase::Uncertain, tr("未收到停止确认，设备可能仍在采集；可再次停止"));
        }
        return;
    }
    m_port.send(Wire::stop(m_target));
    const int interval = stopIntervals[(m_stopAttempts++) % stopIntervals.size()];
    m_timer.start(interval);
}

void InclinometerSession::onTimeout()
{
    switch (m_phase) {
    case Phase::Discovering:
    case Phase::Reading:
        if (m_config.address) {
            m_target = m_config.address;
            transition(Phase::Ready, tr("设备信息读取超时"));
        } else {
            // 旧会话可能仍在布防。只有主机已提供或查到地址时才允许发送停止。
            transition(Phase::Listening, m_target ? tr("设备信息读取超时，可尝试停止旧采集")
                                                    : tr("未发现设备，请检查设备地址和波特率"));
        }
        break;
    case Phase::Echo: beginConfirmation(); break;
    case Phase::Confirming: sendProbe(); break;
    case Phase::Capturing:
        transition(Phase::Uncertain, tr("等待设备数据或布防回复超时，可发送停止确认状态"));
        break;
    case Phase::StartingStop:
    case Phase::Stopping: sendStop(); break;
    default: break;
    }
}

void InclinometerSession::ingest(const QByteArray &bytes)
{
    if (!active() || bytes.isEmpty()) return;
    m_input.append(bytes);
    if (m_input.size() > maxInput) m_input.remove(0, m_input.size() - maxInput);
    while (!m_input.isEmpty()) {
        int bad = 0;
        const bool samplesExpected = m_phase == Phase::Capturing || m_phase == Phase::Stopping ||
                                     m_phase == Phase::Uncertain;
        const quint8 address = m_findStartupAddress ? 0 : m_target;
        const auto frame = Wire::take(m_input, address, m_phase == Phase::Discovering, m_echo,
            samplesExpected ? m_request.mask : 0, samplesExpected ? m_request.groups : 0, &bad);
        m_plot->noteBadFrames(bad);
        if (bad && m_phase == Phase::Capturing && m_request.total) {
            // 有限流无帧序号，坏帧后无法保证末帧零填充的有效边界。
            m_finiteFrameLost = true;
            if (m_request.mode == 0) {
                m_timer.stop();
                transition(Phase::Uncertain, tr("问询收到 CRC 错误，本轮数据不完整，可发送停止"));
            }
        }
        if (frame.kind == Wire::Kind::None) break;
        accept(frame);
    }
}

void InclinometerSession::acceptInfo(const Wire::Config &config)
{
    if (Wire::baudRates[config.baud] != m_port.baud()) return;
    if (m_phase == Phase::Confirming) {
        if (config == m_requested) {
            m_config = config;
            captureEnded(tr("配置已保存，读回一致"));
        } else if (config.address == m_requested.address || config.address == m_config.address) {
            m_config = config;
            captureEnded(tr("设备读回值与写入请求不一致"));
        }
    } else if ((m_phase == Phase::Listening && !m_target) ||
               ((m_phase == Phase::Listening || m_phase == Phase::Reading) && config.address == m_target)) {
        m_config = config;
        captureEnded(tr("设备已就绪"));
    } else if ((m_phase == Phase::Capturing || m_phase == Phase::Stopping || m_phase == Phase::Uncertain) &&
               config.address == m_target) {
        m_config = config;
        captureEnded(tr("收到设备启动信息，本轮已结束"));
    }
}

void InclinometerSession::accept(const Wire::Frame &frame)
{
    const auto &bytes = frame.bytes;
    switch (frame.kind) {
    case Wire::Kind::Info:
        acceptInfo(Wire::readInfo(bytes));
        break;
    case Wire::Kind::Discovery:
        if (m_phase == Phase::Discovering) {
            requestConfig(quint8(bytes[4]));
        }
        break;
    case Wire::Kind::Echo:
        if (m_phase == Phase::Echo) beginConfirmation();
        break;
    case Wire::Kind::Error:
        if (m_phase == Phase::Capturing && m_first)
            captureEnded(errorName(quint8(bytes[3]), qFromLittleEndian<quint16>(bytes.constData() + 4)));
        break;
    case Wire::Kind::Status:
        switch (quint8(bytes[3])) {
        case 0:
            if (m_phase == Phase::Capturing && m_request.mode == 2) {
                m_timer.stop();
                m_waitingTrigger = true;
                transition(Phase::Capturing, tr("已布防，等待触发"));
            }
            break;
        case 1:
            if (m_phase == Phase::Capturing && m_request.mode == 2) {
                m_timer.stop();
                const bool complete = !m_finiteFrameLost && m_roundReceived == m_request.total;
                m_roundReceived = 0;
                m_waitingTrigger = true;
                m_newRound = true;
                m_finiteFrameLost = false;
                transition(Phase::Capturing, complete ? tr("本轮完成，继续监听")
                                                      : tr("本轮数据有缺失，设备继续监听"));
            }
            break;
        case 2:
            if (m_phase == Phase::StartingStop && quint8(bytes[0]) == m_target) {
                m_findStartupAddress = false;
                m_timer.stop();
                requestConfig(m_target);
            } else if (m_phase == Phase::Stopping || m_phase == Phase::Uncertain || m_phase == Phase::Capturing) {
                captureEnded(tr("设备已停止"));
            }
            break;
        case 3:
            if (m_phase == Phase::Capturing || m_phase == Phase::Stopping || m_phase == Phase::Uncertain)
                captureEnded(tr("设备采集故障，本轮已结束"));
            break;
        default:
            break;
        }
        break;
    case Wire::Kind::Samples:
        acceptSamples(bytes);
        break;
    default:
        break;
    }
}

void InclinometerSession::acceptSamples(QByteArrayView bytes)
{
    if (m_phase == Phase::StartingStop) {
        if (m_findStartupAddress && quint8(bytes[0]) != m_target) {
            // 单机连接的旧采集帧经 CRC 校验后可用于识别改过的地址。
            m_findStartupAddress = false;
            m_target = quint8(bytes[0]);
            beginStop(Phase::StartingStop);
        }
        return;
    }
    if (m_phase == Phase::Listening) {
        m_target = quint8(bytes[0]);
        m_request = {};
        m_request.mode = 1;
        m_request.mask = quint8(bytes[3]);
        m_request.groups = quint8(bytes[4]);
        m_roundReceived = 0;
        m_first = true;
        m_newRound = false;
        m_finiteFrameLost = false;
        m_waitingTrigger = false;
        transition(Phase::Capturing, tr("检测到设备正在上报，可发送停止"));
    }
    if ((m_phase != Phase::Capturing && m_phase != Phase::Stopping && m_phase != Phase::Uncertain) ||
        m_finiteFrameLost || quint8(bytes[0]) != m_target || quint8(bytes[3]) != m_request.mask ||
        quint8(bytes[4]) != m_request.groups) {
        return;
    }
    quint64 count = m_request.groups;
    if (m_request.total) {
        count = std::min<quint64>(count, m_request.total - m_roundReceived);
    }
    const auto samples = Wire::decodeSamples(bytes, int(count));
    if (samples.isEmpty()) return;
    const quint32 period = m_request.hz ? 1000000U / m_request.hz : 1000U;
    m_plot->ingestInclination(samples, m_request.mask, period, m_first, m_newRound);
    m_roundReceived += samples.size();
    if ((m_first || m_waitingTrigger) && m_phase == Phase::Capturing)
        transition(Phase::Capturing, tr("正在接收倾角仪数据"));
    m_first = m_newRound = m_waitingTrigger = false;
    if (m_phase == Phase::Capturing && m_request.mode == 0 && m_roundReceived == m_request.total) {
        captureEnded(tr("问询完成，共 %1 组有效数据").arg(m_roundReceived));
    } else {
        setCaptureTimeout();
    }
}

void InclinometerSession::captureEnded(const QString &text)
{
    m_timer.stop();
    m_target = m_config.address;
    m_request = {};
    m_echo.clear();
    transition(m_config.address ? Phase::Ready : Phase::Listening, text);
}
