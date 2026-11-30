/** @file vibration_session.h
 * @brief 振动设备串口会话：命令互斥、配置读回、复位重连和采集收尾。
 */
#pragma once

#include "vibration_protocol.h"
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <functional>

class AccelController;
class SerialPortController;

class VibrationSession final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool canRead READ canRead NOTIFY changed)
    Q_PROPERTY(bool canReset READ canReset NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(int address READ address NOTIFY changed)
    Q_PROPERTY(int baudCode READ baudCode NOTIFY changed)
    Q_PROPERTY(int range READ range NOTIFY changed)
    Q_PROPERTY(int hpf READ hpf NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QVariantList rates READ rates CONSTANT)
    Q_PROPERTY(QVariantList baudChoices READ baudChoices CONSTANT)
public:
    struct Port {
        std::function<bool()> claim; ///< 独占已打开的串口。
        std::function<void()> release; ///< 归还串口。
        std::function<bool(const QByteArray &)> send; ///< 完整入队，失败返回 false。
        std::function<int()> baud; ///< 当前串口速率，单位 bps。
        std::function<bool(int)> changeBaud; ///< 保持独占，切换已打开的串口速率。
        std::function<QString()> name; ///< 当前选择的串口名，用于限定断线后的复位目标。
    };

    VibrationSession(SerialPortController *serial, AccelController *plot);
    VibrationSession(Port port, AccelController *plot);
    ~VibrationSession() override;

    bool active() const { return m_state != State::Off; }
    bool canRead() const { return m_state == State::Listening || m_state == State::Ready; }
    bool ready() const { return m_state == State::Ready; }
    bool canReset() const;
    int address() const { return m_config.address; }
    int baudCode() const { return m_config.baud; }
    int range() const { return m_config.range; }
    int hpf() const { return m_config.hpf; }
    QString status() const { return m_status; }
    QVariantList rates() const;
    QVariantList baudChoices() const;

    /** @brief 独占串口并监听；由用户单独发起发现或采集。 */
    Q_INVOKABLE void enable();
    /** @brief 待命时可退出，采集中必须先断开串口或复位设备。 */
    Q_INVOKABLE void disable();
    /** @brief 发送单机发现，随后以返回地址定向查询。 */
    Q_INVOKABLE void readConfig();
    /** @brief 提交一个字段：0 地址、1 波特率档、2 量程、3 高通档。 */
    Q_INVOKABLE void writeConfig(int field, int value);
    /** @brief 采集准入上限，单位 Hz。 */
    Q_INVOKABLE int limit(int baud, int groups) const;
    /** @brief 发起有限或持续采集；total 以十进制文本传入，避免截断 uint32。 */
    Q_INVOKABLE void startCapture(int hz, const QString &total, int groups);
    /** @brief 发送监听布防；阈值单位 mg，等待单位秒，0 为无限等待。 */
    Q_INVOKABLE void startListening(int hz, int groups, int axes, int thresholdMg,
                                   int hits, int durationSeconds);
    /** @brief 用当前设备地址请求复位，采集期间等待 RS485 接收间隙。 */
    Q_INVOKABLE void resetDevice();

    /** @brief 消费独占串口的原始字节，支持任意分段。 */
    void ingest(const QByteArray &data);
    /** @brief 串口断开时结束会话，保留已收到的曲线。 */
    void disconnected();

signals:
    void changed();

private slots:
    void onTimeout();

private:
    enum class State {
        Off,         ///< 未占用串口。
        Listening,   ///< 监听启动报告，或等待用户发现设备。
        Ready,       ///< 配置已确认，可以执行命令。
        Discovering, ///< 等待单机发现回复。
        Reading,     ///< 等待定向配置回复。
        Writing,     ///< 等待写入回填。
        Probing,     ///< 按新旧配置有界探测提交结果。
        Capture,     ///< 接收波形或采集准入错误。
        Arming,      ///< 已发送布防请求，等待设备建立基准及回复。
        Monitoring,  ///< 已布防，静默等待触发。
        Resetting,   ///< 等待总线静默、回填或复位后的启动报告。
        Locked       ///< 监听采完或采集中断，等待设备复位。
    };

    struct ResetTarget {
        QString portName; ///< 识别到该地址时使用的串口。
        int baud = 0; ///< 识别时的实际波特率，单位 bps。
        quint8 address = 0; ///< 只用于定向复位，不能代替本次连接的配置报告。
        int groups = 0; ///< 已知的采集帧组数，用于跳过重连前的旧波形。
        bool requiresReset = false; ///< 连续或监听模式锁在重开同一串口时保留。
    };

    void transition(State state, const QString &status);
    bool send(const QByteArray &frame, int timeoutMs);
    void accept(const VibrationProtocol::Frame &frame);
    void acceptConfig(const VibrationProtocol::Config &config);
    void acceptSamples(const QByteArray &frame);
    void prepareCapture(int periodUs, quint32 total, int groups, bool requiresReset);
    bool acceptTrailingReport();
    quint8 resetAddress() const;
    void observeStream(const QByteArray &data);
    void waitForResetGap();
    void sendReset();
    void failReset(const QString &status);
    int resetGapMs() const;
    void startProbe();
    void probe();
    void finish(const QString &status);

    Port m_port;
    AccelController *m_plot;
    QTimer m_timer;
    QTimer m_resetGap;
    QByteArray m_input;
    QByteArray m_echo;
    QByteArray m_streamProbe; ///< 未知地址时保留最近两个完整波形帧及可能的残段。
    VibrationProtocol::Config m_config;
    VibrationProtocol::Config m_requested;
    ResetTarget m_lastResetTarget;
    QString m_status = tr("启用后监听启动报告，可手动读取设备配置");
    State m_state = State::Off;
    quint8 m_queryAddress = 0;
    int m_probeAttempt = 0;
    int m_resetAttempts = 0;
    bool m_resetAcknowledged = false;
    bool m_resetProbeSent = false; ///< 回填已确认但启动报告丢失时，只补查一次配置。
    int m_groups = 0;
    int m_periodUs = 0;
    int m_timeoutMs = 0;
    quint32 m_total = 0;
    quint64 m_received = 0;
    quint32 m_lastSampleUs = 0;
};
