// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "activationobserver.h"
#include <QMetaMethod>

namespace a2ui::quick::contract {
void ActivationObserver::setTarget(QQuickItem *target)
{
    if (m_target == target) return;
    m_target = target;
    refresh();
    emit targetChanged();
}
void ActivationObserver::refresh()
{
    for (const auto &c : std::as_const(m_connections)) disconnect(c);
    m_connections.clear();
    const auto output = metaObject()->method(metaObject()->indexOfSignal("activated()"));
    std::function<void(QQuickItem *)> visit = [&](QQuickItem *item) {
        if (!item) return;
        m_connections << connect(item, &QQuickItem::childrenChanged, this, [this] {
            QMetaObject::invokeMethod(this, &ActivationObserver::refresh, Qt::QueuedConnection);
        });
        const auto signal = item->metaObject()->indexOfSignal("clicked()");
        if (signal >= 0) m_connections << connect(item, item->metaObject()->method(signal), this, output);
        for (auto *child : item->childItems()) visit(child);
    };
    visit(m_target);
}
}
