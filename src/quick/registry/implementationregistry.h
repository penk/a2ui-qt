// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uiquick_export.h>
#include <core/catalog/catalog.h>
#include <QObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QPointer>

namespace a2ui::quick {
struct ComponentImplementation {
    ComponentApi api;
    QUrl registeredUrl;
    QString accessibilityTarget;
};
// Engine-local, host-authored registrations only. No global mutable registry.
class A2UIQUICK_EXPORT ImplementationRegistry : public QObject {
    Q_OBJECT
public:
    /// Creates an engine-owned GUI-thread registry. Engine must outlive all mounts.
    explicit ImplementationRegistry(QQmlEngine *engine);
    /// Borrows an engine-owned registry. GUI thread; throws on null engine.
    static ImplementationRegistry &forEngine(QQmlEngine *engine);
    /// Copies a local implementation before mounting. GUI thread; throws for invalid URLs.
    /// Replacing an existing entry requires the explicit replace flag. No callbacks are invoked.
    void registerComponent(QString catalogId, ComponentImplementation implementation, bool replace = false);
    /// Accepts only absolute, authority-free host file/qrc URLs. Does not load code.
    static bool isLocalQmlUrl(const QUrl &url);
private:
    friend class A2uiCatalog;
    friend class A2uiBasicCatalog;
    friend class A2uiDataCatalog;
    friend class NodeView;
    friend class SurfaceContext;
    const ComponentImplementation *find(QStringView catalogId, QStringView type) const;
    QQmlComponent *component(const QUrl &url);
public:
    /// Borrows the GUI-thread engine. Null after destruction.
    QQmlEngine *engine() const { return m_engine; }
private:
    QPointer<QQmlEngine> m_engine;
    QMap<QPair<QString, QString>, ComponentImplementation> m_implementations;
    QMap<QUrl, QPointer<QQmlComponent>> m_components;
};
}
