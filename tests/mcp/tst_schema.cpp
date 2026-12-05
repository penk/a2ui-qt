// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "testhelpers.h"
#include <core/validation/schema.h>
#include <mcp/codec.h>
#include <mcp/schema.h>
using namespace a2ui;
using namespace a2ui::mcp;
using namespace a2ui::mcp::detail;
class SchemaTest : public QObject {
    Q_OBJECT
private slots:
    void mappings_data();
    void mappings();
    void outcomes_data();
    void outcomes();
    void refusals_data();
    void refusals();
    void spellings_data();
    void spellings();
    void passThroughAndCoreBoundary();
    void headersAndOutput_data();
    void headersAndOutput();
    void bounds();
};
namespace {
QJsonValue value(QByteArray text)
{
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson('[' + text + ']', &error);
    if (error.error != QJsonParseError::NoError)
        qFatal("Invalid authored schema fixture");
    return doc.array()[0];
}
QJsonObject draft(QByteArray text)
{
    auto object = value(text).toObject();
    if (!object.contains(QStringLiteral("$schema")))
        object.insert(QStringLiteral("$schema"), QStringLiteral("http://json-schema.org/draft-07/schema#"));
    return object;
}
}
void SchemaTest::mappings_data()
{
    QTest::addColumn<QByteArray>("before");
    QTest::addColumn<QByteArray>("after");
    QTest::newRow("definitions")
        << QByteArray(
               R"({"definitions":{"n":{"type":"integer"}},"properties":{"n":{"$ref":"#/definitions/n"}}})")
        << QByteArray(R"({"$defs":{"n":{"type":"integer"}},"properties":{"n":{"$ref":"#/$defs/n"}}})");
    QTest::newRow("nested-definitions")
        << QByteArray(
               R"({"definitions":{"x":{"definitions":{"y":{"type":"string"}}}},"properties":{"v":{"$ref":"#/definitions/x/definitions/y"}}})")
        << QByteArray(
               R"({"$defs":{"x":{"$defs":{"y":{"type":"string"}}}},"properties":{"v":{"$ref":"#/$defs/x/$defs/y"}}})");
    QTest::newRow("tuple-closed")
        << QByteArray(R"({"items":[{"type":"integer"},{"type":"string"}],"additionalItems":false})")
        << QByteArray(R"({"prefixItems":[{"type":"integer"},{"type":"string"}],"items":false})");
    QTest::newRow("tuple-tail") << QByteArray(R"({"items":[true],"additionalItems":{"type":"boolean"}})")
                                << QByteArray(R"({"prefixItems":[true],"items":{"type":"boolean"}})");
    QTest::newRow("tuple-open") << QByteArray(R"({"items":[false]})")
                                << QByteArray(R"({"prefixItems":[false],"items":true})");
    QTest::newRow("ignored-additional")
        << QByteArray(R"({"items":{"type":"integer"},"additionalItems":false})")
        << QByteArray(R"({"items":{"type":"integer"}})");
    QTest::newRow("ignored-without-items")
        << QByteArray(R"({"additionalItems":{"type":"string"}})") << QByteArray(R"({})");
    QTest::newRow("dependencies")
        << QByteArray(R"({"dependencies":{"a":["b","c"],"x":{"required":["y"]},"never":false}})")
        << QByteArray(
               R"({"dependentRequired":{"a":["b","c"]},"dependentSchemas":{"x":{"required":["y"]},"never":false}})");
    QTest::newRow("pointer-escapes")
        << QByteArray(
               R"({"definitions":{"a/b~c":false,"":true},"properties":{"a":{"$ref":"#/definitions/a~1b~0c"},"b":{"$ref":"#/definitions/"}}})")
        << QByteArray(
               R"({"$defs":{"a/b~c":false,"":true},"properties":{"a":{"$ref":"#/$defs/a~1b~0c"},"b":{"$ref":"#/$defs/"}}})");
    QTest::newRow("percent-and-unicode")
        << QByteArray(
               R"({"definitions":{"é":{"type":"integer"}},"properties":{"v":{"$ref":"#/%64efinitions/%C3%A9"}}})")
        << QByteArray(R"({"$defs":{"é":{"type":"integer"}},"properties":{"v":{"$ref":"#/$defs/%C3%A9"}}})");
    QTest::newRow("property-named-definitions")
        << QByteArray(
               R"({"properties":{"definitions":{"type":"integer"},"v":{"$ref":"#/properties/definitions"}}})")
        << QByteArray(
               R"({"properties":{"definitions":{"type":"integer"},"v":{"$ref":"#/properties/definitions"}}})");
    QTest::newRow("tuple-reference")
        << QByteArray(
               R"({"properties":{"a":{"items":[{"type":"integer"}]},"b":{"$ref":"#/properties/a/items/0"}}})")
        << QByteArray(
               R"({"properties":{"a":{"prefixItems":[{"type":"integer"}],"items":true},"b":{"$ref":"#/properties/a/prefixItems/0"}}})");
    QTest::newRow("dependency-reference")
        << QByteArray(
               R"({"dependencies":{"a":{"type":"object"}},"properties":{"b":{"$ref":"#/dependencies/a"}}})")
        << QByteArray(
               R"({"dependentSchemas":{"a":{"type":"object"}},"properties":{"b":{"$ref":"#/dependentSchemas/a"}}})");
    QTest::newRow("tail-reference")
        << QByteArray(
               R"({"properties":{"a":{"items":[{}],"additionalItems":{"type":"integer"}},"b":{"$ref":"#/properties/a/additionalItems"}}})")
        << QByteArray(
               R"({"properties":{"a":{"prefixItems":[{}],"items":{"type":"integer"}},"b":{"$ref":"#/properties/a/items"}}})");
    const QByteArray data
        = R"({"const":{"definitions":{"x":1},"items":[{"$ref":"https://invalid.test"}],"dependencies":{"a":["b"]},"$schema":"unknown"},"default":{"definitions":false},"examples":[{"additionalItems":false}]})";
    QTest::newRow("instance-data") << data << data;
}
void SchemaTest::mappings()
{
    QFETCH(QByteArray, before);
    QFETCH(QByteArray, after);
    auto input = draft(before);
    const auto snapshot = input;
    QJsonValue output;
    const auto error = normalizeToolSchema(input, {}, output);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    auto expected = value(after).toObject();
    expected.insert(
        QStringLiteral("$schema"), QStringLiteral("https://json-schema.org/draft/2020-12/schema"));
    QCOMPARE(output, QJsonValue(expected));
    QCOMPARE(input, snapshot);
}
void SchemaTest::outcomes_data()
{
    QTest::addColumn<QByteArray>("schema");
    QTest::addColumn<QByteArray>("instance");
    QTest::addColumn<bool>("valid");
    // Hand-written outcomes from draft-07 validation sections 6.4 and 6.5;
    // reference rules are in draft-07 core section 8.3.
    const auto row = [](const char *name, QByteArray schema, QByteArray instance, bool valid) {
        QTest::newRow(name) << schema << instance << valid;
    };
    const QByteArray def
        = R"({"type":"object","definitions":{"n":{"type":"integer","minimum":2}},"properties":{"n":{"$ref":"#/definitions/n"}},"required":["n"]})";
    row("definition-accept", def, R"({"n":2})", true);
    row("definition-reject", def, R"({"n":1})", false);
    row("definition-type", def, R"({"n":"2"})", false);
    row("definition-required", def, "{}", false);
    const QByteArray tuple
        = R"({"type":"array","items":[{"type":"integer"},{"type":"string"}],"additionalItems":false})";
    row("tuple-accept", tuple, R"([1,"x"])", true);
    row("tuple-short", tuple, "[1]", true);
    row("tuple-empty", tuple, "[]", true);
    row("tuple-extra", tuple, R"([1,"x",true])", false);
    row("tuple-type", tuple, R"(["1","x"])", false);
    const QByteArray tail
        = R"({"type":"array","items":[{"type":"integer"}],"additionalItems":{"type":"boolean"}})";
    row("tail-accept", tail, "[1,true,false]", true);
    row("tail-reject", tail, "[1,2]", false);
    const QByteArray general = R"({"items":{"type":"integer"},"additionalItems":false})";
    row("ignored-additional-accept", general, "[1,2,3]", true);
    row("ignored-additional-reject", general, R"([1,"x"])", false);
    row("ignored-without-items", R"({"additionalItems":false})", R"([1,"x"])", true);
    const QByteArray deps
        = R"({"dependencies":{"card":["billing"],"a":{"required":["b"]},"forbidden":false}})";
    row("property-dependency-absent", deps, "{}", true);
    row("property-dependency-accept", deps, R"({"card":1,"billing":"x"})", true);
    row("property-dependency-reject", deps, R"({"card":1})", false);
    row("schema-dependency-accept", deps, R"({"a":1,"b":2})", true);
    row("schema-dependency-reject", deps, R"({"a":1})", false);
    row("boolean-dependency-reject", deps, R"({"forbidden":false})", false);
    const QByteArray nested
        = R"({"definitions":{"x":{"definitions":{"y":{"type":"string"}}}},"properties":{"v":{"$ref":"#/definitions/x/definitions/y"}}})";
    row("nested-accept", nested, R"({"v":"ok"})", true);
    row("nested-reject", nested, R"({"v":3})", false);
    row("empty-name-reference",
        R"({"definitions":{"":{"type":"integer"}},"properties":{"v":{"$ref":"#/definitions/"}}})",
        R"({"v":"wrong"})", false);
    row("property-not-renamed",
        R"({"properties":{"definitions":{"type":"integer"},"v":{"$ref":"#/properties/definitions"}}})",
        R"({"v":4})", true);
    row("tuple-reference-reject",
        R"({"properties":{"a":{"items":[{"type":"integer"}]},"b":{"$ref":"#/properties/a/items/0"}}})",
        R"({"b":"wrong"})", false);
    row("tail-reference-reject",
        R"({"properties":{"a":{"items":[{}],"additionalItems":{"type":"integer"}},"b":{"$ref":"#/properties/a/additionalItems"}}})",
        R"({"b":"wrong"})", false);
    const QByteArray conditional
        = R"({"if":{"properties":{"flag":{"const":true}},"required":["flag"]},"then":{"required":["v"],"properties":{"v":{"type":"string"}}},"else":{"properties":{"v":{"type":"integer"}}}})";
    row("conditional-true", conditional, R"({"flag":true,"v":"x"})", true);
    row("conditional-false", conditional, R"({"flag":false,"v":3})", true);
    row("conditional-missing", conditional, R"({"flag":true})", false);
    row("conditional-type", conditional, R"({"flag":false,"v":"x"})", false);
    row("contains-accept", R"({"contains":{"type":"integer"}})", "[true,2]", true);
    row("contains-reject", R"({"contains":{"type":"integer"}})", "[true,false]", false);
    row("exclusive-reject", R"({"exclusiveMinimum":1})", "1", false);
    row("exclusive-accept", R"({"exclusiveMinimum":1})", "1.1", true);
    row("literal-data", R"({"const":{"definitions":{"x":1}}})", R"({"definitions":{"x":1}})", true);
}
void SchemaTest::outcomes()
{
    QFETCH(QByteArray, schema);
    QFETCH(QByteArray, instance);
    QFETCH(bool, valid);
    QJsonValue output;
    const auto error = normalizeToolSchema(draft(schema), {}, output);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    const auto compiled = SchemaValidator().compile(output, {});
    QCOMPARE(SchemaValidator().isValid(compiled, value(instance)), valid);
}
void SchemaTest::refusals_data()
{
    QTest::addColumn<QByteArray>("schema");
    QTest::addColumn<QString>("reason");
    const auto row = [](const char *name, QByteArray schema, const char *reason) {
        QTest::newRow(name) << schema << QString::fromLatin1(reason);
    };
    row("ref-siblings",
        R"({"definitions":{"x":{"type":"integer"}},"properties":{"v":{"$ref":"#/definitions/x","minimum":3}}})",
        "siblings");
    row("remote", R"({"properties":{"v":{"$ref":"https://user:credential@other.test/schema"}}})", "Remote");
    row("anchor", R"({"properties":{"v":{"$ref":"#named"}}})", "anchor");
    row("missing", R"({"properties":{"v":{"$ref":"#/definitions/missing"}}})", "target");
    row("malformed-tilde", R"({"properties":{"v":{"$ref":"#/definitions/~2"}}})", "pointer");
    row("bad-utf8-escape", R"({"properties":{"v":{"$ref":"#/definitions/%FF"}}})", "encoding");
    row("bad-ref-type", R"({"properties":{"v":{"$ref":3}}})", "reference");
    row("data-reference",
        R"({"default":{"hidden":{"type":"integer"}},"properties":{"v":{"$ref":"#/default/hidden"}}})",
        "target");
    row("dropped-reference",
        R"({"properties":{"a":{"items":{},"additionalItems":false},"v":{"$ref":"#/properties/a/additionalItems"}}})",
        "target");
    row("nested-id", R"({"definitions":{"x":{"$id":"nested","type":"integer"}}})", "identifiers");
    row("fragment-id", R"({"$id":"https://example.test/schema#named"})", "identifiers");
    row("nested-dialect", R"({"properties":{"x":{"$schema":"http://json-schema.org/draft-07/schema#"}}})",
        "Nested");
    row("unknown-dialect", R"({"$schema":"https://example.test/schema"})", "dialect");
    row("bad-map", R"({"definitions":[]})", "map");
    row("bad-items", R"({"items":3})", "subschema");
    row("bad-tail", R"({"additionalItems":3})", "additionalItems");
    row("bad-dependencies", R"({"dependencies":[]})", "dependencies");
    row("bad-required", R"({"dependencies":{"a":["b","b"]}})", "dependency");
    row("bad-dependency-type", R"({"dependencies":{"a":3}})", "subschema");
    for (const auto &keyword :
        { QStringLiteral("$defs"), QStringLiteral("prefixItems"), QStringLiteral("dependentRequired"),
            QStringLiteral("dependentSchemas"), QStringLiteral("unevaluatedProperties"),
            QStringLiteral("minContains"), QStringLiteral("$dynamicRef") })
        QTest::newRow(qPrintable(keyword))
            << QJsonDocument(QJsonObject { { keyword, true } }).toJson() << QStringLiteral("keyword");
}
void SchemaTest::refusals()
{
    QFETCH(QByteArray, schema);
    QFETCH(QString, reason);
    QJsonValue output;
    const auto error = normalizeToolSchema(draft(schema), {}, output);
    QVERIFY2(error.contains(reason), qPrintable(error));
    QVERIFY(!error.contains(QStringLiteral("credential")));
    auto input = draft(schema);
    input.insert(QStringLiteral("type"), QStringLiteral("object"));
    CompiledTool compiled;
    QVERIFY(!tool(
        QJsonObject { { "name", "disabled" }, { "inputSchema", input } }, Version::V20260728, {}, compiled));
    QVERIFY(!compiled.tool.enabled);
    QVERIFY(!compiled.tool.disabledReason.isEmpty());
}
void SchemaTest::spellings_data()
{
    QTest::addColumn<QString>("uri");
    for (const auto &scheme : { QStringLiteral("http"), QStringLiteral("https") })
        for (const auto &suffix : { QString {}, QStringLiteral("#") }) {
            const auto uri = scheme + QStringLiteral("://json-schema.org/draft-07/schema") + suffix;
            QTest::newRow(qPrintable(uri)) << uri;
        }
}
void SchemaTest::spellings()
{
    QFETCH(QString, uri);
    QJsonValue output;
    const auto error
        = normalizeToolSchema(QJsonObject { { "$schema", uri }, { "type", "object" } }, {}, output);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(output.toObject().value("$schema"),
        QJsonValue(QStringLiteral("https://json-schema.org/draft/2020-12/schema")));
}
void SchemaTest::passThroughAndCoreBoundary()
{
    for (const auto &input :
        { QJsonValue(true), QJsonValue(false), QJsonValue(QJsonObject { { "type", "object" } }),
            QJsonValue(QJsonObject {
                { "$schema", "https://json-schema.org/draft/2020-12/schema" }, { "type", "integer" } }) }) {
        QJsonValue output;
        QVERIFY(normalizeToolSchema(input, {}, output).isEmpty());
        QCOMPARE(input, output);
    }
    const auto original = draft(R"({"type":"object"})");
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, SchemaValidator().compile(original, {}));
}
void SchemaTest::headersAndOutput_data()
{
    QTest::addColumn<bool>("legacy");
    QTest::newRow("modern") << false;
    QTest::newRow("legacy") << true;
}
void SchemaTest::headersAndOutput()
{
    QFETCH(bool, legacy);
    const auto version = legacy ? Version::V20251125 : Version::V20260728;
    const auto input = draft(
        R"({"type":"object","properties":{"value":{"type":"integer","x-mcp-header":"Count"}},"required":["value"]})");
    const auto output = draft(
        R"({"type":"object","definitions":{"text":{"type":"string"}},"properties":{"message":{"$ref":"#/definitions/text"}},"required":["message"]})");
    const QJsonObject descriptor { { "name", "echo" }, { "inputSchema", input }, { "outputSchema", output } };
    CompiledTool compiled;
    QVERIFY(!tool(descriptor, version, {}, compiled));
    QVERIFY2(compiled.tool.enabled, qPrintable(compiled.tool.disabledReason));
    QCOMPARE(compiled.tool.inputSchema, input);
    QCOMPARE(compiled.tool.raw, descriptor);
    QMap<QByteArray, QByteArray> headers;
    QVERIFY(!arguments(compiled, { { "value", 42 } }, {}, headers));
    if (legacy)
        QVERIFY(headers.isEmpty());
    else
        QCOMPARE(headers.value("Mcp-Param-Count"), QByteArray("42"));
    QVERIFY(arguments(compiled, { { "value", "wrong" } }, {}, headers));
    QJsonObject result { { "content", QJsonArray {} }, { "resultType", "complete" },
        { "structuredContent", QJsonObject { { "message", "ok" } } } };
    QVERIFY(!toolResult(compiled, result, version, {}));
    result.insert("structuredContent", QJsonObject { { "message", 3 } });
    QCOMPARE(toolResult(compiled, result, version, {}).code, Error::InvalidResult);
    auto bad = descriptor;
    auto badOutput = output;
    badOutput.insert("$schema", "unsupported");
    bad.insert("outputSchema", badOutput);
    QVERIFY(!tool(bad, version, {}, compiled));
    QVERIFY(!compiled.tool.enabled);
    QVERIFY(compiled.tool.disabledReason.startsWith(QStringLiteral("Output schema:")));
}
void SchemaTest::bounds()
{
    QJsonValue output;
    Limits limits;
    limits.jsonDepth = 2;
    QVERIFY(!normalizeToolSchema(draft(R"({"properties":{"a":{"properties":{"b":{}}}}})"), limits, output)
            .isEmpty());
    limits = {};
    limits.frameBytes = 20;
    QVERIFY(!normalizeToolSchema(draft(R"({"type":"object"})"), limits, output).isEmpty());
    limits = {};
    const auto longName = QString(4097, QLatin1Char('a'));
    QVERIFY(normalizeToolSchema(QJsonObject { { "$schema", "http://json-schema.org/draft-07/schema#" },
                                    { "properties", QJsonObject { { longName, QJsonObject {} } } } },
        limits, output)
            .contains(QStringLiteral("pointer budget")));
    QJsonObject many;
    for (int i = 0; i < 1500; ++i)
        many.insert(QString::number(i), QJsonObject {});
    const QJsonObject amplified { { "$schema", "http://json-schema.org/draft-07/schema#" },
        { "properties",
            QJsonObject { { QString(3500, QLatin1Char('a')), QJsonObject { { "properties", many } } } } } };
    QVERIFY(normalizeToolSchema(amplified, {}, output).contains(QStringLiteral("pointer budget")));
}
QTEST_GUILESS_MAIN(SchemaTest)
#include "tst_schema.moc"
