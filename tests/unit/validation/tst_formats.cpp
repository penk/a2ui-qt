// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/catalog/catalog.h>
#include <core/processing/messageprocessor.h>
#include <core/resolution/node.h>
#include <QJsonArray>
#include <QtTest>

using namespace a2ui;

class FormatTest : public QObject {
    Q_OBJECT
private slots:
    void literals_data();
    void literals();
    void dateTimeBounds_data();
    void dateTimeBounds();
    void boundPaths();
    void uriArguments();
    void boundedChecks();
};

void FormatTest::literals_data()
{
    QTest::addColumn<QString>("format");
    QTest::addColumn<QString>("value");
    QTest::addColumn<bool>("valid");
    const auto row = [](const char *name, const char *format, const char *value, bool valid) {
        QTest::newRow(name) << QString::fromLatin1(format) << QString::fromUtf8(value) << valid;
    };
    row("date", "date", "2026-12-02", true);
    row("year-zero", "date", "0000-02-29", true);
    row("empty-date", "date", "", false);
    row("leap-four", "date", "2024-02-29", true);
    row("leap-century", "date", "2000-02-29", true);
    row("common-century", "date", "1900-02-29", false);
    row("common-year", "date", "2025-02-29", false);
    row("april", "date", "2026-04-31", false);
    row("zero-day", "date", "2026-12-00", false);
    row("zero-month", "date", "2026-00-02", false);
    row("month-13", "date", "2026-13-02", false);
    row("short-month", "date", "2026-1-02", false);
    row("short-day", "date", "2026-12-2", false);
    row("week-date", "date", "2026-W49-3", false);
    row("ordinal-date", "date", "2026-336", false);
    row("extended-year", "date", "+02026-12-02", false);
    row("date-nonascii", "date", "202৬-12-02", false);
    row("date-trailing-newline", "date", "2026-12-02\n", false);
    row("date-trailing-time", "date", "2026-12-02T00:00:00Z", false);
    row("empty-time", "time", "", false);
    row("utc-time", "time", "12:34:56Z", true);
    row("lower-utc-time", "time", "12:34:56z", true);
    row("positive-offset", "time", "12:34:56+05:30", true);
    row("negative-offset", "time", "12:34:56-08:00", true);
    row("unknown-offset", "time", "12:34:56-00:00", true);
    row("large-offset", "time", "12:34:56+23:59", true);
    row("fraction", "time", "12:34:56.123456789Z", true);
    row("missing-offset", "time", "12:34:56", false);
    row("missing-seconds", "time", "12:34Z", false);
    row("midnight-24", "time", "24:00:00Z", false);
    row("minute-60", "time", "12:60:00Z", false);
    row("second-61", "time", "23:59:61Z", false);
    row("empty-fraction", "time", "12:34:56.Z", false);
    row("comma-fraction", "time", "12:34:56,1Z", false);
    row("offset-hour-24", "time", "12:34:56+24:00", false);
    row("offset-minute-60", "time", "12:34:56+00:60", false);
    row("offset-short", "time", "12:34:56+1:00", false);
    row("offset-no-colon", "time", "12:34:56+0100", false);
    row("offset-double", "time", "12:34:56Z+01:00", false);
    row("time-trailing", "time", "12:34:56Zextra", false);
    row("time-newline", "time", "12:34:56Z\n", false);
    row("leap-second", "time", "23:59:60Z", true);
    row("leap-second-offset", "time", "01:29:60+01:30", true);
    row("wrong-leap-second", "time", "23:59:60+01:00", false);
    row("date-time", "date-time", "2024-02-29T12:34:56Z", true);
    row("lower-date-time", "date-time", "2024-02-29t12:34:56z", true);
    row("fraction-date-time", "date-time", "2000-02-29T12:34:56.123456789-03:30", true);
    row("date-time-common-century", "date-time", "1900-02-29T12:34:56Z", false);
    row("date-time-no-zone", "date-time", "2026-12-02T12:34:56", false);
    row("date-time-space", "date-time", "2026-12-02 12:34:56Z", false);
    row("date-time-date-only", "date-time", "2026-12-02", false);
    row("date-time-newline", "date-time", "2026-12-02T12:34:56Z\n", false);
    row("uri-https", "uri", "https://example.org/a?b=c#d", true);
    row("uri-urn", "uri", "urn:example:value", true);
    row("uri-empty-tail", "uri", "custom:", true);
    row("uri-python-grammar", "uri", "custom:%zz", true);
    row("uri-relative", "uri", "/relative", false);
    row("uri-no-scheme", "uri", "example.org", false);
    row("uri-bad-scheme", "uri", "1http:example", false);
    row("uri-space", "uri", "https://example.org/a b", false);
    row("uri-leading-space", "uri", " https://example.org", false);
    row("uri-nbsp", "uri", "https://example.org/ ", false);
    row("uri-newline", "uri", "https://example.org\n", false);
}

