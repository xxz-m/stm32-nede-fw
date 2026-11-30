/**
 * @file serial_port_controller.h
 * @brief Serial port IO service for SerialAssistant.
 */

#ifndef SERIAL_ASSISTANT_SERIAL_PORT_CONTROLLER_H
#define SERIAL_ASSISTANT_SERIAL_PORT_CONTROLLER_H

#include <QObject>
#include <QSerialPort>
#include <QTimer>
#include <QVariantList>

class SettingsManager;

/**
 * Owns QSerialPort and exposes raw asynchronous serial IO to the application.
 */
class SerialPortController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList ports READ ports NOTIFY portsChanged)
    Q_PROPERTY(QString portName READ portName WRITE setPortName NOTIFY portNameChanged)
    Q_PROPERTY(int baudRate READ baudRate WRITE setBaudRate NOTIFY baudRateChanged)
    Q_PROPERTY(int dataBits READ dataBits WRITE setDataBits NOTIFY dataBitsChanged)
    Q_PROPERTY(int parity READ parity WRITE setParity NOTIFY parityChanged)
    Q_PROPERTY(int stopBits READ stopBits WRITE setStopBits NOTIFY stopBitsChanged)
    Q_PROPERTY(int flowControl READ flowControl WRITE setFlowControl NOTIFY flowControlChanged)
    Q_PROPERTY(bool dtrEnabled READ dtrEnabled WRITE setDtrEnabled NOTIFY dtrEnabledChanged)
    Q_PROPERTY(bool rtsEnabled READ rtsEnabled WRITE setRtsEnabled NOTIFY rtsEnabledChanged)
    Q_PROPERTY(bool autoOpen READ autoOpen WRITE setAutoOpen NOTIFY autoOpenChanged)
    Q_PROPERTY(bool rememberPort READ rememberPort WRITE setRememberPort NOTIFY rememberPortChanged)
    Q_PROPERTY(QVariantList baudRateOptions READ baudRateOptions CONSTANT)
    Q_PROPERTY(QVariantList dataBitsOptions READ dataBitsOptions CONSTANT)
    Q_PROPERTY(QVariantList parityOptions READ parityOptions CONSTANT)
    Q_PROPERTY(QVariantList stopBitsOptions READ stopBitsOptions CONSTANT)
    Q_PROPERTY(QVariantList flowControlOptions READ flowControlOptions CONSTANT)
    Q_PROPERTY(bool isOpen READ isOpen NOTIFY isOpenChanged)
    Q_PROPERTY(bool transferActive READ transferActive NOTIFY transferActiveChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)

public:
    explicit SerialPortController(SettingsManager* settingsManager, QObject* parent = nullptr);
    ~SerialPortController() override;

    [[nodiscard]] QVariantList ports() const;
    [[nodiscard]] QString portName() const;
    [[nodiscard]] int baudRate() const;
    [[nodiscard]] int dataBits() const;
    [[nodiscard]] int parity() const;
    [[nodiscard]] int stopBits() const;
    [[nodiscard]] int flowControl() const;
    [[nodiscard]] bool dtrEnabled() const;
    [[nodiscard]] bool rtsEnabled() const;
    [[nodiscard]] bool autoOpen() const;
    [[nodiscard]] bool rememberPort() const;
    [[nodiscard]] QVariantList baudRateOptions() const;
    [[nodiscard]] QVariantList dataBitsOptions() const;
    [[nodiscard]] QVariantList parityOptions() const;
    [[nodiscard]] QVariantList stopBitsOptions() const;
    [[nodiscard]] QVariantList flowControlOptions() const;
    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] QString errorText() const;

    void setPortName(const QString& portName);
    void setBaudRate(int baudRate);
    void setDataBits(int dataBits);
    void setParity(int parity);
    void setStopBits(int stopBits);
    void setFlowControl(int flowControl);
    void setDtrEnabled(bool dtrEnabled);
    void setRtsEnabled(bool rtsEnabled);
    void setAutoOpen(bool autoOpen);
    void setRememberPort(bool rememberPort);

    Q_INVOKABLE void refreshPorts();
    Q_INVOKABLE void openPort();
    Q_INVOKABLE void closePort();
    Q_INVOKABLE bool writeBytes(const QByteArray& data);

    /** @brief 申请 8N1 协议独占；V0.4 额外要求无流控，所有协议要求发送队列已排空。 */
    bool beginTransfer(QObject* owner, bool requireNoFlow = false);
    /** @brief 仅允许当前传输所有者写入原始协议帧。 */
    bool writeTransferBytes(QObject* owner, const QByteArray& data);
    /** @brief 独占方在收发切换点更改速率；单位 bps，端口保持打开。 */
    bool setTransferBaudRate(QObject* owner, int baud);
    /** @brief 取消时丢弃尚未写出的文件数据。 */
    void clearTransferOutput(QObject* owner);
    /** @brief 释放属于调用方的文件传输占用。 */
    void endTransfer(QObject* owner);
    bool transferActive() const { return m_transferOwner != nullptr; }

signals:
    void portsChanged();
    void portNameChanged();
    void baudRateChanged();
    void dataBitsChanged();
    void parityChanged();
    void stopBitsChanged();
    void flowControlChanged();
    void dtrEnabledChanged();
    void rtsEnabledChanged();
    void autoOpenChanged();
    void rememberPortChanged();
    void isOpenChanged();
    void statusTextChanged();
    void errorTextChanged();
    void dataReceived(const QByteArray& data);
    void bytesWritten(qint64 bytes);
    void errorOccurred(const QString& message);
    void transferActiveChanged();
    void transferDataReceived(const QByteArray& data);

private slots:
    void readAvailableData();
    void handleSerialError(QSerialPort::SerialPortError error);

private:
    void applySettings();
    void tryAutoOpen();
    void setStatusText(const QString& statusText);
    void setErrorText(const QString& errorText);
    void closeForParameterChange();

    SettingsManager* m_settingsManager;
    QSerialPort m_serialPort;
    QObject* m_transferOwner = nullptr;
    QMetaObject::Connection m_transferOwnerConnection;
    QVariantList m_ports;
    QTimer m_refreshTimer;
    QString m_portName;
    int m_baudRate;
    int m_dataBits;
    int m_parity;
    int m_stopBits;
    int m_flowControl;
    bool m_dtrEnabled;
    bool m_rtsEnabled;
    bool m_autoOpen;
    bool m_rememberPort;
    bool m_autoOpenAttempted = false;
    QString m_statusText;
    QString m_errorText;
};

#endif
