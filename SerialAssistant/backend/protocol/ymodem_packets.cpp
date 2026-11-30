/**
 * @file ymodem_packets.cpp
 * @brief 协议层：YMODEM 帧构造、CRC 与流式文件读取。
 * @note Qt 桌面事件循环调用，单次最多读取 1024 字节，不持有串口实例。
 */
#include "ymodem_sender.h"

quint16 YmodemSender::crc16(const QByteArray& data)
{
    quint16 crc = 0;
    for (const unsigned char byte : data) {
        crc ^= static_cast<quint16>(byte) << 8;
        for (int i = 0; i < 8; ++i)
            crc = static_cast<quint16>((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return crc;
}

QByteArray YmodemSender::packet(quint8 number, const QByteArray& payload)
{
    QByteArray frame;
    frame.reserve(payload.size() + 5);
    frame.append(payload.size() == 128 ? '\x01' : '\x02');
    frame.append(static_cast<char>(number));
    frame.append(static_cast<char>(~number));
    frame.append(payload);
    const quint16 crc = crc16(payload);
    frame.append(static_cast<char>(crc >> 8));
    frame.append(static_cast<char>(crc & 0xff));
    return frame;
}

void YmodemSender::sendPacket(State state, const QByteArray& frame, const QString& status)
{
    m_state = state;
    m_lastPacket = frame;
    m_attempts = 0;
    m_status = status;
    m_timer.start(m_replyTimeout);
    Q_EMIT changed();
    Q_EMIT frameReady(frame);
}

void YmodemSender::sendHeader()
{
    QByteArray payload(128, '\0');
    const QByteArray name = m_wireName.toLatin1();
    const QByteArray size = QByteArray::number(m_total);
    payload.replace(0, name.size(), name);
    payload.replace(name.size() + 1, size.size(), size);
    sendPacket(State::HeaderAck, packet(0, payload), QStringLiteral("发送文件头，等待确认"));
}

void YmodemSender::sendData()
{
    if (m_confirmed == m_total) { sendEot(); return; }
    if (m_file.size() != m_total) { fail(QStringLiteral("发送期间文件大小发生变化")); return; }
    const qint64 remaining = m_total - m_confirmed;
    const int size = m_blockSize == 128 || remaining <= 128 ? 128 : 1024;
    m_pendingSize = static_cast<int>(qMin<qint64>(remaining, size));
    QByteArray payload = m_file.read(m_pendingSize);
    if (payload.size() != m_pendingSize) { fail(QStringLiteral("读取文件失败或文件已被截断")); return; }
    payload.append(QByteArray(size - payload.size(), '\x1a'));
    sendPacket(State::DataAck, packet(m_number, payload), QStringLiteral("发送数据，等待确认"));
}

void YmodemSender::sendEot()
{
    sendPacket(State::EotAck, QByteArray(1, '\x04'), QStringLiteral("数据已确认，等待文件结束确认"));
}

void YmodemSender::sendFinalHeader()
{
    sendPacket(State::FinalAck, packet(0, QByteArray(128, '\0')), QStringLiteral("发送空文件头，结束批次"));
}

