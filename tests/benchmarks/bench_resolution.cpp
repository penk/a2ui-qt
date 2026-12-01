// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surface.h>
#include <core/resolution/node.h>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <cstdio>

using namespace a2ui;

static std::unique_ptr<SurfaceModel> makeSurface(const std::shared_ptr<const Catalog> &catalog)
{
    auto surface = std::make_unique<SurfaceModel>(QStringLiteral("bench"),
        QMap<QString, std::shared_ptr<const Catalog>>{{catalog->api().id(), catalog}}, catalog->api().id());
    QJsonArray rows;
    for (int i = 0; i < 1000; ++i)
        rows.append(QJsonObject{{QStringLiteral("name"), QString::number(i)}});
    surface->dataModel().set(JsonPointer::parse(u"/rows"), rows);
    surface->componentsModel().replaceComponents({
        {QStringLiteral("root"), QStringLiteral("Column"), catalog,
            {{QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), QStringLiteral("item")},
                {QStringLiteral("path"), QStringLiteral("/rows")}}}}, {}},
        {QStringLiteral("item"), QStringLiteral("Text"), catalog,
            {{QStringLiteral("text"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("name")}}}}, {}}
    });
    return surface;
}

static std::unique_ptr<SurfaceModel> makeMixedSurface(const std::shared_ptr<const Catalog> &catalog)
{
    auto surface = std::make_unique<SurfaceModel>(QStringLiteral("mixed"),
        QMap<QString, std::shared_ptr<const Catalog>>{{catalog->api().id(), catalog}}, catalog->api().id());
    QJsonArray rows, large;
    for (int i = 0; i < 50; ++i)
        rows.append(i);
    for (int i = 0; i < 50000; ++i)
        large.append(i);
    surface->dataModel().set(JsonPointer::parse(u"/rows"), rows);
    surface->dataModel().set(JsonPointer::parse(u"/large"), large);
    const auto number = [](int value) {
        return QJsonObject{{QStringLiteral("@call"), QStringLiteral("formatNumber")},
            {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), value}}}};
    };
    surface->componentsModel().replaceComponents({
        {QStringLiteral("root"), QStringLiteral("Column"), catalog,
            {{QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), QStringLiteral("item")},
                {QStringLiteral("path"), QStringLiteral("/rows")}}}}, {}},
        {QStringLiteral("item"), QStringLiteral("Text"), catalog,
            {{QStringLiteral("text"), QJsonObject{
                {QStringLiteral("array"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/large")}}},
                {QStringLiteral("first"), number(1)}, {QStringLiteral("second"), number(2)}}}}, {}}
    });
    return surface;
}

static double median(QList<qint64> values)
{
    std::sort(values.begin(), values.end());
    return double(values[values.size() / 2]) / 1e6;
}

// The matched HEAD harness keeps the same runtime check while supporting the
// previous diagnostic accessor spelling.
template<typename Resolver>
static qsizetype lastResolved(const Resolver &resolver)
{
    if constexpr (requires { resolver.diagnostics().lastResolvedNodeCount; })
        return resolver.diagnostics().lastResolvedNodeCount;
    else return resolver.lastResolvedNodeCount();
}

// Uses only APIs present before the repair. Compile this identical source against
// HEAD and the candidate, in Release, with the same kit and sample count.
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto catalog = std::make_shared<const Catalog>(Catalog::basic());
    QList<qint64> mountSamples, leafSamples, insertSamples, mixedSamples;
    constexpr int rounds = 31;
    for (int round = 0; round < rounds; ++round) {
        auto surface = makeSurface(catalog);
        QElapsedTimer timer;
        timer.start();
        NodeResolver resolver(*surface);
        mountSamples.append(timer.nsecsElapsed());
        auto *root = resolver.rootNode();
        if (!root || root->children()->rowCount() != 1000) qFatal("Initial mount failed");
        const auto leaf = JsonPointer::parse(u"/rows/500/name");
        timer.restart();
        for (int write = 0; write < 1000; ++write)
            surface->dataModel().set(leaf, QString::number(write));
        leafSamples.append(timer.nsecsElapsed() / 1000);
        if (lastResolved(resolver) != 1) qFatal("Leaf refreshed unrelated nodes");
        auto rows = surface->dataModel().get(JsonPointer::parse(u"/rows")).toArray();
        rows.insert(500, QJsonObject{{QStringLiteral("name"), QStringLiteral("inserted")}});
        timer.restart();
        surface->dataModel().set(JsonPointer::parse(u"/rows"), rows);
        insertSamples.append(timer.nsecsElapsed());
        if (root->children()->rowCount() != 1001) qFatal("Insert failed");
        resolver.dispose();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    constexpr int mixedRounds = 7;
    for (int round = 0; round < mixedRounds; ++round) {
        auto surface = makeMixedSurface(catalog);
        QElapsedTimer timer;
        timer.start();
        NodeResolver resolver(*surface);
        mixedSamples.append(timer.nsecsElapsed());
        if (!resolver.rootNode() || resolver.rootNode()->children()->rowCount() != 50)
            qFatal("Mixed array/call mount failed");
        resolver.dispose();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    const QJsonObject result{{QStringLiteral("rounds"), rounds},
        {QStringLiteral("initial_mount_1000_ms"), median(mountSamples)},
        {QStringLiteral("leaf_update_1000_rows_ms"), median(leafSamples)},
        {QStringLiteral("one_row_insert_1000_ms"), median(insertSamples)},
        {QStringLiteral("mixed_rounds"), mixedRounds},
        {QStringLiteral("array_50000_two_calls_50_rows_ms"), median(mixedSamples)}};
    const auto json = QJsonDocument(result).toJson(QJsonDocument::Compact);
    std::puts(json.constData());
    return 0;
}
