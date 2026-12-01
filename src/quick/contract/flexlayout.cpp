// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "flexlayout.h"
#include <algorithm>

namespace a2ui::quick::contract {
FlexLayout::FlexLayout(QQuickItem *parent) : QQuickItem(parent)
{
    connect(this, &FlexLayout::layoutChanged, this, &QQuickItem::polish);
    connect(this, &QQuickItem::childrenChanged, this, &QQuickItem::polish);
}
void FlexLayout::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickItem::itemChange(change, data);
    if (change == ItemChildAddedChange) {
        if (auto *child = qobject_cast<ChildView *>(data.item)) {
            auto &connections = m_childConnections[child];
            connections << connect(child, &ChildView::rendersChanged, this, &QQuickItem::polish)
                        << connect(child, &ChildView::weightChanged, this, &QQuickItem::polish)
                        << connect(child, &QQuickItem::implicitWidthChanged, this, &QQuickItem::polish)
                        << connect(child, &QQuickItem::implicitHeightChanged, this, &QQuickItem::polish);
        }
        polish();
    } else if (change == ItemChildRemovedChange) {
        const auto connections = m_childConnections.take(data.item);
        for (const auto &c : connections)
            disconnect(c);
        polish();
    }
}
void FlexLayout::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    polish();
}
void FlexLayout::updatePolish()
{
    QPointer<FlexLayout> alive(this);
    QList<QPointer<ChildView>> children;
    const bool horizontal = m_orientation == Qt::Horizontal;
    qreal natural = 0, crossNatural = 0, totalWeight = 0;
    for (auto *item : childItems()) {
        auto *child = qobject_cast<ChildView *>(item);
        if (!child || !child->renders())
            continue;
        children << child;
        const auto margin = child->margin();
        natural += (horizontal ? child->implicitWidth() : child->implicitHeight()) + 2 * margin;
        crossNatural = qMax(crossNatural, (horizontal ? child->implicitHeight() : child->implicitWidth()) + 2 * margin);
        totalWeight += child->weight();
    }
    setImplicitWidth(horizontal ? natural : crossNatural);
    if (!alive) return;
    if (!horizontal || children.isEmpty()) setImplicitHeight(horizontal ? crossNatural : natural);
    if (!alive) return;
    if (children.isEmpty())
        return;
    const qreal main = horizontal ? width() : height();
    const qreal cross = horizontal ? height() : width();
    const qreal extra = qMax(0., main - natural);
    qreal cursor = 0, gap = 0;
    if (totalWeight == 0 && m_justify != QLatin1String("stretch")) {
        if (m_justify == QLatin1String("end")) cursor = extra;
        else if (m_justify == QLatin1String("center")) cursor = extra / 2;
        else if (m_justify == QLatin1String("spaceBetween") && children.size() > 1) gap = extra / (children.size() - 1);
        else if (m_justify == QLatin1String("spaceAround")) { gap = extra / children.size(); cursor = gap / 2; }
        else if (m_justify == QLatin1String("spaceEvenly")) { gap = extra / (children.size() + 1); cursor = gap; }
    }
    // A row narrower than its content shrinks the widest children first (a
    // common cap), so icons and short labels keep their size and text wraps.
    // Columns are not shrunk: the host scrolls tall content.
    qreal cap = -1;
    if (horizontal && main > 0 && natural > main) {
        QList<qreal> widths;
        qreal space = main;
        for (const auto &child : children) {
            if (!child) continue;
            widths << child->implicitWidth();
            space -= 2 * child->margin();
        }
        std::sort(widths.begin(), widths.end());
        space = qMax(0., space);
        for (qsizetype i = 0; i < widths.size(); ++i) {
            const qreal share = space / (widths.size() - i);
            if (widths[i] >= share) { cap = share; break; }
            space -= widths[i];
        }
    }
    bool wrap = false;
    if (cap >= 0) {
        for (const auto &child : children)
            if (child && child->minimumWidth() > cap) wrap = true;
    }
    if (wrap) {
        qreal x = 0;
        qreal y = 0;
        qreal lineHeight = 0;
        for (const auto &child : children) {
            if (!child) continue;
            const qreal margin = child->margin();
            const qreal extent = qMin(child->implicitWidth(), qMax(0., main - 2 * margin));
            const qreal occupied = extent + 2 * margin;
            if (x > 0 && x + occupied > main) {
                y += lineHeight;
                x = 0;
                lineHeight = 0;
            }
            child->setPosition(QPointF(x + margin, y + margin));
            if (!alive) return;
            if (!child) continue;
            child->setSize(QSizeF(extent, child->implicitHeight()));
            if (!alive) return;
            if (!child) continue;
            lineHeight = qMax(lineHeight, child->implicitHeight() + 2 * margin);
            x += occupied;
        }
        setImplicitHeight(y + lineHeight);
        return;
    }
    if (horizontal) setImplicitHeight(crossNatural);
    if (!alive) return;
    for (const auto &child : children) {
        if (!child) continue;
        const qreal margin = child->margin();
        qreal extent = horizontal ? child->implicitWidth() : child->implicitHeight();
        if (totalWeight > 0)
            extent += extra * child->weight() / totalWeight; // CSS flex-grow
        else if (m_justify == QLatin1String("stretch"))
            extent += extra / children.size();
        if (cap >= 0) extent = qMin(extent, cap);
        qreal naturalCross = horizontal ? child->implicitHeight() : child->implicitWidth();
        // Wide content in a column wraps to the column instead of spilling out.
        if (!horizontal && cross > 0) naturalCross = qMin(naturalCross, qMax(0., cross - 2 * margin));
        const qreal crossExtent = m_align == QLatin1String("stretch") ? qMax(0., cross - 2 * margin) : naturalCross;
        qreal crossAt = margin;
        if (m_align == QLatin1String("center")) crossAt = (cross - crossExtent) / 2;
        else if (m_align == QLatin1String("end")) crossAt = cross - margin - crossExtent;
        child->setPosition(horizontal ? QPointF(cursor + margin, crossAt) : QPointF(crossAt, cursor + margin));
        if (!alive) return;
        if (!child) continue;
        child->setSize(horizontal ? QSizeF(extent, crossExtent) : QSizeF(crossExtent, extent));
        if (!alive) return;
        cursor += extent + 2 * margin + gap;
    }
}
}
