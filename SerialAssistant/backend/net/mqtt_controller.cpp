/**
 * @file mqtt_controller.cpp
 * @brief MqttController 实现；自实现 MQTT 3.1.1 所需子集。
 * @note 本文件不内置任何账号凭据：用户名和密码由界面输入后经 QSettings 持久化。
 */
#include "mqtt_controller.h"

#include "../settings/settings_manager.h"

#include <QAbstractSocket>
#include <QDateTime>
#include <QTcpSocket>
#include <QTimer>
#include <QVariantMap>
#include <algorithm>

namespace {
/** 保活间隔与固件 CloudDevice 的 keep_alive_seconds 保持一致。 */
constexpr quint16 kKeepAliveSeconds = 60;
/** 断线后重连延迟；与固件 CLOUD_RECONNECT_DELAY_MS 对齐。 */
constexpr int kReconnectDelayMs = 5000;
/** 判定回环报文的时间窗。 */
constexpr qint64 kEchoWindowMs = 5000;

/* MQTT 3.1.1 控制报文类型（固定头高四位）。 */
constexpr quint8 kTypeConnect = 0x10;
constexpr quint8 kTypeConnAck = 0x20;
constexpr quint8 kTypePublish = 0x30;
constexpr quint8 kTypePubAck = 0x40;
constexpr quint8 kTypeSubscribe = 0x82;
constexpr quint8 kTypeSubAck = 0x90;
constexpr quint8 kTypeUnsubscribe = 0xA2;
constexpr quint8 kTypeUnsubAck = 0xB0;
constexpr quint8 kTypePingReq = 0xC0;
constexpr quint8 kTypePingResp = 0xD0;
constexpr quint8 kTypeDisconnect = 0xE0;
}  // namespace

MqttController::MqttController(SettingsManager* settingsManager, QObject* parent)
    : QObject(parent)
    , m_settingsManager(settingsManager)
{
    if (m_settingsManager) {
        m_host = m_settingsManager->mqttHost();
        m_port = static_cast<quint16>(m_settingsManager->mqttPort());
        m_productId = m_settingsManager->mqttProductId();
        m_deviceId = m_settingsManager->mqttDeviceId();
        m_clientId = m_settingsManager->mqttClientId();
        m_username = m_settingsManager->mqttUsername();
        m_password = m_settingsManager->mqttPassword();
        m_topicFilter = m_settingsManager->mqttTopicFilter();
        m_downlinkTopic = m_settingsManager->mqttDownlinkTopic();
        m_autoReconnect = m_settingsManager->mqttAutoReconnect();
        m_showRawJson = m_settingsManager->mqttShowRawJson();
    }

    m_socket = new QTcpSocket(this);
    connect(m_socket, &QTcpSocket::connected, this, &MqttController::handleSocketConnected);
    connect(m_socket, &QTcpSocket::disconnected, this, &MqttController::handleSocketDisconnected);
    connect(m_socket, &QTcpSocket::errorOccurred, this, &MqttController::handleSocketError);
    connect(m_socket, &QTcpSocket::readyRead, this, &MqttController::handleSocketReadyRead);

    m_reconnectTimer = new QTimer(this);
    m_reconnectTimer->setSingleShot(true);
    m_reconnectTimer->setInterval(kReconnectDelayMs);
    connect(m_reconnectTimer, &QTimer::timeout, this, &MqttController::handleReconnectTimeout);

    m_keepAliveTimer = new QTimer(this);
    m_keepAliveTimer->setInterval(kKeepAliveSeconds * 1000);
    connect(m_keepAliveTimer, &QTimer::timeout, this, &MqttController::handleKeepAliveTimeout);

    m_statusText = QStringLiteral("未连接");
    if (m_host.isEmpty())
        applyDevicePreset();
}

MqttController::~MqttController()
{
    m_manualDisconnect = true;
    if (m_socket && m_socket->state() != QAbstractSocket::UnconnectedState) {
        sendDisconnect();
        m_socket->disconnectFromHost();
    }
}

QString MqttController::host() const { return m_host; }
int MqttController::port() const { return static_cast<int>(m_port); }
QString MqttController::productId() const { return m_productId; }
QString MqttController::deviceId() const { return m_deviceId; }
QString MqttController::clientId() const { return m_clientId; }
QString MqttController::username() const { return m_username; }
QString MqttController::password() const { return m_password; }
QString MqttController::topicFilter() const { return m_topicFilter; }
QString MqttController::downlinkTopic() const { return m_downlinkTopic; }
bool MqttController::autoReconnect() const { return m_autoReconnect; }
bool MqttController::showRawJson() const { return m_showRawJson; }
bool MqttController::connected() const { return m_connected; }
QString MqttController::statusText() const { return m_statusText; }
QString MqttController::errorText() const { return m_errorText; }
qulonglong MqttController::rxCount() const { return m_rxCount; }
qulonglong MqttController::txCount() const { return m_txCount; }

