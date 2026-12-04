// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "harness.h"
#include <core/version.h>
#include <transport/version.h>
#include <QtCore/QTemporaryDir>
#include <QtCore/QFileInfo>
#include <QtTest/QTest>
#include <stdexcept>

using namespace conformance;
class HarnessTest : public QObject {
    Q_OBJECT
    const Case test{QStringLiteral("core/data_model.yaml"), QStringLiteral("example"), {}};
    QJsonObject known() const
    {
        return {{QStringLiteral("suite"), test.suite}, {QStringLiteral("case"), test.id},
                {QStringLiteral("reason"), QStringLiteral("A real defect")}, {QStringLiteral("target"), QStringLiteral("later")}};
    }
private slots:
    void versionsLink()
    {
        QCOMPARE(a2ui::version(), QStringLiteral(A2UI_EXPECTED_VERSION));
        QCOMPARE(a2ui::transport::version(), a2ui::version());
    }
    void xfailAndStrictXfail()
    {
        const auto failures = loadFailures(QJsonArray{known()}, {test});
        Registry registry;
        registry.insert(test.suite, [](const Case &) { return Outcome{QStringLiteral("failed"), QStringLiteral("actual failure")}; });
        QCOMPARE(runCase(test, registry, failures, QStringLiteral("qt-core")).status, QStringLiteral("xfailed"));
        registry[test.suite] = [](const Case &) { return Outcome{QStringLiteral("passed"), {}}; };
        const auto result = runCase(test, registry, failures, QStringLiteral("qt-core"));
        QCOMPARE(result.status, QStringLiteral("failed"));
        QVERIFY(result.reason.contains(QStringLiteral("Strict xfail")));
        // An unsupported case cannot hide a known failure either.
        QCOMPARE(runCase(test, {}, failures, QStringLiteral("qt-core")).status, QStringLiteral("failed"));
        QCOMPARE(runCase(test, registry, {}, QStringLiteral("qt-core")).status, QStringLiteral("passed"));
    }
    void invalidKnownFailures()
    {
        auto entry = known();
        entry[QStringLiteral("case")] = QStringLiteral("unknown");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, loadFailures(QJsonArray{entry}, {test}));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, loadFailures(QJsonArray{known(), known()}, {test}));
        for (const auto &field : {QStringLiteral("reason"), QStringLiteral("target")}) {
            entry = known();
            entry.remove(field);
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, loadFailures(QJsonArray{entry}, {test}));
            entry[field] = QStringLiteral("  ");
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, loadFailures(QJsonArray{entry}, {test}));
        }
    }
    void versionsAreFilteredPerCase()
    {
        auto mixed = test;
        mixed.data = {{QStringLiteral("catalog"), QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("v0.9")}}}};
        QVERIFY(!versionSkip(mixed).isEmpty());
        mixed.data[QStringLiteral("protocolVersion")] = QStringLiteral("1.0");
        QVERIFY(versionSkip(mixed).isEmpty());
        bool called = false;
        Registry registry{{test.suite, [&](const Case &) { called = true; return Outcome{QStringLiteral("passed"), {}}; }}};
        mixed.data[QStringLiteral("protocolVersion")] = QStringLiteral("v0.9.1");
        QCOMPARE(runCase(mixed, registry, {}, QStringLiteral("qt-core")).status, QStringLiteral("skipped"));
        QVERIFY(!called);
    }
    void realVersionNeutralCasesReachHandlers()
    {
        const auto core = loadCases(QStringLiteral(A2UI_INDEX), QStringLiteral("core"));
        QMap<QString, int> reached;
        Registry handlers;
        for (const auto &suite : {QStringLiteral("core/data_model.yaml"), QStringLiteral("core/data_context.yaml")})
            handlers[suite] = [&](const Case &candidate) {
                ++reached[candidate.suite];
                return Outcome{QStringLiteral("passed"), {}};
            };
        int neutral = 0;
        int legacy = 0;
        for (const auto &candidate : core) {
            if (handlers.contains(candidate.suite)) {
                ++neutral;
                QCOMPARE(candidate.data.value(QStringLiteral("catalog")).toObject().value(QStringLiteral("protocolVersion")).toString(), QStringLiteral("v0.9"));
                QVERIFY(versionSkip(candidate).isEmpty());
                QCOMPARE(runCase(candidate, handlers, {}, QStringLiteral("qt-core")).status, QStringLiteral("passed"));
                const auto unimplemented = runCase(candidate, {}, {}, QStringLiteral("qt-core"));
                QCOMPARE(unimplemented.category, QStringLiteral("not-implemented.data"));
                QVERIFY(unimplemented.reason.startsWith(QLatin1String("Data")));
            } else if (candidate.suite == QLatin1String("core/validator_v0_9.yaml")) {
                ++legacy;
                bool called = false;
                const Registry validator{{candidate.suite, [&](const Case &) {
                    called = true;
                    return Outcome{QStringLiteral("passed"), {}};
                }}};
                QCOMPARE(runCase(candidate, validator, {}, QStringLiteral("qt-core")).status, QStringLiteral("skipped"));
                QVERIFY(!called);
            }
        }
        QCOMPARE(neutral, 63);
        QCOMPARE(reached.value(QStringLiteral("core/data_model.yaml")), 52);
        QCOMPARE(reached.value(QStringLiteral("core/data_context.yaml")), 11);
        QCOMPARE(legacy, 40);
        qInfo("Real index: 63/63 version-neutral cases reached handlers; 40 legacy validator cases skipped");
    }
    void unknownVersionIsAnErrorEvenForNeutralActions()
    {
        auto candidate = test;
        candidate.data[QStringLiteral("action")] = QStringLiteral("data_model");
        for (const auto &version : {QStringLiteral("v1.0"), QStringLiteral("1.0.0"), QStringLiteral("0.9"), QStringLiteral("unknown")}) {
            candidate.data[QStringLiteral("protocolVersion")] = version;
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, versionSkip(candidate));
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, runCase(candidate, {}, {}, QStringLiteral("qt-core")));
        }
        for (const auto &version : {QStringLiteral("v0.8"), QStringLiteral("v0.9"), QStringLiteral("v0.9.1")}) {
            candidate.data[QStringLiteral("protocolVersion")] = version;
            QVERIFY(versionSkip(candidate).isEmpty());
            candidate.data[QStringLiteral("action")] = QStringLiteral("validate");
            QVERIFY(!versionSkip(candidate).isEmpty()); // Exemption requires BOTH suite and action.
            candidate.data[QStringLiteral("action")] = QStringLiteral("data_model");
            candidate.suite = QStringLiteral("core/validator_v0_9.yaml");
            QVERIFY(!versionSkip(candidate).isEmpty());
            candidate.suite = test.suite;
        }
    }
    void pendingDecisionsComeFromRealCasesAndFixtures()
    {
        const auto core = loadCases(QStringLiteral(A2UI_INDEX), QStringLiteral("core"));
        int nodes = 0;
        int legacyFixtures = 0;
        int booleanValidators = 0;
        for (const auto &candidate : core) {
            const auto decision = scopeDecision(candidate, QStringLiteral("qt-core"));
            if (candidate.suite == QLatin1String("core/node_resolution.yaml")) {
                ++nodes;
                if (!pendingScopeNote(candidate).isEmpty()) {
                    QCOMPARE(decision.category, QStringLiteral("out-of-scope.legacy-syntax"));
                    QVERIFY(decision.outOfScope);
                    ++legacyFixtures;
                    QVERIFY(decision.reason.contains(QStringLiteral("fixture uses the v0.9.1 basic catalog; pre-1.0 syntax is out of scope")));
                } else { QVERIFY(!decision.outOfScope); QCOMPARE(decision.category, QStringLiteral("not-implemented.nodes")); }
            } else if (candidate.suite == QLatin1String("core/functions.yaml") && !pendingScopeNote(candidate).isEmpty()) {
                ++booleanValidators;
                QCOMPARE(decision.category, QStringLiteral("out-of-scope.legacy-syntax"));
                QVERIFY(decision.outOfScope);
                QVERIFY(decision.reason.contains(QStringLiteral("expects pre-1.0 boolean result; pre-1.0 syntax is out of scope")));
            }
        }
        QCOMPARE(nodes, 32);
        QCOMPARE(legacyFixtures, 24);
        QCOMPARE(booleanValidators, 21);
        qInfo("Real index: 24/32 node cases use v0.9.1 basic catalog fixtures; 21 unversioned validation-function cases expect booleans");
    }
    void scopeExpectationsAndReports()
    {
        const auto core = loadCases(QStringLiteral(A2UI_INDEX), QStringLiteral("core"));
        auto adapter = loadCases(QStringLiteral(A2UI_INDEX), QStringLiteral("adapter"));
        const auto e2e = loadCases(QStringLiteral(A2UI_INDEX), QStringLiteral("e2e"));
        QCOMPARE(e2e.size(), 8);
        adapter.append(e2e);
        const auto expected = readJson(QStringLiteral(A2UI_SCOPE_EXPECTATIONS)).toObject();
        checkScopeExpectations(core, QStringLiteral("qt-core"), expected);
        // Timing is an execution opt-in, not a permanent scope exclusion.
        QVERIFY(expected.value(QStringLiteral("qt-core")).toObject()
                    .value(QStringLiteral("core/message_processor_scaling.yaml")).toObject().isEmpty());
        int timing = 0;
        for (const auto &candidate : core) {
            if (candidate.suite == QLatin1String("core/message_processor_scaling.yaml")) {
                ++timing;
                QVERIFY(!scopeDecision(candidate, QStringLiteral("qt-core")).outOfScope);
            }
        }
        QCOMPARE(timing, 3);
        checkScopeExpectations(adapter, QStringLiteral("qt-quick"), expected);
        auto changed = expected;
        auto suites = changed.value(QStringLiteral("qt-core")).toObject();
        suites[QStringLiteral("core/data_model.yaml")] = QJsonObject{{QStringLiteral("out-of-scope.version"), 52}};
        changed[QStringLiteral("qt-core")] = suites;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, checkScopeExpectations(core, QStringLiteral("qt-core"), changed));
        changed = expected;
        suites = changed.value(QStringLiteral("qt-core")).toObject();
        suites.remove(QStringLiteral("core/catalog.yaml"));
        changed[QStringLiteral("qt-core")] = suites;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, checkScopeExpectations(core, QStringLiteral("qt-core"), changed));
        changed = expected;
        suites = changed.value(QStringLiteral("qt-core")).toObject();
        suites[QStringLiteral("unknown/suite.yaml")] = QJsonObject{};
        changed[QStringLiteral("qt-core")] = suites;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, checkScopeExpectations(core, QStringLiteral("qt-core"), changed));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QMap<QString, Outcome> outcomes;
        for (const auto &candidate : core)
            outcomes[key(candidate)] = runCase(candidate, {}, {}, QStringLiteral("qt-core"));
        const auto path = dir.filePath(QStringLiteral("scope.md"));
        writeScopeReport(core, outcomes, QStringLiteral("qt-core"), path);
        QFile report(path);
        QVERIFY(report.open(QIODevice::ReadOnly));
        const auto bytes = report.readAll();
        QVERIFY(bytes.contains("| `core/data_model.yaml` | not-implemented.data | 52 |"));
        QVERIFY(bytes.contains("| `core/catalog.yaml` | out-of-scope.version | 24 |"));
        QVERIFY(bytes.contains("fixture uses the v0.9.1 basic catalog; pre-1.0 syntax is out of scope | 24 |"));
        QVERIFY(bytes.contains("expects pre-1.0 boolean result; pre-1.0 syntax is out of scope | 21 |"));
    }
    void conversionRefusalCannotReachAHandler()
    {
        auto opaque = test;
        opaque.conversionError = QStringLiteral("NaN is not JSON");
        bool called = false;
        Registry registry{{test.suite, [&](const Case &) { called = true; return Outcome{QStringLiteral("passed"), {}}; }}};
        QCOMPARE(runCase(opaque, registry, {}, QStringLiteral("qt-core")).status, QStringLiteral("failed"));
        QVERIFY(!called);
        const auto result = runCase(opaque, {}, {}, QStringLiteral("qt-core"));
        QCOMPARE(result.status, QStringLiteral("skipped"));
        QVERIFY(result.reason.contains(opaque.conversionError));
    }
    void manifestLifecycle()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto filename = dir.filePath(QStringLiteral("unit.jsonl"));
        const auto receipt = dir.filePath(QStringLiteral("unit.complete"));
        {
            Manifest manifest;
            manifest.start(dir.path(), QStringLiteral("unit"));
            manifest.record(test, {QStringLiteral("failed"), QStringLiteral("deliberate failure")});
            QFile read(filename);
            QVERIFY(read.open(QIODevice::ReadOnly));
            QVERIFY(read.readAll().contains("failed")); // Visible before finish, including failures.
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, manifest.record(test, {QStringLiteral("passed"), {}}));
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, manifest.finish(2));
            QVERIFY(!QFile::exists(receipt));
            manifest.finish(1);
            QVERIFY(QFile::exists(receipt));
        }
        {
            Manifest next;
            next.start(dir.path(), QStringLiteral("unit"));
            QVERIFY(!QFile::exists(receipt));
            QCOMPARE(QFileInfo(filename).size(), 0);
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, next.finish(0));
            // Simulated interruption: no receipt is committed on destruction.
        }
        QVERIFY(!QFile::exists(receipt));
    }
    void missingReasonsAndBadHandler()
    {
        for (const auto &status : {QStringLiteral("skipped"), QStringLiteral("xfailed"), QStringLiteral("failed")})
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, validateOutcome({status, {}}));
        Registry registry{{test.suite, [](const Case &) { return Outcome{QStringLiteral("skipped"), QStringLiteral("handler bypass")}; }}};
        QCOMPARE(runCase(test, registry, {}, QStringLiteral("qt-core")).status, QStringLiteral("failed"));
        registry[test.suite] = [](const Case &) -> Outcome { throw std::runtime_error("exception"); };
        QCOMPARE(runCase(test, registry, {}, QStringLiteral("qt-core")).status, QStringLiteral("failed"));
    }
};
QTEST_GUILESS_MAIN(HarnessTest)
#include "tst_harness.moc"
