/**
 * @file tile_proxy.cpp
 * @brief TileProxy 实现。
 */
#include "tile_proxy.h"

#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>

namespace {
/** 内存缓存上限；QtLocation 自己会把瓦片落到磁盘，这里只挡重复请求。 */
constexpr int kMaxCachedTiles = 512;
/** 高德矢量路网瓦片，style=8 为标准路网图。 */
const char* const kUpstreamTemplate =
    "https://webrd0%1.is.autonavi.com/appmaptile?lang=zh_cn&size=1&scale=1&style=8&x=%2&y=%3&z=%4";
}  // namespace

TileProxy::TileProxy(QObject* parent)
    : QObject(parent)
{
    m_server = new QTcpServer(this);
    m_network = new QNetworkAccessManager(this);
    connect(m_server, &QTcpServer::newConnection, this, &TileProxy::handleNewConnection);
}

QString TileProxy::url() const { return m_url; }
bool TileProxy::running() const { return m_server && m_server->isListening(); }

bool TileProxy::start()
{
    if (!m_server)
        return false;
    if (m_server->isListening())
        return true;
    if (!m_server->listen(QHostAddress::LocalHost, 0))
        return false;

    m_url = QStringLiteral("http://127.0.0.1:%1/").arg(m_server->serverPort());
    Q_EMIT urlChanged();
    Q_EMIT runningChanged();
    return true;
}

void TileProxy::handleNewConnection()
{
    while (m_server->hasPendingConnections()) {
        QTcpSocket* socket = m_server->nextPendingConnection();
        m_buffers.insert(socket, QByteArray());

        connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
            m_buffers[socket].append(socket->readAll());
            handleRequest(socket, m_buffers.value(socket));
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
            m_buffers.remove(socket);
            socket->deleteLater();
        });
    }
}

void TileProxy::handleRequest(QTcpSocket* socket, const QByteArray& buffer)
{
    const int lineEnd = buffer.indexOf("\r\n");
    if (lineEnd < 0)
        return;  // 请求行还没收全，等下一批数据

    const QList<QByteArray> parts = buffer.left(lineEnd).split(' ');
    if (parts.size() < 2) {
        respond(socket, 400, QByteArray());
        return;
    }

    /* 形如 /13/6825/3328.png；插件可能拼出多余斜杠，用 SkipEmptyParts 归一化。 */
    const QStringList segments = QString::fromUtf8(parts.at(1)).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (segments.size() != 3 || !segments.at(2).endsWith(QLatin1String(".png"))) {
        respond(socket, 404, QByteArray());
        return;
    }

    const int zoom = segments.at(0).toInt();
    const int column = segments.at(1).toInt();
    const int row = segments.at(2).chopped(4).toInt();
    if (zoom <= 0 || column < 0 || row < 0) {
        respond(socket, 404, QByteArray());
        return;
    }

    const QString key = QStringLiteral("%1/%2/%3").arg(zoom).arg(column).arg(row);
    if (m_cache.contains(key)) {
        respond(socket, 200, m_cache.value(key));
        return;
    }

    /* 四个子域轮换，避免单域名被限流。 */
    const int subdomain = 1 + static_cast<int>(qHash(key) % 4U);
    const QUrl upstream(QString::fromLatin1(kUpstreamTemplate)
                            .arg(subdomain)
                            .arg(column)
                            .arg(row)
                            .arg(zoom));
    QNetworkReply* reply = m_network->get(QNetworkRequest(upstream));
    reply->setProperty("tileKey", key);
    m_pending.insert(reply, socket);
    connect(reply, &QNetworkReply::finished, this, &TileProxy::handleReplyFinished);
}

void TileProxy::handleReplyFinished()
{
    QNetworkReply* reply = qobject_cast<QNetworkReply*>(sender());
    if (reply == nullptr)
        return;

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QString key = reply->property("tileKey").toString();
    const bool ok = (reply->error() == QNetworkReply::NoError) && (status == 200) && !body.isEmpty();
    reply->deleteLater();

    QTcpSocket* socket = m_pending.take(reply);
    if (socket == nullptr || !m_buffers.contains(socket))
        return;  // 客户端已经断开，丢弃这一片

    if (!ok) {
        respond(socket, 502, QByteArray());
        return;
    }
    rememberTile(key, body);
    respond(socket, 200, body);
}

void TileProxy::rememberTile(const QString& key, const QByteArray& body)
{
    if (key.isEmpty())
        return;
    if (!m_cache.contains(key)) {
        m_cacheOrder.append(key);
        if (m_cacheOrder.size() > kMaxCachedTiles)
            m_cache.remove(m_cacheOrder.takeFirst());
    }
    m_cache.insert(key, body);
}

void TileProxy::respond(QTcpSocket* socket, int statusCode, const QByteArray& body)
{
    if (socket == nullptr || !m_buffers.contains(socket))
        return;

    QByteArray header;
    header += "HTTP/1.1 " + QByteArray::number(statusCode)
              + (statusCode == 200 ? " OK" : " Error") + "\r\n";
    header += "Content-Type: image/png\r\n";
    header += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    header += "Connection: close\r\n\r\n";

    socket->write(header);
    if (!body.isEmpty())
        socket->write(body);
    socket->flush();
    socket->disconnectFromHost();
}
