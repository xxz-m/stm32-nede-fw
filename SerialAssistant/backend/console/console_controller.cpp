/**
 * @file console_controller.cpp
 * @brief ConsoleController implementation.
 */

#include "console_controller.h"

#include "../../models/console_record_model.h"
#include "../io/serial_port_controller.h"
#include "../net/cloud_payload.h"
#include "../net/geo_coordinate.h"
#include "../settings/settings_manager.h"
#include "text_codec.h"

#include <QDateTime>
#include <QDir>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVariantMap>

ConsoleController::ConsoleController(SerialPortController* serialController,
                                     ConsoleRecordModel* recordModel,
                                     SettingsManager* settingsManager,
                                     QObject* parent)
    : QObject(parent)
    , m_recordModel(recordModel)
    , m_settingsManager(settingsManager)
{
    m_flushTimer.setInterval(30);
    m_flushTimer.setSingleShot(true);
    connect(&m_flushTimer, &QTimer::timeout, this, &ConsoleController::flushReceivedData);

    if (serialController) {
        connect(serialController, &SerialPortController::dataReceived,
                this, &ConsoleController::appendReceivedBytes);
    }

    if (m_recordModel && m_settingsManager) {
        m_recordModel->setTimeFormat(m_settingsManager->timestampFormat());
        connect(m_settingsManager, &SettingsManager::timestampFormatChanged, this, [this]() {
            if (m_recordModel && m_settingsManager)
                m_recordModel->setTimeFormat(m_settingsManager->timestampFormat());
        });
    }
}

ConsoleRecordModel* ConsoleController::records() const { return m_recordModel; }
bool ConsoleController::receivePaused() const { return m_receivePaused; }
qulonglong ConsoleController::rxBytes() const { return m_rxBytes; }
qulonglong ConsoleController::rxFrames() const { return m_rxFrames; }
bool ConsoleController::hasPosition() const { return m_hasPosition; }
double ConsoleController::lastLon() const { return m_lastLon; }
double ConsoleController::lastLat() const { return m_lastLat; }
QVariantList ConsoleController::trackPoints() const { return m_trackPoints; }

double ConsoleController::mapLon() const
{
    double mapLon = 0.0;
    double mapLat = 0.0;
    GeoCoordinate::wgs84ToGcj02(m_lastLon, m_lastLat, &mapLon, &mapLat);
    return mapLon;
}

double ConsoleController::mapLat() const
{
    double mapLon = 0.0;
    double mapLat = 0.0;
    GeoCoordinate::wgs84ToGcj02(m_lastLon, m_lastLat, &mapLon, &mapLat);
    return mapLat;
}

QVariantList ConsoleController::mapTrackPoints() const
{
    QVariantList converted;
    converted.reserve(m_trackPoints.size());
    for (const QVariant& entry : m_trackPoints) {
        QVariantMap point = entry.toMap();
        double mapLon = 0.0;
        double mapLat = 0.0;
        GeoCoordinate::wgs84ToGcj02(point.value(QStringLiteral("lon")).toDouble(),
                                    point.value(QStringLiteral("lat")).toDouble(),
                                    &mapLon, &mapLat);
        point.insert(QStringLiteral("lon"), mapLon);
        point.insert(QStringLiteral("lat"), mapLat);
        converted.append(point);
    }
    return converted;
}

void ConsoleController::setReceivePaused(bool receivePaused)
{
    if (m_receivePaused == receivePaused)
        return;
    m_receivePaused = receivePaused;
    Q_EMIT receivePausedChanged();
}

