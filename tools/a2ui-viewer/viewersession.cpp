// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "viewersession.h"
#include <QMetaEnum>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QtQml/QQmlEngine>
#include <algorithm>

static QString json(const QJsonValue &value)
{
    if (value.isObject()) return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Indented));
    if (value.isArray()) return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Indented));
    return QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);
}
static QString timestamp() { return QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")); }
static QString messageJson(QJsonValue value)
{
#if A2UI_HAS_MCP
    auto envelope = value.toObject();
    for (const auto &kind : {QStringLiteral("createSurface"), QStringLiteral("updateComponents")}) {
        auto body = envelope.value(kind).toObject();
        if (!body.value(QStringLiteral("components")).isArray()) continue;
        auto components = body.value(QStringLiteral("components")).toArray();
        for (qsizetype i = 0; i < components.size(); ++i) {
            auto component = components[i].toObject();
            if (component.value(QStringLiteral("component")) != QLatin1String("McpApp")) continue;
            if (component.contains(QStringLiteral("htmlContent")))
                component.insert(QStringLiteral("htmlContent"), QStringLiteral("[HTML omitted]"));
            components[i] = component;
        }
        body.insert(QStringLiteral("components"), components);
        envelope.insert(kind, body);
    }
    if (value.isObject()) value = envelope;
#endif
    return json(value);
}

int ViewerRecords::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : int(m_rows.size()); }
QVariant ViewerRecords::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) return {};
    return m_rows.at(index.row()).value(QString::fromUtf8(roleNames().value(role)));
}
QHash<int, QByteArray> ViewerRecords::roleNames() const
{
    return {{Title, "title"}, {Detail, "detail"}, {Source, "source"}, {Group, "group"}, {State, "status"}, {Number, "number"}};
}
void ViewerRecords::replace(QList<QVariantMap> rows) { beginResetModel(); m_rows = std::move(rows); endResetModel(); }
void ViewerRecords::append(QVariantMap row, int maximumRows)
{
    if (maximumRows > 0 && m_rows.size() >= maximumRows) {
        const int remove = int(m_rows.size()) - maximumRows + 1;
        beginRemoveRows({}, 0, remove - 1);
        m_rows.remove(0, remove);
        endRemoveRows();
    }
    const int next = int(m_rows.size()); beginInsertRows({}, next, next); m_rows.append(std::move(row)); endInsertRows();
}
void ViewerRecords::upsert(QVariantMap row, int maximumRows)
{
    for (int i=0; i<m_rows.size(); ++i) if (m_rows[i].value(QStringLiteral("source")) == row.value(QStringLiteral("source"))) {
        m_rows[i] = std::move(row); emit dataChanged(index(i), index(i)); return;
    }
    append(std::move(row), maximumRows);
}
void ViewerRecords::setState(int row, const QString &value)
{
    m_rows[row].insert(QStringLiteral("status"), value); emit dataChanged(index(row), index(row), {State});
}

