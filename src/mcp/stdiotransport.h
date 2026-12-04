// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <mcp/mcptransport.h>

namespace a2ui::mcp {
namespace detail { struct StdioAccess; }
struct StdioOptions {
    QString program; // Host-selected absolute executable, never a shell command.
    QStringList arguments;
    QString workingDirectory; // Absolute existing directory.
    QStringList inheritEnvironment; // Names explicitly copied from the host.
    QMap<QString, QString> environment; // Explicit overrides, no other inheritance.
    Limits limits;
    int shutdownGraceMs = 2000; // EOF grace, then terminate grace, then kill.
};
class A2UIMCP_EXPORT StdioTransport final : public McpTransport {
    Q_OBJECT
public:
    explicit StdioTransport(StdioOptions, QObject *parent = nullptr);
    ~StdioTransport() override;
    Kind kind() const override { return Stdio; }
    void open() override;
    void send(const OutboundMessage &) override;
    void finish(const QString &) override;
    void cancel(const QString &) override;
    void close() override;
    qint64 processId() const;
    QByteArray stderrTail() const; // Bounded, untrusted bytes; display as plain text.
private:
    friend struct detail::StdioAccess;
    struct Private;
    std::shared_ptr<Private> d;
};
}
