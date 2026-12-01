// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uiquick_export.h>
#include <QObject>
#include <QPointer>
#include <QQuickItem>

namespace a2ui::quick {
class A2uiSurface;
class PopupFence;
class PopupObserver;
// Native popup objects stay Qt-owned. Only their public visual item is moved;
// native modality is replaced by a shield restricted to the host's viewport.
class A2UIQUICK_EXPORT PopupContainment : public QObject {
    Q_OBJECT
public:
    PopupContainment(A2uiSurface *, QObject *parent);
    QQuickItem *area() const;
    void watch(QObject *implementation);
    void shutdown();
    bool contained() const;
    // Host diagnostics used to verify delegate churn without exposing helpers
    // through the component contract or relying on Qt private types.
    qsizetype fenceCount() const { return m_fences.size(); }
    qsizetype observedObjectCount() const;
signals:
    void areaChanged();
private:
    void updateArea();
    void observeAncestors();
    QPointer<A2uiSurface> m_host;
    QPointer<QQuickItem> m_area;
    QList<QMetaObject::Connection> m_ancestry;
    QList<QPointer<PopupFence>> m_fences;
    QList<QPointer<PopupObserver>> m_observers;
    bool m_active = true;
    quint64 m_order = 0;
    friend class PopupFence;
    friend class PopupObserver;
};
}