ViewerSession::ViewerSession(QObject *parent) : QObject(parent)
{
    m_timer.setInterval(160);
    connect(&m_timer, &QTimer::timeout, this, [this] { if (!step() || m_processed == total()) pause(); });
    createProcessor();
}
ViewerSession::~ViewerSession()
{
    m_timer.stop();
#if A2UI_HAS_MCP
    if (m_mcp) m_mcp->close();
    m_mcp.reset();
#endif
#if A2UI_HAS_A2A
    m_a2a.reset();
#endif
    m_live.reset();
    disconnect(&m_processor->model(), nullptr, this, nullptr);
    m_listeners.clear();
#if A2UI_HAS_MCP
    m_publishedBinding.reset();
    m_publishedCatalog.reset();
#endif
    m_processor.reset();
}
void ViewerSession::createProcessor()
{
    a2ui::ProcessorOptions options;
    // This is a renderer preview: let NodeResolver expose unknown/cyclic
    // fallbacks and their diagnostics. Core still enforces input safety,
    // catalog routing and resource limits without candidate graph validation.
    options.validationConfig = std::nullopt;
    m_processor = std::make_unique<a2ui::MessageProcessor>(QList<a2ui::Catalog>{a2ui::Catalog::basic()}, options);
    for (const auto &catalog : m_catalogs) m_processor->addCatalog(catalog);
#if A2UI_HAS_MCP
    if (m_usePublishedMcp) {
        m_publishedBinding = std::make_unique<a2ui::mcp::McpUiBinding>(*m_processor,viewerMcpBindingOptions());
        m_publishedCatalog = m_publishedBinding->createPublishedCatalog();
        m_processor->addCatalog(*m_publishedCatalog);
    }
#endif
    m_processor->setOutboundListener([this](QJsonObject value) {
        if (value.contains(QStringLiteral("error"))) appendError(QStringLiteral("Outbound renderer"), json(value));
        else appendAction(value);
    });
    connect(&m_processor->model(), &a2ui::SurfaceGroupModel::surfaceAdded, this, &ViewerSession::attach);
    connect(&m_processor->model(), &a2ui::SurfaceGroupModel::surfaceAboutToBeRemoved, this, [this](const QString &id) {
        if (m_surface && m_surface->id() == id) { m_surface = nullptr; emit surfaceChanged(); emit dataChanged(); }
        m_listeners.erase(id);
    });
    connect(&m_processor->model(), &a2ui::SurfaceGroupModel::surfaceRemoved, this, [this] {
        if (!m_surface && !surfaceIds().isEmpty()) setActiveSurfaceId(surfaceIds().first());
        else emit surfaceChanged();
    });
}
void ViewerSession::attach(a2ui::SurfaceModel *surface)
{
#if A2UI_HAS_MCP
    if (m_mcp && !m_mcp->presents(surface)) return; // Mount only after host grants are installed.
#endif
    QQmlEngine::setObjectOwnership(surface, QQmlEngine::CppOwnership);
    auto &listeners = m_listeners[surface->id()];
    listeners.push_back(surface->dataModel().subscribe(a2ui::JsonPointer::parse(u"/"), [this](QJsonValue) { emit dataChanged(); }).handle);
    listeners.push_back(surface->errors().subscribe([this, id = surface->id()](const a2ui::A2uiErrorInfo &error) {
        if (isMcp()) { appendError(QStringLiteral("MCP surface · ")+id,error.code+QStringLiteral(": Surface validation or function execution failed")); return; }
        appendError(QStringLiteral("Surface · ") + id, error.code + QStringLiteral(": ") + error.message
            + (error.path ? QStringLiteral(" [component/path: %1]").arg(*error.path) : QString{}));
    }));
#if A2UI_HAS_A2A
    if (m_a2a) {
        listeners.push_back(surface->actions().subscribe([this](const QJsonObject &action) {
            appendAction({{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("action"), action}});
        }));
    }
#endif
    if (isLive() || !m_surface) m_surface = surface;
    emit surfaceChanged(); emit dataChanged();
}
QStringList ViewerSession::surfaceIds() const
{
    auto ids=m_processor?m_processor->model().surfaceIds():QStringList{};
#if A2UI_HAS_MCP
    if (m_mcp) ids.removeIf([this](const QString &id) {return m_mcp->isBootstrap(id);});
#endif
    return ids;
}
QString ViewerSession::activeSurfaceId() const { return m_surface ? m_surface->id() : QString{}; }
void ViewerSession::setActiveSurfaceId(const QString &id)
{
    auto *next = surfaceIds().contains(id)?m_processor->model().surface(id):nullptr;
    if (next == m_surface) return;
    m_surface = next; emit surfaceChanged(); emit dataChanged();
}
QString ViewerSession::dataJson() const { return m_surface ? json(m_surface->dataModel().jsonSnapshot()) : QStringLiteral("{}"); }
void ViewerSession::discoverExamples(const QString &directory)
{
    m_allSamples.clear();
    for (const auto &file : QDir(directory).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile input(file.absoluteFilePath());
        if (!input.open(QIODevice::ReadOnly)) continue;
        const auto doc = QJsonDocument::fromJson(input.readAll()).object();
        m_allSamples.append({{QStringLiteral("title"), doc.value(QStringLiteral("name")).toString(file.completeBaseName())},
                             {QStringLiteral("detail"), doc.value(QStringLiteral("description")).toString()},
                             {QStringLiteral("source"), file.absoluteFilePath()},
                             {QStringLiteral("group"), file.fileName().startsWith(QLatin1String("scaffold-")) ? QStringLiteral("01  FOUNDATIONS") : QStringLiteral("02  BASIC CATALOG")}});
    }
    std::stable_sort(m_allSamples.begin(), m_allSamples.end(), [](const auto &a, const auto &b) {
        return a.value(QStringLiteral("group")).toString() < b.value(QStringLiteral("group")).toString();
    });
    search({});
}
void ViewerSession::search(const QString &query)
{
    QList<QVariantMap> matches;
    for (const auto &entry : m_allSamples)
        if (entry.value(QStringLiteral("title")).toString().contains(query, Qt::CaseInsensitive)
            || entry.value(QStringLiteral("source")).toString().contains(query, Qt::CaseInsensitive)) matches.append(entry);
    m_samples.replace(std::move(matches));
}
bool ViewerSession::loadFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { reportViewerError(QStringLiteral("File"), file.errorString()); return false; }
    if (file.size() > 64 * 1024 * 1024) { reportViewerError(QStringLiteral("File"), QStringLiteral("Replay exceeds 64 MiB")); return false; }
    QJsonParseError failure;
    const auto document = QJsonDocument::fromJson(file.readAll(), &failure);
    if (failure.error != QJsonParseError::NoError) { reportViewerError(QStringLiteral("JSON"), failure.errorString()); return false; }
    return loadDocument(document.isArray() ? QJsonValue(document.array()) : QJsonValue(document.object()), path);
}
bool ViewerSession::loadDocument(const QJsonValue &document, const QString &fileName)
{
    QJsonArray messages;
    if (document.isArray()) messages = document.toArray();
    else if (document.isObject()) {
        const auto object = document.toObject();
        if (object.contains(QStringLiteral("messages"))) {
            if (!object.value(QStringLiteral("messages")).isArray()) {
                reportViewerError(QStringLiteral("JSON"), QStringLiteral("messages must be an array")); return false;
            }
            messages = object.value(QStringLiteral("messages")).toArray();
        } else messages.append(object);
    } else { reportViewerError(QStringLiteral("JSON"), QStringLiteral("Expected an object or array")); return false; }
    m_input = messages;
    m_fileName = fileName;
    const auto object = document.toObject();
    m_title = object.value(QStringLiteral("name")).toString(QFileInfo(fileName).completeBaseName());
    if (m_title.isEmpty()) m_title = QStringLiteral("Untitled replay");
    m_description = object.value(QStringLiteral("description")).toString(QStringLiteral("A2UI 1.0 message replay"));
    reset(); emit scenarioChanged(); return true;
}
void ViewerSession::reset()
{
    pause();
#if A2UI_HAS_MCP
    retireMcp();
#endif
#if A2UI_HAS_A2A
    m_a2a.reset();
#endif
    m_live.reset(); emit connectionStatusChanged();
    // Unmount the Quick resolver synchronously before Core is destroyed.
    m_surface = nullptr; emit surfaceChanged(); emit dataChanged();
    m_listeners.clear();
#if A2UI_HAS_MCP
    m_publishedBinding.reset();
    m_publishedCatalog.reset();
#endif
    m_processor.reset();
    m_actions.replace({}); m_errors.replace({});
    m_processed = 0;
    m_errorSerial = 0;
    QList<QVariantMap> rows;
    for (const auto &message : m_input) {
        QString type = QStringLiteral("Invalid message");
        const auto envelope = message.toObject();
        for (const auto &key : envelope.keys()) if (key != QLatin1String("version")) { type = key; break; }
        rows.append({{QStringLiteral("title"), type}, {QStringLiteral("detail"), messageJson(message)},
                     {QStringLiteral("status"), QStringLiteral("pending")}, {QStringLiteral("number"), rows.size() + 1}});
    }
    m_messages.replace(std::move(rows)); createProcessor();
    emit progressChanged(); emit errorsChanged(); emit actionsChanged();
}
bool ViewerSession::step()
{
    if (isLive() || m_processed >= total()) return false;
    const int row = m_processed++;
    const auto before = m_errorSerial;
    try { m_processor->processMessages(m_input.at(row)); }
    catch (const std::exception &error) {
        if (m_errorSerial == before) appendError(QStringLiteral("Processing"), QString::fromUtf8(error.what()));
    }
    m_messages.setState(row, m_errorSerial == before ? QStringLiteral("processed") : QStringLiteral("error"));
    emit dataChanged(); emit progressChanged(); return true;
}
void ViewerSession::advance(int count) { for (int i = 0; i < count && step(); ++i) {} }
void ViewerSession::play() { if (m_processed < total()) { m_timer.start(); emit progressChanged(); } }
void ViewerSession::pause() { m_timer.stop(); emit progressChanged(); }
void ViewerSession::appendAction(const QJsonObject &value)
{
    m_actions.append({{QStringLiteral("title"), timestamp() + QStringLiteral("  ·  Resolved action")},
                      {QStringLiteral("detail"), json(value)}}, 1000);
    emit actionsChanged();
}
void ViewerSession::appendError(const QString &origin, const QString &detail)
{
    m_errors.append({{QStringLiteral("title"), timestamp() + QStringLiteral("  ·  ") + origin}, {QStringLiteral("detail"), detail}}, 1000);
    ++m_errorSerial;
    emit errorsChanged();
}
void ViewerSession::reportViewerError(const QString &origin, const QString &detail) { appendError(origin, detail); }

