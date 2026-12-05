// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <mcp/types.h>
#include <QObject>
#include <QMap>

namespace a2ui::mcp {
struct OutboundMessage {
    QString id; // Empty for notifications and replies to server requests.
    QString method;
    QString name;
    Version version = Version::Auto;
    QJsonObject object;
    QMap<QByteArray, QByteArray> parameterHeaders;
    std::function<bool()> beforeDispatch; // Local admission receipt, never serialized.
};

// Owner-thread interface. Implementations emit complete JSON envelopes, never
// fragments. Streamable HTTP binds exchangeId; stdio and legacy SSE leave it empty.
class A2UIMCP_EXPORT McpTransport : public QObject {
    Q_OBJECT
public:
    enum Kind { Stdio, StreamableHttp, Custom, LegacySse };
    explicit McpTransport(QObject *parent = nullptr) : QObject(parent) {}
    virtual Kind kind() const = 0;
    virtual void open() = 0;
    virtual void send(const OutboundMessage &) = 0;
    virtual void finish(const QString &id) = 0;
    virtual void cancel(const QString &id) = 0;
    virtual void close() = 0;
signals:
    void opened();
    void received(QByteArray json, QString exchangeId);
    void requestFailed(QString id, a2ui::mcp::Error error);
    void failed(a2ui::mcp::Error error);
    void closed();
    void diagnostic(QByteArray text);
};
}
