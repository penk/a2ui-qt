// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <mcp/mcptransport.h>
#include <QUrl>
#include <optional>

namespace a2ui::mcp {
struct HttpProxy { QString host; quint16 port = 0; };
struct HttpOptions {
    enum Mode { Streamable, LegacySse };
    QUrl endpoint;
    bool allowLoopbackHttp = false;
    std::function<QByteArray(const QUrl &origin)> bearerToken;
    std::optional<HttpProxy> httpProxy;
    Limits limits;
    int headerTimeoutMs = 10000; // Opening/control traffic; tool/resource calls use callTimeoutMs.
    bool terminateSessionOnClose = true; // Best-effort DELETE for Streamable HTTP 2025-11-25 only.
    Mode mode = Streamable; // LegacySse is an explicit 2025-11-25-only opt-in.
};
class A2UIMCP_EXPORT HttpTransport final : public McpTransport {
    Q_OBJECT
public:
    explicit HttpTransport(HttpOptions, QObject *parent = nullptr);
    ~HttpTransport() override;
    Kind kind() const override;
    void open() override;
    void send(const OutboundMessage &) override;
    void finish(const QString &) override;
    void cancel(const QString &) override;
    void close() override;
private:
    struct Private;
    std::shared_ptr<Private> d;
};
}
