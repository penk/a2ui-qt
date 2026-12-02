// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "datagrid.h"
#include <cmath>

namespace a2ui::quick::data {
using contract::ChildView;
DataGrid::DataGrid(QQuickItem *parent) : QQuickItem(parent)
{
    connect(this, &DataGrid::layoutChanged, this, &QQuickItem::polish);
}
void DataGrid::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickItem::itemChange(change, data);
    if (change == ItemChildAddedChange) {
        if (auto *child = qobject_cast<ChildView *>(data.item)) {
            auto &connections = m_connections[child];
            connections << connect(child, &ChildView::rendersChanged, this, &QQuickItem::polish)
                        << connect(child, &ChildView::weightChanged, this, &QQuickItem::polish)
                        << connect(child, &QQuickItem::implicitWidthChanged, this, &QQuickItem::polish)
                        << connect(child, &QQuickItem::implicitHeightChanged, this, &QQuickItem::polish);
        }
        polish();
    } else if (change == ItemChildRemovedChange) {
        for (const auto &connection : m_connections.take(data.item)) disconnect(connection);
        polish();
    }
}
void DataGrid::geometryChange(const QRectF &rect, const QRectF &old)
{
    QQuickItem::geometryChange(rect, old);
    polish();
}
void DataGrid::updatePolish()
{
    QList<QPointer<ChildView>> children;
    qreal minimum = qMax(1., m_minimum);
    const auto actual = childItems();
    QList<QQuickItem *> ordered;
    for (const auto &value : std::as_const(m_order)) {
        auto *item = value.value<QQuickItem *>();
        if (actual.contains(item)) ordered << item;
    }
    if (m_order.isEmpty()) ordered = actual;
    for (auto *item : std::as_const(ordered)) if (auto *child = qobject_cast<ChildView *>(item); child && child->renders()) {
        children << child;
        minimum = qMax(minimum, child->minimumWidth() + 2 * child->margin());
    }
    const qreal gap = qMax(0., m_gap);
    const int columns = qBound(1, int(std::floor((qMax(0., width()) + gap) / (minimum + gap))), qMax(1, m_maximum));
    QList<qreal> weights(columns, 0), widths(columns, minimum);
    qreal totalWeight = 0;
    for (int i = 0; i < children.size(); ++i) if (children[i])
        weights[i % columns] = qMax(weights[i % columns], children[i]->weight());
    for (const auto weight : std::as_const(weights)) totalWeight += weight;
    const qreal extra = qMax(0., width() - columns * minimum - (columns - 1) * gap);
    for (int column = 0; column < columns; ++column)
        widths[column] = width() < minimum ? qMax(0., width()) : minimum + extra * (totalWeight > 0 ? weights[column] / totalWeight : 1. / columns);
    QPointer<DataGrid> alive(this);
    setImplicitWidth(minimum);
    if (!alive) return;
    qreal y = 0;
    for (int first = 0; first < children.size(); first += columns) {
        qreal rowHeight = 0;
        for (int i = first; i < qMin(first + columns, int(children.size())); ++i) if (children[i])
            rowHeight = qMax(rowHeight, children[i]->implicitHeight() + 2 * children[i]->margin());
        qreal x = 0;
        for (int i = first; i < qMin(first + columns, int(children.size())); ++i) {
            auto child = children[i];
            if (!child) continue;
            const auto margin = child->margin();
            child->setPosition(QPointF(x + margin, y + margin));
            if (!alive) return;
            if (child) child->setSize(QSizeF(qMax(0., widths[i - first] - 2 * margin), qMax(0., rowHeight - 2 * margin)));
            if (!alive) return;
            x += widths[i - first] + gap;
        }
        y += rowHeight + gap;
    }
    setImplicitHeight(children.isEmpty() ? 0 : y - gap);
}
}