QString ViewerSession::connectionStatus() const
{
#if A2UI_HAS_MCP
    if (m_mcp) return m_mcp->status();
#endif
#if A2UI_HAS_A2A
    if (m_a2a) return QString::fromLatin1(QMetaEnum::fromType<a2ui::a2a::A2aSession::State>().valueToKey(m_a2a->state()));
#endif
    return m_live ? m_live->status() : QStringLiteral("Offline replay");
}
void ViewerSession::connectTransport(a2ui::transport::Transport &transport)
{
    m_input = {}; reset();
    m_title = QStringLiteral("Live agent");
    m_description = QStringLiteral("NON-official a2ui-qt/1 session");
    m_fileName.clear();
    m_processor->setOutboundListener({});
    m_live = std::make_unique<a2ui::transport::TransportSession>(*m_processor, transport);
    connect(m_live.get(), &a2ui::transport::TransportSession::statusChanged, this, &ViewerSession::connectionStatusChanged);
    connect(m_live.get(), &a2ui::transport::TransportSession::diagnostic, this, [this](const QString &detail) {
        appendError(QStringLiteral("Transport"), detail);
    });
    connect(m_live.get(), &a2ui::transport::TransportSession::outbound, this, [this](QJsonObject value) {
        m_actions.append({{QStringLiteral("title"), timestamp() + QStringLiteral("  ·  Outbound frame")},
            {QStringLiteral("detail"), json(value)}}, 1000);
        emit actionsChanged();
    });
    connect(m_live.get(), &a2ui::transport::TransportSession::inbound, this, [this](QJsonObject value) {
        m_messages.append({{QStringLiteral("title"), QStringLiteral("Agent message")},
            {QStringLiteral("detail"), messageJson(value)}, {QStringLiteral("status"), QStringLiteral("processed")},
            {QStringLiteral("number"), m_processed + 1}}, 1000);
        ++m_processed; emit progressChanged();
    });
    emit scenarioChanged(); emit connectionStatusChanged();
}

