// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "implementationregistry.h"
#include <QQmlEngine>

namespace a2ui::quick {
ImplementationRegistry::ImplementationRegistry(QQmlEngine *engine) : QObject(engine), m_engine(engine) {}
ImplementationRegistry &ImplementationRegistry::forEngine(QQmlEngine *engine)
{
    if (!engine) throw A2uiCatalogError(QStringLiteral("Implementation registry requires a QML engine"));
    auto *registry = engine->findChild<ImplementationRegistry *>(QString{}, Qt::FindDirectChildrenOnly);
    return registry ? *registry : *new ImplementationRegistry(engine);
}
bool ImplementationRegistry::isLocalQmlUrl(const QUrl &url)
{
    return url.isValid() && !url.isEmpty() && !url.isRelative() && url.authority().isEmpty()
        && !url.hasQuery() && !url.hasFragment() && url.path().startsWith(QLatin1Char('/'))
        && (url.scheme() == QLatin1String("qrc") || url.scheme() == QLatin1String("file"));
}
void ImplementationRegistry::registerComponent(QString catalogId, ComponentImplementation implementation, bool replace)
{
    const auto name = implementation.api.name;
    if (!isLocalQmlUrl(implementation.registeredUrl))
        throw A2uiCatalogError(QStringLiteral("Implementation requires an absolute host-owned qrc or file QML URL"));
    if (!replace && m_implementations.contains({catalogId, name}))
        throw A2uiCatalogError(QStringLiteral("Implementation already registered: %1/%2").arg(catalogId, name));
    m_implementations.insert({std::move(catalogId), name}, std::move(implementation));
}
const ComponentImplementation *ImplementationRegistry::find(QStringView catalogId, QStringView type) const
{
    const auto it = m_implementations.constFind({catalogId.toString(), type.toString()});
    return it == m_implementations.cend() ? nullptr : &it.value();
}
QQmlComponent *ImplementationRegistry::component(const QUrl &url)
{
    if (!m_engine) return nullptr;
    auto &entry = m_components[url];
    if (!entry) entry = new QQmlComponent(m_engine, url, QQmlComponent::PreferSynchronous, this);
    // Completing a container can synchronously instantiate another container
    // from the same URL. QQmlComponent itself forbids overlapping creations.
    if (entry->property("a2uiCreating").toBool()) {
        auto *nested = new QQmlComponent(m_engine, url, QQmlComponent::PreferSynchronous, this);
        nested->setProperty("a2uiEphemeral", true);
        return nested;
    }
    return entry;
}
}
