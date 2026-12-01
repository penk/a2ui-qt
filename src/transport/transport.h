// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uitransport_export.h>
#include <QJsonObject>
#include <QObject>

namespace a2ui::transport {
struct Limits {
    qsizetype maxFrameBytes = 4 * 1024 * 1024;
    qint64 maxPendingBytes = 8 * 1024 * 1024;
};
/// Implementors use one owning Qt event-loop thread for methods, devices and signals.
/// Send accepts a complete JSON frame into a bounded queue; true is not a peer ACK.
/// Emit received in order, and disconnected once after peer loss; close may discard input.
/// Commit state before emitting signals. Slots may reenter, replace or destroy the transport.
/// Guard lifetime and connection generation after callbacks. Never throw from event callbacks.
/// Consumers must not throw from connected slots. Devices remain owned by the implementor or host.
class A2UITRANSPORT_EXPORT Transport : public QObject {
    Q_OBJECT
public:
    /// QObject parent owns this transport. Construct on its event-loop thread; no throw.
    explicit Transport(QObject *parent = nullptr) : QObject(parent) {}
    /// Owning thread; returns queue admission, false on refusal. May reenter; no throw.
    virtual bool send(const QJsonObject &) = 0;
    /// Owning thread; idempotently drops the endpoint. May notify/reenter; no throw.
    virtual void close() = 0;
    /// Owning-thread connection snapshot, independent of session negotiation. No throw.
    virtual bool isConnected() const = 0;
    /// Owning-thread queued byte count, including endpoint buffers. No throw.
    virtual qint64 pendingBytes() const = 0;
    /// Owning-thread limits snapshot. No throw.
    virtual Limits frameLimits() const { return {}; }
signals:
    /// Endpoint became usable. Owning-thread slots may destroy us; never throw.
    void connected();
    /// Endpoint became unusable after final preserved frames. Owning thread, no throw.
    void disconnected();
    /// Complete decoded binding frame, before session validation. Owning thread, no throw.
    void received(QJsonObject);
    /// Local error text at detection, never a protocol envelope. Owning thread, no throw.
    void diagnostic(QString);
    /// Output queue is empty; not a peer ACK. Owning-thread slots may reenter; no throw.
    void drained();
protected:
    bool decode(const QByteArray &);
};
}
