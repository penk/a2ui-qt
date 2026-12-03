// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "flexlayout.h"
#include <algorithm>
#include <utility>

namespace a2ui::quick::contract {
static std::pair<qreal, qreal> spacing(const QString &justify, qsizetype count, qreal extra, qreal gap)
{
    qreal cursor = 0;
    if (justify == QLatin1String("end")) cursor = extra;
    else if (justify == QLatin1String("center")) cursor = extra / 2;
    else if (justify == QLatin1String("spaceBetween") && count > 1) gap += extra / (count - 1);
    else if (justify == QLatin1String("spaceAround") && count) { gap += extra / count; cursor = extra / count / 2; }
    else if (justify == QLatin1String("spaceEvenly")) { gap += extra / (count + 1); cursor = extra / (count + 1); }
    return {cursor, gap};
}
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
    qreal natural = 0, crossNatural = 0, totalWeight = 0, minimumWidth = 0;
    const auto actual = childItems();
    QList<QQuickItem *> ordered;
    for (const auto &value : std::as_const(m_order)) {
        auto *item = value.value<QQuickItem *>();
        if (actual.contains(item)) ordered << item;
    }
    if (m_order.isEmpty()) ordered = actual;
    for (auto *item : std::as_const(ordered)) {
        auto *child = qobject_cast<ChildView *>(item);
        if (!child || !child->renders())
            continue;
        children << child;
        const auto margin = child->margin();
        minimumWidth = qMax(minimumWidth, child->minimumWidth() + 2 * margin);
        natural += (horizontal ? child->implicitWidth() : child->implicitHeight()) + 2 * margin;
        crossNatural = qMax(crossNatural, (horizontal ? child->implicitHeight() : child->implicitWidth()) + 2 * margin);
        totalWeight += child->weight();
    }
    if (!qFuzzyCompare(m_minimumWidth, minimumWidth)) {
        m_minimumWidth = minimumWidth;
        emit contractMinimumWidthChanged();
        if (!alive) return;
    }
    natural += qMax(qsizetype(0), children.size() - 1) * qMax(0., m_gap);
    const bool constrainedWrap = m_wrap && natural > (horizontal ? width() : height());
    if (horizontal || !constrainedWrap || children.isEmpty()) setImplicitWidth(horizontal ? natural : crossNatural);
    if (!alive) return;
    if (!horizontal || children.isEmpty()) setImplicitHeight(horizontal ? crossNatural : natural);
    if (!alive) return;
    if (children.isEmpty())
        return;
    const qreal main = horizontal ? width() : height();
    const qreal cross = horizontal ? height() : width();
    const qreal extra = qMax(0., main - natural);
    auto [cursor, gap] = spacing(totalWeight == 0 ? m_justify : QString{}, children.size(), extra, qMax(0., m_gap));
    // A row narrower than its content shrinks the widest children first (a
    // common cap), so icons and short labels keep their size and text wraps.
    // Columns are not shrunk: the host scrolls tall content.
    qreal cap = -1;
    if (horizontal && main > 0 && natural > main) {
        QList<qreal> widths;
        qreal space = main - qMax(qsizetype(0), children.size() - 1) * qMax(0., m_gap);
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
    bool wrap = constrainedWrap;
    if (cap >= 0) {
        for (const auto &child : children)
            if (child && child->minimumWidth() > cap) wrap = true;
    }
    if (wrap) {
        const qreal rowGap = qMax(0., m_gap);
        const auto occupiedMain = [main, horizontal](const ChildView *child) {
            const auto extent = horizontal ? child->implicitWidth() : child->implicitHeight();
            return qMin(extent, qMax(0., main - 2 * child->margin())) + 2 * child->margin();
        };
        QList<QList<QPointer<ChildView>>> rows(1);
        qreal used = 0;
        for (const auto &child : children) {
            if (!child) continue;
            const qreal occupied = occupiedMain(child);
            if (!rows.last().isEmpty() && used + rowGap + occupied > main) {
                rows.append(QList<QPointer<ChildView>>{});
                used = 0;
            }
            if (!rows.last().isEmpty()) used += rowGap;
            rows.last() << child;
            used += occupied;
        }
        qreal y = 0;
        for (const auto &row : std::as_const(rows)) {
            if (row.isEmpty()) continue;
            qreal lineCross = 0, lineWeight = 0, occupied = rowGap * (row.size() - 1);
            for (const auto &child : row) if (child) {
                occupied += occupiedMain(child);
                const auto extent = horizontal ? child->implicitHeight() : child->implicitWidth();
                lineCross = qMax(lineCross, extent + 2 * child->margin());
                lineWeight += child->weight();
            }
            const qreal remaining = qMax(0., main - occupied);
            auto [x, lineGap] = spacing(lineWeight == 0 ? m_justify : QString{}, row.size(), remaining, rowGap);
            for (const auto &child : row) {
                if (!child) continue;
                const qreal margin = child->margin();
                qreal extent = qMin(horizontal ? child->implicitWidth() : child->implicitHeight(), qMax(0., main - 2 * margin));
                if (lineWeight > 0) extent += remaining * child->weight() / lineWeight;
                else if (m_justify == QLatin1String("stretch")) extent += remaining / row.size();
                const qreal crossExtent = m_align == QLatin1String("stretch") ? qMax(0., lineCross - 2 * margin)
                    : horizontal ? child->implicitHeight() : child->implicitWidth();
                qreal at = margin;
                if (m_align == QLatin1String("center")) at = (lineCross - crossExtent) / 2;
                else if (m_align == QLatin1String("end")) at = lineCross - margin - crossExtent;
                child->setPosition(horizontal ? QPointF(x + margin, y + at) : QPointF(y + at, x + margin));
                if (!alive) return;
                if (child) child->setSize(horizontal ? QSizeF(extent, crossExtent) : QSizeF(crossExtent, extent));
                if (!alive) return;
                x += extent + 2 * margin + lineGap;
            }
            y += lineCross + rowGap;
        }
        if (horizontal) setImplicitHeight(qMax(0., y - rowGap));
        else setImplicitWidth(qMax(0., y - rowGap));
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