#if A2UI_HAS_A2A
void ViewerSession::connectA2a(a2ui::a2a::Options options, QString prompt)
{
    m_input = {}; reset();
    m_title = QStringLiteral("A2A agent"); m_description = QStringLiteral("A2UI 1.0 over A2A 0.3"); m_fileName.clear();
    m_processor->setOutboundListener({});
    m_a2a = std::make_unique<a2ui::a2a::A2aSession>(*m_processor, std::move(options), this);
    connect(m_a2a.get(), &a2ui::a2a::A2aSession::stateChanged, this, [this, prompt = std::move(prompt), sent = false]() mutable {
        emit connectionStatusChanged();
        if (!sent && m_a2a && m_a2a->state() == a2ui::a2a::A2aSession::Ready) { sent = true; m_a2a->sendText(prompt); }
    });
    connect(m_a2a.get(), &a2ui::a2a::A2aSession::textReceived, this, [this](const QString &, const QString &text) {
        m_messages.append({{QStringLiteral("title"), QStringLiteral("Agent text")}, {QStringLiteral("detail"), text},
            {QStringLiteral("status"), QStringLiteral("received")}, {QStringLiteral("number"), ++m_processed}}, 1000);
        emit progressChanged();
    });
    connect(m_a2a.get(), &a2ui::a2a::A2aSession::failure, this,
        [this](const QString &, a2ui::a2a::A2aSession::Layer, int, const QString &reason) { appendError(QStringLiteral("A2A"), reason); });
    m_a2a->open(); emit scenarioChanged(); emit connectionStatusChanged();
}
#endif

