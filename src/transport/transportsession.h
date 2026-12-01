// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "transport.h"
#include <core/processing/messageprocessor.h>
#include <QPointer>
#include <deque>

namespace a2ui::transport {
class A2UITRANSPORT_EXPORT TransportSession : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool ready READ isReady NOTIFY readyChanged)
public:
    /// Borrows processor and transport on their owning thread; destroy the session first.
    /// Throws A2uiStateError before mutation if a live session owns either endpoint or processor.
    /// Throws A2uiStateError before mutation if the processor already has a listener.
    /// Owns surfaces created while attached; callbacks may reenter or destroy the session.
    TransportSession(MessageProcessor &, Transport &, QObject *parent = nullptr);
    /// Stops on the owning thread; cancels calls and may defer surface cleanup. Does not throw.
    ~TransportSession() override;
    /// Returns display text on the owning thread. Does not throw.
    QString status() const { return m_status; }
    /// True after hello reply admission; false on peer loss or stop. Owning thread, no throw.
    bool isReady() const { return m_ready; }
    /// Detaches and closes the peer on the owning thread. Idempotent; does not throw.
    /// Cancellation and notifications may reenter or destroy this session.
    void stop() noexcept;
signals:
    /// Display text changed synchronously on the owning thread; slots must not throw.
    void statusChanged();
    /// Ready changed synchronously on the owning thread; slots may reenter, never throw.
    void readyChanged();
    /// Bare A2UI envelope before Core processing, including envelopes Core may reject.
    /// Owning-thread observation only; slots may reenter or destroy us, never throw.
    void inbound(QJsonObject);
    /// Complete binding frame, including hello, after send acceptance, without peer ACK.
    /// Owning-thread observation only; slots may reenter or destroy us, never throw.
    void outbound(QJsonObject);
    /// Valid peer turnEnd consumed in order, without Core processing or an ACK.
    /// Owning-thread slots may reenter or destroy us, never throw.
    void turnEnded();
    /// Local error text at detection; no A2UI envelope or delivery acknowledgement.
    /// Owning-thread slots may reenter or destroy us, never throw.
    void diagnostic(QString);
private:
    void sendMessage(QJsonObject);
    bool concernsLocalSurface(const std::weak_ptr<SurfaceLifetime> &) const;
    void fail(QString) noexcept;
    void receive(QJsonObject);
    void receiveImpl(QJsonObject);
    void processFrame(QJsonObject);
    void processFrameImpl(QJsonObject);
    void scheduleReceive();
    void clearReceived();
    void setStatus(QString);
    void setReady(bool);
    void lost();
    void endPeer(bool removeListener);
    struct Cleanup;
    bool transmit(QJsonObject);
    MessageProcessor &m_processor;
    QPointer<Transport> m_transport;
    QString m_status = QStringLiteral("Disconnected");
    bool m_ready = false, m_stopped = false;
    bool m_handshaking = false;
    QPointer<SurfaceGroupModel> m_model;
    struct CoreCallbacks;
    std::shared_ptr<CoreCallbacks> m_coreCallbacks;
    std::deque<QPair<QJsonObject, qint64>> m_received;
    qint64 m_receivedBytes = 0;
    bool m_receiveScheduled = false, m_deliveringDeferred = false, m_receiveParked = false;
    std::shared_ptr<Cleanup> m_cleanup;
    quint64 m_connectionEpoch = 0;
    QList<QPair<QString, QPointer<SurfaceModel>>> m_existingSurfaces;
    std::vector<std::weak_ptr<SurfaceLifetime>> m_existingOrigins;
};
}
