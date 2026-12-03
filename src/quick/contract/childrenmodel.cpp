// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "childrenmodel.h"
#include <algorithm>
#include <QQmlEngine>

namespace a2ui::quick::contract {
ChildrenModel::ChildrenModel(QObject *parent) : QAbstractListModel(parent) {}
ChildrenModel::~ChildrenModel()
{
    // Also covers C++ consumers that read roles without creating JS wrappers.
    for (const auto &entry : std::as_const(m_entries)) delete entry.node.data();
}
int ChildrenModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_entries.size();
}
QVariant ChildrenModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    if (index.model() != this || index.column() != 0) return {};
    if (role == NodeRole) {
        auto *self = const_cast<ChildrenModel *>(this);
        if (!m_entries[index.row()].node) {
            QPointer<ChildrenModel> alive(self);
            const auto next = self->entry(index.row(), true);
            if (!alive || !next.node) return {};
            self->m_entries[index.row()] = next;
        }
        return QVariant::fromValue(m_entries[index.row()].node.data());
    }
    const auto &e = m_entries[index.row()];
    if (role == InstanceIdRole)
        return e.id;
    return {};
}
QHash<int, QByteArray> ChildrenModel::roleNames() const
{
    return {{NodeRole, "node"}, {InstanceIdRole, "instanceId"}};
}
ChildrenModel::Entry ChildrenModel::entry(int row, bool materialize)
{
    QPointer<ChildrenModel> alive(this);
    const auto model = m_source;
    const auto revision = m_revision;
    if (!model || row < 0 || row >= model->rowCount()) return {};
    const auto index = model->index(row, 0);
    const auto id = model->data(index, m_idRole).toString();
    if (!materialize) return {id, nullptr};
    auto *source = qobject_cast<NodeSource *>(model->data(index, m_nodeRole).value<QObject *>());
    if (!alive || !model || m_source != model || m_revision != revision) return {};
    QPointer<Node> facade = new Node(source);
    // The delegate's JS reference owns this facade. The model remembers only a
    // weak pointer, so collected offscreen delegates release their source lease.
    QQmlEngine::setObjectOwnership(facade, QQmlEngine::JavaScriptOwnership);
    // A native ChildView property can receive the role without evaluating JS.
    // Create its wrapper so JavaScriptOwnership also covers that delegate form.
    for (auto *owner = static_cast<QObject *>(this); owner; owner = owner->parent()) {
        if (auto *engine = qmlEngine(owner)) {
            engine->newQObject(facade);
            break;
        }
    }
    // Source lookup and facade construction can reenter model code. Never
    // publish a row obtained from a deleted, retargeted or mutated source.
    if (!alive || !model || m_source != model || m_revision != revision
        || row >= model->rowCount() || model->data(model->index(row, 0), m_idRole).toString() != id) {
        if (facade) facade->deleteLater();
        return {};
    }
    return {id, facade};
}
void ChildrenModel::refresh(int first, int last)
{
    QPointer<ChildrenModel> alive(this);
    const auto model = m_source;
    const auto revision = m_revision;
    if (!model || first < 0 || last >= m_entries.size()) return;
    for (int row = first; row <= last; ++row) {
        const auto modelIndex = model->index(row, 0);
        if (!m_entries[row].node) {
            const auto id = model->data(modelIndex, m_idRole).toString();
            if (!alive || !model || m_source != model || m_revision != revision || row >= m_entries.size()) return;
            m_entries[row].id = id;
            continue;
        }
        auto *source = qobject_cast<NodeSource *>(model->data(modelIndex, m_nodeRole).value<QObject *>());
        if (!alive || !model || m_source != model || m_revision != revision || row >= m_entries.size()) return;
        QPointer<Node> facade = m_entries[row].node;
        facade->setSource(source);
        if (!alive || !model || m_source != model || m_revision != revision || !facade) return;
        const auto id = model->data(model->index(row, 0), m_idRole).toString();
        if (!alive || !model || m_source != model || m_revision != revision || row >= m_entries.size()) return;
        m_entries[row].id = id;
    }
    emit dataChanged(index(first), index(last), {NodeRole, InstanceIdRole});
}
void ChildrenModel::setSource(QAbstractItemModel *source, bool lazy)
{
    if (m_source == source && m_lazy == lazy)
        return;
    QPointer<ChildrenModel> alive(this);
    QPointer<QAbstractItemModel> sourceGuard(source);
    const auto revision = ++m_revision;
    for (const auto &c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    // Reconcile a replacement model by stable key as well (no reset).
    m_source = source;
    m_lazy = lazy;
    m_nodeRole = m_idRole = -1;
    if (source) {
        const auto roles = source->roleNames();
        m_nodeRole = roles.key("node", -1);
        m_idRole = roles.key("instanceId", -1);
    }
    const int count = source ? source->rowCount() : 0;
    QStringList ids;
    QSet<QString> wanted;
    for (int row = 0; row < count; ++row) {
        const auto id = source->data(source->index(row, 0), m_idRole).toString();
        if (!alive || !sourceGuard || m_revision != revision) return;
        ids.append(id);
        wanted.insert(id);
    }
    // Compact removals in ranges, instead of shifting the tail once per row.
    for (int last = m_entries.size() - 1; last >= 0;) {
        if (wanted.contains(m_entries[last].id)) {
            --last;
            continue;
        }
        int first = last;
        while (first > 0 && !wanted.contains(m_entries[first - 1].id)) --first;
        beginRemoveRows({}, first, last);
        if (!alive) return;
        QList<QPointer<Node>> retired;
        for (int row = first; row <= last; ++row) retired.append(m_entries[row].node);
        m_entries.remove(first, last - first + 1);
        endRemoveRows();
        for (const auto &node : retired) if (node) node->deleteLater();
        if (!alive) return;
        last = first - 1;
    }
    QHash<QString, Entry> retained;
    for (const auto &entry : std::as_const(m_entries)) retained.insert(entry.id, entry);
    // Remaining rows keep their original relative order as each desired row
    // moves to the fixed prefix. A Fenwick tree computes its current rank in
    // O(log n), avoiding a linear scan or position-map rewrite for every move.
    QHash<QString, int> originalPosition;
    QList<int> ranks(m_entries.size() + 1, 0);
    const auto addRank = [&ranks](int position, int delta) {
        for (int i = position + 1; i < ranks.size(); i += i & -i) ranks[i] += delta;
    };
    const auto remainingRank = [&ranks](int position) {
        int result = 0;
        for (int i = position + 1; i > 0; i -= i & -i) result += ranks[i];
        return result;
    };
    for (int row = 0; row < m_entries.size(); ++row) {
        originalPosition.insert(m_entries[row].id, row);
        addRank(row, 1);
    }
    int fixed = 0;
    for (const auto &id : std::as_const(ids)) {
        const auto position = originalPosition.constFind(id);
        if (position == originalPosition.cend()) continue;
        const int found = fixed + remainingRank(position.value()) - 1;
        if (found != fixed) {
            beginMoveRows({}, found, found, {}, fixed);
            if (!alive) return;
            m_entries.move(found, fixed);
            endMoveRows();
            if (!alive || m_revision != revision) return;
        }
        addRank(position.value(), -1);
        ++fixed;
    }
    for (int row = 0; row < count;) {
        if (retained.contains(ids[row])) {
            ++row;
            continue;
        }
        const int first = row;
        QList<Entry> added;
        while (row < count && !retained.contains(ids[row])) {
            const auto next = entry(row, !m_lazy);
            if (!alive || !sourceGuard || m_revision != revision) {
                for (const auto &prepared : added) if (prepared.node) prepared.node->deleteLater();
                return;
            }
            added.append(next);
            ++row;
        }
        beginInsertRows({}, first, row - 1);
        if (!alive) return;
        m_entries.insert(first, added.size(), Entry{});
        std::copy(added.cbegin(), added.cend(), m_entries.begin() + first);
        endInsertRows();
        if (!alive || !sourceGuard) return;
    }
    if (count) refresh(0, count - 1);
    if (!alive || !sourceGuard) return;
    if (!source)
        return;
    m_connections << connect(source, &QAbstractItemModel::rowsAboutToBeInserted, this,
        [this] { ++m_revision; });
    m_connections << connect(source, &QAbstractItemModel::rowsInserted, this,
        [this](const QModelIndex &, int first, int last) {
            QPointer<ChildrenModel> alive(this);
            const auto model = m_source;
            const auto revision = m_revision;
            QList<Entry> prepared;
            for (int row = first; row <= last; ++row) {
                const auto next = entry(row, !m_lazy);
                if (!alive || !model || m_source != model || m_revision != revision) {
                    for (const auto &entry : prepared) if (entry.node) entry.node->deleteLater();
                    return;
                }
                prepared.append(next);
            }
            beginInsertRows({}, first, last);
            if (!alive) return;
            m_entries.insert(first, prepared.size(), Entry{});
            std::copy(prepared.cbegin(), prepared.cend(), m_entries.begin() + first);
            endInsertRows();
        });
    m_connections << connect(source, &QAbstractItemModel::rowsAboutToBeRemoved, this,
        [this](const QModelIndex &, int first, int last) { ++m_revision; beginRemoveRows({}, first, last); });
    m_connections << connect(source, &QAbstractItemModel::rowsRemoved, this,
        [this](const QModelIndex &, int first, int last) {
            QList<QPointer<Node>> removed;
            for (int row = first; row <= last; ++row)
                removed << m_entries.takeAt(first).node;
            endRemoveRows();
            for (const auto &node : removed) if (node) node->deleteLater();
        });
    m_connections << connect(source, &QAbstractItemModel::rowsAboutToBeMoved, this,
        [this](const QModelIndex &, int first, int last, const QModelIndex &, int dest) {
            ++m_revision;
            beginMoveRows({}, first, last, {}, dest);
        });
    m_connections << connect(source, &QAbstractItemModel::rowsMoved, this,
        [this](const QModelIndex &, int first, int last, const QModelIndex &, int dest) {
            QList<Entry> moved;
            for (int i = first; i <= last; ++i)
                moved << m_entries.takeAt(first);
            const int at = dest > first ? dest - moved.size() : dest;
            for (int i = 0; i < moved.size(); ++i)
                m_entries.insert(at + i, moved[i]);
            endMoveRows();
        });
    m_connections << connect(source, &QAbstractItemModel::dataChanged, this,
        [this](const QModelIndex &first, const QModelIndex &last) { refresh(first.row(), last.row()); });
    m_connections << connect(source, &QObject::destroyed, this, [this] {
        // QPointer has cleared before this signal; force reconciliation.
        m_source = nullptr;
        ++m_revision;
        QPointer<ChildrenModel> alive(this);
        if (!m_entries.isEmpty()) {
            beginRemoveRows({}, 0, m_entries.size() - 1);
            if (!alive) return;
            QList<QPointer<Node>> retired;
            for (const auto &e : std::as_const(m_entries)) retired << e.node;
            m_entries.clear();
            endRemoveRows();
            for (const auto &node : retired) if (node) node->deleteLater();
        }
    });
}
}
