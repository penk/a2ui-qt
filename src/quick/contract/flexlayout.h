// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "childview.h"

namespace a2ui::quick::contract {
class A2UICONTRACT_EXPORT FlexLayout : public QQuickItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(Qt::Orientation orientation MEMBER m_orientation NOTIFY layoutChanged)
    Q_PROPERTY(QString justify MEMBER m_justify NOTIFY layoutChanged)
    Q_PROPERTY(QVariantList orderedItems MEMBER m_order NOTIFY layoutChanged)
    Q_PROPERTY(qreal gap MEMBER m_gap NOTIFY layoutChanged)
    Q_PROPERTY(bool wrap MEMBER m_wrap NOTIFY layoutChanged)
    Q_PROPERTY(QString align MEMBER m_align NOTIFY layoutChanged)
    Q_PROPERTY(qreal contractMinimumWidth READ contractMinimumWidth NOTIFY contractMinimumWidthChanged)
public:
    explicit FlexLayout(QQuickItem *parent = nullptr);
    qreal contractMinimumWidth() const { return m_minimumWidth; }
protected:
    void itemChange(ItemChange change, const ItemChangeData &data) override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void updatePolish() override;
signals:
    void layoutChanged();
    void contractMinimumWidthChanged();
private:
    QVariantList m_order;
    qreal m_gap = 0;
    qreal m_minimumWidth = 0;
    bool m_wrap = false;
    Qt::Orientation m_orientation = Qt::Horizontal;
    QString m_justify = QStringLiteral("start");
    QString m_align = QStringLiteral("stretch");
    QHash<QQuickItem *, QList<QMetaObject::Connection>> m_childConnections;
};
}
