// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <quick/contract/childview.h>
#include <QtQml/qqmlregistration.h>

namespace a2ui::quick::data {
class DataGrid : public QQuickItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(qreal minimumWidth MEMBER m_minimum NOTIFY layoutChanged)
    Q_PROPERTY(int maximumColumns MEMBER m_maximum NOTIFY layoutChanged)
    Q_PROPERTY(QVariantList orderedItems MEMBER m_order NOTIFY layoutChanged)
    Q_PROPERTY(qreal gap MEMBER m_gap NOTIFY layoutChanged)
public:
    explicit DataGrid(QQuickItem *parent = nullptr);
protected:
    void itemChange(ItemChange, const ItemChangeData &) override;
    void geometryChange(const QRectF &, const QRectF &) override;
    void updatePolish() override;
signals:
    void layoutChanged();
private:
    QVariantList m_order;
    qreal m_minimum = 200, m_gap = 8;
    int m_maximum = 4;
    QHash<QQuickItem *, QList<QMetaObject::Connection>> m_connections;
};
}
