// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "childview.h"
#include <QtQml/qqml.h>
#include <QQmlEngine>
#include <cmath>

namespace a2ui::quick::contract {
ViewContext *ViewContext::get(QObject *object)
{
    return qobject_cast<ViewContext *>(qmlAttachedPropertiesObject<ViewContext>(object, true));
}
QQuickItem *ViewContext::parentItem(QQuickItem *item)
{
    auto *context = qobject_cast<ViewContext *>(qmlAttachedPropertiesObject<ViewContext>(item, false));
    return context && context->contextItem() ? context->contextItem() : item->parentItem();
}
void ViewContext::setContextItem(QQuickItem *item)
{
    if (m_contextItem == item) return;
    m_contextItem = item;
    emit contextItemChanged();
}
void ViewContext::setFactory(ViewFactory *factory)
{
    if (m_factory == factory)
        return;
    disconnect(m_destroyed);
    disconnect(m_popupAreaChanged);
    m_factory = factory;
    if (factory)
        m_destroyed = connect(factory, &QObject::destroyed, this, &ViewContext::factoryChanged);
    if (factory)
        m_popupAreaChanged = connect(factory, &ViewFactory::popupAreaChanged, this, &ViewContext::factoryChanged);
    emit factoryChanged();
}
ChildView::ChildView(QQuickItem *parent) : QQuickItem(parent)
{
    setVisible(false);
    connect(ViewContext::get(this), &ViewContext::contextItemChanged, this, &ChildView::rebuild);
}
ChildView::~ChildView()
{
    // Disconnect before QQuickItem tears down its visual children. Delegate
    // destruction can emit implicit-size changes while this item is half gone.
    if (m_view) disconnect(m_view, nullptr, this, nullptr);
}
void ChildView::setNode(Node *node)
{
    if (m_node == node)
        return;
    for (const auto &c : std::as_const(m_nodeConnections))
        disconnect(c);
    m_nodeConnections.clear();
    m_node = node;
    // Native required properties do not root JS-owned role objects themselves.
    // Keep the facade alive for exactly as long as this view uses it.
    auto *engine = qmlEngine(this);
    m_nodeReference = node && engine && QQmlEngine::objectOwnership(node) == QQmlEngine::JavaScriptOwnership
        ? engine->newQObject(node) : QJSValue{};
    if (node) {
        m_nodeConnections << connect(node, &Node::propsChanged, this, &ChildView::weightChanged);
        m_nodeConnections << connect(node, &Node::identityChanged, this, &ChildView::rendersChanged);
        m_nodeConnections << connect(node, &QObject::destroyed, this, &ChildView::rebuild);
    }
    QPointer<ChildView> alive(this);
    rebuild();
    if (!alive) return;
    emit nodeChanged();
    if (alive) emit weightChanged();
}
qreal ChildView::weight() const
{
    const auto w = m_node ? m_node->props().value(QStringLiteral("weight")).toDouble() : 0;
    return renders() && std::isfinite(w) && w > 0 ? w : 0;
}
qreal ChildView::margin() const
{
    if (!renders())
        return 0;
    // Containers declare zero margins; the adapter dispatcher forwards the
    // implementation's contractMargin property. Custom views default to zero.
    const qreal margin = m_view->contractMargin();
    return std::isfinite(margin) ? qMax(0., margin) : 0;
}
qreal ChildView::minimumWidth() const
{
    const auto minimum = renders() ? m_view->contractMinimumWidth() : 0;
    return std::isfinite(minimum) ? qMax(0., minimum) : 0;
}
void ChildView::componentComplete()
{
    QQuickItem::componentComplete();
    m_complete = true;
    rebuild();
}
void ChildView::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickItem::itemChange(change, data);
    if (change == ItemParentHasChanged && m_complete)
        rebuild();
}
void ChildView::rebuild()
{
    if (!m_complete)
        return;
    for (const auto &c : std::as_const(m_ambientConnections))
        disconnect(c);
    m_ambientConnections.clear();
    ViewFactory *factory = nullptr;
    QString parentType;
    QSet<QQuickItem *> visited;
    for (auto *p = ViewContext::parentItem(this); p && !visited.contains(p); p = ViewContext::parentItem(p)) {
        visited.insert(p);
        m_ambientConnections << connect(p, &QQuickItem::parentChanged, this, &ChildView::rebuild);
        auto *context = ViewContext::get(p);
        m_ambientConnections << connect(context, &ViewContext::factoryChanged, this, &ChildView::rebuild);
        m_ambientConnections << connect(context, &ViewContext::contextItemChanged, this, &ChildView::rebuild);
        if (!factory)
            factory = context->factory();
        if (parentType.isEmpty()) parentType = context->property("componentType").toString();
        if (parentType.isEmpty()) {
            if (auto *child = qobject_cast<ChildView *>(p); child && child->node())
                parentType = child->node()->type();
        }
    }
    if (m_view && m_factory == factory && m_viewNode == m_node && m_parentType == parentType) {
        sync();
        return;
    }
    QPointer<ChildView> alive(this);
    if (m_view) disconnect(m_view, nullptr, this, nullptr);
    delete m_view;
    if (!alive) return;
    m_view = nullptr;
    m_factory = factory;
    m_viewNode = m_node;
    m_parentType = parentType;
    if (factory && m_node) {
        QPointer<AbstractNodeView> created = factory->create(m_node, this, parentType);
        if (!alive) { if (created) created->deleteLater(); return; }
        m_view = created;
        if (m_view) {
            m_view->setParentItem(this);
            m_view->setParent(this);
            connect(m_view, &AbstractNodeView::hasContentsChanged, this, &ChildView::sync);
            connect(m_view, &AbstractNodeView::contractMarginChanged, this, &ChildView::sync);
            connect(m_view, &AbstractNodeView::contractMinimumWidthChanged, this, &ChildView::sync);
            connect(m_view, &QQuickItem::implicitWidthChanged, this, &ChildView::sync);
            connect(m_view, &QQuickItem::implicitHeightChanged, this, &ChildView::sync);
        }
    }
    sync();
    if (alive) emit itemChanged();
}
void ChildView::sync()
{
    QPointer<ChildView> alive(this);
    const auto view = m_view;
    const bool present = renders();
    setVisible(present);
    if (!alive || view != m_view) return;
    setImplicitWidth(present ? m_view->implicitWidth() : 0);
    if (!alive || view != m_view) return;
    setImplicitHeight(present ? m_view->implicitHeight() : 0);
    if (!alive || view != m_view) return;
    // Geometry belongs to the host's QML bindings. setSize(0,0) here destroys
    // those bindings while a popup's child is pending, so it can never recover
    // its viewport width on open. Invisible, zero-implicit-size slots already
    // have no layout footprint and are excluded by contract containers.
    if (present)
        m_view->setSize(size());
    if (!alive) return;
    emit rendersChanged();
    if (alive) emit weightChanged();
}
void ChildView::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (m_view)
        m_view->setSize(newGeometry.size());
}
}
