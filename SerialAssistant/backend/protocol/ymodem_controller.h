/**
 * @file ymodem_controller.h
 * @brief 应用后端：文件选择、串口独占和 YMODEM 界面状态。
 * @note 面向 Qt 桌面事件循环，不依赖固件内核；协议由 YmodemSender 管理。
 */
#ifndef SERIAL_ASSISTANT_YMODEM_CONTROLLER_H
#define SERIAL_ASSISTANT_YMODEM_CONTROLLER_H
#include "ymodem_sender.h"
#include "firmware_upgrade.h"
#include <QUrl>

class SerialPortController;

/** @brief 将独立协议状态机接入已有串口服务，不另开第二个串口实例。 */
class YmodemController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString fileName READ fileName NOTIFY changed)
    Q_PROPERTY(QString wireFileName READ wireFileName NOTIFY changed)
    Q_PROPERTY(qint64 totalBytes READ totalBytes NOTIFY changed)
    Q_PROPERTY(qint64 sentBytes READ sentBytes NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY changed)
    Q_PROPERTY(QString statusText READ statusText NOTIFY changed)
    Q_PROPERTY(QString errorText READ errorText NOTIFY changed)
    Q_PROPERTY(int retryCount READ retryCount NOTIFY changed)
    Q_PROPERTY(int blockSize READ blockSize WRITE setBlockSize NOTIFY changed)
    Q_PROPERTY(bool firmwareMode READ firmwareMode WRITE setFirmwareMode NOTIFY changed)
public:
    explicit YmodemController(SerialPortController* serial, QObject* parent = nullptr);
    ~YmodemController() override;
    bool active() const { return m_sender.active() || m_upgrade.active(); }
    QString fileName() const { return m_sender.fileName(); }
    QString wireFileName() const { return m_sender.wireFileName(); }
    qint64 totalBytes() const { return m_firmwareResult ? m_upgrade.totalBytes() : m_sender.totalBytes(); }
    qint64 sentBytes() const { return m_firmwareResult ? m_upgrade.sentBytes() : m_sender.sentBytes(); }
    double progress() const { return m_firmwareResult ? m_upgrade.progress() : m_sender.progress(); }
    QString statusText() const { return m_firmwareResult ? m_upgrade.statusText() : m_sender.statusText(); }
    QString errorText() const { return m_firmwareResult ? m_upgrade.errorText() : m_sender.errorText(); }
    int retryCount() const { return m_firmwareResult ? m_upgrade.retryCount() : m_sender.retryCount(); }
    bool firmwareMode() const { return m_firmwareMode; }
    /** @brief 空闲时选择通用发送或项目固件完整升级流程。 */
    void setFirmwareMode(bool enabled);
    int blockSize() const { return m_blockSize; }
    /** @brief 空闲时切换数据块大小。 */
    void setBlockSize(int size);
    /** @brief 选择本地文件；URL 可含中文与空格。 */
    Q_INVOKABLE bool selectFile(const QUrl& url);
    /** @brief 用户明确开始后申请串口独占并等待接收端握手。 */
    Q_INVOKABLE void start();
    /** @brief 清理待发数据，通知接收端取消，并释放串口。 */
    Q_INVOKABLE void cancel();
signals:
    void changed();
    void completed(bool success, const QString& message);
private:
    SerialPortController* m_serial;
    YmodemSender m_sender;
    FirmwareUpgrade m_upgrade;
    QString m_path;
    bool m_firmwareMode = false, m_firmwareResult = false;
    int m_blockSize = 1024;
};
#endif
