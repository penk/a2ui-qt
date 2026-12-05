// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QCommandLineParser>
#include <QPointer>
#include <map>
#include <mcp/httptransport.h>
#include <mcp/mcpuibinding.h>
#include <mcp/stdiotransport.h>
#include <optional>

a2ui::mcp::BindingOptions viewerMcpBindingOptions();

struct ViewerMcpGrant {
    QString name;
    a2ui::mcp::ToolGrant::Mode mode = a2ui::mcp::ToolGrant::ActivatedAction;
    bool allowTargetWrite = false;
    bool allowHydration = false;
    QStringList resourceUris, resourcePrefixes;
};
struct ViewerMcpOptions {
    bool enabled = false;
    bool publishedCatalog = false;
    a2ui::mcp::Version version = a2ui::mcp::Version::Auto;
    std::optional<a2ui::mcp::StdioOptions> stdio;
    a2ui::mcp::HttpOptions http;
    QList<ViewerMcpGrant> grants;
    QString call;
    QJsonObject arguments;
};
void addViewerMcpOptions(QCommandLineParser &);
// Throws A2uiStateError before any client/process is created. Diagnostics omit
// values.
ViewerMcpOptions parseViewerMcpOptions(const QCommandLineParser &, QByteArray bearerToken = {});

// Viewer-only ownership and presentation. No outbound listener is installed.
class ViewerMcpConnection final : public QObject {
    Q_OBJECT
public:
    ViewerMcpConnection(a2ui::MessageProcessor &, ViewerMcpOptions, QObject *parent = nullptr);
    ~ViewerMcpConnection() override;
    a2ui::Catalog catalog(bool published = false);
    void start();
    void cancel();
    void close();
    QString status() const;
    qsizetype pending() const;
    bool isBootstrap(QStringView id) const { return id == m_bootstrapId; }
    bool presents(a2ui::SurfaceModel *surface) const
    {
        return m_surfaces.contains(surface) && !isBootstrap(surface->id());
    }
    bool closed() const { return m_closed; }
    bool stopping() const { return m_closed && !m_transportFinished; }
    a2ui::mcp::McpClient::State state() const { return m_client->state(); }
signals:
    void surfaceReady(a2ui::SurfaceModel *surface);
    void statusChanged();
    void callChanged(quint64 id, QString tool, int argumentFields, bool action, QString state, QString text);
    void safeError(QString message);

private:
    void grantSurfaces();
    void bootstrap();
    quint64 beginCall(const QJsonObject &, bool action);
    void watch(quint64, const std::shared_ptr<a2ui::DeferredFunctionResult> &);
    void settled(quint64, const a2ui::DeferredFunctionOutcome &);
    struct Call {
        QString tool;
        int argumentFields = 0;
        bool action = false;
        std::optional<a2ui::DeferredFunctionOutcome> outcome;
    };
    std::map<quint64, Call> m_calls;
    a2ui::MessageProcessor &m_processor;
    ViewerMcpOptions m_options;
    QPointer<a2ui::mcp::StdioTransport> m_stdio;
    bool m_transportFinished = true;
    std::unique_ptr<a2ui::mcp::McpClient> m_client;
    std::unique_ptr<a2ui::mcp::McpUiBinding> m_binding;
    QString m_bootstrapId;
    QList<QPointer<a2ui::SurfaceModel>> m_surfaces;
    a2ui::StateSubscription<a2ui::Evaluation> m_bootstrap;
    a2ui::Subscription m_bootstrapErrors;
    std::map<quint64, a2ui::Subscription> m_observers;
    quint64 m_sequence = 0;
    bool m_started = false, m_closed = false, m_bootstrapped = false;
};
