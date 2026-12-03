// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "viewfactory.h"
#include <QJSValue>

namespace a2ui::quick::contract {
class A2UICONTRACT_EXPORT ChildView : public QQuickItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(a2ui::quick::contract::Node *node READ node WRITE setNode NOTIFY nodeChanged REQUIRED)
    Q_PROPERTY(bool renders READ renders NOTIFY rendersChanged)
    Q_PROPERTY(QQuickItem *item READ item NOTIFY itemChanged)
    Q_PROPERTY(qreal weight READ weight NOTIFY weightChanged)
    Q_PROPERTY(qreal margin READ margin NOTIFY rendersChanged)
    Q_PROPERTY(qreal minimumWidth READ minimumWidth NOTIFY rendersChanged)
public:
    explicit ChildView(QQuickItem *parent = nullptr);
    ~ChildView() override;
    Node *node() const { return m_node; }
    void setNode(Node *node);
    bool renders() const { return m_view && m_view->hasContents(); }
    QQuickItem *item() const { return m_view; }
    qreal weight() const;
    qreal margin() const;
    /// GUI-thread borrowed view constraint in logical pixels. Empty slots return zero.
    qreal minimumWidth() const;
protected:
    void componentComplete() override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
signals:
    void nodeChanged();
    void rendersChanged();
    void itemChanged();
    void weightChanged();
private:
    void rebuild();
    void sync();
    QPointer<Node> m_node;
    QJSValue m_nodeReference;
    QPointer<AbstractNodeView> m_view;
    QPointer<ViewFactory> m_factory;
    QPointer<Node> m_viewNode;
    QString m_parentType;
    QList<QMetaObject::Connection> m_nodeConnections;
    QList<QMetaObject::Connection> m_ambientConnections;
    bool m_complete = false;
};
}
