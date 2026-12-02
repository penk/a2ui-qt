// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/validation/schema.h>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>
using namespace a2ui;
static QJsonDocument read(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("missing fixture");
    return QJsonDocument::fromJson(file.readAll());
}
class SuiteTest : public QObject {
    Q_OBJECT
private slots:
    void required();
    void formats_data();
    void formats();
};
void SuiteTest::required()
{
    const QString root = QStringLiteral(A2UI_SCHEMA_SUITE);
    const auto expectations = read(QStringLiteral(A2UI_SCHEMA_REFUSALS)).object();
    QSet<QString> observed;
    SchemaRegistry registry;
    QDirIterator it(root + QStringLiteral("/remotes"), {QStringLiteral("*.json")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto path = it.next();
        const auto doc = read(path);
        if (doc.isNull()) continue; // Deliberately malformed remotes from other dialects.
        const auto rel = QDir(root + QStringLiteral("/remotes")).relativeFilePath(path);
        if (rel.startsWith(QLatin1String("draft")) && !rel.startsWith(QLatin1String("draft2020-12/"))) continue;
        registry.add(QUrl(QStringLiteral("http://localhost:1234/") + rel),
                     doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()));
    }
    SchemaValidator validator;
    int passed = 0, refused = 0, total = 0;
    const QDir directory(root + QStringLiteral("/tests/draft2020-12"));
    const auto files = directory.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    QCOMPARE(files.size(), 46);
    for (const auto &name : files) {
        int filePassed = 0, fileRefused = 0;
        for (const auto &group : read(directory.filePath(name)).array()) {
            const auto g = group.toObject();
            const auto context = name + QLatin1Char('/') + g.value(QStringLiteral("description")).toString();
            const auto tests = g.value(QStringLiteral("tests")).toArray();
            total += int(tests.size());
            CompiledSchema program;
            try {
                program = validator.compile(g.value(QStringLiteral("schema")), registry);
            } catch (const A2uiCatalogError &error) {
                QVERIFY2(expectations.contains(context), qPrintable(context + QStringLiteral(": ") + error.info().message));
                const auto expected = expectations.value(context).toObject();
                QVERIFY2(error.info().message.contains(expected.value(QStringLiteral("reason")).toString()), qPrintable(error.info().message));
                QJsonArray descriptions;
                for (const auto &test : tests) descriptions.append(test.toObject().value(QStringLiteral("description")));
                QCOMPARE(descriptions, expected.value(QStringLiteral("tests")).toArray());
                observed.insert(context);
                refused += int(tests.size());
                fileRefused += int(tests.size());
                continue;
            }
            QVERIFY2(!expectations.contains(context), qPrintable(QStringLiteral("Stale refusal expectation: ") + context));
            for (const auto &test : tests) {
                const auto t = test.toObject();
                const auto label = context + QLatin1Char('/') + t.value(QStringLiteral("description")).toString();
                const bool valid = validator.isValid(program, t.value(QStringLiteral("data")));
                QVERIFY2(valid == t.value(QStringLiteral("valid")).toBool(), qPrintable(label));
                // Diagnostics must describe the same verdict as the fast path.
                QCOMPARE(validator.validate(program, t.value(QStringLiteral("data"))).isEmpty(), valid);
                ++passed;
                ++filePassed;
            }
        }
        qInfo().noquote() << name << "passed" << filePassed << "refused" << fileRefused;
    }
    QCOMPARE(total, 1271);
    QCOMPARE(observed.size(), expectations.size());
    qInfo("Required draft2020-12: %d passed, %d compilation refusals, 0 wrong verdicts (%d total)", passed, refused, total);
}
void SuiteTest::formats_data()
{
    QTest::addColumn<QString>("name");
    for (const auto &name : {"date", "time", "date-time"})
        QTest::newRow(name) << QString::fromLatin1(name);
}
void SuiteTest::formats()
{
    QFETCH(QString, name);
    SchemaValidator validator;
    int passed = 0;
    const auto path = QStringLiteral(A2UI_SCHEMA_SUITE)
        + QStringLiteral("/tests/draft2020-12/optional/format/") + name + QStringLiteral(".json");
    for (const auto &group : read(path).array()) {
        const auto g = group.toObject();
        const auto program = validator.compile(g.value(QStringLiteral("schema")), {});
        for (const auto &test : g.value(QStringLiteral("tests")).toArray()) {
            const auto t = test.toObject();
            const auto value = t.value(QStringLiteral("data"));
            const auto label = name + QLatin1Char('/') + t.value(QStringLiteral("description")).toString();
            const bool valid = validator.isValid(program, value, true);
            QVERIFY2(valid == t.value(QStringLiteral("valid")).toBool(), qPrintable(label));
            QCOMPARE(validator.validate(program, value, true).isEmpty(), valid);
            QVERIFY(validator.isValid(program, value));
            ++passed;
        }
    }
    QVERIFY(passed > 0);
    qInfo().noquote() << name << "format:" << passed << "passed, 0 wrong verdicts";
}
QTEST_GUILESS_MAIN(SuiteTest)
#include "tst_jsonschema_suite.moc"
