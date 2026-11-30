/** @file vibration_session.cpp
 * @brief V0.4 会话状态机及串口所有权接线。
 */
#include "vibration_session.h"
#include "../io/serial_port_controller.h"
#include "../plot/accel_controller.h"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace Wire = VibrationProtocol;

namespace {
constexpr int commandTimeoutMs = 750;
constexpr int resetWaitMs = 180;
constexpr int probeTimeoutMs = 350;
constexpr int probesPerConfig = 2;
constexpr int resetGapTimeoutMs = 1200;
constexpr int resetEchoTimeoutMs = 320;
constexpr int resetReportTimeoutMs = 1500;
constexpr std::array resetGapsMs{7, 8, 6, 9, 5};
constexpr int maxResetAttempts = int(resetGapsMs.size());
}

VibrationSession::VibrationSession(SerialPortController *serial, AccelController *plot)
    : VibrationSession(Port{
          [this, serial] { return serial->beginTransfer(this, true); },
          [this, serial] { serial->endTransfer(this); },
          [this, serial](const QByteArray &data) { return serial->writeTransferBytes(this, data); },
          [serial] { return serial->baudRate(); },
          [this, serial](int baud) { return serial->setTransferBaudRate(this, baud); },
          [serial] { return serial->portName(); }}, plot)
{
    connect(serial, &SerialPortController::transferDataReceived, this, &VibrationSession::ingest);
    connect(serial, &SerialPortController::portNameChanged, this, &VibrationSession::changed);
    connect(serial, &SerialPortController::baudRateChanged, this, &VibrationSession::changed);
    connect(serial, &SerialPortController::isOpenChanged, this, [this, serial] {
        if (!serial->isOpen()) {
            disconnected();
        }
    });
}

VibrationSession::VibrationSession(Port port, AccelController *plot)
    : m_port(std::move(port)), m_plot(plot)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &VibrationSession::onTimeout);
    m_resetGap.setSingleShot(true);
    m_resetGap.setTimerType(Qt::PreciseTimer);
    connect(&m_resetGap, &QTimer::timeout, this, &VibrationSession::sendReset);
}

VibrationSession::~VibrationSession()
{
    if (active()) {
        m_port.release();
    }
}

quint8 VibrationSession::resetAddress() const
{
    if (m_config.address) {
        return m_config.address;
    }
    return m_lastResetTarget.baud == m_port.baud() && m_lastResetTarget.portName == m_port.name()
           ? m_lastResetTarget.address : 0;
}

bool VibrationSession::canReset() const
{
    switch (m_state) {
    case State::Off:
    case State::Listening:
    case State::Ready:
    case State::Capture:
    case State::Arming:
    case State::Monitoring:
    case State::Locked:
        return resetAddress() != 0;
    default:
        return false;
    }
}

QVariantList VibrationSession::rates() const
{
    QVariantList values;
    for (int rate : Wire::sampleRates) {
        values.append(rate);
    }
    return values;
}

QVariantList VibrationSession::baudChoices() const
{
    QVariantList values;
    for (int code = 0; code < int(Wire::baudRates.size()); ++code) {
        values.append(QVariantMap{{QStringLiteral("text"), QString::number(Wire::baudRates[code])},
                                  {QStringLiteral("value"), code}});
    }
    return values;
}

void VibrationSession::transition(State state, const QString &status)
{
    m_state = state;
    m_status = status;
    emit changed();
}

void VibrationSession::enable()
{
    if (active()) {
        return;
    }
    if (!m_port.claim()) {
        transition(State::Off, tr("无法接管串口，请检查连接、8N1、无流控及串口占用"));
        return;
    }
    if (resetAddress() && m_lastResetTarget.requiresReset) {
        transition(State::Locked, tr("设备仍处于连续或监听会话，请先复位设备"));
        return;
    }
    transition(State::Listening, resetAddress()
               ? tr("已记住设备地址 %1，可直接复位或读取配置").arg(resetAddress())
               : tr("正在监听启动报告或采集波形，也可点击读取配置"));
}

void VibrationSession::disable()
{
    if (canRead()) {
        disconnected();
    }
}

void VibrationSession::disconnected()
{
    if (!active()) {
        return;
    }
    const bool interrupted = m_groups != 0;
    m_timer.stop();
    m_resetGap.stop();
    m_input.clear();
    m_streamProbe.clear();
    m_echo.clear();
    m_config = {};
    m_groups = 0;
    transition(State::Off, interrupted ? tr("采集已断开，曲线保留；重开原串口可直接复位")
                                       : tr("V0.4 已退出，曲线保留"));
    m_port.release();
}

