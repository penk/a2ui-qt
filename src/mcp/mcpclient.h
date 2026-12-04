// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <mcp/mcptransport.h>

namespace a2ui::mcp {
struct A2UIMCP_EXPORT ClientOptions {
    ClientOptions();
    Version version = Version::Auto;
    QJsonObject clientInfo;
    Limits limits;
};

// A low-level host API. It does not expose a catalog function, grant authority,
// interpret A2UI, hydrate resources or share a processor with another protocol.
// Calls and handles belong to this object's thread. Completion may reenter it.
class A2UIMCP_EXPORT McpClient : public QObject {
    Q_OBJECT
public:
    enum State { Closed, Opening, Discovering, Ready, Failed };
    Q_ENUM(State)
    // Takes ownership of an unparented transport on the same thread.
    explicit McpClient(std::unique_ptr<McpTransport>, ClientOptions = {}, QObject *parent = nullptr);
    ~McpClient() override;
    void open();
    void close();
    State state() const;
    ServerInfo serverInfo() const;
    QList<Tool> tools() const;
    qsizetype pendingRequests() const;
    bool refreshTools();
    RequestHandle callTool(QString name, QJsonObject arguments, Completion, std::function<bool()> beforeDispatch = {});
    // Returns a raw result; decodeResources validates and decodes it once.
    RequestHandle readResource(QString uri, Completion, std::function<bool()> beforeDispatch = {});
    static Error decodeResources(const Reply &, Version, QList<ResourceContent> &, Limits = {});
signals:
    void stateChanged(a2ui::mcp::McpClient::State state);
    void toolsChanged();
    void resourceUpdated(QString uri);
    void errorOccurred(a2ui::mcp::Error error);
private:
    struct Private;
    std::shared_ptr<Private> d;
};
}