void ViewerSession::setSidecar(ViewerSession *value)
{
    if (m_sidecar == value)
        return;
    if (m_sidecar)
        disconnect(m_sidecar, &QObject::destroyed, this, nullptr);
    m_sidecar = value;
    if (value)
        connect(value, &QObject::destroyed, this, [this] {
            m_sidecar = nullptr;
            emit sidecarChanged();
        });
    emit sidecarChanged();
}
bool ViewerSession::isMcp() const
{
#if A2UI_HAS_MCP
    return bool(m_mcp);
#else
    return false;
#endif
}
bool ViewerSession::mcpOpen() const
{
#if A2UI_HAS_MCP
    return m_mcp && !m_mcp->closed();
#else
    return false;
#endif
}
bool ViewerSession::mcpStopping() const
{
#if A2UI_HAS_MCP
    return (m_mcp && m_mcp->stopping())
        || std::any_of(m_retiredMcp.begin(), m_retiredMcp.end(),
            [](const auto &connection) { return connection->stopping(); });
#else
    return false;
#endif
}
qsizetype ViewerSession::mcpPending() const
{
#if A2UI_HAS_MCP
    return m_mcp ? m_mcp->pending() : 0;
#else
    return 0;
#endif
}
void ViewerSession::cancelMcp()
{
#if A2UI_HAS_MCP
    if (m_mcp)
        m_mcp->cancel();
#endif
}
void ViewerSession::closeMcp()
{
#if A2UI_HAS_MCP
    if (m_mcp)
        m_mcp->close();
#endif
}
#if A2UI_HAS_MCP
void ViewerSession::reapMcpLater()
{
    if (m_retiredMcp.empty())
        return;
    QMetaObject::invokeMethod(
        this,
        [this] {
            std::erase_if(m_retiredMcp, [](const auto &connection) { return !connection->stopping(); });
        },
        Qt::QueuedConnection);
}
void ViewerSession::retireMcp()
{
    if (!m_mcp)
        return;
    m_mcp->close();
    // Keep asynchronous process cleanup observable after a processor reset.
    // A closed connection no longer accesses its former processor.
    m_retiredMcp.push_back(std::move(m_mcp));
    reapMcpLater();
}
void ViewerSession::connectMcp(ViewerMcpOptions options)
{
    m_usePublishedMcp = false;
    const bool published = options.publishedCatalog;
    m_input = {};
    reset();
    m_title = QStringLiteral("MCP server");
    m_description = QStringLiteral("A2UI 1.0 over MCP");
    m_fileName.clear();
    m_processor->setOutboundListener({});
    m_mcp = std::make_unique<ViewerMcpConnection>(*m_processor, std::move(options));
    m_processor->addCatalog(m_mcp->catalog());
    if (published) {
        m_publishedCatalog = m_mcp->catalog(true);
        m_processor->addCatalog(*m_publishedCatalog);
    }
    connect(m_mcp.get(), &ViewerMcpConnection::surfaceReady, this, &ViewerSession::attach);
    connect(m_mcp.get(), &ViewerMcpConnection::statusChanged, this, [this] {
        emit connectionStatusChanged();
        reapMcpLater();
    });
    connect(m_mcp.get(), &ViewerMcpConnection::safeError, this,
        [this](const QString &reason) { appendError(QStringLiteral("MCP"), reason); });
    connect(m_mcp.get(), &ViewerMcpConnection::callChanged, this,
        [this, source = m_mcp.get()](quint64 id, const QString &tool, int fields, bool action, const QString &state, const QString &text) {
            if (source != m_mcp.get()) return;
            const auto key = QStringLiteral("mcp:") + QString::number(id);
            m_messages.upsert({{QStringLiteral("title"), QStringLiteral("MCP · ") + tool},
                {QStringLiteral("source"), key}, {QStringLiteral("detail"), text},
                {QStringLiteral("status"), state}, {QStringLiteral("number"), int(id)}}, 128);
            if (state == QLatin1String("pending")) {++m_processed; emit progressChanged();}
            if (action) {
                QJsonObject summary{{QStringLiteral("tool"), tool}, {QStringLiteral("argumentFields"), fields},
                    {QStringLiteral("argumentValues"), QStringLiteral("hidden")}, {QStringLiteral("state"), state}};
                if (state == QLatin1String("failed")) summary.insert(QStringLiteral("error"), text);
                m_actions.upsert({{QStringLiteral("title"), QStringLiteral("MCP · ") + tool + QStringLiteral(" · ") + state},
                    {QStringLiteral("source"), key}, {QStringLiteral("detail"), json(summary)}, {QStringLiteral("status"), state}}, 1000);
                emit actionsChanged();
            }
        });
    m_mcp->start();
    emit scenarioChanged();
    emit connectionStatusChanged();
}
void ViewerSession::enablePublishedMcpCatalog()
{
    if (m_usePublishedMcp) return;
    if (isLive() || !m_processor->model().surfaceIds().isEmpty())
        throw a2ui::A2uiStateError(QStringLiteral("Enable the published MCP catalog before opening a session"));
    m_usePublishedMcp = true;
    m_publishedBinding = std::make_unique<a2ui::mcp::McpUiBinding>(*m_processor,viewerMcpBindingOptions());
    m_publishedCatalog = m_publishedBinding->createPublishedCatalog();
    m_processor->addCatalog(*m_publishedCatalog);
}
#endif
