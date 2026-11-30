/** @file inclinometer_session.h
 * @brief 倾角仪协议会话，串口独占、写配置确认和采集状态统一由 C++ 管理。
 */
#pragma once
#include "inclinometer_protocol.h"
#include <QObject>
#include <QElapsedTimer>
#include <QTimer>
#include <QVariantList>
#include <functional>

class AccelController;
class SerialPortController;

class InclinometerSession final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool canRead READ canRead NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool canStop READ canStop NOTIFY changed)
    Q_PROPERTY(int address READ address NOTIFY changed)
    Q_PROPERTY(int baudCode READ baudCode NOTIFY changed)
    Q_PROPERTY(int modeCode READ modeCode NOTIFY changed)
    Q_PROPERTY(int lowPass READ lowPass NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QVariantList baudChoices READ baudChoices CONSTANT)
    Q_PROPERTY(QVariantList modeChoices READ modeChoices CONSTANT)
public:
    struct Port {
        std::function<bool()> claim;
        std::function<void()> release;
        std::function<bool(const QByteArray &)> send;
        std::function<int()> baud;
        std::function<bool(int)> changeBaud;
    };

    InclinometerSession(SerialPortController *serial, AccelController *plot);
    InclinometerSession(Port port, AccelController *plot);
    ~InclinometerSession() override;

    bool active() const { return m_phase != Phase::Off; }
    bool canRead() const { return m_phase == Phase::Listening || ready(); }
    bool ready() const { return m_phase == Phase::Ready; }
    bool canStop() const;
    int address() const { return m_config.address ? m_config.address : m_target; }
    int baudCode() const { return m_config.baud; }
    int modeCode() const { return m_config.mode; }
    int lowPass() const { return m_config.lowPass; }
    QString status() const { return m_status; }
    QVariantList baudChoices() const;
    QVariantList modeChoices() const;
    /** @brief 返回当前测量模式支持的软件低通档位。 */
    Q_INVOKABLE QVariantList lowPassChoices(int mode) const;
    /** @brief 申请串口独占，停止指定设备的旧采集后读回配置。地址 0 为单机模式。 */
    Q_INVOKABLE void enable(int address = 0);
    /** @brief 待命下释放串口。 */
    Q_INVOKABLE void disable();
    /** @brief 地址 0 为单机发现，其他值用于定向查询。 */
    Q_INVOKABLE void readConfig(int address);
    /** @brief 写入地址、波特率、模式或低通并查询生效值。 */
    Q_INVOKABLE void writeConfig(int field, int value);
    /** @brief 返回采集参数对应的带宽上限。 */
    Q_INVOKABLE int limit(int baud, int groups, int mask) const;
    /** @brief 开始问询、持续或监听，total 为十进制 uint32。 */
    Q_INVOKABLE void start(int mode, int hz, const QString &total, int groups, int mask,
                           int trigger, int axes, int threshold, int hits);
    /** @brief 发送停止命令，等待设备状态 02。 */
    Q_INVOKABLE void stopCapture();

    /** @brief 接收串口分段数据并重组完整回复。 */
    void ingest(const QByteArray &bytes);
    /** @brief 串口断开时放弃在途事务，保留波形。 */
    void disconnected();

signals:
    void changed();

private:
    enum class Phase { Off, StartingStop, Listening, Discovering, Reading, Ready, Echo,
                       Confirming, Capturing, Stopping, Uncertain };
    void transition(Phase phase, const QString &text);
    void onTimeout();
    void acceptInfo(const InclinometerProtocol::Config &config);
    void accept(const InclinometerProtocol::Frame &frame);
    void acceptSamples(QByteArrayView bytes);
    void requestConfig(quint8 address);
    void beginStop(Phase phase);
    void beginConfirmation();
    void sendProbe();
    void sendStop();
    void setCaptureTimeout();
    void captureEnded(const QString &text);

    Port m_port;
    AccelController *m_plot;
    QTimer m_timer;
    QElapsedTimer m_stopElapsed;
    QByteArray m_input, m_echo;
    InclinometerProtocol::Config m_config, m_requested;
    InclinometerProtocol::Request m_request;
    Phase m_phase = Phase::Off;
    QString m_status = tr("打开串口后启用倾角仪协议");
    quint8 m_target = 0;
    bool m_findStartupAddress = false;
    quint64 m_roundReceived = 0;
    bool m_waitingTrigger = false, m_first = true, m_newRound = false;
    bool m_finiteFrameLost = false;
    int m_probe = 0, m_stopAttempts = 0;
};
