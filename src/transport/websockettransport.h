// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "transport.h"
#include <QUrl>
#include <memory>

#if A2UI_HAS_WEBSOCKETS
namespace a2ui::transport {
class A2UITRANSPORT_EXPORT WebSocketTransport : public Transport {
    Q_OBJECT
public:
    /// Owns its sockets and listener; QObject parent owns this object. Owning thread, no throw.
    explicit WebSocketTransport(Limits = {}, QObject *parent = nullptr);
    /// Closes endpoints on the owning thread; may notify observers. Does not throw.
    ~WebSocketTransport() override;
    /// Validates before replacing the endpoint. False and diagnostic on invalid URLs.
    /// False if a disconnected callback destroys or supersedes us. Owning thread; no throw.
    bool open(const QUrl &);
    /// Binds loopback before replacement; failure leaves the existing endpoint alive.
    /// Absent Origin is accepted; browser Origins require the supplied allowlist.
    /// False on failure or callback supersession. Owning thread; reentrant, no throw.
    bool listen(quint16 port = 0, const QStringList &allowedOrigins = {});
    /// Owning-thread listener port, or zero when absent. No throw.
    quint16 serverPort() const;
    /// Drops endpoints on the owning thread. Observers may reenter or destroy us. No throw.
    void close() override;
    /// Queues a complete frame on the owning thread; false on refusal, not an ACK. No throw.
    bool send(const QJsonObject &) override;
    /// Owning-thread endpoint snapshot, independent of negotiation. No throw.
    bool isConnected() const override;
    /// Owning-thread socket output bytes. No throw.
    qint64 pendingBytes() const override;
    /// Owning-thread limits snapshot. No throw.
    Limits frameLimits() const override;
private:
    struct State;
    std::unique_ptr<State> d;
    void attach();
    void dropPeer(bool preserveInput = false);
    void drainInput();
};
}
#endif