QVariantList MqttController::downlinkTopics() const
{
    static const struct
    {
        const char* text;
        const char* suffix;
    } kTopics[] = {
        {"状态检查", "state-check"},
        {"读属性", "properties/read"},
        {"写配置", "properties/write"},
        {"功能调用", "function/invoke"},
        {"数据上报（模拟）", "properties/report"},
    };

    QVariantList list;
    for (const auto& item : kTopics) {
        QVariantMap entry;
        entry.insert(QStringLiteral("text"), QString::fromUtf8(item.text));
        entry.insert(QStringLiteral("value"), topicFor(QString::fromLatin1(item.suffix)));
        entry.insert(QStringLiteral("suffix"), QString::fromLatin1(item.suffix));
        list.append(entry);
    }
    return list;
}

void MqttController::setHost(const QString& host)
{
    if (m_host == host)
        return;
    m_host = host;
    if (m_settingsManager)
        m_settingsManager->setMqttHost(host);
    Q_EMIT hostChanged();
}

void MqttController::setPort(int port)
{
    if (port <= 0 || port > 65535 || static_cast<int>(m_port) == port)
        return;
    m_port = static_cast<quint16>(port);
    if (m_settingsManager)
        m_settingsManager->setMqttPort(port);
    Q_EMIT portChanged();
}

void MqttController::setProductId(const QString& productId)
{
    if (m_productId == productId)
        return;
    m_productId = productId;
    if (m_settingsManager)
        m_settingsManager->setMqttProductId(productId);
    /* 主题前缀变了，订阅和下行主题都要跟着重建。 */
    setTopicFilter(QStringLiteral("/%1/%2/#").arg(m_productId, m_deviceId));
    setDownlinkTopic(topicFor(QStringLiteral("state-check")));
    Q_EMIT topicBaseChanged();
}

void MqttController::setDeviceId(const QString& deviceId)
{
    if (m_deviceId == deviceId)
        return;
    m_deviceId = deviceId;
    if (m_settingsManager)
        m_settingsManager->setMqttDeviceId(deviceId);
    setTopicFilter(QStringLiteral("/%1/%2/#").arg(m_productId, m_deviceId));
    setDownlinkTopic(topicFor(QStringLiteral("state-check")));
    Q_EMIT topicBaseChanged();
}

void MqttController::setClientId(const QString& clientId)
{
    if (m_clientId == clientId)
        return;
    m_clientId = clientId;
    if (m_settingsManager)
        m_settingsManager->setMqttClientId(clientId);
    Q_EMIT clientIdChanged();
}

void MqttController::setUsername(const QString& username)
{
    if (m_username == username)
        return;
    m_username = username;
    if (m_settingsManager)
        m_settingsManager->setMqttUsername(username);
    Q_EMIT usernameChanged();
}

void MqttController::setPassword(const QString& password)
{
    if (m_password == password)
        return;
    m_password = password;
    if (m_settingsManager)
        m_settingsManager->setMqttPassword(password);
    Q_EMIT passwordChanged();
}

void MqttController::setTopicFilter(const QString& topicFilter)
{
    if (m_topicFilter == topicFilter)
        return;
    m_topicFilter = topicFilter;
    if (m_settingsManager)
        m_settingsManager->setMqttTopicFilter(topicFilter);
    Q_EMIT topicFilterChanged();
    resubscribe();
}

void MqttController::setDownlinkTopic(const QString& downlinkTopic)
{
    if (m_downlinkTopic == downlinkTopic)
        return;
    m_downlinkTopic = downlinkTopic;
    if (m_settingsManager)
        m_settingsManager->setMqttDownlinkTopic(downlinkTopic);
    Q_EMIT downlinkTopicChanged();
}

void MqttController::setAutoReconnect(bool autoReconnect)
{
    if (m_autoReconnect == autoReconnect)
        return;
    m_autoReconnect = autoReconnect;
    if (m_settingsManager)
        m_settingsManager->setMqttAutoReconnect(autoReconnect);
    Q_EMIT autoReconnectChanged();
}

