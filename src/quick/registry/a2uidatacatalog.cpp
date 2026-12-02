// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "a2uidatacatalog.h"
#include "a2uicatalog.h"
#include <QFile>
#include <QJsonDocument>

static void initializeDataResources()
{
    Q_INIT_RESOURCE(A2uiData_raw_qml_0);
}
namespace a2ui::quick {
Catalog A2uiDataCatalog::createCatalog(ImplementationRegistry &registry)
{
    initializeDataResources();
    A2uiCatalog builder;
    builder.setCatalogId(QStringLiteral("urn:a2ui-qt:data:1"));
    const QStringList names{QStringLiteral("LineChart"), QStringLiteral("BarChart"), QStringLiteral("PieChart"),
                            QStringLiteral("Sparkline"), QStringLiteral("Table"), QStringLiteral("Grid"),
                            QStringLiteral("Stack"), QStringLiteral("Progress"), QStringLiteral("Stat")};
    for (const auto &name : names) {
        QFile file(QStringLiteral(":/qt/qml/A2UI/Data/%1.schema.json").arg(name));
        if (!file.open(QIODevice::ReadOnly)) throw A2uiCatalogError(QStringLiteral("Missing Data schema: ") + name);
        if (!builder.addComponent(name, QJsonDocument::fromJson(file.readAll()).object(),
                                  QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Data/%1.qml").arg(name))))
            throw A2uiCatalogError(builder.lastError());
    }
    auto catalog = builder.build();
    auto entries = registry.m_implementations;
    for (const auto &name : names) {
        const auto key = qMakePair(catalog.api().id(), name);
        const auto api = catalog.api().components().value(name);
        if (entries.contains(key)) {
            const auto &old = entries[key].api;
            if (old.schema != api.schema || old.metadata != api.metadata || old.allowedParents != api.allowedParents
                || old.allowedChildren != api.allowedChildren || old.checkable != api.checkable)
                throw A2uiCatalogError(QStringLiteral("Data implementation conflict: ") + name);
        } else entries.insert(key, {api, QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Data/%1.qml").arg(name)), {}});
    }
    registry.m_implementations.swap(entries);
    return catalog;
}
Catalog A2uiDataCatalog::createCatalog(QQmlEngine *engine)
{
    return createCatalog(ImplementationRegistry::forEngine(engine));
}
}
