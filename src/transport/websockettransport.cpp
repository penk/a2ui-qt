// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "websockettransport.h"
#if A2UI_HAS_WEBSOCKETS
#include <QHostAddress>
#include <QJsonDocument>
#include <QPointer>
#include <QThread>
#include <QWebSocket>
#include <QWebSocketCorsAuthenticator>
#include <QWebSocketServer>
#include <QQueue>
#include <QTimer>
#include <utility>

namespace a2ui::transport {
struct WebSocketTransport::State {
    Limits limits;
    QQueue<QByteArray> incoming;
    qint64 incomingBytes = 0;
    bool drainScheduled = false;
    bool disconnectPending = false;
    quint64 generation = 0;
    quint64 revision = 0;
    bool destroying = false;
    QPointer<QWebSocket> socket;
    QWebSocketServer *server = nullptr;
};
WebSocketTransport::WebSocketTransport(Limits limits, QObject *parent) : Transport(parent), d(std::make_unique<State>()) { d->limits = limits; }
WebSocketTransport::~WebSocketTransport()
{
    d->destroying = true;
    close();
}
bool WebSocketTransport::open(const QUrl &url)
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (!url.isValid() || (url.scheme() != QLatin1String("ws") && url.scheme() != QLatin1String("wss"))
        || d->limits.maxFrameBytes <= 0 || d->limits.maxPendingBytes <= 0
        || url.port(1) == 0 || d->destroying || url.host().isEmpty() || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()) {
        emit diagnostic(QStringLiteral("Invalid WebSocket URL or limits (no credentials/query/fragment allowed)"));
        return false;
    }
    const QPointer<WebSocketTransport> guard(this);
    const auto revision = d->revision + 1;
    close();
    if (!guard || d->revision != revision) return false;
    d->socket = new QWebSocket(QString{}, QWebSocketProtocol::VersionLatest, this);
    attach();
    d->socket->open(url);
    return guard && d->revision == revision;
}
void WebSocketTransport::attach()
{
    const QPointer<QWebSocket> socket = d->socket;
    const auto generation = d->generation;
    socket->setMaxAllowedIncomingFrameSize(quint64(d->limits.maxFrameBytes));
    socket->setMaxAllowedIncomingMessageSize(quint64(d->limits.maxFrameBytes));
    // The HTTP upgrade headers must fit even when the application frame cap is tiny.
    socket->setReadBufferSize(qMax<qint64>(d->limits.maxFrameBytes, 64 * 1024));
    connect(socket, &QWebSocket::connected, this, &Transport::connected);
    connect(socket, &QWebSocket::disconnected, this, [this, socket, generation] { if (d->socket == socket && d->generation == generation) dropPeer(true); });
    connect(socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        emit diagnostic(d->socket ? d->socket->errorString() : QStringLiteral("WebSocket error"));
    });
    connect(socket, &QWebSocket::textMessageReceived, this, [this, socket, generation](const QString &text) {
        if (d->socket != socket || d->generation != generation) return;
        const auto bytes = text.toUtf8();
        const qint64 charge = qMax<qint64>(bytes.size(), sizeof(QByteArray));
        if (bytes.size() > d->limits.maxFrameBytes) {
            QPointer<WebSocketTransport> guard(this);
            emit diagnostic(QStringLiteral("WebSocket input frame limit exceeded"));
            if (guard && d->socket == socket && d->generation == generation) dropPeer();
        } else if (charge > d->limits.maxPendingBytes - d->incomingBytes) {
            QPointer<WebSocketTransport> guard(this);
            emit diagnostic(QStringLiteral("WebSocket input queue limit exceeded"));
            if (guard && d->socket == socket && d->generation == generation) dropPeer();
        } else {
            d->incoming.enqueue(bytes);
            d->incomingBytes += charge;
            if (!d->drainScheduled) {
                d->drainScheduled = true;
                QTimer::singleShot(0, this, &WebSocketTransport::drainInput);
            }
        }
    });
    connect(socket, &QWebSocket::binaryMessageReceived, this, [this, socket, generation] {
        QPointer<WebSocketTransport> guard(this);
        emit diagnostic(QStringLiteral("Binary WebSocket message forbidden"));
        if (guard && d->socket == socket && d->generation == generation) dropPeer();
    });
    connect(socket, &QWebSocket::bytesWritten, this, [this] { if (!pendingBytes()) emit drained(); });
}
void WebSocketTransport::drainInput()
{
    d->drainScheduled = false;
    QPointer<WebSocketTransport> guard(this);
    const auto generation = d->generation;
    // Bound application decoding/callbacks independently of Qt's socket parser.
    for (int frames = 0; frames < 32 && !d->incoming.isEmpty(); ++frames) {
        const auto bytes = d->incoming.dequeue();
        d->incomingBytes -= qMax<qint64>(bytes.size(), sizeof(QByteArray));
        decode(bytes);
        if (!guard || d->generation != generation) return;
    }
    if (!d->incoming.isEmpty() && !d->drainScheduled) {
        d->drainScheduled = true;
        QTimer::singleShot(0, this, &WebSocketTransport::drainInput);
    } else if (d->incoming.isEmpty() && d->disconnectPending) {
        d->disconnectPending = false;
        emit disconnected();
    }
}
bool WebSocketTransport::listen(quint16 port, const QStringList &origins)
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (d->destroying || d->limits.maxFrameBytes <= 0 || d->limits.maxPendingBytes <= 0) {
        emit diagnostic(QStringLiteral("Invalid WebSocket limits or closing transport"));
        return false;
    }
    auto candidate = std::make_unique<QWebSocketServer>(QStringLiteral("a2ui-qt demo"), QWebSocketServer::NonSecureMode);
    candidate->setMaxPendingConnections(1);
    if (!candidate->listen(QHostAddress::LocalHost, port)) {
        const auto error = candidate->errorString();
        emit diagnostic(error);
        return false;
    }
    const QPointer<WebSocketTransport> guard(this);
    const auto revision = d->revision + 1;
    close();
    if (!guard || d->revision != revision) return false;
    d->server = candidate.release();
    d->server->setParent(this);
    connect(d->server, &QWebSocketServer::originAuthenticationRequired, this, [origins](QWebSocketCorsAuthenticator *auth) {
        auth->setAllowed(auth->origin().isEmpty() || origins.contains(auth->origin()));
    });
    connect(d->server, &QWebSocketServer::newConnection, this, [this] {
        auto *peer = d->server->nextPendingConnection();
        if (!peer) return;
        if (d->socket || d->disconnectPending) {
            peer->abort();
            peer->deleteLater();
            return;
        }
        peer->setParent(this);
        d->socket = peer;
        attach();
        emit connected();
    });
    return true;
}
quint16 WebSocketTransport::serverPort() const { return d->server ? d->server->serverPort() : 0; }
bool WebSocketTransport::isConnected() const { return d->socket && d->socket->state() == QAbstractSocket::ConnectedState; }
qint64 WebSocketTransport::pendingBytes() const { return d->socket ? d->socket->bytesToWrite() : 0; }
Limits WebSocketTransport::frameLimits() const { return d->limits; }
bool WebSocketTransport::send(const QJsonObject &frame)
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (!isConnected()) return false;
    const auto bytes = QJsonDocument(frame).toJson(QJsonDocument::Compact);
    if (bytes.size() > d->limits.maxFrameBytes || pendingBytes() + bytes.size() > d->limits.maxPendingBytes) {
        emit diagnostic(QStringLiteral("WebSocket output limit exceeded")); return false;
    }
    return d->socket->sendTextMessage(QString::fromUtf8(bytes)) >= 0;
}
void WebSocketTransport::dropPeer(bool preserveInput)
{
    auto *peer = d->socket.data();
    if (!peer) return;
    d->socket = nullptr;
    if (!preserveInput) {
        ++d->generation;
        d->incoming.clear();
        d->incomingBytes = 0;
    }
    // A received() consumer may destroy us from inside Qt's frame parser.
    // Detach before deferred deletion so QObject's child cleanup cannot destroy
    // the socket while its textMessageReceived stack is still running.
    disconnect(peer, nullptr, this, nullptr);
    peer->setParent(nullptr); peer->abort(); peer->deleteLater();
    if (preserveInput && !d->incoming.isEmpty()) {
        d->disconnectPending = true;
        if (!d->drainScheduled) {
            d->drainScheduled = true;
            QTimer::singleShot(0, this, &WebSocketTransport::drainInput);
        }
    } else {
        emit disconnected();
    }
}
void WebSocketTransport::close()
{
    const QPointer<WebSocketTransport> guard(this);
    const auto revision = ++d->revision;
    ++d->generation;
    d->incoming.clear();
    d->incomingBytes = 0;
    const bool notify = std::exchange(d->disconnectPending, false);
    if (d->server) {
        auto *server = d->server;
        d->server = nullptr;
        disconnect(server, nullptr, this, nullptr);
        server->setParent(nullptr);
        server->close();
        server->deleteLater();
    }
    dropPeer();
    if (guard && d->revision == revision && notify) emit disconnected();
}
}
#endif