void MqttController::setShowRawJson(bool showRawJson)
{
    if (m_showRawJson == showRawJson)
        return;
    m_showRawJson = showRawJson;
    if (m_settingsManager)
        m_settingsManager->setMqttShowRawJson(showRawJson);
    Q_EMIT showRawJsonChanged();
}

void MqttController::connectBroker()
{
    if (!m_socket)
        return;
    if (m_host.isEmpty()) {
        setErrorText(QStringLiteral("请先填写服务器地址"));
        return;
    }
    if (m_socket->state() != QAbstractSocket::UnconnectedState)
        return;

    m_manualDisconnect = false;
    m_reconnectTimer->stop();
    m_connectPacketSent = false;
    m_buffer.clear();
    setErrorText(QString());
    setStatusText(QStringLiteral("正在连接 %1:%2").arg(m_host).arg(m_port));
    m_socket->connectToHost(m_host, m_port);
}

void MqttController::disconnectBroker()
{
    if (!m_socket)
        return;
    m_manualDisconnect = true;
    m_reconnectTimer->stop();
    m_keepAliveTimer->stop();
    if (m_socket->state() != QAbstractSocket::UnconnectedState) {
        sendDisconnect();
        m_socket->disconnectFromHost();
    }
    setConnected(false);
    setStatusText(QStringLiteral("未连接"));
}

QString MqttController::topicFor(const QString& suffix) const
{
    if (m_productId.isEmpty() || m_deviceId.isEmpty() || suffix.isEmpty())
        return QString();
    return QStringLiteral("/%1/%2/%3").arg(m_productId, m_deviceId, suffix);
}

void MqttController::resubscribe()
{
    if (!m_connected || m_topicFilter.isEmpty())
        return;

    /* 先退订旧过滤器，避免改主题后还留着上一份订阅。 */
    if (!m_activeFilters.isEmpty()) {
        QByteArray body;
        const quint16 packetId = m_nextPacketId++;
        body.append(static_cast<char>((packetId >> 8) & 0xFF));
        body.append(static_cast<char>(packetId & 0xFF));
        for (const QString& filter : m_activeFilters)
            body.append(encodeString(filter));
        writePacket(kTypeUnsubscribe, body);
        m_activeFilters.clear();
    }
    sendSubscribe();
}

bool MqttController::publish(const QString& topic, const QString& payload)
{
    if (!m_connected) {
        setErrorText(QStringLiteral("尚未连接云端"));
        return false;
    }
    const QString target = topic.isEmpty() ? m_downlinkTopic : topic;
    if (target.isEmpty()) {
        setErrorText(QStringLiteral("请先选择下发主题"));
        return false;
    }
    if (payload.isEmpty()) {
        setErrorText(QStringLiteral("下发内容为空"));
        return false;
    }

    QByteArray body;
    body.append(encodeString(target));
    const quint16 packetId = m_nextPacketId++;
    body.append(static_cast<char>((packetId >> 8) & 0xFF));
    body.append(static_cast<char>(packetId & 0xFF));
    body.append(payload.toUtf8());
    writePacket(static_cast<quint8>(kTypePublish | 0x02), body);  // QoS 1

    rememberPublished(target, payload);
    ++m_txCount;
    Q_EMIT statisticsChanged();
    Q_EMIT messagePublished(target, payload);
    setErrorText(QString());
    return true;
}

void MqttController::applyDevicePreset()
{
    /* 预填连接与主题参数：服务器、端口、产品标识、设备标识都取自固件
     * Core/Src/main.c 的 cloud_config，主题前缀与固件的 /{productId}/{deviceId} 对齐。
     * 账号口令不在这里预置，由界面输入一次后经 QSettings 保存。
     * clientId 必须区别于设备：设备用 deviceId 且 clean session 为 1，
     * 同标识再连一次会把设备顶下线，所以固定加 -monitor 后缀。 */
    setHost(QStringLiteral("www.xiaoqingchong.com"));
    setPort(48040);
    setProductId(QStringLiteral("sensor-product"));
    setDeviceId(QStringLiteral("869413084698153"));
    setClientId(QStringLiteral("869413084698153-monitor"));
    setTopicFilter(QStringLiteral("/sensor-product/869413084698153/#"));
    setDownlinkTopic(topicFor(QStringLiteral("state-check")));
    setAutoReconnect(true);
}

void MqttController::handleSocketConnected()
{
    sendConnect();
}

