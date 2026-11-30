/** @file firmware_upgrade.h
 * @brief 固件升级控制状态机；Qt 事件循环，无串口所有权，独立实现。
 */
#ifndef FIRMWARE_UPGRADE_H
#define FIRMWARE_UPGRADE_H
#include "firmware_package.h"
#include "ymodem_sender.h"
/** @brief 将进入 Boot、YMODEM、安装确认和 App 版本确认串成有界流程。 */
class FirmwareUpgrade final : public QObject {
    Q_OBJECT
public:
    explicit FirmwareUpgrade(QObject* parent = nullptr);
    /** @brief 校验文件并请求进入 Boot；调用方须已取得串口独占。 */
    bool start(const QString& path, int blockSize, int intervalMs = 500, int attempts = 30,
               int packetTimeoutMs = 10000);
    /** @brief 输入串口原始字节，按阶段分流文本和 YMODEM。 */
    void receive(const QByteArray& bytes);
    /** @brief 取消或报告端口故障，停止所有后续动作。 */
    void cancel();
    void fail(const QString& error);
    bool active() const { return m_stage != Stage::Idle; }
    QString statusText() const { return m_status; }
    QString errorText() const { return m_error; }
    qint64 sentBytes() const { return m_sender.sentBytes(); }
    qint64 totalBytes() const { return m_sender.totalBytes(); }
    double progress() const { return m_sender.progress(); }
    int retryCount() const { return m_sender.retryCount(); }
signals:
    void changed();
    void frameReady(const QByteArray& bytes);
    void discardOutput();
    void finished(bool success, const QString& message);
private:
    enum class Stage { Idle, Connecting, Transfer, Checking, Starting, AppVersion };
    void line(const QByteArray& bytes);
    void timeout();
    void finish(bool success, const QString& message);
    void command(const QByteArray& bytes);
    FirmwarePackage m_package;
    YmodemSender m_sender;
    QTimer m_timer;
    QByteArray m_line;
    Stage m_stage = Stage::Idle;
    QString m_status, m_error;
    int m_blockSize = 1024, m_attempts = 0, m_limit = 30;
    int m_packetTimeout = 10000;
};
#endif
