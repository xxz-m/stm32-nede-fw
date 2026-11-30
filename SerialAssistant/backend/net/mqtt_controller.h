/**
 * @file mqtt_controller.h
 * @brief 云端 MQTT 连接服务；自实现最小 MQTT 3.1.1 客户端，只依赖 Qt Network。
 * @note 不引入 Qt MQTT 模块：该模块未随 Qt 6.11 的开源在线包发布（官方仓库里没有
 *       qt.qt6.6111.addons.qtmqtt），因此这里基于 QTcpSocket 直接实现所需子集：
 *       CONNECT/CONNACK、SUBSCRIBE/SUBACK、PUBLISH(QoS 0/1)/PUBACK、PINGREQ/PINGRESP、
 *       DISCONNECT。足以覆盖订阅显示与下行控制。本文件不内置任何账号凭据。
 */
#ifndef SERIAL_ASSISTANT_MQTT_CONTROLLER_H
#define SERIAL_ASSISTANT_MQTT_CONTROLLER_H

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVector>

class QTimer;
class QTcpSocket;
class SettingsManager;

/**
 * 维护与 Broker 的 TCP 连接和 MQTT 会话，把云端收发暴露给界面层。
 */
class MqttController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString host READ host WRITE setHost NOTIFY hostChanged)
    Q_PROPERTY(int port READ port WRITE setPort NOTIFY portChanged)
    Q_PROPERTY(QString productId READ productId WRITE setProductId NOTIFY topicBaseChanged)
    Q_PROPERTY(QString deviceId READ deviceId WRITE setDeviceId NOTIFY topicBaseChanged)
    Q_PROPERTY(QString clientId READ clientId WRITE setClientId NOTIFY clientIdChanged)
    Q_PROPERTY(QString username READ username WRITE setUsername NOTIFY usernameChanged)
    Q_PROPERTY(QString password READ password WRITE setPassword NOTIFY passwordChanged)
    Q_PROPERTY(QString topicFilter READ topicFilter WRITE setTopicFilter NOTIFY topicFilterChanged)
    Q_PROPERTY(QString downlinkTopic READ downlinkTopic WRITE setDownlinkTopic NOTIFY downlinkTopicChanged)
    Q_PROPERTY(bool autoReconnect READ autoReconnect WRITE setAutoReconnect NOTIFY autoReconnectChanged)
    Q_PROPERTY(bool showRawJson READ showRawJson WRITE setShowRawJson NOTIFY showRawJsonChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)
    Q_PROPERTY(qulonglong rxCount READ rxCount NOTIFY statisticsChanged)
    Q_PROPERTY(qulonglong txCount READ txCount NOTIFY statisticsChanged)
    Q_PROPERTY(QVariantList downlinkTopics READ downlinkTopics NOTIFY topicBaseChanged)

public:
    explicit MqttController(SettingsManager* settingsManager, QObject* parent = nullptr);
    ~MqttController() override;

    [[nodiscard]] QString host() const;
    [[nodiscard]] int port() const;
    [[nodiscard]] QString productId() const;
    [[nodiscard]] QString deviceId() const;
    [[nodiscard]] QString clientId() const;
    [[nodiscard]] QString username() const;
    [[nodiscard]] QString password() const;
    [[nodiscard]] QString topicFilter() const;
    [[nodiscard]] QString downlinkTopic() const;
    [[nodiscard]] bool autoReconnect() const;
    [[nodiscard]] bool showRawJson() const;
    [[nodiscard]] bool connected() const;
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] QString errorText() const;
    [[nodiscard]] qulonglong rxCount() const;
    [[nodiscard]] qulonglong txCount() const;
    [[nodiscard]] QVariantList downlinkTopics() const;

    void setHost(const QString& host);
    void setPort(int port);
    void setProductId(const QString& productId);
    void setDeviceId(const QString& deviceId);
    void setClientId(const QString& clientId);
    void setUsername(const QString& username);
    void setPassword(const QString& password);
    void setTopicFilter(const QString& topicFilter);
    void setDownlinkTopic(const QString& downlinkTopic);
    void setAutoReconnect(bool autoReconnect);
    void setShowRawJson(bool showRawJson);

    /** 连接云端；已连接或正在连接时直接返回。 */
    Q_INVOKABLE void connectBroker();
    /** 主动断开；不会触发自动重连。 */
    Q_INVOKABLE void disconnectBroker();
    /** 按主题后缀拼出完整主题，例如 properties/read。 */
    Q_INVOKABLE QString topicFor(const QString& suffix) const;
    /** 取消当前订阅并按 topicFilter 重新订阅。 */
    Q_INVOKABLE void resubscribe();
    /**
     * @brief 发布一条下行报文，QoS 1。
     * @param topic [in] 完整主题；为空时使用 downlinkTopic。
     * @param payload [in] 负载文本。
     * @return 已受理返回 true；未连接或参数非法返回 false。
     */
    Q_INVOKABLE bool publish(const QString& topic, const QString& payload);
    /** 把界面字段回落到固件里那套实测参数（不含账号凭据）。 */
    Q_INVOKABLE void applyDevicePreset();

