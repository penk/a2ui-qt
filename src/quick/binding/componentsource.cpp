// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "componentsource.h"

namespace a2ui::quick {
// Roles are translated, topology is forwarded without resets or copies to JS.
class SourceList final : public QAbstractListModel {
public:
    SourceList(ChildListModel *list, ComponentNode *owner, SourcePool *pool, QObject *parent)
        : QAbstractListModel(parent), m_list(list), m_pool(pool)
    {
        auto track = [&](QMetaObject::Connection c) { m_leases.push_back(owner->trackConnection(c, NodeConnectionKind::QuickBridge)); };
        track(connect(list, &QAbstractItemModel::rowsAboutToBeInserted, this,
            [this](const QModelIndex &, int a, int b) { beginInsertRows({}, a, b); }));
        track(connect(list, &QAbstractItemModel::rowsInserted, this, [this] { endInsertRows(); }));
        track(connect(list, &QAbstractItemModel::rowsAboutToBeRemoved, this,
            [this](const QModelIndex &, int a, int b) { beginRemoveRows({}, a, b); }));
        track(connect(list, &QAbstractItemModel::rowsRemoved, this, [this] { endRemoveRows(); }));
        track(connect(list, &QAbstractItemModel::rowsAboutToBeMoved, this,
            [this](const QModelIndex &, int a, int b, const QModelIndex &, int dest) { beginMoveRows({}, a, b, {}, dest); }));
        track(connect(list, &QAbstractItemModel::rowsMoved, this, [this] { endMoveRows(); }));
        track(connect(list, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex &a, const QModelIndex &b) { emit dataChanged(index(a.row()), index(b.row())); }));
    }
    int rowCount(const QModelIndex &p = {}) const override { return !p.isValid() && m_list ? m_list->rowCount() : 0; }
    QHash<int, QByteArray> roleNames() const override { return {{ChildListModel::NodeRole, "node"}, {ChildListModel::InstanceIdRole, "instanceId"}}; }
    QVariant data(const QModelIndex &i, int role) const override {
        if (!m_list || !i.isValid() || i.row() < 0 || i.row() >= rowCount()) return {};
        if (role == ChildListModel::NodeRole) return QVariant::fromValue(static_cast<contract::NodeSource *>(m_pool->source(m_list->at(i.row()))));
        return m_list->data(m_list->index(i.row()), role);
    }
private:
    QPointer<ChildListModel> m_list;
    SourcePool *m_pool;
    std::vector<Subscription> m_leases;
};
ComponentSource *SourcePool::source(ComponentNode *node)
{
    if (!node || node->disposed()) return nullptr;
    auto &entry = m_sources[node];
    // Core reclaims retired nodes between messages; allocator addresses can be
    // reused while an old bridge is still retained by a facade snapshot.
    if (entry && entry->coreNode() == node) return entry;
    auto *created = new ComponentSource(node, this);
    entry = created;
    return created;
}
ComponentSource::ComponentSource(ComponentNode *node, SourcePool *pool)
    : NodeSource(pool), m_node(node), m_pool(pool)
{
    m_props = node->trackConnection(connect(node, &ComponentNode::propsChanged, this, &NodeSource::propsChanged));
    m_disposed = node->trackConnection(connect(node, &ComponentNode::disposedOnce, this, [this, node] {
        if (m_pool->m_sources.value(node) == this) m_pool->m_sources.remove(node);
        // Facades hold QPointers. Keep the bridge alive through the notification
        // stack, then let their destroyed handlers clear the retired snapshots.
        deleteLater();
        emit propsChanged();
    }), NodeConnectionKind::QuickBridge);
}
QVariant ComponentSource::unwrap(const QVariant &value, const QString &propertyPath) const
{
    // Core's props keeps immutable list snapshots for headless consumers. The
    // Node API also supplies living models for these same structural slots.
    if (m_node && !propertyPath.isEmpty()) {
        if (auto *list = m_node->childList(propertyPath))
            return unwrap(QVariant::fromValue(list));
    }
    if (value.metaType() == QMetaType::fromType<WritableBinding>()) return value.value<WritableBinding>().value.toVariant();
    if (value.metaType() == QMetaType::fromType<ResolvedBinding>()) return value.value<ResolvedBinding>().value.toVariant();
    if (value.metaType() == QMetaType::fromType<NodeAction>()) return true;
    if (auto *node = qobject_cast<ComponentNode *>(value.value<QObject *>()))
        return QVariant::fromValue(static_cast<contract::NodeSource *>(m_pool->source(node)));
    if (auto *list = qobject_cast<ChildListModel *>(value.value<QObject *>())) {
        auto *&proxy = m_lists[list];
        if (!proxy) proxy = new SourceList(list, m_node, m_pool, const_cast<ComponentSource *>(this));
        return QVariant::fromValue(proxy);
    }
    if (value.metaType() == QMetaType::fromType<QVariantMap>()) {
        QVariantMap result;
        const auto map = value.toMap();
        for (auto it = map.cbegin(); it != map.cend(); ++it) result.insert(it.key(), unwrap(it.value(), propertyPath + QLatin1Char('/') + it.key()));
        return result;
    }
    if (value.metaType() == QMetaType::fromType<QVariantList>()) {
        QVariantList result;
        int index = 0;
        for (const auto &entry : value.toList()) result << unwrap(entry, propertyPath + QLatin1Char('/') + QString::number(index++));
        return result;
    }
    return value;
}
QVariantMap ComponentSource::props() const { return m_node ? unwrap(m_node->props()).toMap() : QVariantMap{}; }
QVariant ComponentSource::metadata() const { return m_node ? m_node->metadata() : QVariant{}; }
QString ComponentSource::componentId() const { return m_node ? m_node->componentId() : QString{}; }
QString ComponentSource::type() const { return m_node ? m_node->type() : QString{}; }
QAbstractItemModel *ComponentSource::children() const
{
    if (!m_node || m_node->children()->rowCount() == 0) {
        // A real empty children slot still needs observation for future inserts.
        if (!m_node || !m_node->childList(QStringLiteral("children"))) return nullptr;
    }
    return unwrap(QVariant::fromValue(m_node->children())).value<QAbstractItemModel *>();
}
bool ComponentSource::write(const QString &property, const QVariant &value)
{
    if (!m_node || m_node->disposed()) return false;
    m_node->write(property, QJsonValue::fromVariant(value));
    return true;
}
bool ComponentSource::invokeAction(const QString &property, const QVariantMap &options)
{
    if (!m_node || m_node->disposed()) return false;
    // Dispatch may synchronously destroy this entire mount. Do not touch this after it.
    return m_node->invokeAction(property, ActionDispatchOptions(options.value(QStringLiteral("metadata"))),
                                ActivationIntent::UserGesture);
}
void ComponentSource::observeMetadata(bool observed)
{
    m_metadataReaders += observed ? 1 : -1;
    m_metadata.reset();
    if (m_node && m_metadataReaders > 0)
        m_metadata = m_node->trackConnection(connect(m_node, &ComponentNode::metadataChanged, this, &NodeSource::metadataChanged), NodeConnectionKind::Metadata);
}
}
