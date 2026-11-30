/**
 * @file ymodem_sender.h
 * @brief 协议层：事件驱动的 YMODEM 单文件发送器。
 * @note 面向 Qt 桌面程序，无固件内核和串口所有权；按公开协议独立实现。
 */
#ifndef SERIAL_ASSISTANT_YMODEM_SENDER_H
#define SERIAL_ASSISTANT_YMODEM_SENDER_H

#include <QFile>
#include <QObject>
#include <QTimer>

/** @brief 以帧信号连接异步传输端口，只按确认的数据量更新进度。 */
class YmodemSender final : public QObject
{
    Q_OBJECT
public:
    explicit YmodemSender(QObject* parent = nullptr);
    /** @brief 选择本地文件；传输中拒绝更换，不提前打开串口。 */
    bool prepareFile(const QString& path);
    /** @brief 开始握手；测试可缩短超时，数据块仅允许 128 或 1024 字节。 */
    bool start(int blockSize = 1024, int replyTimeoutMs = 10000, int handshakeTimeoutMs = 60000);
    /** @brief 输入原始接收字节，支持控制字拆包与 ACK/C 合包。 */
    void receive(const QByteArray& data);
    /** @brief 用户取消，发送 CAN 并结束会话。 */
    void cancel();
    /** @brief 报告端口或文件错误，停止定时器并结束会话。 */
    void fail(const QString& message);

    bool active() const { return m_state != State::Idle; }
    QString fileName() const { return m_fileName; }
    QString wireFileName() const { return m_wireName; }
    qint64 totalBytes() const { return m_total; }
    qint64 sentBytes() const { return m_confirmed; }
    double progress() const;
    QString statusText() const { return m_status; }
    QString errorText() const { return m_error; }
    int retryCount() const { return m_retries; }
    /** @brief CRC16-XMODEM，初值 0，多项式 0x1021，网络字节序发送。 */
    static quint16 crc16(const QByteArray& data);

signals:
    void changed();
    void frameReady(const QByteArray& frame);
    void outputDiscardRequested();
    void finished(bool success, const QString& message);

private:
    enum class State { Idle, StartC, HeaderAck, DataC, DataAck, EotAck, FinalC, FinalAck };
    void sendPacket(State state, const QByteArray& frame, const QString& status);
    void sendHeader();
    void sendData();
    void sendEot();
    void sendFinalHeader();
    void retry();
    void timeout();
    void finish(bool success, const QString& message, bool sendCancel);
    static QByteArray packet(quint8 number, const QByteArray& payload);

    QFile m_file;
    QString m_path, m_fileName, m_wireName;
    QString m_status = QStringLiteral("请选择文件");
    QString m_error;
    QTimer m_timer;
    State m_state = State::Idle;
    QByteArray m_lastPacket;
    qint64 m_total = 0, m_confirmed = 0;
    int m_blockSize = 1024, m_pendingSize = 0;
    int m_replyTimeout = 10000, m_attempts = 0, m_retries = 0, m_cancelCount = 0;
    quint8 m_number = 1;
};
#endif
