// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "transportsession.h"
#include <core/processing/processoraccess.h>
#include <core/processing/peerlifetime.h>
#include <QJsonDocument>
#include <QHash>
#include <QThread>
#include <QScopeGuard>

namespace a2ui::transport {
// Processor models and sessions are confined to the same event-loop thread.
static thread_local QHash<Transport *, QPointer<TransportSession>> endpoints;

static QJsonObject frame(const QString &type, QJsonObject metadata)
{
    return {{QStringLiteral("binding"), QStringLiteral("a2ui-qt/1")},
            {QStringLiteral("type"), type}, {QStringLiteral("metadata"), metadata}};
}
TransportSession::TransportSession(MessageProcessor &processor, Transport &transport, QObject *parent)
    : QObject(parent), m_processor(processor), m_transport(&transport), m_model(&processor.model())
{
    Q_ASSERT(transport.thread() == thread() && processor.model().thread() == thread());
    if (endpoints.value(&transport))
        throw A2uiStateError(QStringLiteral("Transport already belongs to a live session"));
    m_peer = std::make_shared<detail::PeerLifetime>(processor, *this);
    endpoints.insert(&transport, this);
    connect(&transport, &QObject::destroyed, this, [this, endpoint = &transport] {
        if (endpoints.value(endpoint) == this) endpoints.remove(endpoint);
    });
    connect(&transport, &Transport::connected, this, [this] {
        const QPointer<TransportSession> guard(this);
        ++m_peer->epoch;
        m_handshaking = false;
        clearReceived();
        const auto epoch = m_peer->epoch;
        setReady(false);
        if (!guard || m_stopped || m_peer->epoch != epoch) return;
        setStatus(QStringLiteral("Awaiting agent handshake"));
    });
    connect(&transport, &Transport::disconnected, this, &TransportSession::lost);
    connect(&transport, &Transport::destroyed, this, &TransportSession::lost);
    connect(&transport, &Transport::diagnostic, this, &TransportSession::diagnostic);
    connect(&transport, &Transport::received, this, &TransportSession::receive);
    QPointer<TransportSession> guard(this);
    m_peer->installListener([guard](QJsonObject message) {
        if (guard) guard->sendMessage(std::move(message));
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
    const bool wasReady = std::exchange(m_ready, false);
    m_handshaking = false;
    const auto epoch = ++m_peer->epoch;
    clearReceived();
    const bool deferred = m_peer->callbacks->depth != 0;
    m_peer->prepareCleanup();
    const auto cleanup = m_peer->cleanup;
    cleanup->completed = [guard, epoch] {
        if (!guard) return;
        guard->m_receiveParked = false;
        guard->scheduleReceive();
        if (guard->m_peer->epoch == epoch && !guard->m_ready)
            guard->setStatus(QStringLiteral("Disconnected"));
    };
    // Queue before cancellation: its completion can destroy both the session
    // and processor. Revocation itself is synchronous, even inside Core.
    if (deferred) cleanup->schedule();
    if (wasReady) emit readyChanged();
    // Notification can destroy us or stop us and attach a replacement session.
    if (guard) guard->m_peer->revoke(removeListener);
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
    const auto epoch = m_peer->epoch;
    const auto transport = m_transport;
    try {
        if (!transport || !transport->send(value)) {
            if (guard && m_peer->epoch == epoch && m_transport == transport) stop();
            return false;
        }
    } catch (const std::exception &error) {
        if (guard && m_peer->epoch == epoch && m_transport == transport) fail(QString::fromUtf8(error.what()));
        return false;
    } catch (...) {
        if (guard && m_peer->epoch == epoch && m_transport == transport) fail(QStringLiteral("Unknown transport send failure"));
        return false;
    }
    if (!guard || m_stopped || m_peer->epoch != epoch) return false;
    emit outbound(value);
    return guard && !m_stopped && m_peer->epoch == epoch;
}
void TransportSession::fail(QString error) noexcept
{
    const QPointer<TransportSession> guard(this);
    const auto epoch = m_peer->epoch;
    const auto transport = m_transport;
    try {
        emit diagnostic(std::move(error));
    } catch (...) {
    }
    if (!guard || m_peer->epoch != epoch || m_transport != transport) return;
    try {
        stop();
    } catch (...) {
    }
}
void TransportSession::sendMessage(QJsonObject message)
{
    const QPointer<TransportSession> guard(this);
    try {
        Q_ASSERT(thread() == QThread::currentThread());
        if (!m_ready || m_stopped || !m_model || (m_peer->cleanup && !m_peer->cleanup->finished)) return;
        validateOutbound(message);
        const auto callbacks = m_peer->callbacks;
        ++callbacks->depth;
        const auto leaveCore = qScopeGuard([callbacks] {
            callbacks->leave();
        });
        QJsonObject metadata;
        if (auto model = m_peer->rendererDataModel())
            metadata.insert(QStringLiteral("a2uiRendererDataModel"), *model);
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
    const auto epoch = m_peer->epoch;
    m_peer->callbacks->post([guard, epoch] {
        if (!guard || guard->m_peer->epoch != epoch) return;
        guard->m_receiveScheduled = false;
        if (guard->m_peer->cleanup && !guard->m_peer->cleanup->finished) {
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
            if (guard->m_peer->epoch != epoch) break;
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
    if (m_handshaking || m_deliveringDeferred || !m_received.empty() || (m_peer->cleanup && !m_peer->cleanup->finished)) {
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
    const auto epoch = m_peer->epoch;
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
            const auto callbacks = m_peer->callbacks;
            ++callbacks->depth;
            const auto leaveHandshake = qScopeGuard([callbacks] { callbacks->leave(); });
            m_handshaking = true;
            if (!transmit(frame(QStringLiteral("hello"), {{QStringLiteral("a2uiRendererCapabilities"), rendererCaps}}))) return;
            m_handshaking = false;
            setReady(true);
            if (guard && m_ready && m_peer->epoch == epoch) setStatus(QStringLiteral("Connected · A2UI 1.0"));
            return;
        }
    } else if (valid && m_ready && type == QLatin1String("turnEnd") && !value.contains(QStringLiteral("message"))) {
        emit turnEnded();
        return;
    } else if (valid && m_ready && type == QLatin1String("message") && value.value(QStringLiteral("message")).isObject()) {
        const auto message = value.value(QStringLiteral("message")).toObject();
        emit inbound(message);
        if (!guard || !m_model || m_stopped || !m_ready || m_peer->epoch != epoch) return;
        const auto callbacks = m_peer->callbacks;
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
