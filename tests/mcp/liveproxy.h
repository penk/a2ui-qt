// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QDir>
#include <QFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <memory>

// Test-only transparent recorder. It never interprets or retries an exchange.
class LiveProxy : public QTcpServer
{
public:
    LiveProxy(quint16 upstreamPort, const QString& directory)
        : port(upstreamPort)
        , root(directory)
    {
        if (!QDir().mkpath(root))
            qFatal("Cannot create wire capture directory");
        connect(this, &QTcpServer::newConnection, this,
            [this]
            {
                while (auto downstream = nextPendingConnection())
                {
                    auto upstream = new QTcpSocket(downstream);
                    auto request
                        = std::make_shared<QFile>(root + QStringLiteral("/%1-request.http").arg(++sequence));
                    auto response
                        = std::make_shared<QFile>(root + QStringLiteral("/%1-response.http").arg(sequence));
                    if (!request->open(QIODevice::WriteOnly) || !response->open(QIODevice::WriteOnly))
                        qFatal("Cannot open HTTP wire capture");
                    const auto bounded = [](const std::shared_ptr<QFile>& file, const QByteArray& data)
                    {
                        if (file->size() + data.size() > 16 * 1024 * 1024 || file->write(data) != data.size()
                            || !file->flush())
                            qFatal("HTTP wire capture exceeded its budget or could not be written");
                    };
                    connect(downstream, &QIODevice::readyRead, downstream,
                        [=]
                        {
                            const auto data = downstream->readAll();
                            bounded(request, data);
                            if (upstream->write(data) != data.size())
                                qFatal("Proxy request write failed");
                        });
                    connect(upstream, &QIODevice::readyRead, downstream,
                        [=]
                        {
                            const auto data = upstream->readAll();
                            bounded(response, data);
                            if (downstream->write(data) != data.size())
                                qFatal("Proxy response write failed");
                        });
                    connect(downstream, &QTcpSocket::disconnected, downstream,
                        [=]
                        {
                            upstream->abort();
                            downstream->deleteLater();
                        });
                    connect(upstream, &QTcpSocket::disconnected, downstream,
                        [=] { downstream->disconnectFromHost(); });
                    connect(upstream, &QTcpSocket::errorOccurred, downstream,
                        [=](QAbstractSocket::SocketError) { downstream->abort(); });
                    upstream->connectToHost(QHostAddress::LocalHost, port);
                }
            });
    }

private:
    quint16 port;
    QString root;
    int sequence = 0;
};
