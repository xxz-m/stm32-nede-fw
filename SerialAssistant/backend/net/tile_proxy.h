/**
 * @file tile_proxy.h
 * @brief 本地瓦片代理：把 Qt Location 的 /z/x/y.png 请求转成高德瓦片请求。
 * @note Qt 的 osm 插件只支持 z/x/y.png 路径形式，而国内瓦片服务都是查询串形式，
 *       所以这里起一个只监听 127.0.0.1 的迷你 HTTP 服务做转换，并带一层内存缓存。
 */
#ifndef SERIAL_ASSISTANT_TILE_PROXY_H
#define SERIAL_ASSISTANT_TILE_PROXY_H

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

class QNetworkAccessManager;
class QNetworkReply;
class QTcpServer;
class QTcpSocket;

/**
 * 供 osm.mapping.custom.host 使用的本地瓦片服务。
 */
class TileProxy final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString url READ url NOTIFY urlChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)

public:
    explicit TileProxy(QObject* parent = nullptr);

    /** 形如 http://127.0.0.1:53421/，直接交给 osm.mapping.custom.host。 */
    [[nodiscard]] QString url() const;
    [[nodiscard]] bool running() const;

    /** 启动监听；端口由系统分配，失败返回 false。 */
    bool start();

signals:
    void urlChanged();
    void runningChanged();

private slots:
    void handleNewConnection();
    void handleReplyFinished();

private:
    void handleRequest(QTcpSocket* socket, const QByteArray& buffer);
    void respond(QTcpSocket* socket, int statusCode, const QByteArray& body);
    void rememberTile(const QString& key, const QByteArray& body);

    QTcpServer* m_server = nullptr;
    QNetworkAccessManager* m_network = nullptr;
    QHash<QTcpSocket*, QByteArray> m_buffers;
    QHash<QNetworkReply*, QTcpSocket*> m_pending;
    QHash<QString, QByteArray> m_cache;
    QVector<QString> m_cacheOrder;
    QString m_url;
};

#endif // SERIAL_ASSISTANT_TILE_PROXY_H