void MqttController::handleSocketDisconnected()
{
    m_keepAliveTimer->stop();
    m_connectPacketSent = false;
    m_buffer.clear();
    setConnected(false);
    if (!m_manualDisconnect && m_autoReconnect && !m_reconnectTimer->isActive()) {
        setStatusText(QStringLiteral("连接已断开，%1 秒后重连").arg(kReconnectDelayMs / 1000));
        m_reconnectTimer->start();
    } else {
        setStatusText(QStringLiteral("未连接"));
    }
}

void MqttController::handleSocketError()
{
    if (!m_socket || m_socket->error() == QAbstractSocket::UnknownSocketError)
        return;
    setErrorText(m_socket->errorString());
}

void MqttController::handleSocketReadyRead()
{
    if (!m_socket)
        return;
    m_buffer.append(m_socket->readAll());
    processBuffer();
}

void MqttController::handleReconnectTimeout()
{
    if (m_manualDisconnect)
        return;
    connectBroker();
}

void MqttController::handleKeepAliveTimeout()
{
    sendPing();
    m_keepAliveTimer->start();
}

void MqttController::setStatusText(const QString& statusText)
{
    if (m_statusText == statusText)
        return;
    m_statusText = statusText;
    Q_EMIT statusTextChanged();
}

void MqttController::setErrorText(const QString& errorText)
{
    if (m_errorText == errorText)
        return;
    m_errorText = errorText;
    Q_EMIT errorTextChanged();
}

void MqttController::setConnected(bool connected)
{
    if (m_connected == connected)
        return;
    m_connected = connected;
    Q_EMIT connectedChanged();
}

bool MqttController::isSelfEcho(const QString& topic, const QString& payload) const
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const EchoEntry& entry : m_echoHistory) {
        if ((now - entry.timestampMs) > kEchoWindowMs)
            continue;
        if (entry.topic == topic && entry.payload == payload)
            return true;
    }
    return false;
}

void MqttController::rememberPublished(const QString& topic, const QString& payload)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    m_echoHistory.erase(std::remove_if(m_echoHistory.begin(), m_echoHistory.end(),
                                       [now](const EchoEntry& entry) {
                                           return (now - entry.timestampMs) > kEchoWindowMs;
                                       }),
                        m_echoHistory.end());
    m_echoHistory.append(EchoEntry{topic, payload, now});
}

void MqttController::sendConnect()
{
    QByteArray body;
    body.append(encodeString(QStringLiteral("MQTT")));      // 协议名
    body.append(static_cast<char>(0x04));                    // 协议级别：3.1.1
    quint8 flags = 0x02;                                     // clean session
    if (!m_username.isEmpty())
        flags |= 0x80;
    if (!m_password.isEmpty())
        flags |= 0x40;
    body.append(static_cast<char>(flags));
    body.append(static_cast<char>((kKeepAliveSeconds >> 8) & 0xFF));
    body.append(static_cast<char>(kKeepAliveSeconds & 0xFF));
    body.append(encodeString(m_clientId.isEmpty() ? QStringLiteral("SerialAssistant-monitor") : m_clientId));
    if (!m_username.isEmpty())
        body.append(encodeString(m_username));
    if (!m_password.isEmpty())
        body.append(encodeString(m_password));

    m_connectPacketSent = true;
    setStatusText(QStringLiteral("TCP 已连接，等待 Broker 确认"));
    writePacket(kTypeConnect, body);
}

void MqttController::sendSubscribe()
{
    if (m_topicFilter.isEmpty())
        return;

    QByteArray body;
    const quint16 packetId = m_nextPacketId++;
    body.append(static_cast<char>((packetId >> 8) & 0xFF));
    body.append(static_cast<char>(packetId & 0xFF));
    body.append(encodeString(m_topicFilter));
    body.append(static_cast<char>(0x01));  // 请求 QoS 1
    writePacket(kTypeSubscribe, body);
}

void MqttController::sendPing()
{
    writePacket(kTypePingReq, QByteArray());
}

void MqttController::sendDisconnect()
{
    writePacket(kTypeDisconnect, QByteArray());
}

void MqttController::writePacket(quint8 header, const QByteArray& body)
{
    if (!m_socket || m_socket->state() != QAbstractSocket::ConnectedState)
        return;
    QByteArray packet;
    packet.append(static_cast<char>(header));
    packet.append(encodeLength(body.size()));
    packet.append(body);
    m_socket->write(packet);
}

