// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "node.h"
#include "childrenmodel.h"
#include <QMetaMethod>
#include <QJSValue>

namespace a2ui::quick::contract {
Node::Node(NodeSource *source, QObject *parent) : Node(source, parent, false) {}
Node::Node(NodeSource *source, QObject *parent, bool deferChildren)
    : QObject(parent), m_children(new ChildrenModel(this)), m_deferChildren(deferChildren)
{
    setSource(source);
}
void Node::attachChildren(ChildrenModel *model, QAbstractItemModel *source, bool lazy)
{
    if (m_deferChildren) m_pendingChildren.insert(model, {model, source, lazy});
    else {
        m_pendingChildren.remove(model);
        model->setSource(source, lazy);
    }
}
void Node::completeCreation()
{
    if (!std::exchange(m_deferChildren, false)) return;
    QPointer<Node> alive(this);
    while (!m_pendingChildren.isEmpty()) {
        const auto entry = m_pendingChildren.take(m_pendingChildren.begin().key());
        if (entry.model) entry.model->setSource(entry.source, entry.lazy);
        if (!alive) return;
    }
}
Node::~Node()
{
    if (m_source && m_observingMetadata)
        m_source->observeMetadata(false);
}
QAbstractItemModel *Node::children() const { return m_children; }
QVariant Node::metadata() const { return m_source ? m_source->metadata() : QVariant{}; }
QString Node::componentId() const { return m_source ? m_source->componentId() : QString{}; }
QString Node::type() const { return m_source ? m_source->type() : QString{}; }
void Node::setSource(NodeSource *source)
{
    if (m_source == source)
        return;
    if (m_source && m_observingMetadata)
        m_source->observeMetadata(false);
    m_observingMetadata = false;
    disconnect(m_metadataConnection);
    for (const auto &c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    m_retention = source ? source->retain() : nullptr;
    m_source = source;
    if (source) {
        m_connections << connect(source, &NodeSource::propsChanged, this, &Node::refresh);
        m_connections << connect(source, &NodeSource::identityChanged, this, &Node::identityChanged);
        m_connections << connect(source, &NodeSource::childrenChanged, this,
            [this] { attachChildren(m_children, m_source->children(), m_source->lazyChildren()); });
        m_connections << connect(source, &QObject::destroyed, this, [this] {
            QPointer<Node> alive(this);
            m_observingMetadata = false;
            attachChildren(m_children, nullptr, false);
            if (!alive) return;
            refresh();
            if (!alive) return;
            emit identityChanged();
            if (alive) emit metadataChanged();
        });
    }
    QPointer<Node> alive(this);
    attachChildren(m_children, source ? source->children() : nullptr, source && source->lazyChildren());
    if (!alive) return;
    refresh();
    if (!alive) return;
    updateMetadataObservation();
    if (!alive) return;
    emit identityChanged();
    if (alive) emit metadataChanged();
}
void Node::connectNotify(const QMetaMethod &signal)
{
    if (signal == QMetaMethod::fromSignal(&Node::metadataChanged)) {
        ++m_metadataReaders;
        // QObject forbids reconnecting from connectNotify (its mutex is held).
        QMetaObject::invokeMethod(this, &Node::updateMetadataObservation, Qt::QueuedConnection);
    }
}
void Node::disconnectNotify(const QMetaMethod &signal)
{
    if (!signal.isValid())
        m_metadataReaders = 0;
    else if (signal == QMetaMethod::fromSignal(&Node::metadataChanged))
        --m_metadataReaders;
    else
        return;
    QMetaObject::invokeMethod(this, &Node::updateMetadataObservation, Qt::QueuedConnection);
}
void Node::updateMetadataObservation()
{
    const bool wanted = m_source && m_metadataReaders > 0;
    if (wanted == m_observingMetadata)
        return;
    m_observingMetadata = wanted;
    disconnect(m_metadataConnection);
    if (wanted) {
        m_metadataConnection = connect(m_source, &NodeSource::metadataChanged, this, &Node::metadataChanged);
        m_source->observeMetadata(true);
        emit metadataChanged(); // catch an update during subscription setup
    } else if (m_source) {
        m_source->observeMetadata(false);
    }
}
QVariant Node::unwrap(const QVariant &value, const QString &slot, QSet<QString> &live)
{
    QPointer<Node> alive(this);
    if (auto *source = qobject_cast<NodeSource *>(value.value<QObject *>())) {
        live.insert(slot);
        QPointer<Node> node = m_references.value(slot);
        if (!node) {
            node = new Node(source, this);
            m_references.insert(slot, node);
        } else node->setSource(source);
        return alive ? QVariant::fromValue(node.data()) : QVariant{};
    }
    if (auto *model = qobject_cast<QAbstractItemModel *>(value.value<QObject *>())) {
        if (m_source && model == m_source->children())
            return QVariant::fromValue(static_cast<QAbstractItemModel *>(m_children));
        live.insert(slot);
        auto *&proxy = m_lists[slot];
        if (!proxy)
            proxy = new ChildrenModel(this);
        QPointer<ChildrenModel> stable = proxy;
        attachChildren(stable, model, m_source && m_source->lazyChildren());
        return alive ? QVariant::fromValue(static_cast<QAbstractItemModel *>(stable.data())) : QVariant{};
    }
    if (value.metaType() == QMetaType::fromType<QVariantMap>()) {
        QVariantMap result;
        const auto map = value.toMap();
        for (auto it = map.cbegin(); it != map.cend(); ++it) {
            result.insert(it.key(), unwrap(it.value(), slot + QStringLiteral("/%1:%2").arg(it.key().size()).arg(it.key()), live));
            if (!alive) return {};
        }
        return result;
    }
    if (value.metaType() == QMetaType::fromType<QVariantList>()) {
        QVariantList result;
        const auto list = value.toList();
        for (int i = 0; i < list.size(); ++i) {
            result << unwrap(list[i], slot + QStringLiteral("/[%1]").arg(i), live);
            if (!alive) return {};
        }
        return result;
    }
    return value;
}
void Node::refresh()
{
    QPointer<Node> alive(this);
    QSet<QString> live;
    auto snapshot = m_source ? m_source->props() : QVariantMap{};
    snapshot.remove(QStringLiteral("@checks"));
    snapshot.remove(QStringLiteral("@accessibility"));
    const auto next = unwrap(snapshot, QString{}, live).toMap();
    if (!alive) return;
    const bool changed = m_props != next;
    m_props = next;
    for (auto it = m_references.begin(); it != m_references.end();) {
        if (!live.contains(it.key())) {
            it.value()->deleteLater();
            it = m_references.erase(it);
        } else { ++it; }
    }
    for (auto it = m_lists.begin(); it != m_lists.end();) {
        if (!live.contains(it.key())) {
            m_pendingChildren.remove(it.value());
            it.value()->deleteLater();
            it = m_lists.erase(it);
        } else { ++it; }
    }
    // Publish last: a native handler may synchronously destroy this facade.
    if (changed) emit propsChanged();
}
bool Node::write(QString property, QVariant value) noexcept
{
    try {
        // QML arrays/objects arrive in a QVariant as QJSValue. Convert them to
        // the contract's plain value types before crossing a host bridge.
        if (value.metaType() == QMetaType::fromType<QJSValue>()) value = value.value<QJSValue>().toVariant();
        return m_source && m_source->write(property, value);
    }
    catch (...) { return false; }
}
bool Node::invokeAction(QString property, QVariantMap options) noexcept
{
    try {
        for (auto it = options.begin(); it != options.end(); ++it) {
            if (it.value().metaType() == QMetaType::fromType<QJSValue>())
                it.value() = it.value().value<QJSValue>().toVariant();
        }
        return m_source && m_source->invokeAction(property, options);
    }
    catch (...) { return false; }
}
}