void FormatTest::literals()
{
    QFETCH(QString, format);
    QFETCH(QString, value);
    QFETCH(bool, valid);
    const QJsonObject schema{{QStringLiteral("format"), format}};
    SchemaValidator validator;
    const auto program = validator.compile(schema, {});
    QVERIFY(validator.isValid(program, value));
    QVERIFY(validator.validate(program, value).isEmpty());
    try {
        QCOMPARE(validator.isValid(program, value, true), valid);
        const auto issues = validator.validate(program, value, true);
        QCOMPARE(issues.isEmpty(), valid);
        if (!valid) {
            QCOMPARE(issues.first().keyword, QStringLiteral("format"));
            QCOMPARE(issues.first().instancePath, QString{});
        }
        for (const QJsonValue &nonString : {QJsonValue(12), QJsonValue(false), QJsonValue(),
                                          QJsonValue(QJsonObject{}), QJsonValue(QJsonArray{})}) {
            QVERIFY(validator.isValid(program, nonString, true));
            QVERIFY(validator.validate(program, nonString, true).isEmpty());
        }
        const auto catalog = Catalog::basic();
        QCOMPARE(catalog.api().matches(schema, value), valid);
    } catch (const A2uiError &error) {
        QFAIL(qPrintable(error.info().message));
    }
}

void FormatTest::dateTimeBounds_data()
{
    QTest::addColumn<QString>("literal");
    QTest::addColumn<bool>("valid");
    QTest::newRow("date") << QStringLiteral("2024-02-29") << true;
    QTest::newRow("time") << QStringLiteral("12:34:56.123+01:30") << true;
    QTest::newRow("date-time") << QStringLiteral("2024-02-29T12:34:56-08:00") << true;
    QTest::newRow("invalid-date") << QStringLiteral("2025-02-29") << false;
    QTest::newRow("invalid-time") << QStringLiteral("25:00:00Z") << false;
    QTest::newRow("invalid-date-time") << QStringLiteral("2024-02-29T12:34:56") << false;
    QTest::newRow("empty") << QString{} << false;
}

static QJsonObject dateTimeInput()
{
    return {{QStringLiteral("id"), QStringLiteral("root")},
            {QStringLiteral("component"), QStringLiteral("DateTimeInput")},
            {QStringLiteral("value"), QString{}}};
}

static QJsonObject envelope(const QString &kind, const QJsonObject &body)
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {kind, body}};
}

void FormatTest::dateTimeBounds()
{
    QFETCH(QString, literal);
    QFETCH(bool, valid);
    const auto catalog = Catalog::basic();
    const PayloadValidator validator(catalog);
    const auto properties = catalog.api().components().value(QStringLiteral("DateTimeInput")).properties;
    for (const auto &bound : {QStringLiteral("min"), QStringLiteral("max")}) {
        const auto boundSchema = properties.value(bound).schema;
        // Use the authored conditional oneOf, including its DynamicString reference.
        QCOMPARE(catalog.api().matches(boundSchema, literal), valid);
        int matchingFormats = 0;
        for (const auto &kind : {QStringLiteral("date"), QStringLiteral("time"), QStringLiteral("date-time")})
            matchingFormats += int(catalog.api().matches(QJsonObject{{QStringLiteral("format"), kind}}, literal));
        QCOMPARE(matchingFormats, valid ? 1 : 0);
        auto component = dateTimeInput();
        component.insert(bound, literal);
        MessageProcessor processor({catalog});
        const auto create = envelope(QStringLiteral("createSurface"), {
            {QStringLiteral("surfaceId"), QStringLiteral("s")},
            {QStringLiteral("catalogId"), catalog.api().id()},
            {QStringLiteral("components"), QJsonArray{component}}});
        if (valid) {
            validator.validateComponent(component);
            processor.processMessages(create);
            QVERIFY(processor.model().surface(u"s"));
        } else {
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.validateComponent(component));
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, processor.processMessages(create));
            QVERIFY(!processor.model().surface(u"s"));
        }
        MessageProcessor updater({catalog});
        auto initial = create;
        auto body = initial.value(QStringLiteral("createSurface")).toObject();
        body.insert(QStringLiteral("components"), QJsonArray{dateTimeInput()});
        initial.insert(QStringLiteral("createSurface"), body);
        updater.processMessages(initial);
        const auto update = envelope(QStringLiteral("updateComponents"), {
            {QStringLiteral("surfaceId"), QStringLiteral("s")},
            {QStringLiteral("components"), QJsonArray{component}}});
        if (valid)
            updater.processMessages(update);
        else
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, updater.processMessages(update));
        const auto stored = updater.model().surface(u"s")->componentsModel().get(u"root");
        QVERIFY(stored);
        QCOMPARE(stored->properties.contains(bound), valid);
        if (valid)
            QCOMPARE(stored->properties.value(bound), QJsonValue(literal));
    }
}

