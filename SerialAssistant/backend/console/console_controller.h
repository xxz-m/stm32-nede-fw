/**
 * @file console_controller.h
 * @brief Receive-side console backend controller.
 */

#ifndef SERIAL_ASSISTANT_CONSOLE_CONTROLLER_H
#define SERIAL_ASSISTANT_CONSOLE_CONTROLLER_H

#include <QByteArray>
#include <QDateTime>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QVariantList>

#include "../../models/console_record_model.h"

class SerialPortController;
class SettingsManager;

/**
 * Converts incoming serial bytes into bounded console records and statistics;
 * also tracks the latest device position reported over MQTT.
 */
class ConsoleController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ConsoleRecordModel* records READ records CONSTANT)
    Q_PROPERTY(bool receivePaused READ receivePaused WRITE setReceivePaused NOTIFY receivePausedChanged)
    Q_PROPERTY(qulonglong rxBytes READ rxBytes NOTIFY statisticsChanged)
    Q_PROPERTY(qulonglong rxFrames READ rxFrames NOTIFY statisticsChanged)
    Q_PROPERTY(bool hasPosition READ hasPosition NOTIFY positionChanged)
    Q_PROPERTY(double lastLon READ lastLon NOTIFY positionChanged)
    Q_PROPERTY(double lastLat READ lastLat NOTIFY positionChanged)
    Q_PROPERTY(QVariantList trackPoints READ trackPoints NOTIFY trackChanged)
    Q_PROPERTY(double mapLon READ mapLon NOTIFY positionChanged)
    Q_PROPERTY(double mapLat READ mapLat NOTIFY positionChanged)
    Q_PROPERTY(QVariantList mapTrackPoints READ mapTrackPoints NOTIFY trackChanged)

public:
    ConsoleController(SerialPortController* serialController,
                      ConsoleRecordModel* recordModel,
                      SettingsManager* settingsManager,
                      QObject* parent = nullptr);

    [[nodiscard]] ConsoleRecordModel* records() const;
    [[nodiscard]] bool receivePaused() const;
    [[nodiscard]] qulonglong rxBytes() const;
    [[nodiscard]] qulonglong rxFrames() const;
    [[nodiscard]] bool hasPosition() const;
    [[nodiscard]] double lastLon() const;
    [[nodiscard]] double lastLat() const;
    [[nodiscard]] QVariantList trackPoints() const;
    /** 以上三者是同一份位置的 GCJ-02 版本，供高德底图使用。 */
    [[nodiscard]] double mapLon() const;
    [[nodiscard]] double mapLat() const;
    [[nodiscard]] QVariantList mapTrackPoints() const;

    void setReceivePaused(bool receivePaused);

    Q_INVOKABLE void clear();
    /** @brief 建议的 TXT 保存路径，默认放到文档目录。 */
    Q_INVOKABLE QUrl defaultExportFile() const;
    /** @brief 将缓存记录安全写入 UTF-8 TXT；通过 exportFinished 报告结果。 */
    Q_INVOKABLE bool exportTextFile(const QUrl& fileUrl, bool hexDisplay = false);
    /** 只清空位置轨迹，保留已收到的记录和统计。 */
    Q_INVOKABLE void clearTrack();

    /** 云端报文到达；按设置决定显示可读摘要还是原始 JSON。 */
    void appendCloudMessage(const QString& topic, const QString& payload);
    /** 本地发出的云端报文回显。 */
    void appendCloudPublished(const QString& topic, const QString& payload);

signals:
    void exportFinished(bool success, const QString& message);
    void receivePausedChanged();
    void statisticsChanged();
    void positionChanged();
    void trackChanged();

private slots:
    void appendReceivedBytes(const QByteArray& data);
    void flushReceivedData();

private:
    void commitRecord(const QByteArray& data, const QDateTime& timestamp);
    /** 从上报报文里取坐标并更新轨迹；报文里没有坐标时不做任何事。 */
    void updatePosition(const QByteArray& payload);
    void resetPosition();

    ConsoleRecordModel* m_recordModel;
    SettingsManager* m_settingsManager;
    QTimer m_flushTimer;
    QByteArray m_pendingData;
    QDateTime m_pendingTimestamp;
    bool m_receivePaused = false;
    qulonglong m_rxBytes = 0;
    qulonglong m_rxFrames = 0;

    bool m_hasPosition = false;
    double m_lastLon = 0.0;
    double m_lastLat = 0.0;
    /** 轨迹点，每项为 {lon, lat, time}；只保留最近 kMaxTrackPoints 个。 */
    QVariantList m_trackPoints;
};

#endif
