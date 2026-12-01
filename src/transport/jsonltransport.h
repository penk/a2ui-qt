// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "transport.h"
#include <QIODevice>
#include <QPointer>

namespace a2ui::transport {
class A2UITRANSPORT_EXPORT JsonlTransport : public Transport {
    Q_OBJECT
public:
    /// Borrows devices on their owning thread; parent owns this object. No throw.
    JsonlTransport(QIODevice *input, QIODevice *output, Limits = {}, QObject *parent = nullptr);
    /// Detaches borrowed devices and closes on the owning thread. May notify; no throw.
    ~JsonlTransport() override;
    /// Starts borrowed devices on their owning thread. Returns false with a diagnostic
    /// for invalid endpoints or limits. Idempotent; callbacks may destroy us. No throw.
    bool start();
    /// Owning thread: call at EOF when the device has no readChannelFinished signal.
    /// Drains complete input before disconnecting; may reenter or destroy us. No throw.
    void finishInput();
    /// Owning-thread queue admission; false on refusal, not a peer ACK. May reenter; no throw.
    bool send(const QJsonObject &) override;
    /// Detaches without closing borrowed devices. Owning thread; may reenter, no throw.
    void close() override;
    /// Owning-thread endpoint snapshot, independent of negotiation. No throw.
    bool isConnected() const override { return m_open; }
    /// Owning-thread queued bytes, including device output. No throw.
    qint64 pendingBytes() const override;
    /// Owning-thread limits snapshot. No throw.
    Limits frameLimits() const override { return m_limits; }
private:
    void read();
    void flush();
    QPointer<QIODevice> m_input, m_output;
    Limits m_limits;
    QByteArray m_in, m_out, m_chunk;
    qsizetype m_chunkOffset = 0;
    bool m_resumeScheduled = false, m_eof = false;
    bool m_open = false, m_reading = false, m_flushing = false;
};
}