signals:
    void hostChanged();
    void portChanged();
    void topicBaseChanged();
    void clientIdChanged();
    void usernameChanged();
    void passwordChanged();
    void topicFilterChanged();
    void downlinkTopicChanged();
    void autoReconnectChanged();
    void showRawJsonChanged();
    void connectedChanged();
    void statusTextChanged();
    void errorTextChanged();
    void statisticsChanged();
    /** 收到云端报文；由上层决定怎么显示。 */
    void messageReceived(const QString& topic, const QString& payload);
    /** 已发出的下行报文；用于在终端区回显。 */
    void messagePublished(const QString& topic, const QString& payload);

private slots:
    void handleSocketConnected();
    void handleSocketDisconnected();
    void handleSocketError();
    void handleSocketReadyRead();
    void handleReconnectTimeout();
    void handleKeepAliveTimeout();

private:
    void setStatusText(const QString& statusText);
    void setErrorText(const QString& errorText);
    void setConnected(bool connected);
    /** 自己发出的报文会被 Broker 回环回来，按主题和负载在短时间内丢弃一次。 */
    [[nodiscard]] bool isSelfEcho(const QString& topic, const QString& payload) const;
    void rememberPublished(const QString& topic, const QString& payload);

    void sendConnect();
    void sendSubscribe();
    void sendPing();
    void sendDisconnect();
    /** 补上固定头与剩余长度后写入 socket。 */
    void writePacket(quint8 header, const QByteArray& body);
    /** 从接收缓冲里按需解出完整报文并分发。 */
    void processBuffer();
    void dispatchPacket(quint8 header, const QByteArray& body);
    void handlePublish(quint8 flags, const QByteArray& body);
    /** UTF-8 字符串按 MQTT 的两字节长度前缀编码。 */
    [[nodiscard]] static QByteArray encodeString(const QString& text);
    [[nodiscard]] static QByteArray encodeLength(int length);

    SettingsManager* m_settingsManager = nullptr;
    QTcpSocket* m_socket = nullptr;
    QTimer* m_reconnectTimer = nullptr;
    QTimer* m_keepAliveTimer = nullptr;
    QString m_host;
    quint16 m_port = 1883;
    QString m_productId;
    QString m_deviceId;
    QString m_clientId;
    QString m_username;
    QString m_password;
    QString m_topicFilter;
    QString m_downlinkTopic;
    bool m_autoReconnect = true;
    bool m_showRawJson = false;
    bool m_manualDisconnect = false;
    bool m_connected = false;
    bool m_connectPacketSent = false;
    QString m_statusText;
    QString m_errorText;
    qulonglong m_rxCount = 0;
    qulonglong m_txCount = 0;
    QByteArray m_buffer;
    quint16 m_nextPacketId = 1;
    /** 当前生效的订阅过滤器；重新订阅时用它退订。 */
    QStringList m_activeFilters;

    struct EchoEntry
    {
        QString topic;
        QString payload;
        qint64 timestampMs = 0;
    };
    QVector<EchoEntry> m_echoHistory;
};

#endif // SERIAL_ASSISTANT_MQTT_CONTROLLER_H
