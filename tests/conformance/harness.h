// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QMap>
#include <QtCore/QSet>
#include <functional>

namespace conformance {
struct Case {
    QString suite;
    QString id;
    QJsonObject data;
    QString conversionError = {};
    QString scopeNote = {};
};
struct Outcome {
    QString status;
    QString reason;
    QString category = {};
};
using Handler = std::function<Outcome(const Case &)>;
class Registry : public QMap<QString, Handler> {
public:
    using QMap<QString, Handler>::QMap;
    void registerHandler(QString suite, QString action, Handler handler) {
        actions.insert({std::move(suite), std::move(action)}, std::move(handler));
    }
    const Handler *handler(const Case &test) const {
        const auto found = actions.constFind({test.suite, test.data.value(QStringLiteral("action")).toString()});
        if (found != actions.cend()) return &found.value();
        const auto fallback = constFind(test.suite);
        return fallback == cend() ? nullptr : &fallback.value();
    }
    bool hasSuite(const QString &suite) const {
        if (contains(suite)) return true;
        for (auto it = actions.cbegin(); it != actions.cend(); ++it) if (it.key().first == suite) return true;
        return false;
    }
private:
    QMap<QPair<QString, QString>, Handler> actions;
};
using Failures = QMap<QString, QString>;
inline const QSet<QString> SUPPORTED_PROTOCOL_VERSIONS{QStringLiteral("1.0")};
inline const QMap<QString, QString> SKIP_TEST_NAMES{};
QString key(const Case &test);
QJsonValue readJson(const QString &path);
QList<Case> loadCases(const QString &indexPath, const QString &corpus);
Failures loadFailures(const QJsonArray &entries, const QList<Case> &allCases);
QString versionSkip(const Case &test);
struct ScopeDecision {
    QString category;
    QString reason;
    bool outOfScope = false;
};
ScopeDecision scopeDecision(const Case &test, const QString &harness);
QString scopeReason(const Case &test, const QString &harness);
QString pendingScopeNote(const Case &test);
QJsonObject scopeCounts(const QList<Case> &cases, const QString &harness);
void checkScopeExpectations(const QList<Case> &cases, const QString &harness,
                            const QJsonObject &expectations);
void writeScopeReport(const QList<Case> &cases, const QMap<QString, Outcome> &outcomes,
                      const QString &harness, const QString &path);
Outcome runCase(const Case &test, const Registry &handlers, const Failures &failures,
                const QString &harness);
void validateOutcome(const Outcome &outcome);

class Manifest {
public:
    void start(const QString &directory, const QString &harness, const QString &suffix = {});
    void record(const Case &test, const Outcome &outcome);
    void finish(qsizetype expected);
private:
    QFile file;
    QString harness;
    QString receipt;
    QSet<QString> seen;
};
}
