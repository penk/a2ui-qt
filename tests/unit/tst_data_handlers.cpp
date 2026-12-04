// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "data_handlers.h"
#include <QtTest/QTest>
using namespace conformance;
class DataHandlersTest : public QObject {
    Q_OBJECT
    Registry registry;
    Case modelCase(QJsonObject step) const {
        return {QStringLiteral("core/data_model.yaml"), QStringLiteral("negative_probe"),
                {{QStringLiteral("action"), QStringLiteral("data_model")}, {QStringLiteral("steps"), QJsonArray{step}}}};
    }
    Outcome run(const Case &test) const { return runCase(test, registry, {}, QStringLiteral("qt-core")); }
private slots:
    void initTestCase() { registerDataHandlers(registry); }
    void actionRegistration()
    {
        auto test = modelCase({{QStringLiteral("op"), QStringLiteral("get")}, {QStringLiteral("path"), QStringLiteral("/")}, {QStringLiteral("expect"), QJsonObject{}}});
        QCOMPARE(run(test).status, QStringLiteral("passed"));
        test.data[QStringLiteral("action")] = QStringLiteral("unknown");
        QCOMPARE(run(test).status, QStringLiteral("failed"));
        for (const auto &suite : {QStringLiteral("core/data_model_pointers.yaml"), QStringLiteral("core/data_deletion.yaml"), QStringLiteral("core/expressions.yaml")}) {
            test.suite = suite;
            for (const auto &action : {QStringLiteral("validate"), QStringLiteral("process_messages")}) {
                test.data[QStringLiteral("action")] = action;
                const auto outcome = run(test);
                QCOMPARE(outcome.status, QStringLiteral("skipped"));
                QCOMPARE(outcome.reason, QStringLiteral("Needs MessageProcessor"));
            }
        }
    }
    void realCorpusActions()
    {
        const auto cases = loadCases(QStringLiteral(A2UI_INDEX), QStringLiteral("core"));
        QMap<QString, int> passes, skips;
        for (const auto &test : cases) {
            if (!registry.hasSuite(test.suite)) continue;
            const auto outcome = run(test);
            QVERIFY2(outcome.status != QLatin1String("failed"), qPrintable(test.id + QStringLiteral(": ") + outcome.reason));
            if (outcome.status == QLatin1String("passed")) ++passes[test.suite];
            else {
                QCOMPARE(outcome.status, QStringLiteral("skipped"));
                QCOMPARE(outcome.reason, QStringLiteral("Needs MessageProcessor"));
                ++skips[test.suite];
            }
        }
        QCOMPARE(passes.value(QStringLiteral("core/data_model.yaml")), 52);
        QCOMPARE(passes.value(QStringLiteral("core/data_context.yaml")), 11);
        QCOMPARE(passes.value(QStringLiteral("core/expressions.yaml")), 105);
        QCOMPARE(skips.value(QStringLiteral("core/data_model_pointers.yaml")), 7);
        QCOMPARE(skips.value(QStringLiteral("core/data_deletion.yaml")), 7);
        QCOMPARE(skips.value(QStringLiteral("core/expressions.yaml")), 6);
    }
    void unknownFieldsFail()
    {
        const QJsonObject good{{QStringLiteral("op"), QStringLiteral("get")}, {QStringLiteral("path"), QStringLiteral("/")}, {QStringLiteral("expect"), QJsonObject{}}};
        for (const auto &field : {QStringLiteral("args"), QStringLiteral("expect_unknown"), QStringLiteral("unknown")}) {
            auto step = good; step[field] = true;
            QCOMPARE(run(modelCase(step)).status, QStringLiteral("failed"));
        }
        auto step = good; step[QStringLiteral("op")] = QStringLiteral("unknown");
        QCOMPARE(run(modelCase(step)).status, QStringLiteral("failed"));
        step = good; step[QStringLiteral("expect_type")] = QStringLiteral("unknown");
        QCOMPARE(run(modelCase(step)).status, QStringLiteral("failed"));
        Case context{QStringLiteral("core/data_context.yaml"), QStringLiteral("probe"),
                     {{QStringLiteral("action"), QStringLiteral("resolve_path")}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("path"), QStringLiteral("x")}, {QStringLiteral("unknown"), true}}}, {QStringLiteral("expect"), QStringLiteral("/x")}}};
        QCOMPARE(run(context).status, QStringLiteral("failed"));
    }
    void strictComparison()
    {
        QJsonObject step{{QStringLiteral("op"), QStringLiteral("get")}, {QStringLiteral("path"), QStringLiteral("/missing")}, {QStringLiteral("expect"), QJsonValue(QJsonValue::Null)}};
        QCOMPARE(run(modelCase(step)).status, QStringLiteral("failed"));
        step = {{QStringLiteral("op"), QStringLiteral("get")}, {QStringLiteral("path"), QStringLiteral("/")}, {QStringLiteral("expect"), QJsonArray{}}};
        QCOMPARE(run(modelCase(step)).status, QStringLiteral("failed"));
        step = {{QStringLiteral("op"), QStringLiteral("set")}, {QStringLiteral("path"), QStringLiteral("/x")}, {QStringLiteral("value"), 1}, {QStringLiteral("expect_notified"), QJsonArray{QStringLiteral("/x"), QStringLiteral("/x")}}};
        auto test = modelCase(step); test.data[QStringLiteral("watch")] = QJsonArray{QStringLiteral("/x")};
        QCOMPARE(run(test).status, QStringLiteral("failed"));
        step[QStringLiteral("expect_notified")] = QJsonArray{};
        test.data[QStringLiteral("steps")] = QJsonArray{step};
        QCOMPARE(run(test).status, QStringLiteral("failed"));
        step = {{QStringLiteral("op"), QStringLiteral("get")}, {QStringLiteral("path"), QStringLiteral("/")}, {QStringLiteral("expect"), QJsonObject{}}};
        test = modelCase(step); test.data[QStringLiteral("initial")] = QJsonObject{{QStringLiteral("extra"), 1}};
        QCOMPARE(run(test).status, QStringLiteral("failed"));
    }
    void handlerCannotSkip()
    {
        Registry bad;
        bad.registerHandler(QStringLiteral("core/data_model.yaml"), QStringLiteral("data_model"), [](const Case &) { return Outcome{QStringLiteral("skipped"), QStringLiteral("bypass")}; });
        const auto test = modelCase({{QStringLiteral("op"), QStringLiteral("dispose")}});
        QCOMPARE(runCase(test, bad, {}, QStringLiteral("qt-core")).status, QStringLiteral("failed"));
    }
};
QTEST_GUILESS_MAIN(DataHandlersTest)
#include "tst_data_handlers.moc"
