// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "harness.h"
#ifndef A2UI_QUICK_HARNESS
#include "data_handlers.h"
#include "processing_handlers.h"
#include "node_handlers.h"
#else
#include "quick_handlers.h"
#include "e2e_helpers.h"
#endif
#include <QtTest/QTest>
#include <algorithm>
#include <stdexcept>

using namespace conformance;
class ConformanceTest : public QObject {
    Q_OBJECT
private:
    QList<Case> cases;
    Failures failures;
    Registry handlers; 
    Manifest manifest;
    QMap<QString, Outcome> outcomes;
private slots:
    void initTestCase()
    {
        try {
#ifndef A2UI_QUICK_HARNESS
            registerDataHandlers(handlers);
            registerProcessingHandlers(handlers);
            registerNodeHandlers(handlers);
#else
            registerQuickHandlers(handlers);
#endif
            manifest.start(qEnvironmentVariable("A2UI_CONFORMANCE_MANIFEST_DIR"), QStringLiteral(A2UI_HARNESS));
            const auto index = QStringLiteral(A2UI_INDEX);
            const auto core = loadCases(index, QStringLiteral("core"));
            const auto adapter = loadCases(index, QStringLiteral("adapter"));
            auto all = core;
            all.append(adapter);
            all.append(loadCases(index, QStringLiteral("e2e")));
            const auto known = readJson(QStringLiteral(A2UI_KNOWN_FAILURES));
            if (!known.isArray())
                throw std::runtime_error("known_failures.json must be an array");
            failures = loadFailures(known.toArray(), all);
            cases = loadCases(index, QStringLiteral(A2UI_CORPUS));
#ifdef A2UI_QUICK_HARNESS
            cases.append(loadCases(index, QStringLiteral("e2e")));
#endif
            checkScopeExpectations(cases, QStringLiteral(A2UI_HARNESS), readJson(QStringLiteral(A2UI_SCOPE_EXPECTATIONS)).toObject());
            QVERIFY2(!cases.isEmpty(), "Zero recorded cases is a failure");
            for (auto it = SKIP_TEST_NAMES.cbegin(); it != SKIP_TEST_NAMES.cend(); ++it) {
                QVERIFY2(!it.value().trimmed().isEmpty(), "Transition skip needs a reason");
                QVERIFY2(std::any_of(cases.cbegin(), cases.cend(), [&](const Case &test) { return key(test) == it.key(); }), "Unknown transition skip");
            }
        } catch (const std::exception &exception) {
            QFAIL(exception.what());
        }
    }
    void execute_data()
    {
        QTest::addColumn<int>("index");
        for (qsizetype i = 0; i < cases.size(); ++i)
            QTest::newRow(qPrintable(cases[i].suite + QStringLiteral("#") + cases[i].id)) << int(i);
    }
    void execute()
    {
        QFETCH(int, index);
        const auto &test = cases[index];
        Outcome result;
        try {
#ifdef A2UI_QUICK_HARNESS
            // Validate fixture keys even when a copy is skipped because of its version.
            if (test.suite.startsWith(QLatin1String("e2e/"))) e2e::assertScenario(test.data);
#endif
            result = runCase(test, handlers, failures, QStringLiteral(A2UI_HARNESS));
        } catch (const std::exception &exception) {
            result = {QStringLiteral("failed"), QString::fromUtf8(exception.what())};
        }
        try {
            outcomes.insert(key(test), result);
            manifest.record(test, result); // Always record before asserting a failure.
        } catch (const std::exception &exception) {
            QFAIL(exception.what());
        }
        QVERIFY2(result.status != QLatin1String("failed"), qPrintable(result.reason));
        if (result.status == QLatin1String("skipped") || result.status == QLatin1String("xfailed"))
            QSKIP(qPrintable(result.status + QStringLiteral(": ") + result.reason));
    }
    void cleanupTestCase()
    {
        try {
            writeScopeReport(cases, outcomes, QStringLiteral(A2UI_HARNESS), QStringLiteral(A2UI_SCOPE_REPORT));
            manifest.finish(cases.size());
        } catch (const std::exception &exception) {
            QFAIL(exception.what());
        }
    }
};
#ifdef A2UI_QUICK_HARNESS
QTEST_MAIN(ConformanceTest)
#else
QTEST_GUILESS_MAIN(ConformanceTest)
#endif
#include "tst_conformance.moc"
