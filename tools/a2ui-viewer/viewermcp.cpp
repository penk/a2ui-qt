// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "viewermcp.h"
#include <QJsonDocument>
#include <QMetaEnum>
#include <QUuid>
#include <algorithm>
using namespace a2ui;
using namespace a2ui::mcp;
namespace {
QString displayText(QString value)
{
    constexpr int maximum = 65536;
    if (value.size() > maximum)
        value = value.first(maximum) + QStringLiteral("\n[display truncated]");
    return value;
}
} // namespace
ViewerMcpConnection::ViewerMcpConnection(
    MessageProcessor &processor, ViewerMcpOptions options, QObject *parent)
    : QObject(parent)
    , m_processor(processor)
    , m_options(std::move(options))
{
    std::unique_ptr<McpTransport> transport;
    if (m_options.stdio) {
        auto stdio = std::make_unique<StdioTransport>(*m_options.stdio);
        m_stdio = stdio.get();
        connect(stdio.get(), &McpTransport::closed, this, [this] {
            m_transportFinished = true;
            emit statusChanged();
        });
        transport = std::move(stdio);
    } else
        transport = std::make_unique<HttpTransport>(m_options.http);
    ClientOptions clientOptions;
    if (!m_options.stdio && m_options.http.mode == HttpOptions::LegacySse)
        clientOptions.version = Version::V20251125;
    m_client = std::make_unique<McpClient>(std::move(transport), clientOptions);
    m_binding = std::make_unique<McpUiBinding>(m_processor);
    m_binding->addClient(QStringLiteral("viewer"), *m_client);
    connect(m_binding.get(), &McpUiBinding::surfaceAvailable, this, [this](const QString &id) {
        auto surface = m_processor.model().surface(id);
        if (!surface || m_closed)
            return;
        if (!m_surfaces.contains(surface))
            m_surfaces.append(surface);
        grantSurfaces();
        emit surfaceReady(surface);
    });
    connect(m_binding.get(), &McpUiBinding::textReceived, this,
        [this](QString value) { emit textReceived(displayText(value)); });
    connect(m_binding.get(), &McpUiBinding::unsupportedUi, this, &ViewerMcpConnection::textReceived);
    connect(m_client.get(), &McpClient::errorOccurred, this,
        [this](const Error &error) { emit safeError(error.message); });
    connect(m_client.get(), &McpClient::stateChanged, this, [this] {
        QPointer<ViewerMcpConnection> guard(this);
        emit statusChanged();
        if (guard && !m_closed && m_client->state() == McpClient::Ready && !m_bootstrapped)
            bootstrap();
    });
}
ViewerMcpConnection::~ViewerMcpConnection() { close(); }
Catalog ViewerMcpConnection::catalog()
{
    const auto original = m_binding->createCatalog();
    QMap<QString, FunctionImplementation> functions;
    for (const auto &name : original.api().functions().keys())
        functions.insert(name, *original.implementation(name));
    const auto handler = functions.value(QStringLiteral("callMcpTool"));
    functions.insert(QStringLiteral("callMcpTool"),
        [weak = QPointer<ViewerMcpConnection>(this), handler](
            const QJsonObject &args, FunctionInvocationContext &context) -> FunctionResult {
            if (!weak || weak->m_closed)
                throw A2uiExpressionError(QStringLiteral("MCP viewer connection is closed"));
            auto result = handler(args, context);
            if (weak)
                if (const auto deferred = std::get_if<std::shared_ptr<DeferredFunctionResult>>(&result);
                    deferred && *deferred)
                    weak->watch(*deferred);
            return result;
        });
    return Catalog(original.api(), std::move(functions));
}
void ViewerMcpConnection::watch(const std::shared_ptr<DeferredFunctionResult> &deferred)
{
    if (deferred->outcome().status != DeferredFunctionStatus::Pending) {
        QPointer<ViewerMcpConnection> guard(this);
        settled(deferred->outcome());
        if (guard)
            emit statusChanged();
        return;
    }
    const auto id = ++m_sequence;
    auto subscription = deferred->subscribe([this, id](const DeferredFunctionOutcome &outcome) {
        if (outcome.status == DeferredFunctionStatus::Pending)
            return;
        // Observe completion after Core has resumed its continuation. No
        // polling, captured invocation context or strong result ownership is
        // needed.
        QMetaObject::invokeMethod(
            this,
            [this, id, outcome] {
                m_observers.erase(id);
                QPointer<ViewerMcpConnection> guard(this);
                if (!m_closed)
                    settled(outcome);
                if (guard)
                    emit statusChanged();
            },
            Qt::QueuedConnection);
    });
    m_observers.emplace(id, std::move(subscription.handle));
    emit statusChanged();
}
void ViewerMcpConnection::settled(const DeferredFunctionOutcome &outcome)
{
    if (outcome.status == DeferredFunctionStatus::Value) {
        const auto payload = outcome.value.toObject();
        if (!payload.contains(QStringLiteral("text"))
            && payload.value(QStringLiteral("structuredContent")).isObject())
            emit textReceived(displayText(
                QString::fromUtf8(QJsonDocument(payload.value(QStringLiteral("structuredContent")).toObject())
                        .toJson(QJsonDocument::Indented))));
    } else if (outcome.status == DeferredFunctionStatus::Error)
        emit safeError(outcome.error);
}
void ViewerMcpConnection::start()
{
    if (m_started || m_closed)
        return;
    m_started = true;
    m_transportFinished = !m_stdio;
    m_client->open();
}
void ViewerMcpConnection::grantSurfaces()
{
    m_surfaces.erase(std::remove_if(m_surfaces.begin(), m_surfaces.end(),
                         [](const auto &surface) { return !surface || surface->isDisposed(); }),
        m_surfaces.end());
    QList<ToolGrant> grants;
    for (const auto &surface : m_surfaces)
        for (const auto &definition : m_options.grants) {
            if (isBootstrap(surface->id()) && definition.name != m_options.call)
                continue;
            ToolGrant grant;
            grant.clientId = QStringLiteral("viewer");
            grant.toolName = definition.name;
            grant.surface = surface;
            grant.mode = definition.mode;
            grant.arguments = [](const QJsonObject &) { return true; };
            grant.allowTargetWrite = definition.allowTargetWrite;
            grant.allowHydration = definition.allowHydration;
            grant.resourceUris = definition.resourceUris;
            grant.resourcePrefixes = definition.resourcePrefixes;
            grants.append(grant);
        }
    m_binding->setGrants(std::move(grants));
}
void ViewerMcpConnection::bootstrap()
{
    m_bootstrapped = true;
    if (m_options.call.isEmpty())
        return;
    // Host-only origin, never mounted. Background evaluation requires the
    // explicit read-only grant and cannot manufacture user activation.
    m_bootstrapId = QStringLiteral("viewerBootstrap") + QUuid::createUuid().toString(QUuid::Id128);
    m_processor.processMessages(QJsonObject { { QStringLiteral("version"), QStringLiteral("1.0") },
        { QStringLiteral("createSurface"),
            QJsonObject { { QStringLiteral("surfaceId"), m_bootstrapId },
                { QStringLiteral("catalogId"), Catalog::basic().api().id() } } } });
    auto surface = m_processor.model().surface(m_bootstrapId);
    if (!surface) {
        emit safeError(QStringLiteral("Cannot create MCP bootstrap context"));
        return;
    }
    DataContext(surface->dataModel(), {}, *surface).set(u"/bootstrapArguments", m_options.arguments);
    m_surfaces.append(surface);
    grantSurfaces();
    m_bootstrapErrors = surface->errors().subscribe([this](const A2uiErrorInfo &error) {
        emit safeError(
            error.code + QStringLiteral(": MCP bootstrap refused; check the grant, tool and arguments"));
    });
    const QJsonObject expression {
        { QStringLiteral("@call"), QStringLiteral("callMcpTool") },
        { QStringLiteral("catalogId"), McpUiBinding::catalogId() },
        { QStringLiteral("args"),
            QJsonObject { { QStringLiteral("name"), m_options.call },
                { QStringLiteral("arguments"),
                    QJsonObject { { QStringLiteral("@path"), QStringLiteral("/bootstrapArguments") } } } } }
    };
    m_bootstrap
        = DataContext(surface->dataModel(), {}, *surface)
              .subscribeDynamicValue(expression, { EvaluationUse::Binding }, [this](const Evaluation &value) {
                  if (!value.pending)
                      QMetaObject::invokeMethod(
                          this,
                          [this] {
                              m_bootstrap.handle.reset();
                              emit statusChanged();
                          },
                          Qt::QueuedConnection);
              });
    if (!m_bootstrap.value().pending)
        m_bootstrap.handle.reset();
    emit statusChanged();
}
void ViewerMcpConnection::cancel()
{
    if (m_closed)
        return;
    m_bootstrap.handle.reset();
    m_binding->setGrants({}); // Revokes all current continuations synchronously.
    grantSurfaces(); // Fresh calls remain available; old operations cannot
                     // revive.
    emit statusChanged();
}
void ViewerMcpConnection::close()
{
    if (m_closed)
        return;
    m_closed = true;
    m_bootstrap.handle.reset();
    m_bootstrapErrors.reset();
    m_binding->close();
    m_observers.clear();
    m_client->close();
    m_surfaces.clear();
    if (!m_bootstrapId.isEmpty())
        m_processor.model().deleteSurface(m_bootstrapId);
    emit statusChanged();
}
qsizetype ViewerMcpConnection::pending() const { return m_binding->pendingOperations(); }
QString ViewerMcpConnection::status() const
{
    const auto state
        = QString::fromLatin1(QMetaEnum::fromType<McpClient::State>().valueToKey(m_client->state()));
    const auto info = m_client->serverInfo();
    const auto name = info.implementation.value(QStringLiteral("name")).toString().left(128);
    const auto peer = name.isEmpty() ? QStringLiteral("MCP") : QStringLiteral("MCP ") + name;
    const auto version
        = info.version == Version::Auto ? QString {} : QStringLiteral(" / ") + versionString(info.version);
    return peer + version + QStringLiteral(" / ") + state + QStringLiteral(" / %1 pending").arg(pending());
}