bool VibrationSession::send(const QByteArray &frame, int timeoutMs)
{
    m_timer.start(timeoutMs);
    if (m_port.send(frame)) {
        return true;
    }
    m_timer.stop();
    return false;
}

void VibrationSession::readConfig()
{
    if (!canRead()) {
        return;
    }
    m_input.clear();
    m_streamProbe.clear();
    m_config = {};
    transition(State::Discovering, tr("正在读取单机地址…"));
    if (!send(Wire::query(), commandTimeoutMs)) {
        finish(tr("发现请求发送失败"));
    }
}

void VibrationSession::writeConfig(int field, int value)
{
    if (!ready()) {
        return;
    }
    m_requested = m_config;
    switch (field) {
    case 0:
        if (value < 1 || value > 255) {
            break;
        }
        m_requested.address = quint8(value);
        m_echo = Wire::setAddress(quint8(value));
        break;
    case 1:
        if (value < 0 || value >= int(Wire::baudRates.size())) {
            break;
        }
        m_requested.baud = quint8(value);
        m_echo = Wire::write(m_config.address, Wire::Register::Baud, quint16(value));
        break;
    case 2:
        if (value != 2 && value != 4 && value != 8) {
            break;
        }
        m_requested.range = quint8(value);
        m_echo = Wire::write(m_config.address, Wire::Register::Range, quint16(value));
        break;
    case 3:
        if (value < 0 || value > 6) {
            break;
        }
        m_requested.hpf = quint8(value);
        m_echo = Wire::write(m_config.address, Wire::Register::Hpf, quint16(value));
        break;
    }
    if (m_echo.isEmpty()) {
        transition(State::Ready, tr("配置值无效"));
        return;
    }
    if (m_requested.address != m_config.address || m_requested.baud != m_config.baud) {
        // 写入结果待确认，旧地址或波特率不再用于断线后的复位。
        m_lastResetTarget = {};
    }
    transition(State::Writing, tr("等待设备保存并回填…"));
    if (!send(m_echo, commandTimeoutMs)) {
        startProbe();
    }
}

int VibrationSession::limit(int baud, int groups) const
{
    return Wire::rateLimit(baud, groups);
}

void VibrationSession::startCapture(int hz, const QString &total, int groups)
{
    if (!ready()) {
        return;
    }
    bool totalOk = false;
    const auto count = total.toULongLong(&totalOk, 10);
    const int period = Wire::periodUs(hz);
    const int maximum = limit(m_config.baud, groups);
    if (!totalOk || count > std::numeric_limits<quint32>::max() || !period || hz > maximum) {
        transition(State::Ready, tr("采集参数无效，当前每帧组数的上限为 %1 Hz").arg(maximum));
        return;
    }
    prepareCapture(period, quint32(count), groups, count == 0);
    transition(State::Capture, count ? tr("有限采集，等待波形…") : tr("持续采集，点击“复位设备”可结束"));
    if (!send(Wire::start(m_config.address, quint16(hz), m_total, quint8(groups)), m_timeoutMs)) {
        transition(State::Locked, tr("采集命令未能完整入队，设备状态待确认；等待复位报告"));
    }
}

void VibrationSession::prepareCapture(int periodUs, quint32 total, int groups, bool requiresReset)
{
    m_input.clear();
    m_total = total;
    m_groups = groups;
    m_lastResetTarget.groups = groups;
    m_lastResetTarget.requiresReset = requiresReset;
    m_periodUs = periodUs;
    m_received = 0;
    // 最慢一帧可能积累 13 个低频周期，超时须覆盖组帧等待。
    m_timeoutMs = 1200 + (m_periodUs * groups + 999) / 1000;
}

void VibrationSession::startListening(int hz, int groups, int axes, int thresholdMg,
                                      int hits, int durationSeconds)
{
    if (!ready()) {
        return;
    }
    const int period = Wire::periodUs(hz);
    const int maximum = limit(m_config.baud, groups);
    if (!period || hz > maximum || axes < 1 || axes > 7 || thresholdMg < 1 ||
        thresholdMg > 65535 || hits < 0 || hits > 255 || durationSeconds < 0 || durationSeconds > 65535) {
        transition(State::Ready, tr("监听参数无效，当前每帧组数的上限为 %1 Hz").arg(maximum));
        return;
    }
    // 与固件一样从触发样本开始计数，按名义周期换算有效组数并跳过末帧补零。
    const auto total = quint32((qint64(durationSeconds) * 1000000 + period - 1) / period);
    prepareCapture(period, total, groups, true);
    transition(State::Arming, tr("正在布防，等待设备建立静止基准…"));
    // 允许高通稳定和低速采样基准建立，布防成功后使用独立的监听状态。
    const int armTimeoutMs = 3000 + (9 * period + 999) / 1000;
    if (!send(Wire::arm(m_config.address, quint16(hz), quint8(groups), quint8(axes),
                        quint16(thresholdMg), quint8(hits), quint16(durationSeconds)), armTimeoutMs)) {
        transition(State::Locked, tr("布防请求未完整入队，请复位后重试"));
    }
}

