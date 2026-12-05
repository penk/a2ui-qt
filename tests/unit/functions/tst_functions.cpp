// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/catalog/functions/regex.h>
#include <core/catalog/functions/value_functions.h>
#include <core/common/errors.h>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>
using namespace a2ui;
static QJsonArray corpus()
{
    QFile file(QStringLiteral(A2UI_FUNCTIONS));
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("missing converted corpus");
    return QJsonDocument::fromJson(file.readAll()).array();
}
class FunctionsTest : public QObject {
    Q_OBJECT
private slots:
    void regexCorpus_data();
    void regexCorpus();
    void pureCorpus_data();
    void pureCorpus();
    void validationResults();
    void dialectEdges();
    void boundedRepeatSafety_data();
    void boundedRepeatSafety();
    void boundedRepeatTiming();
    void locales();
};
void FunctionsTest::regexCorpus_data()
{
    QTest::addColumn<QJsonObject>("test");
    for (auto c : corpus()) {
        const auto row = c.toObject();
        if (row.value(QStringLiteral("function")) == QLatin1String("regex"))
            QTest::newRow(qPrintable(row.value(QStringLiteral("name")).toString())) << row;
    }
}
void FunctionsTest::regexCorpus()
{
    QFETCH(QJsonObject, test);
    const auto args = test.value(QStringLiteral("args")).toObject();
    const auto error = test.value(QStringLiteral("expectError")).toObject();
    const auto expected = test.value(QStringLiteral("expect"));
    try {
        if (expected.isBool()) {
            // Version-neutral matcher API. This does not implement a legacy function return shape.
            QCOMPARE(regexMatches(args.value(QStringLiteral("pattern")).toString(), args.value(QStringLiteral("value")).toString()), expected.toBool());
        } else {
            const auto result = evaluateValueFunction(u"regex", args);
            QVERIFY2(error.isEmpty(), "Expected ExpressionError");
            QCOMPARE(result, expected);
        }
    } catch (const A2uiExpressionError &e) {
        QVERIFY2(!error.isEmpty(), e.what());
        QCOMPARE(e.info().category, error.value(QStringLiteral("category")).toString());
        if (error.contains(QStringLiteral("message"))) QVERIFY(e.info().message.contains(error.value(QStringLiteral("message")).toString()));
    }
}
void FunctionsTest::pureCorpus_data()
{
    QTest::addColumn<QJsonObject>("test");
    for (auto c : corpus()) {
        auto row = c.toObject();
        if (row.value(QStringLiteral("action")) == QLatin1String("evaluate_function")
            && row.value(QStringLiteral("function")) != QLatin1String("regex"))
            QTest::newRow(qPrintable(row.value(QStringLiteral("name")).toString())) << row;
    }
}
void FunctionsTest::pureCorpus()
{
    QFETCH(QJsonObject, test);
    const auto name = test.value(QStringLiteral("function")).toString();
    const auto version = test.value(QStringLiteral("protocolVersion")).toString();
    if (test.contains(QStringLiteral("surface")) || test.contains(QStringLiteral("catalogPaths")))
        QSKIP("Surface/catalog dispatch and recursive argument resolution belong to the context layer, outside M2A");
    if (name == QLatin1String("formatString")) QSKIP("M1/context function; not a pure value function");
    if (name == QLatin1String("openUrl")) QSKIP("Host/activation function, outside M2A");
    if (version.startsWith(QLatin1String("v0."))) QSKIP("Explicit legacy function case; v1.0 only");
    if (test.value(QStringLiteral("expect")).isBool()
        && QStringList{QStringLiteral("required"), QStringLiteral("email"), QStringLiteral("length"), QStringLiteral("numeric")}.contains(name))
        QSKIP("Legacy boolean validator expectation conflicts with v1.0 ValidationResult; unchanged assertion retained");
    const auto error = test.value(QStringLiteral("expectError")).toObject();
    try {
        const auto result = evaluateValueFunction(name, test.value(QStringLiteral("args")).toObject());
        QVERIFY2(error.isEmpty(), "Expected ExpressionError");
        QCOMPARE(result, test.value(QStringLiteral("expect")));
    } catch (const A2uiExpressionError &e) {
        QVERIFY2(!error.isEmpty(), e.what());
        QCOMPARE(e.info().category, error.value(QStringLiteral("category")).toString());
        if (error.contains(QStringLiteral("message"))) QVERIFY(e.info().message.contains(error.value(QStringLiteral("message")).toString()));
    }
}
void FunctionsTest::validationResults()
{
    auto check = [](QStringView name, QJsonObject args, bool valid) {
        QCOMPARE(evaluateValueFunction(name, args), QJsonValue(QJsonObject{{QStringLiteral("valid"), valid}}));
    };
    check(u"required", {{QStringLiteral("value"), QJsonObject{}}}, true);
    check(u"required", {{QStringLiteral("value"), QJsonArray{}}}, false);
    check(u"required", {}, false);
    check(u"required", {{QStringLiteral("value"), false}}, true);
    check(u"length", {{QStringLiteral("value"), QString::fromUtf8("😀😀")}, {QStringLiteral("min"), 2}, {QStringLiteral("max"), 2}}, true);
    check(u"length", {{QStringLiteral("value"), QJsonArray{1, 2}}, {QStringLiteral("max"), 1}}, false);
    check(u"length", {{QStringLiteral("value"), QJsonValue::Null}, {QStringLiteral("max"), 0}}, true);
    check(u"numeric", {{QStringLiteral("value"), "42.5"}, {QStringLiteral("min"), 40}}, true);
    check(u"numeric", {{QStringLiteral("value"), true}}, false);
    check(u"numeric", {{QStringLiteral("value"), "NaN"}}, false);
    check(u"numeric", {{QStringLiteral("value"), "99"}, {QStringLiteral("max"), 98}}, false);
    check(u"email", {{QStringLiteral("value"), "test@example.invalid"}}, true);
    check(u"email", {{QStringLiteral("value"), "test@example.c"}}, false);
    check(u"email", {{QStringLiteral("value"), "test@example.invalid\n"}}, false);
    const QJsonObject logicalArgs{{QStringLiteral("values"), QJsonArray{
        QJsonObject{{QStringLiteral("valid"), true}}, QJsonObject{{QStringLiteral("valid"), false}}}}};
    QCOMPARE(evaluateValueFunction(u"and", logicalArgs), QJsonValue(false));
}
void FunctionsTest::dialectEdges()
{
    for (auto pattern : {QStringLiteral("[]"), QStringLiteral("a|"), QStringLiteral("|a")}) {
        const bool expected = pattern != QLatin1String("[]");
        QCOMPARE(regexMatches(pattern, u""), expected);
    }
    QVERIFY(regexMatches(u"[^]", QString::fromUtf8("😀")));
    QVERIFY(regexMatches(u"^\\uD83D\\uDE00$", QString::fromUtf8("😀")));
    QVERIFY(regexMatches(u"^\\s$", QString(QChar(0xfeff))));
    QVERIFY(!regexMatches(u"^.$", QString(QChar(0x2028))));
    QVERIFY(regexMatches(u"^\\B$", u""));
    QVERIFY(regexMatches(u"(?!(?:b))a", u"a"));
    QVERIFY(regexMatches(u"(?:a{1,3}){1,4}", u"aaaa"));
    for (auto pattern : {u"(*ACCEPT)", u"[a-\\d]", u"\\q", u"a++", u"a{2,1}", u"a{999999999999999999}",
                         u"\\0" u"1", u"\\u{110000}", u"[", u"(?=a)+", u"\\uD800"})
        QVERIFY_THROWS_EXCEPTION(A2uiExpressionError, regexMatches(pattern, u"a"));
    // Runtime cap catches host-engine cases outside the four normative static rules.
    QElapsedTimer timer; timer.start();
    try { regexMatches(u"(a?){1000}a{1000}", u"aaa!"); } catch (const A2uiExpressionError &) {}
    QVERIFY(timer.elapsed() < 1000);
    QString longPattern(1000000, QLatin1Char('('));
    QVERIFY_THROWS_EXCEPTION(A2uiExpressionError, regexMatches(longPattern, u"a"));
    QVERIFY(!regexMatches(longPattern, QString(4097, QLatin1Char('a'))));
}
void FunctionsTest::boundedRepeatSafety_data()
{
    QTest::addColumn<QString>("pattern"); QTest::addColumn<QString>("token");
    QTest::newRow("optional-nested") << QStringLiteral("(?:a?){25}a{25}[bd]") << QStringLiteral("NESTED_QUANTIFIER");
    QTest::newRow("lazy-nested") << QStringLiteral("(?:a?" "?){25}a{25}[bd]") << QStringLiteral("NESTED_QUANTIFIER");
    QTest::newRow("range-nested") << QStringLiteral("(?:a{0,2}){20}a{20}[bd]") << QStringLiteral("NESTED_QUANTIFIER");
    QTest::newRow("nested-counted") << QStringLiteral("(?:(?:a?){10}){10}[bd]") << QStringLiteral("NESTED_QUANTIFIER");
    QTest::newRow("misleading-delimiter") << QStringLiteral("(?:a?a?b){25}[cd]") << QStringLiteral("NESTED_QUANTIFIER");
    QTest::newRow("nested-alternation") << QStringLiteral("(?:(?:a|aa){2}){20}[bd]") << QStringLiteral("NESTED_QUANTIFIER");
    QTest::newRow("bounded-alternation") << QStringLiteral("(?:a|aa){25}[bd]") << QStringLiteral("OVERLAPPING_ALTERNATION");
    QTest::newRow("embedded-alternation") << QStringLiteral("(?:a(?:a|)){25}[bd]") << QStringLiteral("OVERLAPPING_ALTERNATION");
    QTest::newRow("flat-optionals") << QStringLiteral("a?").repeated(25)+QStringLiteral("a{25}[bd]") << QStringLiteral("ADJACENT_OVERLAP");
    QTest::newRow("fixed-between") << QStringLiteral("a{0,100}a{2}a{0,100}[bd]") << QStringLiteral("ADJACENT_OVERLAP");
    QTest::newRow("adjacent-wide") << QStringLiteral("a{0,100}a{0,100}[bd]") << QStringLiteral("ADJACENT_OVERLAP");
    QTest::newRow("adjacent-chain") << QStringLiteral("a{1,10}a{1,10}a{1,10}a{1,10}[bd]") << QStringLiteral("ADJACENT_OVERLAP");
    QTest::newRow("nullable-separator") << QStringLiteral("a{0,100}b?a{0,100}[cd]") << QStringLiteral("ADJACENT_OVERLAP");
    QTest::newRow("mixed-adjacent") << QStringLiteral("a{0,100}a+[bd]") << QStringLiteral("ADJACENT_OVERLAP");
}
void FunctionsTest::boundedRepeatSafety()
{
    QFETCH(QString, pattern); QFETCH(QString, token);
    // Reject before compiling or matching the hostile pattern.
    try {
        safeRegexPattern(pattern);
        QFAIL("Ambiguous counted repeats were accepted");
    } catch (const A2uiExpressionError &error) {
        QVERIFY2(error.info().message.contains(token), error.what());
    }
}
void FunctionsTest::boundedRepeatTiming()
{
    const QString subject(4096, QLatin1Char('a'));
    QElapsedTimer timer; timer.start();
    const auto check = [&](QStringView pattern, const QString &value, bool expected) {
        try { QCOMPARE(regexMatches(pattern, value), expected); }
        catch (const A2uiExpressionError &error) {
            QFAIL(qPrintable(pattern.toString() + QStringLiteral(": ") + error.info().message));
        }
    };
    check(u"^a{4096}$", subject, true);
    check(u"^a{4096}b$", subject, false);
    // Fixed nested counts and disjoint alternatives have no partition ambiguity.
    check(u"^(?:a{2}){128}$", QString(256, QLatin1Char('a')), true);
    check(u"^[ab]+$", subject, true);
    check(u"^a{1,5000}a{2}$", QString(50, QLatin1Char('a')), true);
    check(u"^a{1,100}b{1,100}$", QString(50, QLatin1Char('a'))+QString(50, QLatin1Char('b')), true);
    check(u"^(?:ab|cd){128}$", QStringLiteral("ab").repeated(128), true);
    check(u"(?:a{1,3}){1,4}", QStringLiteral("aaaa"), true);
    check(u"^(?: ?\\S){1,20}$", QStringLiteral("a b c"), true);
    qInfo() << "REGEX_BOUNDED_4096_US" << timer.nsecsElapsed() / 1000;
    QVERIFY2(timer.elapsed() < 1000, "Accepted bounded patterns exceeded one second");
}
void FunctionsTest::locales()
{
    QCOMPARE(formatNumber({{QStringLiteral("value"), 1234.5}, {QStringLiteral("decimals"), 2}}, u"de-DE").toString(), QStringLiteral("1.234,50"));
    QCOMPARE(formatNumber({{QStringLiteral("value"), 1.25}}).toString(), QStringLiteral("1.25"));
    QCOMPARE(formatNumber({{QStringLiteral("value"), 1234}, {QStringLiteral("grouping"), QJsonObject{{QStringLiteral("valid"), false}}}}).toString(), QStringLiteral("1234"));
    // CLDR revisions use either the fullwidth or narrow yen sign. Compare
    // their Unicode compatibility form, retaining grouping and zero decimals.
    QCOMPARE(formatCurrency({{QStringLiteral("value"), 1234}, {QStringLiteral("currency"), "JPY"}}).toString().normalized(QString::NormalizationForm_KC), QString::fromUtf8("¥1,234"));
    const QJsonObject d{{QStringLiteral("value"), "2026-09-04T23:30:00-05:00"}, {QStringLiteral("format"), "EEE, d MMMM yyyy h:mm a"}};
    QCOMPARE(formatDate(d).toString(), QStringLiteral("Fri, 4 September 2026 11:30 PM"));
    QCOMPARE(formatDate({{QStringLiteral("value"), "2026-09-04T23:30:00-05:00"}, {QStringLiteral("format"), "ISO"}}).toString(), QStringLiteral("2026-09-05T04:30:00.000Z"));
    QCOMPARE(formatDate({{QStringLiteral("value"), 0}, {QStringLiteral("format"), "yyyy-MM-dd"}}).toString(), QStringLiteral("1970-01-01"));
    for (const auto &bad : {QStringLiteral("2026-02-30"), QStringLiteral("2026-09-04T24:00:00Z"), QStringLiteral("2026-09-04\n")})
        QCOMPARE(formatDate({{QStringLiteral("value"), bad}, {QStringLiteral("format"), "yyyy-MM-dd"}}).toString(), QString());
    for (const auto &locale : {u"en-US", u"ru-RU", u"ar-EG", u"pl-PL", u"ja-JP", u"fr-FR"}) {
        const QJsonObject args{{QStringLiteral("value"), 5}, {QStringLiteral("zero"), "zero"}, {QStringLiteral("one"), "one"},
                               {QStringLiteral("two"), "two"}, {QStringLiteral("few"), "few"}, {QStringLiteral("many"), "many"}, {QStringLiteral("other"), "other"}};
        const auto result = pluralize(args, locale).toString();
        const QString expected = QStringView(locale) == u"ar-EG" ? QStringLiteral("few")
            : QStringView(locale) == u"ru-RU" || QStringView(locale) == u"pl-PL" ? QStringLiteral("many") : QStringLiteral("other");
        QCOMPARE(result, expected);
    }
    QCOMPARE(pluralize({{QStringLiteral("value"), 1.5}, {QStringLiteral("one"), "one"}, {QStringLiteral("other"), "other"}}, u"fr-FR").toString(), QStringLiteral("one"));
    QCOMPARE(pluralize({{QStringLiteral("value"), 0}, {QStringLiteral("zero"), ""}, {QStringLiteral("other"), "fallback"}}).toString(), QString());
}
QTEST_GUILESS_MAIN(FunctionsTest)
#include "tst_functions.moc"
