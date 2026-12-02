// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uiquick_export.h>
#include "a2uisurface.h"
#include <quick/contract/viewfactory.h>
#include <quick/binding/componentsource.h>
#include <quick/registry/implementationregistry.h>
#include <quick/binding/popupcontainment.h>
#include <deque>

namespace a2ui::quick {
class A2uiSurface;
class NodeView;
class A2UIQUICK_EXPORT SurfaceContext : public contract::ViewFactory {
    Q_OBJECT
public:
    static SurfaceContext *get(const A2uiSurface *surface) { return surface->m_context; }
    SurfaceContext(A2uiSurface *, SurfaceModel *, QQmlEngine *);
    ~SurfaceContext() override;
    contract::AbstractNodeView *create(contract::Node *, QQuickItem *, const QString &) override;
    QQuickItem *popupArea() const override { return popups->area(); }
    QPointer<A2uiSurface> host;
    QPointer<SurfaceModel> surface;
    QPointer<QQmlEngine> engine;
    ImplementationRegistry *registry;
    PopupContainment *popups;
    NodeResolver resolver;
    SourcePool sources;
    contract::Node rootFacade;
    NodeView *rootView = nullptr;
    QPointer<QQuickItem> style;
    Subscription rootLease, surfaceLease;
    bool active = true;
    int creationDepth = 0;
    void schedule(NodeView *view);
    void drain();
    bool firstMissingImplementation(ComponentNode *node);
private:
    bool m_draining = false;
    QHash<QString, QPointer<ComponentNode>> m_missingImplementations;
    std::deque<QPointer<NodeView>> m_pending;
signals:
    void fallbacksChanged();
};
}
