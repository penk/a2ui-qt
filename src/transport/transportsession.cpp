// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "transportsession.h"
#include <core/processing/processoraccess.h>
#include <core/processing/surfaceaccess.h>
#include <QJsonDocument>
#include <QHash>
#include <QThread>
#include <QTimer>
#include <QScopeGuard>
#include <QAbstractEventDispatcher>

namespace a2ui::transport {
// Processor models and sessions are confined to the same event-loop thread.
static thread_local QHash<SurfaceGroupModel *, QPointer<TransportSession>> attachments;
static thread_local QHash<Transport *, QPointer<TransportSession>> endpoints;

static QJsonObject frame(const QString &type, QJsonObject metadata)
{
    return {{QStringLiteral("binding"), QStringLiteral("a2ui-qt/1")},
            {QStringLiteral("type"), type}, {QStringLiteral("metadata"), metadata}};
}
// Waiters are posted exactly once when the outermost Core call unwinds. This
// state outlives the session, and the dispatcher outlives a destroyed model.
struct TransportSession::CoreCallbacks : std::enable_shared_from_this<CoreCallbacks> {
    int depth = 0;
    std::vector<std::function<void()>> waiting;
    void post(std::function<void()> callback) {
        if (depth) waiting.push_back(std::move(callback));
        else QTimer::singleShot(0, QAbstractEventDispatcher::instance(),
            [self = shared_from_this(), callback = std::move(callback)]() mutable {
                // A new callback may have opened a modal loop since posting.
                // Park the waiter again; never poll that nested event loop.
                if (self->depth) self->waiting.push_back(std::move(callback));
                else callback();
            });
    }
    void leave() {
        if (--depth) return;
        auto callbacks = std::exchange(waiting, {});
        for (auto &callback : callbacks) post(std::move(callback));
    }
};
// A detached cleanup owns only the old peer's identities. It survives session
// destruction, and checks the model again after every call into application code.
struct TransportSession::Cleanup : std::enable_shared_from_this<Cleanup> {
    QPointer<SurfaceGroupModel> model;
    QList<QPair<QString, QPointer<SurfaceModel>>> surfaces;
    std::shared_ptr<CoreCallbacks> coreCallbacks;
    std::function<void()> completed;
    bool started = false, finished = false, scheduled = false;