void VibrationSession::resetDevice()
{
    if (!canReset()) {
        return;
    }
    if (!active()) {
        // 从重开的原串口直接点击复位，仍需走正常的协议独占及串口参数校验。
        enable();
        if (!active()) {
            return;
        }
    }
    const bool idle = ready();
    if (!m_config.address) {
        m_input.clear(); // 监听时可能停在旧采集的半帧，从本次复位重新寻找帧边界。
    }
    m_resetAttempts = 0;
    m_resetAcknowledged = false;
    m_resetProbeSent = false;
    m_echo = Wire::write(resetAddress(), Wire::Register::Reset, 1);
    if (idle) {
        transition(State::Resetting, tr("正在请求设备复位…"));
        sendReset();
    } else {
        waitForResetGap();
    }
}

int VibrationSession::resetGapMs() const
{
    // 9600 bps 的复位帧加 IDLE 约 8.34 ms，只有帧边界才用较短的静默门限。
    if (m_port.baud() == Wire::baudRates.front()) {
        return m_input.isEmpty() ? 1 : 3;
    }
    // USB 分批交付波形时，短静默也可能出现在设备发帧期间。
    // 重试交替观察较长和较短的静默，避免一直错过相同的设备接收窗口。
    return resetGapsMs[std::min(m_resetAttempts, maxResetAttempts - 1)];
}

void VibrationSession::waitForResetGap()
{
    transition(State::Resetting, tr("等待波形间隙发送复位命令…"));
    m_resetGap.start(resetGapMs());
    m_timer.start(resetGapTimeoutMs);
}

void VibrationSession::sendReset()
{
    if (m_state != State::Resetting) {
        return;
    }
    ++m_resetAttempts;
    transition(State::Resetting, tr("已请求复位，等待设备启动报告…"));
    // 未回填时尽快找下一个接收窗口，避免重试总落在相近的设备发送相位。
    if (!send(m_echo, resetEchoTimeoutMs)) {
        failReset(tr("复位命令发送失败，可以重试"));
    }
}

void VibrationSession::failReset(const QString &status)
{
    m_timer.stop();
    m_resetGap.stop();
    m_echo.clear();
    // 设备可能仍在发送波形，保持串口独占并允许用户再次请求复位。
    transition(State::Locked, status);
}

/** @brief 仅在无配置的监听态被动识别仍在上报的设备，复位目标不作为已确认配置。 */
void VibrationSession::observeStream(const QByteArray &data)
{
    constexpr qsizetype capacity = Wire::streamProbeBytes;
    const auto newBytes = std::min(data.size(), capacity);
    const auto retained = std::min(m_streamProbe.size(), capacity - newBytes);
    m_streamProbe.remove(0, m_streamProbe.size() - retained);
    m_streamProbe.append(QByteArrayView(data).last(newBytes));
    const auto layout = Wire::detectStream(m_streamProbe);
    if (layout.address) {
        m_lastResetTarget = {m_port.name(), m_port.baud(), layout.address, layout.groups};
        m_streamProbe.clear();
        transition(State::Listening, tr("已识别正在上报的设备地址 %1，可点击复位").arg(layout.address));
    }
}

void VibrationSession::ingest(const QByteArray &data)
{
    if (!active()) {
        return;
    }
    m_input.append(data);
    while (active()) {
        quint8 address = 0;
        int groups = m_groups;
        if (m_state == State::Reading) {
            address = m_queryAddress;
        } else if (m_state == State::Resetting || m_state == State::Locked) {
            address = resetAddress();
            if (address && !groups) {
                groups = m_lastResetTarget.groups;
            }
        } else if (m_state != State::Probing) {
            address = m_config.address;
        }
        const auto frame = Wire::take(m_input, address, groups, m_state == State::Discovering, m_echo);
        if (frame.kind == Wire::Kind::None) {
            break;
        }
        accept(frame);
    }
    if (m_state == State::Resetting && m_resetGap.isActive()) {
        m_resetGap.start(resetGapMs());
    }
    if (m_state == State::Listening && !resetAddress()) {
        observeStream(data);
    }
}

