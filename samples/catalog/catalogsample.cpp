// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "catalogsample.h"
#include <QFile>
#include <QJsonDocument>

static void initializeSampleResources()
{
    Q_INIT_RESOURCE(hmi);
}

namespace catalogsample {
void registerComponents(a2ui::quick::A2uiCatalog &catalog)
{
    initializeSampleResources();
    catalog.setCatalogId(id());
    for (const auto &name : {QStringLiteral("Climate"), QStringLiteral("Energy")}) {
        QFile file(QStringLiteral(":/hmi/schemas/%1.schema.json").arg(name));
        if (!file.open(QIODevice::ReadOnly)) throw a2ui::A2uiCatalogError(QStringLiteral("Missing sample schema: ") + name);
        if (!catalog.addComponent(name, QJsonDocument::fromJson(file.readAll()).object(),
                QUrl(QStringLiteral("qrc:/hmi/adapters/%1Adapter.qml").arg(name))))
            throw a2ui::A2uiCatalogError(catalog.lastError());
    }
}
a2ui::Catalog install(QQmlEngine *engine)
{
    a2ui::quick::A2uiCatalog catalog;
    registerComponents(catalog);
    return catalog.install(a2ui::quick::ImplementationRegistry::forEngine(engine));
}
void install(a2ui::MessageProcessor &processor, QQmlEngine *engine)
{
    a2ui::quick::A2uiCatalog catalog;
    registerComponents(catalog);
    if (!catalog.install(processor, a2ui::quick::ImplementationRegistry::forEngine(engine)))
        throw a2ui::A2uiCatalogError(catalog.lastError());
}
QJsonObject document()
{
    a2ui::quick::A2uiCatalog catalog;
    registerComponents(catalog);
    return catalog.build().api().document();
}
}