QUrl ConsoleController::defaultExportFile() const
{
    QString directory = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (directory.isEmpty())
        directory = QDir::homePath();
    return QUrl::fromLocalFile(QDir(directory).filePath(
        QStringLiteral("SerialAssistant_%1.txt")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")))));
}

bool ConsoleController::exportTextFile(const QUrl& fileUrl, bool hexDisplay)
{
    if (!fileUrl.isLocalFile() || fileUrl.toLocalFile().isEmpty()) {
        Q_EMIT exportFinished(false, tr("请选择本地 TXT 文件。"));
        return false;
    }
    flushReceivedData();
    const QString text = m_recordModel ? m_recordModel->exportText(hexDisplay) : QString();
    if (text.isEmpty()) {
        Q_EMIT exportFinished(false, tr("当前没有可导出的记录。"));
        return false;
    }
    QSaveFile file(fileUrl.toLocalFile());
    if (!file.open(QIODevice::WriteOnly)) {
        Q_EMIT exportFinished(false, tr("无法创建文件：%1").arg(file.errorString()));
        return false;
    }
    // BOM 让 Windows 文本工具可靠识别中文；保存失败时不会破坏已有文件。
    const QByteArray data = QByteArray::fromHex("efbbbf") + text.toUtf8();
    if (file.write(data) != data.size()) {
        const QString error = file.errorString();
        file.cancelWriting();
        Q_EMIT exportFinished(false, tr("写入失败：%1").arg(error));
        return false;
    }
    if (!file.commit()) {
        Q_EMIT exportFinished(false, tr("保存失败：%1").arg(file.errorString()));
        return false;
    }
    Q_EMIT exportFinished(true, tr("已导出 %1 条记录：\n%2")
                                   .arg(m_recordModel->rowCount()).arg(fileUrl.toLocalFile()));
    return true;
}

void ConsoleController::clear()
{
    m_flushTimer.stop();
    m_pendingData.clear();
    m_pendingTimestamp = QDateTime();
    m_rxBytes = 0;
    m_rxFrames = 0;
    if (m_recordModel)
        m_recordModel->clear();
    resetPosition();
    Q_EMIT statisticsChanged();
}

namespace {
/** 订阅范围是设备级主题，上屏时去掉 /{productId}/{deviceId}/ 前缀，只留后缀。 */
QString shortenTopic(const QString& topic)
{
    const QStringList parts = topic.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.size() <= 2)
        return topic;
    return parts.mid(2).join(QLatin1Char('/'));
}
}  // namespace

void ConsoleController::appendCloudMessage(const QString& topic, const QString& payload)
{
    if (!m_recordModel)
        return;

    const bool rawJson = m_settingsManager ? m_settingsManager->mqttShowRawJson() : false;
    const QString body = rawJson ? payload.trimmed() : CloudPayload::formatSummary(payload.toUtf8());
    const QByteArray data = payload.toUtf8();

    /* 报文里带坐标时同步位置轨迹，供地图卡片使用。 */
    updatePosition(data);

    ++m_rxFrames;
    m_recordModel->appendCloud(QDateTime::currentDateTime(), QStringLiteral("cloud-rx"), data,
                               QStringLiteral("%1 | %2").arg(shortenTopic(topic), body),
                               TextCodec::formatHex(data), topic);
    Q_EMIT statisticsChanged();
}

void ConsoleController::appendCloudPublished(const QString& topic, const QString& payload)
{
    if (!m_recordModel)
        return;

    const QByteArray data = payload.toUtf8();
    m_recordModel->appendCloud(QDateTime::currentDateTime(), QStringLiteral("cloud-tx"), data,
                               QStringLiteral("%1 | %2").arg(shortenTopic(topic), payload.trimmed()),
                               TextCodec::formatHex(data), topic);
}

namespace {
/** 轨迹最多保留的点数；超出时丢最早的点。 */
constexpr int kMaxTrackPoints = 500;
}  // namespace

void ConsoleController::updatePosition(const QByteArray& payload)
{
    double lon = 0.0;
    double lat = 0.0;
    if (!CloudPayload::extractPosition(payload, &lon, &lat))
        return;

    m_lastLon = lon;
    m_lastLat = lat;
    m_hasPosition = true;

    QVariantMap point;
    point.insert(QStringLiteral("lon"), lon);
    point.insert(QStringLiteral("lat"), lat);
    point.insert(QStringLiteral("time"), QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")));
    m_trackPoints.append(point);
    if (m_trackPoints.size() > kMaxTrackPoints)
        m_trackPoints.remove(0, m_trackPoints.size() - kMaxTrackPoints);

    Q_EMIT positionChanged();
    Q_EMIT trackChanged();
}

void ConsoleController::resetPosition()
{
    const bool hadPosition = m_hasPosition;
    const bool hadTrack = !m_trackPoints.isEmpty();

    m_hasPosition = false;
    m_lastLon = 0.0;
    m_lastLat = 0.0;
    m_trackPoints.clear();

    if (hadPosition)
        Q_EMIT positionChanged();
    if (hadTrack)
        Q_EMIT trackChanged();
}

void ConsoleController::clearTrack()
{
    if (m_trackPoints.isEmpty())
        return;
    m_trackPoints.clear();
    Q_EMIT trackChanged();
}

void ConsoleController::appendReceivedBytes(const QByteArray& data)
{
    if (data.isEmpty())
        return;

    m_rxBytes += static_cast<qulonglong>(data.size());
    Q_EMIT statisticsChanged();

    for (char byte : data) {
        if (m_pendingData.isEmpty())
            m_pendingTimestamp = QDateTime::currentDateTime();

        m_pendingData.append(byte);
        if (byte == '\n') {
            const QByteArray recordData = m_pendingData;
            const QDateTime timestamp = m_pendingTimestamp;
            m_pendingData.clear();
            m_pendingTimestamp = QDateTime();
            commitRecord(recordData, timestamp);
        }
    }

    if (!m_pendingData.isEmpty())
        m_flushTimer.start();
}

void ConsoleController::flushReceivedData()
{
    if (m_pendingData.isEmpty())
        return;

    const QByteArray recordData = m_pendingData;
    const QDateTime timestamp = m_pendingTimestamp.isValid() ? m_pendingTimestamp : QDateTime::currentDateTime();
    m_pendingData.clear();
    m_pendingTimestamp = QDateTime();
    commitRecord(recordData, timestamp);
}

void ConsoleController::commitRecord(const QByteArray& data, const QDateTime& timestamp)
{
    if (data.isEmpty())
        return;

    ++m_rxFrames;
    if (!m_receivePaused && m_recordModel) {
        const TextCodec::Encoding encoding = TextCodec::encodingFromName(m_settingsManager ? m_settingsManager->receiveEncoding() : QString());
        const auto invalidPolicy = static_cast<TextCodec::InvalidBytePolicy>(m_settingsManager ? m_settingsManager->invalidBytePolicy() : 0);
        const QString text = TextCodec::decodeText(data, encoding, invalidPolicy).trimmed();
        const QDateTime recordTimestamp = timestamp.isValid() ? timestamp : QDateTime::currentDateTime();
        m_recordModel->appendReceive(recordTimestamp, data, text, TextCodec::formatHex(data));
    }
    Q_EMIT statisticsChanged();
}
