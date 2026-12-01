// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "cockpithost.h"
#include <catalogsample.h>
#include <quick/registry/a2uibasiccatalog.h>
#include <QFile>
#include <QJsonDocument>
#include <QTimer>
#include <QRegularExpression>

static void initializeCockpitResources() { Q_INIT_RESOURCE(cockpit_assets); }
static QString actionLabel(const QString &name)
{
    if (name == QLatin1String("planTrip")) return QStringLiteral("prepare trip");
    if (name == QLatin1String("tripDetails")) return QStringLiteral("trip details");
    if (name == QLatin1String("adjustCabin")) return QStringLiteral("adjust cabin");
    return QString(name).replace(QLatin1Char('_'), QLatin1Char(' '))
        .replace(QRegularExpression(QStringLiteral("([a-z])([A-Z])")), QStringLiteral("\\1 \\2")).left(100);
}

CockpitHost::CockpitHost(QQmlEngine *engine, QObject *parent) : QObject(parent)
{
    initializeCockpitResources();
    m_host.configure(engine);
    auto basic = a2ui::quick::A2uiBasicCatalog::createCatalog(engine);
    // Native host presentation of the stock Video capability. No remote media
    // service is installed: the app displays an original local illustration.
    a2ui::quick::ImplementationRegistry::forEngine(engine).registerComponent(basic.api().id(),
        {basic.api().components().value(QStringLiteral("Video")), QUrl(QStringLiteral("qrc:/cockpit/PreviewVideo.qml")), {}}, true);
    m_processor = std::make_unique<a2ui::MessageProcessor>(QList<a2ui::Catalog>{basic});
    catalogsample::install(*m_processor, engine);
    m_processor->setOutboundListener([this](QJsonObject message) { outbound(message); });
    connect(&m_processor->model(), &a2ui::SurfaceGroupModel::surfaceAdded, this, [this](a2ui::SurfaceModel *surface) {
        QQmlEngine::setObjectOwnership(surface, QQmlEngine::CppOwnership);
        m_surface = surface;
        if (!m_driving) emit displayedSurfaceChanged();
        log(QStringLiteral("Trip panel created"));
        emit surfaceChanged();
    });
    connect(&m_processor->model(), &a2ui::SurfaceGroupModel::surfaceAboutToBeRemoved, this, [this](const QString &id) {
        if (m_surface && m_surface->id() == id) {
            m_surface = nullptr;
            if (!m_driving) emit displayedSurfaceChanged();
            emit surfaceChanged();
        }
    });
}
CockpitHost::~CockpitHost() { stop(); }
void CockpitHost::stop()
{
#if A2UI_HAS_WEBSOCKETS
    if (m_session) disconnect(m_session.get(), nullptr, this, nullptr);
    m_session.reset();
    m_socket.reset();
#endif
    if (m_processor) m_processor->dispose();
}
void CockpitHost::log(QString text)
{
    m_traffic.append(std::move(text));
    if (m_traffic.size() > 80) m_traffic.removeFirst();
    emit trafficChanged();
}
void CockpitHost::outbound(QJsonObject message)
{
    a2ui::validateOutbound(message);
    if (message.contains(QStringLiteral("error"))) {
        const auto error = message.value(QStringLiteral("error")).toObject();
        ++m_unexpectedErrors;
        log(QStringLiteral("Renderer error · ") + error.value(QStringLiteral("message")).toString().left(180));
    } else if (message.contains(QStringLiteral("action"))) {
        if (m_driving) return; // Authorize host effects at the point of use.
        const auto action = message.value(QStringLiteral("action")).toObject();
        log(QStringLiteral("Action sent · ") + actionLabel(action.value(QStringLiteral("name")).toString()));
        // Offline scripted response to a real native action, through the same
        // MessageProcessor entry point as streamed agent messages.
        if (m_offline) QTimer::singleShot(180, this, [this] {
            if (!m_driving) log(QStringLiteral("Local agent acknowledged your request"));
        });
    }
}
void CockpitHost::setDriving(bool driving)
{
    if (m_driving == driving) return;
    m_driving = driving;
    emit displayedSurfaceChanged(); // Withdraw before traffic or vehicle-state observers run.
    log(driving ? QStringLiteral("Host changed to Driving") : QStringLiteral("Host changed to Parked"));
    emit drivingChanged();
}
void CockpitHost::startOffline()
{
    QFile file(QStringLiteral(":/cockpit/offline.json"));
    if (!file.open(QIODevice::ReadOnly)) { ++m_unexpectedErrors; log(QStringLiteral("Offline demo could not be loaded")); return; }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isArray()) {
        ++m_unexpectedErrors; log(QStringLiteral("Offline demo has invalid JSON")); return;
    }
    playOffline(document.array());
}
void CockpitHost::playOffline(QJsonArray messages)
{
    m_offline = true;
    int delay = 0;
    log(QStringLiteral("Local agent connected · no network needed"));
    for (const QJsonValue message : messages) {
        QTimer::singleShot(delay, this, [this, message] {
            const auto previous = m_unexpectedErrors;
            try {
                m_processor->processMessages(message);
                if (message.toObject().contains(QStringLiteral("updateComponents"))) log(QStringLiteral("Agent added comfort and journey controls"));
            } catch (const std::exception &error) {
                if (m_unexpectedErrors == previous) ++m_unexpectedErrors;
                log(QStringLiteral("Offline message rejected · ") + QString::fromUtf8(error.what()).left(160));
            }
        });
        delay += 140;
    }
}
bool CockpitHost::startWebSocket(const QUrl &url)
{
    m_offline = false;
#if A2UI_HAS_WEBSOCKETS
    m_session.reset();
    m_socket.reset();
    m_processor->setOutboundListener({});
    m_socket = std::make_unique<a2ui::transport::WebSocketTransport>();
    m_session = std::make_unique<a2ui::transport::TransportSession>(*m_processor, *m_socket);
    connect(m_session.get(), &a2ui::transport::TransportSession::statusChanged, this, [this, session=m_session.get()] {
        m_connection = session->status(); emit connectionChanged(); log(m_connection);
    });
    connect(m_session.get(), &a2ui::transport::TransportSession::diagnostic, this, [this](const QString &text) { ++m_unexpectedErrors; log(text); });
    connect(m_session.get(), &a2ui::transport::TransportSession::inbound, this, [this](const QJsonObject &) { log(QStringLiteral("Message received from remote agent")); });
    connect(m_session.get(), &a2ui::transport::TransportSession::inbound, this, &CockpitHost::agentMessageReceived);
    connect(m_session.get(), &a2ui::transport::TransportSession::outbound, this, &CockpitHost::rendererFrameSent);
    connect(m_session.get(), &a2ui::transport::TransportSession::turnEnded, this, &CockpitHost::agentTurnEnded);
    connect(m_session.get(), &a2ui::transport::TransportSession::outbound, this, [this](const QJsonObject &frame) {
        if (frame.contains(QStringLiteral("message"))) outbound(frame.value(QStringLiteral("message")).toObject());
    });
    return m_socket->open(url);
#else
    Q_UNUSED(url);
    log(QStringLiteral("This Qt kit was built without WebSockets"));
    return false;
#endif
}