    void run() {
        if (std::exchange(started, true)) return;
        for (const auto &[id, surface] : surfaces) {
            if (!model) break;
            if (surface && model->surface(id) == surface)
                model->deleteSurface(id);
        }
        finished = true;
        const auto notify = completed;
        if (notify) notify();
    }
    void schedule() {
        if (finished || std::exchange(scheduled, true)) return;
        coreCallbacks->post([self = shared_from_this()] { self->run(); });
    }
};
TransportSession::TransportSession(MessageProcessor &processor, Transport &transport, QObject *parent)
    : QObject(parent), m_processor(processor), m_transport(&transport), m_model(&processor.model()),
      m_coreCallbacks(std::make_shared<CoreCallbacks>())
{
    Q_ASSERT(transport.thread() == thread() && processor.model().thread() == thread());
    if (attachments.value(m_model))
        throw A2uiStateError(QStringLiteral("Processor already belongs to a live transport session"));
    if (endpoints.value(&transport))
        throw A2uiStateError(QStringLiteral("Transport already belongs to a live session"));
    if (processor.hasOutboundListener())
        throw A2uiStateError(QStringLiteral("Processor already has an outbound listener"));
    attachments.insert(m_model, this);
    endpoints.insert(&transport, this);
    connect(&transport, &QObject::destroyed, this, [this, endpoint = &transport] {
        if (endpoints.value(endpoint) == this) endpoints.remove(endpoint);
    });
    for (const auto &id : m_model->surfaceIds()) {
        m_existingSurfaces.append({id, m_model->surface(id)});
        m_existingOrigins.push_back(detail::SurfaceAccess::lifetime(*m_model->surface(id)));
    }
    connect(m_model, &QObject::destroyed, this, [this, model = m_model.data()] {
        if (attachments.value(model) == this) attachments.remove(model);
    });
    connect(&transport, &Transport::connected, this, [this] {
        const QPointer<TransportSession> guard(this);
        ++m_connectionEpoch;
        m_handshaking = false;
        clearReceived();
        const auto epoch = m_connectionEpoch;
        setReady(false);
        if (!guard || m_stopped || m_connectionEpoch != epoch) return;
        setStatus(QStringLiteral("Awaiting agent handshake"));
    });
    connect(&transport, &Transport::disconnected, this, &TransportSession::lost);
    connect(&transport, &Transport::destroyed, this, &TransportSession::lost);
    connect(&transport, &Transport::diagnostic, this, &TransportSession::diagnostic);
    connect(&transport, &Transport::received, this, &TransportSession::receive);
    QPointer<TransportSession> guard(this);
    detail::ProcessorAccess::setOutboundListener(processor,
        [guard](QJsonObject message, std::weak_ptr<SurfaceLifetime> origin) {
            if (guard && !guard->concernsLocalSurface(origin)) guard->sendMessage(std::move(message));
        }, [guard](std::weak_ptr<SurfaceLifetime> origin) {
            return guard && !guard->concernsLocalSurface(origin);
        });
    if (guard && m_model && m_transport && m_transport->isConnected()) setStatus(QStringLiteral("Awaiting agent handshake"));
}
TransportSession::~TransportSession()
{
    stop();
    if (m_transport) disconnect(m_transport, nullptr, this, nullptr);
}
void TransportSession::setStatus(QString status)
{
    if (m_status == status) return;
    m_status = std::move(status);
    emit statusChanged();
}
void TransportSession::setReady(bool ready)
{
    if (m_ready == ready) return;
    m_ready = ready;
    emit readyChanged();
}
void TransportSession::lost()
{
    const QPointer<TransportSession> guard(this);
    try {
        if (!m_stopped) endPeer(false);
    } catch (const std::exception &error) {
        if (guard) fail(QString::fromUtf8(error.what()));
    } catch (...) {
        if (guard) fail(QStringLiteral("Unknown peer cleanup failure"));
    }
}
void TransportSession::endPeer(bool removeListener)
{
    const QPointer<TransportSession> guard(this);
    const auto model = m_model;
    auto *processor = &m_processor;
    const bool ownsAttachment = model && attachments.value(model) == this;
    const bool wasReady = std::exchange(m_ready, false);
    m_handshaking = false;
    const auto epoch = ++m_connectionEpoch;
    clearReceived();
    const bool deferred = m_coreCallbacks->depth != 0;
    if (!m_cleanup || m_cleanup->finished) {
        m_cleanup = std::make_shared<Cleanup>();
        m_cleanup->model = model;
        m_cleanup->coreCallbacks = m_coreCallbacks;
        if (ownsAttachment) {
            for (const auto &id : model->surfaceIds()) {
                const QPointer<SurfaceModel> surface(model->surface(id));
                if (!m_existingSurfaces.contains({id, surface}))
                    m_cleanup->surfaces.append({id, surface});
            }
        }
    }
    const auto cleanup = m_cleanup;
    cleanup->completed = [guard, epoch] {
        if (!guard) return;
        guard->m_receiveParked = false;
        guard->scheduleReceive();
        if (guard->m_connectionEpoch == epoch && !guard->m_ready)
            guard->setStatus(QStringLiteral("Disconnected"));
    };
    // Queue before cancellation: its completion can destroy both the session
    // and processor. Revocation itself is synchronous, even inside Core.
    if (deferred) cleanup->schedule();
    if (wasReady) emit readyChanged();
    // Notification can destroy us or stop us and attach a replacement session.
    const bool stillOwner = model && attachments.contains(model) && attachments.value(model) == guard;
    if (stillOwner && removeListener) attachments.remove(model);
    if (stillOwner) {
        if (removeListener)
            processor->setOutboundListener({});
        else
            processor->cancelAgentCalls();
    }
    if (!deferred) cleanup->run();
}
void TransportSession::stop() noexcept
{
    const QPointer<TransportSession> guard(this);
    try {
        if (std::exchange(m_stopped, true)) return;
        const auto transport = m_transport;
        const auto model = m_model;
        if (transport) {
            disconnect(transport, nullptr, this, nullptr);
            if (endpoints.value(transport) == this) endpoints.remove(transport);
        }
        if (model) disconnect(model, nullptr, this, nullptr);
        endPeer(true);
        if (transport && !endpoints.value(transport)) transport->close();
    } catch (const std::exception &error) {
        if (guard) fail(QString::fromUtf8(error.what()));
    } catch (...) {
        if (guard) fail(QStringLiteral("Unknown session stop failure"));
    }
}
bool TransportSession::transmit(QJsonObject value)
{
    const QPointer<TransportSession> guard(this);
    const auto epoch = m_connectionEpoch;
    const auto transport = m_transport;
    try {
        if (!transport || !transport->send(value)) {
            if (guard && m_connectionEpoch == epoch && m_transport == transport) stop();
            return false;
        }
    } catch (const std::exception &error) {
        if (guard && m_connectionEpoch == epoch && m_transport == transport) fail(QString::fromUtf8(error.what()));
        return false;
    } catch (...) {
        if (guard && m_connectionEpoch == epoch && m_transport == transport) fail(QStringLiteral("Unknown transport send failure"));
        return false;
    }
    if (!guard || m_stopped || m_connectionEpoch != epoch) return false;
    emit outbound(value);
    return guard && !m_stopped && m_connectionEpoch == epoch;
}
void TransportSession::fail(QString error) noexcept
{
    const QPointer<TransportSession> guard(this);
    const auto epoch = m_connectionEpoch;
    const auto transport = m_transport;
    try {
        emit diagnostic(std::move(error));
    } catch (...) {
    }
    if (!guard || m_connectionEpoch != epoch || m_transport != transport) return;
    try {
        stop();
    } catch (...) {
    }
}
// The agent does not know surfaces the host created before this session. It
// still receives the errors that its own messages cause.
bool TransportSession::concernsLocalSurface(const std::weak_ptr<SurfaceLifetime> &origin) const
{
    for (const auto &local : m_existingOrigins)
        if (!local.owner_before(origin) && !origin.owner_before(local)) return true;
    return false;
}
void TransportSession::sendMessage(QJsonObject message)
{
    const QPointer<TransportSession> guard(this);
    try {
        Q_ASSERT(thread() == QThread::currentThread());
        if (!m_ready || m_stopped || !m_model || (m_cleanup && !m_cleanup->finished)) return;
        validateOutbound(message);
        const auto callbacks = m_coreCallbacks;
        ++callbacks->depth;
        const auto leaveCore = qScopeGuard([callbacks] {
            callbacks->leave();
        });
        QJsonObject metadata;
        if (auto model = m_processor.getRendererDataModel()) {
            auto surfaces = model->value(QStringLiteral("surfaces")).toObject();
            for (auto it = surfaces.begin(); it != surfaces.end();) {
                const auto id = it.key();
                const QPointer<SurfaceModel> surface(m_model->surface(id));
                const bool owned = !m_existingSurfaces.contains({id, surface});
                if (!owned) it = surfaces.erase(it);
                else ++it;
            }
            if (!surfaces.isEmpty()) {
                model->insert(QStringLiteral("surfaces"), surfaces);
                metadata.insert(QStringLiteral("a2uiRendererDataModel"), *model);
            }
        }
        auto value = frame(QStringLiteral("message"), metadata);
        value.insert(QStringLiteral("message"), message);
        transmit(value);
    } catch (const std::exception &error) {
        if (guard) fail(QString::fromUtf8(error.what()));
    } catch (...) {
        if (guard) fail(QStringLiteral("Unknown outbound processing failure"));
    }
}
void TransportSession::clearReceived()
{
    m_received.clear();
    m_receivedBytes = 0;
    m_receiveScheduled = false;
    m_receiveParked = false;
}
void TransportSession::scheduleReceive()
{
    if (m_receiveScheduled || m_deliveringDeferred || m_received.empty() || m_receiveParked) return;
    m_receiveScheduled = true;
    const QPointer<TransportSession> guard(this);
    const auto epoch = m_connectionEpoch;
    m_coreCallbacks->post([guard, epoch] {
        if (!guard || guard->m_connectionEpoch != epoch) return;
        guard->m_receiveScheduled = false;
        if (guard->m_cleanup && !guard->m_cleanup->finished) {
            guard->m_receiveParked = true;
            return;
        }
        guard->m_deliveringDeferred = true;
        for (int frames = 0; frames < 64 && !guard->m_received.empty(); ++frames) {
            auto [value, bytes] = std::move(guard->m_received.front());
            guard->m_received.pop_front();
            guard->m_receivedBytes -= bytes;
            guard->processFrame(std::move(value));
            if (!guard) return;
            if (guard->m_connectionEpoch != epoch) break;
        }
        guard->m_deliveringDeferred = false;
        guard->scheduleReceive();
    });
}
void TransportSession::receive(QJsonObject value)
{
    const QPointer<TransportSession> guard(this);
    try {
        receiveImpl(std::move(value));
    } catch (const std::exception &error) {
        if (guard) fail(QString::fromUtf8(error.what()));
    } catch (...) {
        if (guard) fail(QStringLiteral("Unknown input queue failure"));
    }
}
void TransportSession::receiveImpl(QJsonObject value)
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (m_stopped || !m_model) return;
    // Deferred delivery keeps later arrivals behind the current frame, even
    // inside a nested event loop. Ordinary reentrant Core calls stay synchronous.
    if (m_handshaking || m_deliveringDeferred || !m_received.empty() || (m_cleanup && !m_cleanup->finished)) {
        const auto limits = m_transport ? m_transport->frameLimits() : Limits{};
        const auto bytes = QJsonDocument(value).toJson(QJsonDocument::Compact).size();
        // Charge a minimum per frame as well, bounding tiny-frame queue overhead.
        const qint64 charge = qMax<qint64>(bytes, sizeof(QJsonObject));
        if (bytes > limits.maxFrameBytes || charge > limits.maxPendingBytes - m_receivedBytes) {
            const QPointer<TransportSession> guard(this);
            emit diagnostic(QStringLiteral("Session input queue limit exceeded"));
            if (guard) stop();
            return;
        }
        m_received.emplace_back(std::move(value), charge);
        m_receivedBytes += charge;
        scheduleReceive();
        return;
    }
    processFrame(std::move(value));
}
void TransportSession::processFrame(QJsonObject value)
{
    const QPointer<TransportSession> guard(this);
    try {
        processFrameImpl(std::move(value));
    } catch (const std::exception &error) {
        if (guard) fail(QString::fromUtf8(error.what()));
    } catch (...) {
        if (guard) fail(QStringLiteral("Unknown inbound processing failure"));
    }
}
void TransportSession::processFrameImpl(QJsonObject value)
{
    if (m_stopped || !m_model) return;
    const QPointer<TransportSession> guard(this);
    const auto epoch = m_connectionEpoch;
    const auto type = value.value(QStringLiteral("type")).toString();
    const auto meta = value.value(QStringLiteral("metadata"));
    bool valid = value.value(QStringLiteral("binding")) == QLatin1String("a2ui-qt/1") && meta.isObject();
    if (valid && !m_ready && type == QLatin1String("hello")) {
        const auto capabilities = meta.toObject().value(QStringLiteral("a2uiAgentCapabilities")).toObject().value(QStringLiteral("1.0"));
        valid = capabilities.isObject();
        const auto caps = capabilities.toObject();
        if (caps.contains(QStringLiteral("acceptsInlineCatalogs")) && !caps.value(QStringLiteral("acceptsInlineCatalogs")).isBool()) valid = false;
        if (caps.contains(QStringLiteral("supportedCatalogIds"))) {
            const auto ids = caps.value(QStringLiteral("supportedCatalogIds"));
            if (!ids.isArray()) valid = false;
            for (const auto &id : ids.toArray()) if (!id.isString()) valid = false;
        }
        if (valid) {
            auto rendererCaps = m_processor.getRendererCapabilities(caps.value(QStringLiteral("acceptsInlineCatalogs")).toBool());
            auto entry = rendererCaps.value(QStringLiteral("1.0")).toObject();
            if (entry.contains(QStringLiteral("inlineCatalogs"))) {
                QJsonArray unfamiliar;
                const auto known = caps.value(QStringLiteral("supportedCatalogIds")).toArray();
                for (const auto &catalog : entry.value(QStringLiteral("inlineCatalogs")).toArray())
                    if (!known.contains(catalog.toObject().value(QStringLiteral("catalogId")))) unfamiliar.append(catalog);
                entry.insert(QStringLiteral("inlineCatalogs"), unfamiliar);
                rendererCaps.insert(QStringLiteral("1.0"), entry);
            }
            const auto callbacks = m_coreCallbacks;
            ++callbacks->depth;
            const auto leaveHandshake = qScopeGuard([callbacks] { callbacks->leave(); });
            m_handshaking = true;
            if (!transmit(frame(QStringLiteral("hello"), {{QStringLiteral("a2uiRendererCapabilities"), rendererCaps}}))) return;
            m_handshaking = false;
            setReady(true);
            if (guard && m_ready && m_connectionEpoch == epoch) setStatus(QStringLiteral("Connected · A2UI 1.0"));
            return;
        }
    } else if (valid && m_ready && type == QLatin1String("turnEnd") && !value.contains(QStringLiteral("message"))) {
        emit turnEnded();
        return;
    } else if (valid && m_ready && type == QLatin1String("message") && value.value(QStringLiteral("message")).isObject()) {
        const auto message = value.value(QStringLiteral("message")).toObject();
        emit inbound(message);
        if (!guard || !m_model || m_stopped || !m_ready || m_connectionEpoch != epoch) return;
        const auto callbacks = m_coreCallbacks;
        ++callbacks->depth;
        const auto leaveCore = qScopeGuard([callbacks] {
            callbacks->leave();
        });
        try { detail::ProcessorAccess::processPeerBytes(m_processor, QJsonDocument(message).toJson(QJsonDocument::Compact)); }
        catch (const std::exception &error) { if (guard) emit diagnostic(QString::fromUtf8(error.what())); }
        catch (...) { if (guard) emit diagnostic(QStringLiteral("Unknown Core processing failure")); }
        return;
    }
    emit diagnostic(QStringLiteral("Invalid binding envelope or handshake"));
    if (guard) stop();
}
}
