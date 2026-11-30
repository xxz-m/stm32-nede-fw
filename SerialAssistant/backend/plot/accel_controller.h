/** @file accel_controller.h
 * @brief 波形数据后端：有界缓存、会话/丢号检查、日志导入、CSV导出和批量UI通知。
 */
#pragma once
#include "../protocol/adxl355_parser.h"
#include "../protocol/vibration_protocol.h"
#include "../protocol/inclinometer_protocol.h"
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <deque>

class AccelController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(int pointCount READ pointCount NOTIFY changed)
    Q_PROPERTY(double bufferSeconds READ bufferSeconds NOTIFY changed)
    Q_PROPERTY(int historySeconds READ historySeconds CONSTANT)
    Q_PROPERTY(qulonglong received READ received NOTIFY changed)
    Q_PROPERTY(qulonglong missing READ missing NOTIFY changed)
    Q_PROPERTY(qulonglong invalid READ invalid NOTIFY changed)
    Q_PROPERTY(qulonglong duplicates READ duplicates NOTIFY changed)
    Q_PROPERTY(int resets READ resets NOTIFY changed)
    Q_PROPERTY(double x READ x NOTIFY changed)
    Q_PROPERTY(double y READ y NOTIFY changed)
    Q_PROPERTY(double z READ z NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool deviceError READ deviceError NOTIFY changed)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    Q_PROPERTY(int fields READ fields NOTIFY changed)
public:
    static constexpr int binaryHistorySeconds = 120;

    explicit AccelController(QObject *parent=nullptr);
    int pointCount() const { return int(m_samples.size()); }
    /** @brief 缓存首末样本的实际时间跨度，单位秒。 */
    double bufferSeconds() const;
    int historySeconds() const { return binaryHistorySeconds; }
    qulonglong received() const { return m_received; }
    qulonglong missing() const { return m_missing; }
    qulonglong invalid() const { return m_invalid; }
    qulonglong duplicates() const { return m_duplicates; }
    int resets() const { return m_resets; }
    double x() const { return m_samples.empty()?0:m_samples.back().mg[0]; }
    double y() const { return m_samples.empty()?0:m_samples.back().mg[1]; }
    double z() const { return m_samples.empty()?0:m_samples.back().mg[2]; }
    QString status() const { return m_status; }
    bool deviceError() const { return m_deviceError; }
    bool paused() const { return m_paused; }
    int fields() const { return m_samples.empty() ? 0 : m_samples.back().inclinationMask; }
    void setPaused(bool paused);
    /** @brief 接收原始串口字节；不等待，不使用终端区的时间戳或HEX文本。 */
    void ingest(const QByteArray &bytes);
    /** @brief 向现有缓存追加一批 V0.4 样本；首批开始新曲线，时间按微秒展开。 */
    void ingestBinary(const QList<VibrationProtocol::Sample> &samples, int range, bool first);
    /** @brief 批量加入已校验的倾角样本，未选择时间戳时按请求周期绘制横轴。 */
    void ingestInclination(const QList<InclinometerProtocol::Sample> &samples, quint8 mask,
                           quint32 nominalUs, bool first, bool newRound);
    /** @brief 将检测到的 CRC 错误合并到波形统计。 */
    void noteBadFrames(int count);
    /** @brief 端口/独占传输切换时清除半行，下一条有效数据开启新图段。 */
    void resetInput();
    void setLiveConnected(bool connected) { m_live=connected; resetInput(); }
    const std::deque<AccelSample>& samples() const { return m_samples; }
    Q_INVOKABLE void clear();
    /** @brief 导入纯设备日志或带Rx时间戳的拆行日志；最大8MiB。 */
    Q_INVOKABLE bool loadLog(const QUrl &url);
    /** @brief 导出当前有界缓存为CSV，含设备序号/毫秒、原始计数及mg。 */
    Q_INVOKABLE bool exportCsv(const QUrl &url);
signals:
    void changed();
    void pausedChanged();
    void operationFinished(bool success,const QString &message);
private:
    void accept(const AccelFrame &frame);
    void notify();
    Adxl355Parser m_parser;
    std::deque<AccelSample> m_samples;
    QTimer m_refresh;
    quint64 m_received=0,m_missing=0,m_invalid=0,m_duplicates=0,m_elapsed=0;
    quint32 m_lastSeq=0,m_lastMs=0;
    quint32 m_lastUs=0;
    int m_resets=0;
    bool m_started=false,m_paused=false,m_live=false,m_deviceError=false;
    QString m_status=QStringLiteral("等待 ADXL355 数据；也可导入串口日志");
};
