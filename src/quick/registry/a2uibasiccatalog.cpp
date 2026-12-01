// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "a2uibasiccatalog.h"
#include "basicresources.h"

namespace a2ui::quick {
Catalog A2uiBasicCatalog::createCatalog(ImplementationRegistry &registry, QString id)
{
    initializeBasicResources();
    auto catalog = Catalog::basic(std::move(id));
    auto mappings = registry.m_implementations;
    for (const auto &name : {QStringLiteral("Text"), QStringLiteral("Row"), QStringLiteral("Column"),
                             QStringLiteral("Button"), QStringLiteral("TextField"), QStringLiteral("Card"), QStringLiteral("Icon"),
                             QStringLiteral("Tabs"), QStringLiteral("Modal"), QStringLiteral("Video"), QStringLiteral("AudioPlayer"), QStringLiteral("Divider"), QStringLiteral("Image"), QStringLiteral("List"),
                             QStringLiteral("CheckBox"), QStringLiteral("ChoicePicker"), QStringLiteral("DateTimeInput"), QStringLiteral("Slider")}) {
        const ComponentImplementation implementation{catalog.api().components().value(name),
            QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Basic/%1.qml").arg(name)),
            name == QLatin1String("Button") ? QStringLiteral("actionControl")
                : (name == QLatin1String("TextField") || name == QLatin1String("CheckBox") || name == QLatin1String("Slider")) ? QStringLiteral("input") : name == QLatin1String("DateTimeInput") ? QStringLiteral("input") : QString{}};
        const auto key = qMakePair(catalog.api().id(), name);
        const auto existing = mappings.constFind(key);
        if (existing != mappings.cend()) {
            // A registered entry is the host's choice of view; only its schema must agree.
            if (existing->api.schema != implementation.api.schema
                || existing->api.metadata != implementation.api.metadata
                || existing->api.allowedParents != implementation.api.allowedParents
                || existing->api.allowedChildren != implementation.api.allowedChildren
                || existing->api.checkable != implementation.api.checkable)
                throw A2uiCatalogError(QStringLiteral("Basic implementation conflict: %1/%2").arg(key.first, name));
        } else {
            mappings.insert(key, implementation);
        }
    }
    registry.m_implementations.swap(mappings);
    return catalog;
}
Catalog A2uiBasicCatalog::createCatalog(QQmlEngine *engine, QString id)
{
    return createCatalog(ImplementationRegistry::forEngine(engine), std::move(id));
}
}