void VibrationSession::accept(const Wire::Frame &frame)
{
    switch (frame.kind) {
    case Wire::Kind::Discovery:
        if (frame.payload[2] == 0 && frame.payload[3] == 0 && frame.payload[4] != 0) {
            m_queryAddress = quint8(frame.payload[4]);
            transition(State::Reading, tr("已发现设备，读取配置…"));
            if (!send(Wire::query(m_queryAddress), commandTimeoutMs)) {
                finish(tr("配置查询发送失败"));
            }
        }
        break;
    case Wire::Kind::Config:
        acceptConfig(Wire::config(frame.payload));
        break;
    case Wire::Kind::Echo:
        if (m_state == State::Resetting) {
            if (m_resetAttempts && !m_resetAcknowledged) {
                m_resetAcknowledged = true;
                m_resetGap.stop();
                m_timer.start(resetReportTimeoutMs);
                transition(State::Resetting, tr("设备已回填复位命令，等待重启确认…"));
            }
        } else {
            startProbe();
        }
        break;
    case Wire::Kind::Samples:
        if (m_groups && (m_state == State::Capture || m_state == State::Resetting ||
                         m_state == State::Arming || m_state == State::Monitoring)) {
            acceptSamples(frame.payload);
        }
        break;
    case Wire::Kind::Error:
        if ((m_state == State::Capture && !m_received) || m_state == State::Arming) {
            const int code = quint8(frame.payload[3]);
            const int maximum = quint8(frame.payload[4]) | (quint8(frame.payload[5]) << 8);
            m_lastResetTarget.requiresReset = false;
            finish(code == 1 ? tr("设备拒绝采集，当前上限 %1 Hz").arg(maximum)
                             : tr("设备拒绝采集，错误码 %1").arg(code));
        }
        break;
    case Wire::Kind::Monitor:
        if (frame.payload[3] == 0 && (m_state == State::Arming || m_state == State::Monitoring)) {
            m_timer.stop();
            transition(State::Monitoring, tr("监听中，等待振动触发；可复位退出"));
        } else if (frame.payload[3] == 1 && m_groups && m_total && m_lastResetTarget.requiresReset &&
                   (m_state == State::Arming || m_state == State::Monitoring ||
                    m_state == State::Capture || m_state == State::Locked)) {
            m_timer.stop();
            const QString status = m_received == m_total
                ? tr("本轮采样完成，共 %1 组；监听中，等待下次触发").arg(m_received)
                : tr("本轮仅收到 %1 / %2 组；监听中，等待下次触发").arg(m_received).arg(m_total);
            m_received = 0;
            transition(State::Monitoring, status);
        }
        break;
    case Wire::Kind::None:
        break;
    }
}

void VibrationSession::acceptConfig(const Wire::Config &config)
{
    if (!config.address || Wire::baudRates[config.baud] != m_port.baud() || m_state == State::Writing) {
        return;
    }
    QString status = tr("配置已确认，设备待命");
    if (m_state == State::Probing) {
        const bool target = config.address == m_requested.address && config.baud == m_requested.baud;
        const bool fallback = m_probeAttempt > probesPerConfig &&
                              config.address == m_config.address && config.baud == m_config.baud;
        if ((!target && !fallback) || (config != m_requested && !m_probeAttempt)) {
            return;
        }
        status = config == m_requested ? tr("已确认新配置")
                                       : tr("已读回设备实际配置，请核对本次修改");
    } else if (m_state == State::Resetting) {
        status = m_resetProbeSent ? tr("设备已应答配置，恢复待命，曲线保留")
                                  : tr("收到设备启动报告，复位已确认，曲线保留");
    } else if (m_state == State::Capture || m_state == State::Arming ||
               m_state == State::Monitoring || m_state == State::Locked) {
        status = tr("收到设备启动报告，旧采集已中断，已校验曲线保留");
    }
    m_config = config;
    m_lastResetTarget = {m_port.name(), m_port.baud(), config.address, 0};
    finish(status);
}