void FormatTest::boundPaths()
{
    const auto catalog = Catalog::basic();
    auto component = dateTimeInput();
    component.insert(QStringLiteral("min"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/lower")}});
    component.insert(QStringLiteral("max"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/upper")}});
    MessageProcessor processor({catalog});
    processor.processMessages(envelope(QStringLiteral("createSurface"), {
        {QStringLiteral("surfaceId"), QStringLiteral("s")},
        {QStringLiteral("catalogId"), catalog.api().id()},
        {QStringLiteral("components"), QJsonArray{component}},
        {QStringLiteral("dataModel"), QJsonObject{{QStringLiteral("lower"), QStringLiteral("2024-02-29")},
                                                 {QStringLiteral("upper"), QStringLiteral("2028-02-29")}}}}));
    auto *surface = processor.model().surface(u"s");
    QVERIFY(surface);
    NodeResolver resolver(*surface);
    QVERIFY(resolver.rootNode());
    QCOMPARE(resolver.rootNode()->props().value(QStringLiteral("min")).value<WritableBinding>().value.toString(), QStringLiteral("2024-02-29"));
    QCOMPARE(resolver.rootNode()->props().value(QStringLiteral("max")).value<WritableBinding>().value.toString(), QStringLiteral("2028-02-29"));
    // The string conditional applies to literals, not to values behind a data path.
    surface->dataModel().set(JsonPointer::parse(u"/lower"), QStringLiteral("not a literal date"));
    QCOMPARE(resolver.rootNode()->props().value(QStringLiteral("min")).value<WritableBinding>().value.toString(), QStringLiteral("not a literal date"));
    const PayloadValidator validator(catalog);
    validator.validateComponent(component);
    component.insert(QStringLiteral("min"), QJsonObject{{QStringLiteral("@path"), 42}});
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.validateComponent(component));
}

void FormatTest::uriArguments()
{
    const PayloadValidator validator(Catalog::basic());
    const QJsonObject args{{QStringLiteral("url"), QStringLiteral("urn:example:value")}};
    QCOMPARE(validator.validateFunction(u"openUrl", args), args);
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError,
        validator.validateFunction(u"openUrl", {{QStringLiteral("url"), QStringLiteral("relative")}}));
    const QJsonObject binding{{QStringLiteral("url"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/url")}}}};
    QCOMPARE(validator.validateFunction(u"openUrl", binding), binding);
}

void FormatTest::boundedChecks()
{
    SchemaValidator validator;
    const auto program = validator.compile(QJsonObject{{QStringLiteral("format"), QStringLiteral("time")}}, {});
    const QString fraction(16384, QLatin1Char('1'));
    const auto value = QStringLiteral("12:34:56.") + fraction + QLatin1Char('Z');
    quint64 work = 0;
    QVERIFY(validator.isValid(program, value, true, &work));
    QVERIFY(work >= quint64(value.size()));
    QVERIFY(work < SchemaLimits{}.work);
    QVERIFY(!validator.isValid(program, value + QLatin1Char('x'), true));
    SchemaLimits limits;
    limits.work = 1024;
    SchemaValidator limited(limits);
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, limited.isValid(program, value, true));
}

QTEST_GUILESS_MAIN(FormatTest)
#include "tst_formats.moc"
