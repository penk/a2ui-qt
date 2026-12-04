// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "ledger.h"
#include <QUuid>

namespace a2ui::mcp::detail {
Ledger::Ledger(Limits limits) : m_limits(limits), m_prefix(QUuid::createUuid().toString(QUuid::WithoutBraces)) {}
QString Ledger::freshId()
{
    // Never reset the sequence, including across client generations.
    return m_prefix + QLatin1Char(':') + QString::number(++m_sequence);
}
Error Ledger::insert(Entry entry)
{
    qsizetype queued = 0, bytes = 0;
    for (const auto &existing : m_entries) {
        if (!existing.dispatched) { ++queued; bytes += existing.bytes; }
    }
    if (m_entries.contains(entry.message.id) || m_tombstones.contains(entry.message.id)
        || (entry.dispatched && inFlight() >= m_limits.inFlight)
        || (!entry.dispatched && (queued >= m_limits.queued || entry.bytes > m_limits.queuedBytes - bytes)))
        return {Error::LimitExceeded, QStringLiteral("Request ledger capacity exceeded")};
    m_entries.insert(entry.message.id, std::move(entry));
    return {};
}
Ledger::Entry *Ledger::find(const QString &id)
{
    auto it = m_entries.find(id);
    return it == m_entries.end() ? nullptr : &it.value();
}
std::optional<Ledger::Entry> Ledger::take(const QString &id)
{
    auto it = m_entries.find(id);
    if (it == m_entries.end()) return {};
    auto entry = std::move(it.value());
    m_entries.erase(it);
    return entry;
}
Error Ledger::tombstone(const QString &id)
{
    if (m_tombstones.contains(id)) return {};
    const auto bytes = id.toUtf8().size();
    if (m_tombstones.size() >= m_limits.tombstones || bytes > m_limits.tombstoneBytes - m_tombstoneBytes)
        return {Error::LimitExceeded, QStringLiteral("Cancellation identity budget exhausted")};
    m_tombstones.insert(id);
    m_tombstoneBytes += bytes;
    return {};
}
bool Ledger::cancelled(const QString &id) const { return m_tombstones.contains(id); }
QStringList Ledger::ids() const { return m_entries.keys(); }
qsizetype Ledger::inFlight() const
{
    qsizetype count = 0;
    for (const auto &entry : m_entries) count += entry.dispatched;
    return count;
}
void Ledger::clear()
{
    m_entries.clear();
    m_tombstones.clear();
    m_tombstoneBytes = 0;
}
}
