// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "private.h"
#include <QSet>
#include <cstdint>
#include <algorithm>

namespace a2ui {
// An indexed implicit treap keeps row lookup and each move O(log n). A vector
// plus indexOf/memmove per row makes reverse-order reconciliation quadratic.
struct ChildListModel::Sequence {
    struct Row {
        Entry entry;
        quint64 priority;
        Row *left = nullptr, *right = nullptr, *parent = nullptr;
        int size = 1;
    };
    Row *root = nullptr;
    QHash<QString, Row *> byKey;
    quint64 random = 0x9e3779b97f4a7c15ULL;
    bool reconciling = false;
    QSet<QString> failed;
    std::optional<QList<Entry>> pending;
    ~Sequence() { qDeleteAll(byKey); }
    static int size(Row *r) { return r ? r->size : 0; }
    static void update(Row *r) {
        if (!r) return;
        r->size = 1 + size(r->left) + size(r->right);
        if (r->left) r->left->parent = r;
        if (r->right) r->right->parent = r;
    }
    static Row *merge(Row *a, Row *b) {
        if (!a) { if (b) b->parent = nullptr; return b; }
        if (!b) { a->parent = nullptr; return a; }
        if (a->priority < b->priority) { a->right = merge(a->right, b); update(a); a->parent = nullptr; return a; }
        b->left = merge(a, b->left); update(b); b->parent = nullptr; return b;
    }
    static std::pair<Row *, Row *> split(Row *r, int count) {
        if (!r) return {};
        if (size(r->left) >= count) {
            auto [a, b] = split(r->left, count); r->left = b; update(r); r->parent = nullptr;
            return {a, r};
        }
        auto [a, b] = split(r->right, count - size(r->left) - 1); r->right = a; update(r); r->parent = nullptr;
        return {r, b};
    }
    Row *at(int i) const {
        auto *r = root;
        while (r) { const int left = size(r->left); if (i == left) return r; if (i < left) r = r->left; else { i -= left + 1; r = r->right; } }
        return nullptr;
    }
    static int rank(Row *r) {
        int i = size(r->left);
        while (r->parent) { if (r == r->parent->right) i += size(r->parent->left) + 1; r = r->parent; }
        return i;
    }
    Row *take(int i) {
        auto [a, rest] = split(root, i); auto [row, b] = split(rest, 1); root = merge(a, b); return row;
    }
    void insert(int i, Row *r) { auto [a, b] = split(root, i); root = merge(merge(a, r), b); }
    Row *create(const Entry &entry) {
        random ^= random << 13; random ^= random >> 7; random ^= random << 17;
        auto *row = new Row{entry, random}; byKey.insert(entry.key, row); return row;
    }
};
ChildListModel::ChildListModel(QObject *parent) : QAbstractListModel(parent), d(std::make_unique<Sequence>()) {}
ChildListModel::~ChildListModel() = default;
int ChildListModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : Sequence::size(d->root); }
ChildListModel::Entry ChildListModel::prepare(QString key, QString component, QString scope,
                                            std::optional<qsizetype> index, ComponentNode *node) const
{
    const auto *old = d->byKey.value(key);
    QString instance;
    if (node) instance = node->instanceId();
    else if (old && old->entry.component == component && old->entry.scope == scope)
        instance = old->entry.instance;
    else if (m_owner) {
        if (auto resolver = m_owner->d->resolver.lock())
            instance = QStringLiteral("instance-%1").arg(++resolver->nextInstance);
    }
    quint64 generation = 0;
    if (old && old->entry.instance == instance) {
        generation = old->entry.generation;
        if (node && old->entry.node && old->entry.node != node) ++generation;
    }
    return {std::move(key), std::move(instance), std::move(component), std::move(scope), index, node, generation};
}
ComponentNode *ChildListModel::at(int i) const
{
    auto *r = i >= 0 && i < rowCount() ? d->at(i) : nullptr;
    if (!r) return nullptr;
    if (r->entry.node && !r->entry.node->disposed()) {
        if (auto resolver = r->entry.node->d->resolver.lock())
            r->entry.node->d->lastAccess = ++resolver->accessClock;
        return r->entry.node;
    }
    if (!m_owner) return nullptr;
    const auto resolver = m_owner->d->resolver.lock();
    if (!resolver) return nullptr;
    const auto entry = r->entry;
    const QPointer<const ChildListModel> alive(this);
    QPointer<ComponentNode> node = resolver->materialize(m_owner, entry);
    if (!alive) return nullptr;
    // Host callbacks can remove this row while its bindings are being created.
    r = d->byKey.value(entry.key);
    if (!r || r->entry.instance != entry.instance) return nullptr;
    if (!node || node->disposed()) { d->failed.insert(entry.key); return nullptr; }
    d->failed.remove(entry.key);
    r->entry.node = node;
    return node;
}
QVariant ChildListModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.model() != this || index.column() != 0
        || index.row() < 0 || index.row() >= rowCount()) return {};
    if (role == NodeRole) return QVariant::fromValue(at(index.row()));
    if (role == InstanceIdRole) return d->at(index.row())->entry.instance;
    return {};
}
QHash<int, QByteArray> ChildListModel::roleNames() const { return {{NodeRole, "node"}, {InstanceIdRole, "instanceId"}}; }
void ChildListModel::reconcile(const QList<Entry> &nodes)
{
    // Teardown may be requested from a row notification. Finish that pair before
    // applying the teardown, without nested begin/end calls on the model.
    d->pending = nodes;
    if (d->reconciling) return;
    d->reconciling = true;
    const QPointer<ChildListModel> guard(this);
    while (d->pending) {
        const auto target = std::exchange(d->pending, {}).value();
        QSet<QString> wanted;
        for (const auto &entry : target) wanted.insert(entry.instance);
        QList<int> removals;
        for (auto it = d->byKey.cbegin(); it != d->byKey.cend(); ++it) if (!wanted.contains(it.value()->entry.instance)) removals.append(Sequence::rank(it.value()));
        std::sort(removals.begin(), removals.end(), std::greater<int>());
        for (int i : removals) {
            beginRemoveRows({}, i, i); if (!guard) return;
            auto *r = d->take(i); d->byKey.remove(r->entry.key); delete r;
            endRemoveRows(); if (!guard) return;
        }
        for (int i = 0; i < target.size(); ++i) {
            const auto &entry = target[i]; auto *r = d->byKey.value(entry.key);
            if (!r) {
                beginInsertRows({}, i, i); if (!guard) return;
                d->insert(i, d->create(entry)); endInsertRows(); if (!guard) return;
            } else {
                const int from = Sequence::rank(r);
                if (from != i) {
                    beginMoveRows({}, from, from, {}, from < i ? i + 1 : i); if (!guard) return;
                    d->insert(i, d->take(from)); endMoveRows(); if (!guard) return;
                }
                if (r->entry.node != entry.node) { r->entry = entry; emit dataChanged(index(i), index(i), {NodeRole}); if (!guard) return; }
            }
        }
        const auto retry = std::exchange(d->failed, {});
        for (const auto &key : retry) {
            if (auto *row = d->byKey.value(key)) {
                const int position = Sequence::rank(row);
                emit dataChanged(index(position), index(position), {NodeRole});
                if (!guard) return;
            }
        }
    }
    d->reconciling = false;
}
}
