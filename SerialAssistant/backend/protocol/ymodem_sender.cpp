/**
 * @file ymodem_sender.cpp
 * @brief 协议层：YMODEM-CRC 握手、逐块确认、重试及批次结束。
 * @note Qt 事件循环驱动，无阻塞等待；依据 Forsberg 协议参考独立实现。
 */
#include "ymodem_sender.h"
#include <QFileInfo>

namespace {
constexpr quint8 ack = 0x06, nak = 0x15, can = 0x18, crcRequest = 'C';
constexpr int maxRetries = 10;
}

YmodemSender::YmodemSender(QObject* parent) : QObject(parent)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &YmodemSender::timeout);
}

bool YmodemSender::prepareFile(const QString& path)
{
    if (active()) return false;
    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable()) {
        fail(QStringLiteral("文件不存在或不可读"));
        return false;
    }
    m_path = info.absoluteFilePath();
    m_fileName = info.fileName();
    m_wireName = m_fileName;
    // NOTE：传统接收端按 ASCII 解析头，中文路径只影响本地读取。
    for (const QChar c : m_fileName) {
        if (c.unicode() < 33 || c.unicode() > 126) {
            m_wireName = QStringLiteral("firmware.bin");
            break;
        }
    }
    m_total = info.size();
    m_confirmed = 0;
    m_retries = 0;
    m_error.clear();
    m_status = QStringLiteral("文件已就绪");
    Q_EMIT changed();
    return true;
}

bool YmodemSender::start(int blockSize, int replyTimeoutMs, int handshakeTimeoutMs)
{
    if (active()) return false;
    if (m_path.isEmpty() || (blockSize != 128 && blockSize != 1024) ||
        replyTimeoutMs <= 0 || handshakeTimeoutMs <= 0) {
        fail(QStringLiteral("请选择文件并使用有效的块大小和超时"));
        return false;
    }
    m_file.setFileName(m_path);
    if (!m_file.open(QIODevice::ReadOnly)) {
        fail(QStringLiteral("打开文件失败：%1").arg(m_file.errorString()));
        return false;
    }
    m_total = m_file.size();
    if (m_wireName.toLatin1().size() + QByteArray::number(m_total).size() + 2 > 128) {
        m_file.close();
        fail(QStringLiteral("文件名太长，无法放入 YMODEM 文件头"));
        return false;
    }
    m_confirmed = 0;
    m_number = 1;
    m_blockSize = blockSize;
    m_replyTimeout = replyTimeoutMs;
    m_attempts = m_retries = m_cancelCount = 0;
    m_error.clear();
    m_lastPacket.clear();
    m_state = State::StartC;
    m_status = QStringLiteral("等待接收端发送 C（最多 %1 秒）").arg(handshakeTimeoutMs / 1000);
    m_timer.start(handshakeTimeoutMs);
    Q_EMIT changed();
    return true;
}

double YmodemSender::progress() const
{
    if (m_total == 0) return m_status == QStringLiteral("发送完成") ? 1.0 : 0.0;
    return static_cast<double>(m_confirmed) / static_cast<double>(m_total);
}

void YmodemSender::retry()
{
    if (++m_attempts > maxRetries) { fail(QStringLiteral("接收端未确认，重试次数已用尽")); return; }
    ++m_retries;
    if (m_state == State::DataC) m_state = State::HeaderAck;
    if (m_state == State::FinalC) m_state = State::EotAck;
    m_status = QStringLiteral("等待确认，重传 %1/%2").arg(m_attempts).arg(maxRetries);
    m_timer.start(m_replyTimeout);
    Q_EMIT changed();
    Q_EMIT frameReady(m_lastPacket);
}

void YmodemSender::timeout()
{
    if (m_state == State::StartC) fail(QStringLiteral("等待接收端 C 超时，请先启用设备的 YMODEM 接收"));
    else if (active()) retry();
}

void YmodemSender::receive(const QByteArray& data)
{
    for (const unsigned char c : data) {
        if (!active()) return;
        if (c == can) {
            if (++m_cancelCount >= 2) finish(false, QStringLiteral("接收端取消了传输"), false);
            continue;
        }
        m_cancelCount = 0;
        switch (m_state) {
        case State::StartC:
            if (c == crcRequest) { sendHeader(); return; }
            break;
        case State::HeaderAck:
            if (c == ack) { m_state = State::DataC; m_timer.start(m_replyTimeout); }
            else if (c == nak) retry();
            else if (c == crcRequest) { retry(); return; }
            break;
        case State::DataC:
            if (c == crcRequest) { sendData(); return; }
            else if (c == nak) retry();
            break;
        case State::DataAck:
            if (c == ack) {
                m_confirmed += m_pendingSize;
                ++m_number; // NOTE：YMODEM 数据块序号按 8 位自然回绕。
                sendData();
                return; // 同一串口读批次中的额外 ACK 不能确认刚发出的下一块。
            }
            if (c == nak || (c == crcRequest && m_confirmed == 0)) { retry(); return; }
            break;
        case State::EotAck:
            if (c == nak) { retry(); return; }
            else if (c == ack) { m_state = State::FinalC; m_timer.start(m_replyTimeout); }
            else if (c == crcRequest) { sendFinalHeader(); return; }
            break;
        case State::FinalC:
            if (c == crcRequest) { sendFinalHeader(); return; }
            else if (c == nak) { retry(); return; }
            break;
        case State::FinalAck:
            if (c == ack) finish(true, QStringLiteral("发送完成"), false);
            else if (c == nak || c == crcRequest) { retry(); return; }
            break;
        case State::Idle: break;
        }
    }
}

void YmodemSender::finish(bool success, const QString& message, bool sendCancel)
{
    const bool wasActive = active();
    m_timer.stop();
    m_state = State::Idle;
    m_file.close();
    m_status = message;
    m_error = success ? QString() : message;
    if (!success && wasActive) Q_EMIT outputDiscardRequested();
    if (sendCancel && wasActive) Q_EMIT frameReady(QByteArray(8, static_cast<char>(can)));
    Q_EMIT changed();
    if (wasActive) Q_EMIT finished(success, message);
}

void YmodemSender::cancel()
{
    if (active()) finish(false, QStringLiteral("已取消发送"), true);
}

void YmodemSender::fail(const QString& message)
{
    finish(false, message, active());
}