void VibrationSession::acceptSamples(const QByteArray &frame)
{
    const bool resetting = m_state == State::Resetting;
    // 完整收齐上一轮时，即使完成状态丢失，下一帧也可以作为新一轮的首帧。
    if (m_state == State::Monitoring && m_total && m_received == m_total) {
        m_received = 0;
    }
    const int count = m_total ? int(std::min<quint64>(m_groups, m_total - m_received)) : m_groups;
    const auto samples = Wire::samples(frame, count);
    quint32 previous = m_lastSampleUs;
    if (!samples.isEmpty()) {
        for (qsizetype i = 0; i < samples.size(); ++i) {
            if ((m_received || i) && samples[i].us - previous != quint32(m_periodUs)) {
                if (!resetting) {
                    m_timer.stop();
                    transition(State::Locked, tr("采样时间不连续，已保留此前曲线；等待复位报告"));
                }
                return;
            }
            previous = samples[i].us;
        }
        m_plot->ingestBinary(samples, m_config.range, m_received == 0);
        m_lastSampleUs = previous;
        m_received += samples.size();
        if (resetting) {
            return; // 复位尚待确认，波形既不结束会话，也不延长复位超时。
        }
        if (m_total && m_received == m_total) {
            if (m_lastResetTarget.requiresReset) {
                m_timer.stop();
                transition(State::Monitoring, tr("本轮采样完成，共 %1 组；监听中，等待下次触发")
                           .arg(m_received));
            } else {
                finish(tr("有限采集完成，共 %1 组").arg(m_received));
            }
        } else {
            if (m_state == State::Arming || m_state == State::Monitoring) {
                transition(State::Capture, m_total ? tr("监听已触发，正在定时采样")
                                                   : tr("监听已触发，正在持续上报；可复位退出"));
            }
            m_timer.start(m_timeoutMs);
        }
    }
}

bool VibrationSession::acceptTrailingReport()
{
    // 复位前若出现半帧，常规解析器会继续等波形。到超时才核对完整的 43 尾帧。
    QByteArray tail = m_input.last(std::min<qsizetype>(7, m_input.size()));
    const auto frame = Wire::take(tail, resetAddress(), 0, false, {});
    if (frame.kind == Wire::Kind::Config) {
        acceptConfig(Wire::config(frame.payload));
        if (ready()) {
            m_input.clear();
            return true;
        }
    }
    return false;
}

void VibrationSession::startProbe()
{
    m_echo.clear();
    m_probeAttempt = 0;
    transition(State::Probing, tr("等待设备就绪并读回配置…"));
    m_timer.start(resetWaitMs);
}

void VibrationSession::probe()
{
    // 新配置优先；只有地址或波特率不同才需要第二条探测路径。
    const bool distinct = m_requested.address != m_config.address || m_requested.baud != m_config.baud;
    const int attempts = distinct ? 2 * probesPerConfig : probesPerConfig;
    while (m_probeAttempt < attempts) {
        const auto &target = m_probeAttempt++ < probesPerConfig ? m_requested : m_config;
        const int baud = Wire::baudRates[target.baud];
        if (baud != m_port.baud()) {
            m_input.clear();
            if (!m_port.changeBaud(baud)) {
                continue;
            }
        }
        if (send(Wire::query(target.address), probeTimeoutMs)) {
            return;
        }
    }
    m_config = {};
    finish(tr("未能读回配置，请确认串口波特率后重新读取"));
}

void VibrationSession::onTimeout()
{
    switch (m_state) {
    case State::Writing:
        startProbe();
        break;
    case State::Probing:
        probe();
        break;
    case State::Capture:
        if (!acceptTrailingReport()) {
            m_input.clear();
            transition(State::Locked, tr("采集超时，已保留曲线；可请求复位或等待启动报告"));
        }
        break;
    case State::Arming:
        if (!acceptTrailingReport()) {
            transition(State::Locked, tr("布防结果未确认，请复位设备后重试"));
        }
        break;
    case State::Resetting:
        if (acceptTrailingReport()) {
            break;
        }
        if (m_resetAcknowledged && !m_resetProbeSent) {
            // 只有已回填才补查。等待启动报告超时后，定向查询成功表示设备已重新待命。
            m_resetProbeSent = true;
            m_input.clear();
            transition(State::Resetting, tr("已收到复位回填，正在读回设备配置…"));
            if (!send(Wire::query(resetAddress()), commandTimeoutMs)) {
                failReset(tr("复位已回填，配置查询发送失败；可以重试"));
            }
        } else if (m_resetAcknowledged) {
            failReset(tr("复位已回填，但未收到启动报告或配置回复；可以重试"));
        } else if (m_resetGap.isActive()) {
            failReset(tr("未检测到可发送复位命令的串口间隙；可以重试"));
        } else if (m_resetAttempts >= maxResetAttempts) {
            failReset(tr("设备未回填复位命令，也未发启动报告；可以重试"));
        } else {
            waitForResetGap();
        }
        break;
    case State::Reading:
    case State::Discovering:
        finish(tr("设备未回应，请检查串口波特率和接线"));
        break;
    default:
        break;
    }
}

void VibrationSession::finish(const QString &status)
{
    m_timer.stop();
    m_resetGap.stop();
    m_echo.clear();
    m_streamProbe.clear();
    m_groups = 0;
    transition(m_config.address ? State::Ready : State::Listening, status);
}
