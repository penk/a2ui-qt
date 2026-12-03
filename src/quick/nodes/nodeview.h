// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uiquick_export.h>
#include <quick/contract/viewfactory.h>
#include <core/resolution/node.h>
#include <QQmlComponent>

namespace a2ui::quick {
class SurfaceContext;
class A2UIQUICK_EXPORT NodeView : public contract::AbstractNodeView {
    Q_OBJECT
    Q_PROPERTY(bool accessibilityHidden READ accessibilityHidden NOTIFY accessibilityChanged)
    Q_PROPERTY(bool logicalNodeView READ logicalNodeView CONSTANT)
public:
    NodeView(contract::Node *, SurfaceContext *, QQuickItem *, QString parentType = {}, bool deferRefresh = false);
    ~NodeView() override;
    bool hasContents() const override { return m_item; }
    qreal contractMargin() const override;
    qreal contractMinimumWidth() const override;
    QQuickItem *implementation() const { return m_item; }
    ComponentNode *coreNode() const;
    contract::Node *facade() const { return m_node; }
    bool accessibilityHidden() const;
    bool logicalNodeView() const { return true; }
    QQuickItem *accessibilityTarget() const { return m_accessibilityTarget; }
    QObject *accessibilityBridge() const { return m_accessibility; }
    QString stateName() const;
    void refresh() noexcept;
signals:
    void accessibilityChanged();
protected:
    void geometryChange(const QRectF &, const QRectF &) override;
    void updatePolish() override;
private slots:
    void retargetAccessibility();
private:
    void polishContents();
    friend class SurfaceContext;
    void clear();
    void refreshOnce();
    void sync();
    void creationFailed(QQmlComponent *, const QString &, const QString &, bool fallback, QString reason);
    QPointer<QQmlComponent> m_failedComponent;
    QString m_failedNode;
    void setupAccessibility(const QString &targetName);
    QPointer<contract::Node> m_node;
    QPointer<contract::Node> m_implementationFacade;
    QPointer<SurfaceContext> m_context;
    QString m_parentType;
    QString m_accessibilityTargetName;
    QUrl m_url;
    QString m_catalogId, m_type;
    bool m_isFallback = false;
    QPointer<QQmlComponent> m_componentIdentity;
    QPointer<QQuickItem> m_item, m_accessibilityTarget;
    QPointer<QObject> m_accessibility;
    QPointer<QQmlContext> m_creationContext;
    QVariantMap m_fallbackInfo;
    bool m_refreshing = false;
    bool m_refreshPending = false;
    bool m_refreshLimitReached = false;
    QPointer<QObject> m_source;
    Subscription m_privateProps;
    QMetaObject::Connection m_targetDestroyed;
};
}
