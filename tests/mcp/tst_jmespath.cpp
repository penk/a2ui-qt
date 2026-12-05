// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "testhelpers.h"
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <mcp/jmespath.h>
using namespace a2ui::mcp::detail;
namespace {
QJsonValue jsonValue(const QByteArray &text)
{
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson('[' + text + ']', &error);
    if (error.error != QJsonParseError::NoError)
        qFatal("Invalid authored JSON test value");
    return doc.array().at(0);
}
QByteArray read(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Cannot read JMESPath corpus");
    return file.readAll();
}
QString errorName(JmespathError::Code code)
{
    switch (code) {
    case JmespathError::Syntax:
        return QStringLiteral("syntax");
    case JmespathError::InvalidArity:
        return QStringLiteral("invalid-arity");
    case JmespathError::InvalidType:
        return QStringLiteral("invalid-type");
    case JmespathError::InvalidValue:
        return QStringLiteral("invalid-value");
    case JmespathError::UnknownFunction:
        return QStringLiteral("unknown-function");
    case JmespathError::Budget:
        return QStringLiteral("budget");
    }
    return {};
}
}
class JmespathTest : public QObject {
    Q_OBJECT
private slots:
    void provenance()
    {
        const QDir root(QStringLiteral(A2UI_MCP_FIXTURES "/jmespath"));
        const auto sources
            = QJsonDocument::fromJson(read(root.filePath(QStringLiteral("sources.json")))).object();
        QCOMPARE(sources.value(QStringLiteral("revision")).toString(),
            QStringLiteral("53abcc37901891cf4308fcd910eab287416c4609"));
        const auto files = sources.value(QStringLiteral("files")).toObject();
        QCOMPARE(files.size(), 16);
        for (auto it = files.begin(); it != files.end(); ++it)
            QCOMPARE(QString::fromLatin1(
                         QCryptographicHash::hash(read(root.filePath(it.key())), QCryptographicHash::Sha256)
                             .toHex()),
                it.value().toString());
        QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(
                     read(root.filePath(QStringLiteral("LICENSE"))), QCryptographicHash::Sha256)
                         .toHex()),
            sources.value(QStringLiteral("licenseSha256")).toString());
    }
    void compliance_data()
    {
        QTest::addColumn<QString>("expression");
        QTest::addColumn<QJsonValue>("given");
        QTest::addColumn<QJsonValue>("expected");
        QTest::addColumn<QString>("error");
        QTest::addColumn<QString>("benchmark");
        const QDir root(QStringLiteral(A2UI_MCP_FIXTURES "/jmespath"));
        for (const auto &name : root.entryList({ QStringLiteral("*.json") }, QDir::Files, QDir::Name)) {
            if (name == QLatin1String("sources.json"))
                continue;
            const auto groups = QJsonDocument::fromJson(read(root.filePath(name))).array();
            for (qsizetype g = 0; g < groups.size(); ++g) {
                const auto group = groups.at(g).toObject();
                const auto cases = group.value(QStringLiteral("cases")).toArray();
                for (qsizetype c = 0; c < cases.size(); ++c) {
                    const auto test = cases.at(c).toObject();
                    const auto label = name + QLatin1Char(':') + QString::number(g) + QLatin1Char(':')
                        + QString::number(c);
                    QTest::newRow(qPrintable(label))
                        << test.value(QStringLiteral("expression")).toString()
                        << group.value(QStringLiteral("given")) << test.value(QStringLiteral("result"))
                        << test.value(QStringLiteral("error")).toString()
                        << test.value(QStringLiteral("bench")).toString();
                }
            }
        }
    }
    void compliance()
    {
        QFETCH(QString, expression);
        QFETCH(QJsonValue, given);
        QFETCH(QJsonValue, expected);
        QFETCH(QString, error);
        QFETCH(QString, benchmark);
        try {
            const auto result = searchJmespath(expression, given);
            QVERIFY2(error.isEmpty(),
                qPrintable(QStringLiteral("Expected ") + error + QStringLiteral(": ") + expression));
            if (benchmark.isEmpty())
                QCOMPARE(result, expected);
        } catch (const JmespathError &failure) {
            QCOMPARE(errorName(failure.code), error);
            QVERIFY2(
                !error.isEmpty(), qPrintable(expression + QStringLiteral(": ") + failure.info().message));
        }
    }
    void budgets_data()
    {
        QTest::addColumn<QString>("expression");
        QTest::addColumn<QJsonValue>("given");
        QTest::addColumn<QString>("reason");
        QTest::newRow("expression-length") << QString(16385, QLatin1Char('a')) << QJsonValue(QJsonObject {})
                                           << QStringLiteral("expression length");
        QTest::newRow("literal-number")
            << QStringLiteral("`0.") + QString(257, QLatin1Char('0')) + QLatin1Char('`') << QJsonValue(0)
            << QStringLiteral("numeric conversion");
        QTest::newRow("string-number") << QStringLiteral("to_number(@)")
                                       << QJsonValue(QStringLiteral("0.") + QString(257, QLatin1Char('0')))
                                       << QStringLiteral("numeric conversion");
        QTest::newRow("parser-nesting")
            << QString(257, QLatin1Char('(')) + QStringLiteral("@") + QString(257, QLatin1Char(')'))
            << QJsonValue(0) << QStringLiteral("depth");
        QStringList path;
        for (int i = 0; i < 257; ++i)
            path.append(QStringLiteral("a"));
        QTest::newRow("ast-depth") << path.join(QLatin1Char('.')) << QJsonValue(QJsonObject {})
                                   << QStringLiteral("AST depth");
        QTest::newRow("result-depth")
            << QString(128, QLatin1Char('[')) + QStringLiteral("@") + QString(128, QLatin1Char(']'))
            << QJsonValue(0) << QStringLiteral("value size or depth");
        QStringList wide;
        for (int i = 0; i < 4200; ++i)
            wide.append(QStringLiteral("@"));
        QTest::newRow("wide-ast") << QLatin1Char('[') + wide.join(QLatin1Char(',')) + QLatin1Char(']')
                                  << QJsonValue(0) << QStringLiteral("AST node");
        QJsonArray rows;
        for (int i = 0; i < 20000; ++i)
            rows.append(i);
        QTest::newRow("huge-sort") << QStringLiteral("sort(@)") << QJsonValue(rows)
                                   << QStringLiteral("collection");
        QJsonArray half;
        for (int i = 0; i < 10000; ++i)
            half.append(i);
        QTest::newRow("flatten-growth")
            << QStringLiteral("[]") << QJsonValue(QJsonArray { half, half }) << QStringLiteral("collection");
        QJsonArray strings;
        for (int i = 0; i < 1000; ++i)
            strings.append(QStringLiteral("x"));
        QTest::newRow("giant-join") << QStringLiteral("join(separator, values)")
                                    << QJsonValue(QJsonObject {
                                           { QStringLiteral("separator"), QString(2000, QLatin1Char('x')) },
                                           { QStringLiteral("values"), strings } })
                                    << QStringLiteral("join growth");
        // A pipe reuses a short AST while doubling the current value at each stage.
        QString amplification = QStringLiteral("[@,@]");
        for (int i = 0; i < 20; ++i)
            amplification += QStringLiteral(" | [@,@]");
        QTest::newRow("exponential-value")
            << amplification << QJsonValue(QStringLiteral("payload")) << QStringLiteral("budget");
        QJsonValue deep = 0;
        for (int i = 0; i < 129; ++i)
            deep = QJsonArray { deep };
        QTest::newRow("input-depth") << QStringLiteral("@") << deep << QStringLiteral("depth");
        QTest::newRow("string-size") << QStringLiteral("@") << QJsonValue(QString(200000, QChar(1)))
                                     << QStringLiteral("string size");
        QJsonArray keys;
        for (int i = 0; i < 500; ++i)
            keys.append(QJsonObject {
                { QStringLiteral("key"), QString(500, QLatin1Char('x')) + QString::number(i) } });
        QTest::newRow("comparison-fuel")
            << QStringLiteral("sort_by(@, &key)") << QJsonValue(keys) << QStringLiteral("fuel");
        QJsonObject first, second;
        for (int i = 0; i < 1000; ++i) {
            first.insert(QStringLiteral("a%1").arg(i), i);
            second.insert(QStringLiteral("b%1").arg(i), i);
        }
        QTest::newRow("object-mutation-fuel")
            << QStringLiteral("merge(a,b)")
            << QJsonValue(QJsonObject { { QStringLiteral("a"), first }, { QStringLiteral("b"), second } })
            << QStringLiteral("fuel");
        QTest::newRow("result-bytes")
            << QStringLiteral("[@,@]") << QJsonValue(QString(600000, QLatin1Char('a')))
            << QStringLiteral("value size");
        QJsonArray nulls;
        for (int i = 0; i < 40000; ++i)
            nulls.append(QJsonValue(QJsonValue::Null));
        QTest::newRow("result-nodes")
            << QStringLiteral("[@,@]") << QJsonValue(nulls) << QStringLiteral("value size");
    }
    void budgets()
    {
        QFETCH(QString, expression);
        QFETCH(QJsonValue, given);
        QFETCH(QString, reason);
        QElapsedTimer timer;
        timer.start();
        JmespathStats stats;
        bool refused = false;
        try {
            searchJmespath(expression, given, {}, &stats);
        } catch (const JmespathError &failure) {
            refused = true;
            QCOMPARE(failure.code, JmespathError::Budget);
            QVERIFY2(failure.info().message.contains(reason), qPrintable(failure.info().message));
        }
        QVERIFY(refused);
        QVERIFY(timer.elapsed() < 3000);
        QVERIFY(stats.steps <= JmespathLimits {}.fuel);
        QVERIFY(stats.nodes <= JmespathLimits {}.allocatedNodes);
        QVERIFY(stats.bytes <= JmespathLimits {}.allocatedBytes);
    }
    void counters()
    {
        const auto data = jsonValue(R"({"entries":[{"name":"a","size":2},{"name":"b","size":1}]})");
        JmespathStats stats;
        QCOMPARE(
            searchJmespath(u"sort_by(entries,&size)[].name", data, {}, &stats), jsonValue(R"(["b","a"])"));
        QVERIFY(stats.steps > 0);
        QVERIFY(stats.nodes > 0);
        QVERIFY(stats.bytes > 0);
    }
    void lowerBudgets_data()
    {
        QTest::addColumn<QString>("limit");
        QTest::addColumn<qlonglong>("maximum");
        QTest::addColumn<QString>("query");
        QTest::addColumn<QString>("reason");
        QTest::newRow("evaluation-depth")
            << QStringLiteral("evaluationDepth") << qlonglong(2) << QStringLiteral("a.b.c.d.e")
            << QStringLiteral("evaluation depth");
        QTest::newRow("allocated-nodes") << QStringLiteral("allocatedNodes") << qlonglong(2)
                                         << QStringLiteral("[@,@,@]") << QStringLiteral("node allocation");
        QTest::newRow("allocated-bytes") << QStringLiteral("allocatedBytes") << qlonglong(4)
                                         << QStringLiteral("[@]") << QStringLiteral("byte allocation");
        QTest::newRow("collection-items") << QStringLiteral("collectionItems") << qlonglong(2)
                                          << QStringLiteral("[@,@,@]") << QStringLiteral("collection size");
    }
    void lowerBudgets()
    {
        QFETCH(QString, limit);
        QFETCH(qlonglong, maximum);
        QFETCH(QString, query);
        QFETCH(QString, reason);
        JmespathLimits bounds;
        if (limit == QLatin1String("evaluationDepth"))
            bounds.evaluationDepth = maximum;
        else if (limit == QLatin1String("allocatedNodes"))
            bounds.allocatedNodes = maximum;
        else if (limit == QLatin1String("allocatedBytes"))
            bounds.allocatedBytes = maximum;
        else
            bounds.collectionItems = maximum;
        JmespathStats stats;
        bool refused = false;
        try {
            searchJmespath(query, 0, bounds, &stats);
        } catch (const JmespathError &error) {
            refused = true;
            QCOMPARE(error.code, JmespathError::Budget);
            QVERIFY2(error.info().message.contains(reason), qPrintable(error.info().message));
        }
        QVERIFY(refused);
        QVERIFY(stats.steps <= bounds.fuel);
        QVERIFY(stats.nodes <= bounds.allocatedNodes);
        QVERIFY(stats.bytes <= bounds.allocatedBytes);
    }
    void unicodeAndShortCircuit()
    {
        QCOMPARE(searchJmespath(u"length(@)", QStringLiteral("a😀é")), QJsonValue(3));
        QCOMPARE(searchJmespath(u"reverse(@)", QStringLiteral("a😀é")), QJsonValue(QStringLiteral("é😀a")));
        QCOMPARE(searchJmespath(u"sort(@)", QJsonArray { QStringLiteral("😀"), QString(QChar(0xe000)) }),
            QJsonValue(QJsonArray { QString(QChar(0xe000)), QStringLiteral("😀") }));
        QCOMPARE(searchJmespath(u"`true` || unknown()", QJsonObject {}), QJsonValue(true));
        QCOMPARE(searchJmespath(u"`false` && unknown()", QJsonObject {}), QJsonValue(false));
        QVERIFY_THROWS_EXCEPTION(JmespathError, searchJmespath(u"not_null(`1`, &x)", QJsonObject {}));
        QCOMPARE(searchJmespath(u"row", jsonValue(R"({"row":{"@path":"/secret"}})")),
            jsonValue(R"({"@path":"/secret"})"));
    }
    void deepValidExpression()
    {
        QStringList path;
        for (int i = 0; i < 250; ++i)
            path.append(QStringLiteral("a"));
        QCOMPARE(searchJmespath(path.join(QLatin1Char('.')), QJsonObject {}), QJsonValue(QJsonValue::Null));
        const auto functions = QStringLiteral("to_array(").repeated(130) + QStringLiteral("@")
            + QString(130, QLatin1Char(')'));
        QCOMPARE(searchJmespath(functions, 0), QJsonValue(QJsonArray { 0 }));
    }
    void serializationChecksGrowth()
    {
        QCOMPARE(searchJmespath(u"to_string(@)",
                     QJsonArray { QStringLiteral("é"), QStringLiteral("😀"), QStringLiteral("\n") }),
            QJsonValue(QStringLiteral(R"(["é","😀","\n"] )").trimmed()));
        JmespathLimits bounds;
        bounds.valueBytes = 64;
        bool refused = false;
        try {
            searchJmespath(u"to_string(@)", QJsonArray { QString(25, QLatin1Char('"')) }, bounds);
        } catch (const JmespathError &error) {
            refused = true;
            QCOMPARE(error.code, JmespathError::Budget);
            QVERIFY(error.info().message.contains(QStringLiteral("serialization string size")));
        }
        QVERIFY(refused);
    }
    void numericConversionDoesNotParseContainers()
    {
        const auto text = QStringLiteral("[") + QStringLiteral("0,").repeated(20000) + QStringLiteral("0]");
        JmespathStats stats;
        QCOMPARE(searchJmespath(u"to_number(@)", text, {}, &stats), QJsonValue(QJsonValue::Null));
        QVERIFY(stats.nodes < 10);
        QVERIFY(stats.bytes < 1024);
        QCOMPARE(searchJmespath(u"to_number(@)", QStringLiteral(" -1.25e+2 \n")), QJsonValue(-125));
        QCOMPARE(searchJmespath(u"to_number(@)", QStringLiteral("+1")), QJsonValue(QJsonValue::Null));
        QCOMPARE(searchJmespath(u"to_number(@)", QStringLiteral("01")), QJsonValue(QJsonValue::Null));
    }
};
QTEST_GUILESS_MAIN(JmespathTest)
#include "tst_jmespath.moc"
