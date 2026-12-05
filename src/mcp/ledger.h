// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
// Private request accounting; no I/O, timers or owner pointers.
#include "codec.h"
#include <QMap>
#include <optional>

namespace a2ui::mcp::detail {
class A2UIMCP_EXPORT Ledger {
public:
    struct Entry {
        OutboundMessage message;
        Completion completion;
        qint64 deadline = 0;
        qsizetype bytes = 0;
        bool dispatched = false;
        qint64 idleDeadline = 0; // Armed only by matching progress.
        qint64 lastProgress = -1;
        double progress = -1;
    };
    explicit Ledger(Limits limits);
    QString freshId();
    Error insert(Entry);
    Entry *find(const QString &);
    std::optional<Entry> take(const QString &);
    Error tombstone(const QString &);
    bool cancelled(const QString &) const;
    QStringList ids() const;
    qsizetype pending() const { return m_entries.size(); }
    qsizetype inFlight() const;
    qsizetype retained() const { return m_tombstones.size(); }
    void clear();
private:
    Limits m_limits;
    QString m_prefix;
    quint64 m_sequence = 0;
    QMap<QString, Entry> m_entries;
    QSet<QString> m_tombstones;
    qsizetype m_tombstoneBytes = 0;
};
}
