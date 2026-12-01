// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "node.h"
#include <QQuickItem>

namespace a2ui::quick::contract {
// NodeView in the adapter derives this class. Empty dispatchers set hasContents
// false, including when a fallback returns null. The view owns its implementation.
class A2UICONTRACT_EXPORT AbstractNodeView : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(bool hasContents READ hasContents NOTIFY hasContentsChanged)
    Q_PROPERTY(qreal contractMargin READ contractMargin NOTIFY contractMarginChanged)
    Q_PROPERTY(qreal contractMinimumWidth READ contractMinimumWidth NOTIFY contractMinimumWidthChanged)
public:
    using QQuickItem::QQuickItem;
    virtual bool hasContents() const = 0;
    // Forward the implementation's margin; containers and custom views default
    // to zero. Notify when a replacement implementation changes this value.
    virtual qreal contractMargin() const { return 0; }
    /// GUI-thread width below which a parent row should wrap. Zero has no constraint.
    virtual qreal contractMinimumWidth() const { return 0; }
signals:
    void hasContentsChanged();
    void contractMarginChanged();
    /// GUI-thread notification when the borrowed implementation changes its width constraint.
    void contractMinimumWidthChanged();
};
class A2UICONTRACT_EXPORT ViewFactory : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
public:
    using QObject::QObject;
    // The returned view follows the facade's source/identity/props changes.
    // parentComponentType comes from the nearest containing ChildView's node.
    virtual AbstractNodeView *create(Node *node, QQuickItem *parent,
                                     const QString &parentComponentType) = 0;
    virtual QQuickItem *popupArea() const { return nullptr; }
signals:
    void popupAreaChanged();
};
class A2UICONTRACT_EXPORT ViewContext : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("ViewContext is an attached property")
    QML_ATTACHED(ViewContext)
    Q_PROPERTY(QString componentType MEMBER m_componentType)
    Q_PROPERTY(QQuickItem *contextItem READ contextItem WRITE setContextItem NOTIFY contextItemChanged)
    Q_PROPERTY(QQuickItem *popupArea READ popupArea NOTIFY factoryChanged)
public:
    explicit ViewContext(QObject *parent = nullptr) : QObject(parent) {}
    static ViewContext *qmlAttachedProperties(QObject *object) { return new ViewContext(object); }
    static ViewContext *get(QObject *object);
    ViewFactory *factory() const { return m_factory; }
    void setFactory(ViewFactory *factory);
    QQuickItem *contextItem() const { return m_contextItem; }
    void setContextItem(QQuickItem *item);
    static QQuickItem *parentItem(QQuickItem *item);
    QQuickItem *popupArea() const { return m_factory ? m_factory->popupArea() : nullptr; }
signals:
    void factoryChanged();
    void contextItemChanged();
private:
    QPointer<ViewFactory> m_factory;
    QPointer<QQuickItem> m_contextItem;
    QMetaObject::Connection m_destroyed;
    QMetaObject::Connection m_popupAreaChanged;
    QString m_componentType;
};
}
QML_DECLARE_TYPEINFO(a2ui::quick::contract::ViewContext, QML_HAS_ATTACHED_PROPERTIES)