void MqttController::processBuffer()
{
    while (true) {
        if (m_buffer.size() < 2)
            return;

        const quint8 header = static_cast<quint8>(m_buffer.at(0));
        int multiplier = 1;
        int length = 0;
        int index = 1;
        quint8 digit = 0;
        do {
            if (index >= m_buffer.size())
                return;  // 剩余长度字段还没收全
            digit = static_cast<quint8>(m_buffer.at(index++));
            length += (digit & 0x7F) * multiplier;
            multiplier *= 128;
            if (multiplier > 128 * 128 * 128) {
                setErrorText(QStringLiteral("报文剩余长度非法，已丢弃接收缓冲"));
                m_buffer.clear();
                return;
            }
        } while ((digit & 0x80) != 0);

        if (m_buffer.size() < index + length)
            return;  // 报文主体还没收全

        const QByteArray body = m_buffer.mid(index, length);
        m_buffer.remove(0, index + length);
        dispatchPacket(header, body);
    }
}

void MqttController::dispatchPacket(quint8 header, const QByteArray& body)
{
    switch (header & 0xF0) {
    case kTypeConnAck: {
        if (body.size() < 2) {
            setErrorText(QStringLiteral("CONNACK 长度异常"));
            return;
        }
        const quint8 returnCode = static_cast<quint8>(body.at(1));
        if (returnCode != 0) {
            /* 认证或标识被拒绝时重连也没用，停掉自动重连并把原因说清楚。 */
            setErrorText(QStringLiteral("Broker 拒绝连接：%1").arg(returnCode == 1 ? QStringLiteral("协议版本不支持")
                                                              : returnCode == 2 ? QStringLiteral("客户端标识被拒绝")
                                                              : returnCode == 4 ? QStringLiteral("用户名或密码错误")
                                                              : returnCode == 5 ? QStringLiteral("未授权")
                                                                                : QStringLiteral("返回码 %1").arg(returnCode)));
            m_manualDisconnect = true;
            m_socket->disconnectFromHost();
            return;
        }
        setConnected(true);
        m_keepAliveTimer->start();
        resubscribe();
        break;
    }
    case kTypeSubAck: {
        if (body.size() < 3)
            return;
        const quint8 granted = static_cast<quint8>(body.at(2));
        if (granted == 0x80) {
            setErrorText(QStringLiteral("订阅被拒绝：%1").arg(m_topicFilter));
            return;
        }
        if (!m_activeFilters.contains(m_topicFilter))
            m_activeFilters.append(m_topicFilter);
        setStatusText(QStringLiteral("已连接 %1:%2，订阅 %3").arg(m_host).arg(m_port).arg(m_topicFilter));
        break;
    }
    case kTypePublish:
        handlePublish(header & 0x0F, body);
        break;
    case kTypePubAck:
    case kTypePingResp:
    case kTypeUnsubAck:
        break;
    default:
        break;
    }
}

void MqttController::handlePublish(quint8 flags, const QByteArray& body)
{
    if (body.size() < 2)
        return;

    const int topicLength = (static_cast<quint8>(body.at(0)) << 8) | static_cast<quint8>(body.at(1));
    if (topicLength <= 0 || body.size() < 2 + topicLength)
        return;

    const QString topic = QString::fromUtf8(body.mid(2, topicLength));
    int offset = 2 + topicLength;
    const quint8 qos = static_cast<quint8>((flags >> 1) & 0x03);
    if (qos > 0) {
        if (body.size() < offset + 2)
            return;
        const quint16 packetId = (static_cast<quint8>(body.at(offset)) << 8)
                                 | static_cast<quint8>(body.at(offset + 1));
        offset += 2;

        QByteArray ack;
        ack.append(static_cast<char>((packetId >> 8) & 0xFF));
        ack.append(static_cast<char>(packetId & 0xFF));
        writePacket(kTypePubAck, ack);
    }

    const QString payload = QString::fromUtf8(body.mid(offset));
    if (isSelfEcho(topic, payload))
        return;

    ++m_rxCount;
    Q_EMIT statisticsChanged();
    Q_EMIT messageReceived(topic, payload);
}

QByteArray MqttController::encodeString(const QString& text)
{
    const QByteArray raw = text.toUtf8();
    QByteArray out;
    out.append(static_cast<char>((raw.size() >> 8) & 0xFF));
    out.append(static_cast<char>(raw.size() & 0xFF));
    out.append(raw);
    return out;
}

QByteArray MqttController::encodeLength(int length)
{
    QByteArray out;
    int remaining = length;
    do {
        quint8 digit = static_cast<quint8>(remaining % 128);
        remaining /= 128;
        if (remaining > 0)
            digit = static_cast<quint8>(digit | 0x80);
        out.append(static_cast<char>(digit));
    } while (remaining > 0);
    return out;
}
