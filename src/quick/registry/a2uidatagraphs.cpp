// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "a2uidatagraphs.h"
#include "a2uidatacatalog.h"
#include <QQmlComponent>
#include <QQmlEngine>

static void initializeGraphsResources()
{
    Q_INIT_RESOURCE(A2uiDataGraphs_raw_qml_0);
}
void a2ui::quick::registerDataGraphs(QQmlEngine *engine)
{
    initializeGraphsResources();
    A2uiDataCatalog::createCatalog(engine);
    auto *backend = engine->singletonInstance<QObject *>("A2UI.Data", "ChartBackend");
    if (!backend) throw A2uiCatalogError(QStringLiteral("Data chart backend is unavailable"));
    auto *component = new QQmlComponent(engine, QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Data/Graphs/GraphPlot.qml")), engine);
    if (!component->isReady()) {
        const auto error = component->errorString();
        delete component;
        throw A2uiCatalogError(error);
    }
    if (!backend->setProperty("renderer", QVariant::fromValue(component))) {
        delete component;
        throw A2uiCatalogError(QStringLiteral("Data chart backend could not be selected"));
    }
}
