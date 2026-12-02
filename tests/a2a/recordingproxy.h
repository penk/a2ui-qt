// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QTcpServer>
#include <QTcpSocket>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkProxy>
#include <QJsonDocument>

// Records the client's HTTP requests without changing the advertised origin.
class RecordingProxy : public QTcpServer {
public:
    QNetworkAccessManager upstream;
    struct Post { QJsonObject body; QByteArray headers; };
    QList<Post> posts;
    RecordingProxy()
    {
        upstream.setProxy(QNetworkProxy::NoProxy);
        if (!listen(QHostAddress::LocalHost)) qFatal("Cannot listen");
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto *socket = nextPendingConnection(); auto bytes = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, bytes] {
                    bytes->append(socket->readAll());
                    if (bytes->size() > 5 * 1024 * 1024) { socket->abort(); return; }
                    const auto end = bytes->indexOf("\r\n\r\n"); if (end < 0) return;
                    const auto headers = bytes->first(end); const auto lines = headers.split('\n');
                    const auto first = lines.first().trimmed().split(' ');
                    qsizetype length = 0;
                    for (const auto &line : lines)
                        if (line.toLower().startsWith("content-length:")) length = line.sliced(15).trimmed().toLongLong();
                    if (bytes->size() < end + 4 + length) return;
                    disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
                    QNetworkRequest request(QUrl(QString::fromUtf8(first.value(1))));
                    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
                    for (const auto &line : lines.sliced(1)) {
                        const auto colon = line.indexOf(':'); if (colon < 0) continue;
                        const auto name = line.first(colon).trimmed();
                        if (name.toLower() != "proxy-connection" && name.toLower() != "connection")
                            request.setRawHeader(name, line.sliced(colon + 1).trimmed());
                    }
                    const auto body = bytes->sliced(end + 4, length);
                    if (first.first() == "POST") posts.append({QJsonDocument::fromJson(body).object(), headers});
                    auto *reply = upstream.sendCustomRequest(request, first.first(), body);
                    const QPointer<QTcpSocket> client(socket); auto sent = std::make_shared<bool>(false);
                    const auto drain = [client, reply, sent] {
                        if (!client) return;
                        if (!*sent && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid()) {
                            *sent = true;
                            client->write("HTTP/1.1 " + reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toByteArray() + " Response\r\n");
                            for (const auto &header : reply->rawHeaderPairs()) {
                                const auto name = header.first.toLower();
                                if (name != "content-length" && name != "transfer-encoding" && name != "connection")
                                    client->write(header.first + ": " + header.second + "\r\n");
                            }
                            client->write("Connection: close\r\n\r\n");
                        }
                        if (*sent) while (reply->bytesAvailable()) client->write(reply->read(64 * 1024));
                    };
                    connect(reply, &QNetworkReply::readyRead, socket, drain);
                    connect(reply, &QNetworkReply::finished, socket, [client, reply, drain] {
                        drain(); if (client) client->disconnectFromHost(); reply->deleteLater();
                    });
                    connect(socket, &QTcpSocket::disconnected, reply, [reply] { reply->abort(); reply->deleteLater(); });
                });
            }
        });
    }
};
