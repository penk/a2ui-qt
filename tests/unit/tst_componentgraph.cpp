// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "componentgraph_oracle.h"
#include <core/processing/componentgraph.h>
#include <core/processing/messageprocessor.h>
#include <QFile>
#include <QJsonDocument>
#include <QtTest/QTest>
#include <random>
#include <type_traits>

using namespace a2ui;
using UpdateSignature = void (SurfaceComponentsModel::*)(const QList<ComponentModel> &, const ValidationConfig &) const;
static_assert(std::is_same_v<decltype(&SurfaceComponentsModel::validateComponentsUpdate), UpdateSignature>);
namespace {
template<class F> std::optional<A2uiErrorInfo> verdict(F operation)
{
    try { operation(); return {}; } catch (const A2uiError &error) { return error.info(); }
}
ComponentModel column(const std::shared_ptr<const Catalog> &catalog, QString id, QJsonArray children)
{
    return {std::move(id), QStringLiteral("Column"), catalog, {{QStringLiteral("children"), children}}, {}};
}
}
class ComponentGraphTest : public QObject {
    Q_OBJECT
private slots:
    void randomSequences_data()
    {
        QTest::addColumn<quint32>("seed");
        QTest::newRow("fixed") << quint32(0x1ac4da6);
        QTest::newRow("seed-1") << quint32(1);
        QTest::newRow("seed-42") << quint32(42);
        QTest::newRow("seed-20261203") << quint32(20261203);
    }
    void randomSequences()
    {
        QFETCH(quint32, seed);
        std::mt19937 rng(seed);
        auto basic = std::make_shared<const Catalog>(Catalog::basic());
        QFile file(QStringLiteral(A2UI_COMPOSITION_CATALOG));
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto composition = std::make_shared<const Catalog>(CatalogApi::fromJson(QJsonDocument::fromJson(file.readAll()).object()));
        std::unique_ptr<SurfaceComponentsModel> model;
        std::unique_ptr<detail::ComponentGraph> index;
        int accepted = 0, rejected = 0, indexed = 0, rawDeletes = 0, rawUpdates = 0;
        const QList<ComponentModel> noChanges;
        auto id = [&](int number) { return number == 0 ? QStringLiteral("root") : QStringLiteral("item_%1").arg(number); };
        for (int step = 0; step < 10000; ++step) {
            if (step % 200 == 0) {
                model = std::make_unique<SurfaceComponentsModel>();
                index = std::make_unique<detail::ComponentGraph>();
            }
            // Deliberately leave some invalid unvalidated states behind: the
            // next candidate may repair them, or tighten its validation config.
            if (rng() % 9 == 0) {
                const auto removed = id(rng() % 64);
                model->removeComponent(removed); index->changed(removed); ++rawDeletes;
            }
            ValidationConfig config;
            config.allowMissingRoot = rng() & 1;
            config.allowOrphanComponents = rng() & 1;
            config.allowDanglingReferences = rng() & 1;
            config.allowUnknownElements = rng() & 1;
            const bool scope = rng() & 1;
            const auto catalog = rng() & 1 ? basic : composition;
            QList<ComponentModel> batch;
            QSet<QString> seen;
            const int count = 1 + rng() % 4;
            for (int j = 0; j < count; ++j) {
                const auto name = id(rng() % 64);
                if (seen.contains(name)) continue;
                seen.insert(name);
                if (rng() % 3 == 0) {
                    QJsonValue text = QStringLiteral("text");
                    if (rng() % 4 == 0) text = QJsonObject{{QStringLiteral("@call"), QStringLiteral("@index")}, {QStringLiteral("args"), QJsonObject{}}};
                    batch.append({name, QStringLiteral("Text"), catalog, {{QStringLiteral("text"), text}}, {}});
                } else {
                    auto component = column(catalog, name, {});
                    if (rng() % 4 == 0)
                        component.properties.insert(QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), id(rng() % 64)}, {QStringLiteral("path"), QStringLiteral("/items")}});
                    else {
                        QJsonArray children;
                        const int edges = rng() % 4;
                        for (int k = 0; k < edges; ++k) children.append(id(rng() % 64));
                        component.properties.insert(QStringLiteral("children"), children);
                    }
                    batch.append(component);
                }
            }
            // Sample both sides of the depth boundary within the random
            // sequence, including chains without a root and empty leaves.
            if (step % 200 == 0 && rng() % 3 == 0) {
                batch.clear();
                const int depth = 48 + rng() % 6;
                const bool root = rng() & 1;
                for (int i = 0; i <= depth; ++i)
                    batch.append(column(catalog, id(root ? i : i + 1),
                        i == depth ? QJsonArray{} : QJsonArray{id(root ? i + 1 : i + 2)}));
            }
            const auto before = model->snapshot();
            const auto expected = graph_oracle::validate(before, batch, config, scope);
            if (index->synchronize(*model)) {
                const bool fast = index->accepts(batch, config, scope);
                if (fast != !expected) {
                    QJsonArray state, updates;
                    for (const auto &component : before) state.append(component.json());
                    for (const auto &component : batch) updates.append(component.json());
                    qWarning().noquote() << QJsonDocument(QJsonObject{{QStringLiteral("before"), state}, {QStringLiteral("batch"), updates}}).toJson(QJsonDocument::Compact);
                    qWarning() << "config" << config.allowMissingRoot << config.allowOrphanComponents << config.allowDanglingReferences << "scope" << scope << "fast" << fast
                               << "expected" << (expected ? expected->message : QStringLiteral("accept"));
                }
                QVERIFY2(fast == !expected, qPrintable(QStringLiteral("Index mismatch seed=%1 step=%2").arg(seed).arg(step)));
                ++indexed;
            } else index = std::make_unique<detail::ComponentGraph>();
            const auto actual = verdict([&] { detail::ComponentGraph::validateUpdate(*model, batch, config, scope); });
            QVERIFY2(actual == expected, qPrintable(QStringLiteral("Verdict mismatch seed=%1 step=%2 expected=%3 actual=%4")
                .arg(seed).arg(step).arg(expected ? expected->message : QStringLiteral("accept"), actual ? actual->message : QStringLiteral("accept"))));
            QCOMPARE(model->snapshot(), before); // Validation itself is atomic.
            if (!actual) {
                model->replaceComponents(batch);
                for (const auto &component : batch) index->changed(component.id);
                ++accepted;
            } else ++rejected;
            if (rng() % 13 == 0) {
                model->replaceComponents(batch);
                for (const auto &component : batch) index->changed(component.id);
                ++rawUpdates;
            }
            // validateTopology forwards an unnamed empty batch. Use the same
            // public validator with a named batch to avoid a GCC ASan fake-
            // stack frame stranded by exception unwinding through that wrapper.
            const auto topology = verdict([&] { model->validateComponentsUpdate(noChanges, config); });
            const auto fullTopology = graph_oracle::validate(model->snapshot(), noChanges, config, false);
            QVERIFY(topology == fullTopology);
        }
        qInfo() << "seed" << seed << "steps 10000 accepted" << accepted << "rejected" << rejected
                << "indexed" << indexed << "raw deletions" << rawDeletes << "raw updates" << rawUpdates;
        QVERIFY(accepted > 100); QVERIFY(rejected > 100); QVERIFY(indexed > 1000);
        QVERIFY(rawDeletes > 100); QVERIFY(rawUpdates > 100);
    }
    void atomicRewireMayTemporarilyExceedDepth()
    {
        auto catalog = std::make_shared<const Catalog>(Catalog::basic());
        SurfaceComponentsModel model;
        QList<ComponentModel> chain;
        for (int i = 0; i <= 48; ++i)
            chain.append(column(catalog, i == 0 ? QStringLiteral("root") : QStringLiteral("item_%1").arg(i),
                i == 48 ? QJsonArray{} : QJsonArray{QStringLiteral("item_%1").arg(i + 1)}));
        model.replaceComponents(chain);
        ValidationConfig relaxed{true, true, true, true, {}};
        detail::ComponentGraph index;
        QVERIFY(index.synchronize(model));
        const QList<ComponentModel> rewire{
            column(catalog, QStringLiteral("item_34"), {QStringLiteral("item_6")}),
            column(catalog, QStringLiteral("item_19"), {})};
        QVERIFY(!graph_oracle::validate(model.snapshot(), rewire, relaxed, true));
        QVERIFY(index.accepts(rewire, relaxed, true));
        detail::ComponentGraph::validateUpdate(model, rewire, relaxed, true);
        model.replaceComponents(rewire);
        model.validateTopology(relaxed);
    }
    void storesKeepIndependentIndices()
    {
        auto catalog = std::make_shared<const Catalog>(Catalog::basic());
        SurfaceComponentsModel original;
        ValidationConfig relaxed{true, true, true, true, {}};
        original.addComponent(column(catalog, QStringLiteral("root"), {}));
        original.validateTopology(relaxed);
        SurfaceComponentsModel copy;
        copy.replaceComponents({column(catalog, QStringLiteral("root"), {})});
        copy.validateTopology(relaxed);
        copy.replaceComponents({column(catalog, QStringLiteral("root"), {QStringLiteral("root")})});
        QVERIFY(!verdict([&] { original.validateTopology(relaxed); }));
        QVERIFY(verdict([&] { copy.validateTopology(relaxed); }));
        SurfaceComponentsModel second;
        second.replaceComponents({column(catalog, QStringLiteral("root"), {})});
        second.validateTopology(relaxed);
        original.replaceComponents({column(catalog, QStringLiteral("root"), {QStringLiteral("root")})});
        QVERIFY(!verdict([&] { second.validateTopology(relaxed); }));
        QVERIFY(verdict([&] { original.validateTopology(relaxed); }));
    }
    void depthCyclesAndScope()
    {
        auto catalog = std::make_shared<const Catalog>(Catalog::basic());
        SurfaceComponentsModel model;
        ValidationConfig relaxed{true, true, true, true, {}};
        QList<ComponentModel> chain;
        for (int i = 0; i <= 50; ++i)
            chain.append(column(catalog, i == 0 ? QStringLiteral("root") : QStringLiteral("c%1").arg(i),
                                i == 50 ? QJsonArray{} : QJsonArray{QStringLiteral("c%1").arg(i + 1)}));
        detail::ComponentGraph::validateUpdate(model, chain, relaxed, true);
        model.replaceComponents(chain);
        auto check = [&](QList<ComponentModel> batch) {
            const auto expected = graph_oracle::validate(model.snapshot(), batch, relaxed, true);
            const auto actual = verdict([&] { detail::ComponentGraph::validateUpdate(model, batch, relaxed, true); });
            QVERIFY(actual == expected);
            QVERIFY(actual.has_value());
        };
        check({column(catalog, QStringLiteral("c50"), {QStringLiteral("extra")}), column(catalog, QStringLiteral("extra"), {})});
        check({column(catalog, QStringLiteral("c50"), {QStringLiteral("root")})});
        check({column(catalog, QStringLiteral("c50"), {QStringLiteral("c50")})});
        check({column(catalog, QStringLiteral("root"), {}), column(catalog, QStringLiteral("root"), {})});
        // @index is permitted only across collection edges; a second plain
        // path to the same definition makes it invalid again.
        ComponentModel indexed{QStringLiteral("index"), QStringLiteral("Text"), catalog,
            {{QStringLiteral("text"), QJsonObject{{QStringLiteral("@call"), QStringLiteral("@index")}}}}, {}};
        auto root = column(catalog, QStringLiteral("root"), {});
        root.properties.insert(QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), indexed.id}, {QStringLiteral("path"), QStringLiteral("/items")}});
        detail::ComponentGraph::validateUpdate(model, {root, indexed}, relaxed, true);
        model.replaceComponents({root, indexed});
        check({column(catalog, QStringLiteral("root"), {indexed.id})});
    }
};
QTEST_GUILESS_MAIN(ComponentGraphTest)
#include "tst_componentgraph.moc"
