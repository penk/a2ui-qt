// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "harness.h"
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonParseError>
#include <QtCore/QSaveFile>
#include <stdexcept>

namespace conformance {
namespace {
[[noreturn]] void error(const QString &message)
{
    throw std::runtime_error(message.toStdString());
}
QString requiredString(const QJsonObject &object, const QString &name)
{
    const auto value = object.value(name);
    if (!value.isString() || value.toString().trimmed().isEmpty())
        error(QStringLiteral("Missing/non-string %1").arg(name));
    return value.toString();
}
}
QString key(const Case &test)
{
    // JSON encoding prevents ambiguous suite/case delimiter collisions.
    return QString::fromUtf8(QJsonDocument(QJsonArray{test.suite, test.id}).toJson(QJsonDocument::Compact));
}
QJsonValue readJson(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        error(QStringLiteral("Cannot open %1: %2").arg(path, file.errorString()));
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError)
        error(QStringLiteral("Invalid JSON %1: %2").arg(path, parse.errorString()));
    if (doc.isArray())
        return doc.array();
    return doc.object();
}
QList<Case> loadCases(const QString &indexPath, const QString &corpus)
{
    const auto index = readJson(indexPath).toObject();
    const auto suites = index.value(QStringLiteral("suites")).toArray();
    const auto selected = index.value(QStringLiteral("corpora")).toObject().value(corpus).toArray();
    if (selected.isEmpty())
        error(QStringLiteral("Empty or missing corpus %1").arg(corpus));
    QList<Case> result;
    QSet<QString> seen;
    QSet<QString> loadedSuites;
    for (const auto &entry : suites) {
        const auto suite = entry.toObject();
        const auto name = requiredString(suite, QStringLiteral("suite"));
        if (!selected.contains(name))
            continue;
        if (loadedSuites.contains(name))
            error(QStringLiteral("Duplicate suite %1").arg(name));
        loadedSuites.insert(name);
        const auto data = readJson(QDir(QFileInfo(indexPath).absolutePath()).filePath(requiredString(suite, QStringLiteral("json"))));
        const auto cases = data.isArray() ? data.toArray() : data.toObject().value(QStringLiteral("tests")).toArray();
        const auto rows = suite.value(QStringLiteral("cases")).toArray();
        if (rows.isEmpty() || rows.size() != cases.size())
            error(QStringLiteral("Empty or incomplete suite index %1").arg(name));
        QSet<int> ordinals;
        for (const auto &row : rows) {
            const auto descriptor = row.toObject();
            const int ordinal = descriptor.value(QStringLiteral("ordinal")).toInt(-1);
            if (ordinal < 0 || ordinal >= cases.size() || ordinals.contains(ordinal) || !cases[ordinal].isObject())
                error(QStringLiteral("Invalid case ordinal in %1").arg(name));
            ordinals.insert(ordinal);
            Case test{name, requiredString(descriptor, QStringLiteral("id")), cases[ordinal].toObject(), descriptor.value(QStringLiteral("conversionError")).toString()};
            if (test.suite == QLatin1String("core/node_resolution.yaml")) {
                auto fixturePath = test.data.value(QStringLiteral("fixture")).toString();
                if (!fixturePath.endsWith(QLatin1String(".yaml")))
                    error(QStringLiteral("Missing/unknown node fixture: %1").arg(test.id));
                fixturePath.chop(5);
                fixturePath += QStringLiteral(".json");
                const auto fixture = readJson(QDir(QFileInfo(indexPath).absolutePath()).filePath(fixturePath)).toObject();
                const auto catalog = QDir::cleanPath(requiredString(fixture, QStringLiteral("catalog")));
                if (catalog.endsWith(QLatin1String("/catalogs/basic/v0_9_1/catalog.json")))
                    test.scopeNote = QStringLiteral("fixture uses the v0.9.1 basic catalog; pre-1.0 syntax is out of scope");
            }
            if (seen.contains(key(test)))
                error(QStringLiteral("Duplicate case %1#%2").arg(name, test.id));
            seen.insert(key(test));
            result.append(test);
        }
    }
    if (loadedSuites.size() != selected.size() || result.isEmpty())
        error(QStringLiteral("Missing suite or zero cases in %1").arg(corpus));
    return result;
}
Failures loadFailures(const QJsonArray &entries, const QList<Case> &allCases)
{
    QSet<QString> existing;
    for (const auto &test : allCases)
        existing.insert(key(test));
    Failures result;
    for (const auto &entry : entries) {
        const auto object = entry.toObject();
        const Case test{requiredString(object, QStringLiteral("suite")), requiredString(object, QStringLiteral("case")), {}};
        const auto reason = requiredString(object, QStringLiteral("reason"));
        const auto target = requiredString(object, QStringLiteral("target"));
        if (object.size() != 4 || !existing.contains(key(test)) || result.contains(key(test)))
            error(QStringLiteral("Unknown, duplicate or malformed known failure: %1#%2").arg(test.suite, test.id));
        result.insert(key(test), reason + QStringLiteral(" (target: %1)").arg(target));
    }
    return result;
}
void validateOutcome(const Outcome &outcome)
{
    static const QSet<QString> statuses{QStringLiteral("passed"), QStringLiteral("failed"), QStringLiteral("skipped"), QStringLiteral("xfailed")};
    if (!statuses.contains(outcome.status))
        error(QStringLiteral("Invalid result status %1").arg(outcome.status));
    if (outcome.status != QLatin1String("passed") && outcome.reason.trimmed().isEmpty())
        error(QStringLiteral("Missing reason for %1").arg(outcome.status));
}
Outcome runCase(const Case &test, const Registry &handlers, const Failures &failures, const QString &harness)
{
    Outcome result;
    const auto decision = scopeDecision(test, harness);
    if (decision.outOfScope) {
        result = {QStringLiteral("skipped"), decision.reason, decision.category};
    } else if (SKIP_TEST_NAMES.contains(key(test))) {
        result = {QStringLiteral("skipped"), SKIP_TEST_NAMES.value(key(test)), QStringLiteral("transition")};
    } else if (!handlers.handler(test)) {
        if (handlers.hasSuite(test.suite) && decision.reason != QLatin1String("Needs MessageProcessor"))
            result = {QStringLiteral("failed"), QStringLiteral("Unknown action for registered suite")};
        else
            result = {QStringLiteral("skipped"), decision.reason, decision.category};
    } else {
        try {
            if (!test.conversionError.isEmpty())
                error(QStringLiteral("Fixture conversion refused; implement a faithful input representation before enabling this handler: %1").arg(test.conversionError));
            result = (*handlers.handler(test))(test);
            if (result.status != QLatin1String("passed") && result.status != QLatin1String("failed"))
                error(QStringLiteral("Handler must return passed/failed"));
            validateOutcome(result);
        } catch (const std::exception &exception) {
            result = {QStringLiteral("failed"), QString::fromUtf8(exception.what())};
        } catch (...) {
            result = {QStringLiteral("failed"), QStringLiteral("Unknown exception in handler")};
        }
    }
    if (result.status == QLatin1String("skipped") && !test.conversionError.isEmpty())
        result.reason += QStringLiteral("; fixture conversion refused: %1; original YAML retained").arg(test.conversionError);
    if (failures.contains(key(test))) {
        if (result.status == QLatin1String("failed"))
            result = {QStringLiteral("xfailed"), failures.value(key(test)) + QStringLiteral(": ") + result.reason};
        else
            result = {QStringLiteral("failed"), QStringLiteral("Strict xfail: expected failure but got %1: %2").arg(result.status, failures.value(key(test)))};
    }
    validateOutcome(result);
    return result;
}
void Manifest::start(const QString &directory, const QString &name, const QString &suffix)
{
    harness = name;
    const auto filename = name + (suffix.isEmpty() ? QString{} : QLatin1Char('-') + suffix);
    seen.clear();
    if (directory.isEmpty())
        return;
    if (!QDir().mkpath(directory))
        error(QStringLiteral("Cannot create manifest directory %1").arg(directory));
    receipt = QDir(directory).filePath(filename + QStringLiteral(".complete"));
    if (QFile::exists(receipt) && !QFile::remove(receipt))
        error(QStringLiteral("Cannot remove stale completion receipt"));
    file.setFileName(QDir(directory).filePath(filename + QStringLiteral(".jsonl")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        error(QStringLiteral("Cannot truncate manifest: %1").arg(file.errorString()));
}
void Manifest::record(const Case &test, const Outcome &outcome)
{
    validateOutcome(outcome);
    if (seen.contains(key(test)))
        error(QStringLiteral("Duplicate manifest case %1#%2").arg(test.suite, test.id));
    if (test.suite.isEmpty() || test.id.isEmpty() || harness.isEmpty())
        error(QStringLiteral("Missing manifest identity"));
    seen.insert(key(test));
    if (!file.isOpen())
        return;
    QJsonObject record{{QStringLiteral("harness"), harness}, {QStringLiteral("suite"), test.suite},
                       {QStringLiteral("case"), test.id}, {QStringLiteral("status"), outcome.status}};
    if (!outcome.reason.isEmpty())
        record.insert(QStringLiteral("reason"), outcome.reason);
    const auto line = QJsonDocument(record).toJson(QJsonDocument::Compact) + '\n';
    if (file.write(line) != line.size() || !file.flush())
        error(QStringLiteral("Cannot flush manifest"));
}
void Manifest::finish(qsizetype expected)
{
    if (expected <= 0 || seen.size() != expected)
        error(QStringLiteral("Incomplete manifest or zero recorded cases"));
    if (!file.isOpen())
        return;
    if (!file.flush())
        error(QStringLiteral("Cannot flush manifest at completion"));
    file.close();
    QSaveFile completion(receipt);
    if (!completion.open(QIODevice::WriteOnly))
        error(QStringLiteral("Cannot create completion receipt"));
    const auto count = QByteArray::number(expected) + '\n';
    if (completion.write(count) != count.size() || !completion.commit())
        error(QStringLiteral("Cannot commit completion receipt"));
}
}
