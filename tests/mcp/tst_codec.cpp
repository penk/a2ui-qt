// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "testhelpers.h"
#include <mcp/codec.h>
#include <mcp/ledger.h>
using namespace a2ui::mcp;
using namespace a2ui::mcp::detail;
class CodecTest : public QObject {
    Q_OBJECT
private slots:
    void probeNullErrorId()
    {
        Message message;
        const auto error = json(errorEnvelope(QJsonValue(QJsonValue::Null),-32000));
        QVERIFY(parse(error,{},message));
        QVERIFY(!parse(error,{},message,true));
        QCOMPARE(message.kind,Message::Failure); QVERIFY(message.id.isNull());
        QVERIFY(parse(json(resultEnvelope(QJsonValue(QJsonValue::Null),{})),{},message,true));
        auto invalid = errorEnvelope(QJsonValue(QJsonValue::Null),-32000);
        invalid.insert(QStringLiteral("method"),QStringLiteral("tools/call"));
        QVERIFY(parse(json(invalid),{},message,true));
    }
    void envelopes_data();
    void envelopes();
    void budgets();
    void versionsAndMetadata();
    void cacheMetadata();
    void toolsAndResources();
    void unsupportedSchemas_data();
    void unsupportedSchemas();
    void headerEncoding_data();
    void headerEncoding();
    void officialSdkFixtures_data();
    void officialSdkFixtures();
    void ledgerAccounting();
};

void CodecTest::envelopes_data()
{
    QTest::addColumn<QByteArray>("wire"); QTest::addColumn<bool>("valid");
    QTest::newRow("result") << json(resultEnvelope(QStringLiteral("1"), {})) << true;
    QTest::newRow("numeric-request") << QByteArray(R"({"jsonrpc":"2.0","id":4,"method":"ping"})") << true;
    QTest::newRow("notification") << QByteArray(R"({"jsonrpc":"2.0","method":"notifications/progress","params":{}})") << true;
    QTest::newRow("error") << json(errorEnvelope(QStringLiteral("a"), -32601)) << true;
    QTest::newRow("batch") << QByteArray("[]") << false;
    QTest::newRow("null-id") << QByteArray(R"({"jsonrpc":"2.0","id":null,"result":{}})") << false;
    QTest::newRow("fraction-id") << QByteArray(R"({"jsonrpc":"2.0","id":1.5,"result":{}})") << false;
    QTest::newRow("bool-id") << QByteArray(R"({"jsonrpc":"2.0","id":true,"result":{}})") << false;
    QTest::newRow("wrong-version") << QByteArray(R"({"jsonrpc":"1.0","id":"a","result":{}})") << false;
    QTest::newRow("both") << QByteArray(R"({"jsonrpc":"2.0","id":"a","result":{},"error":{}})") << false;
    QTest::newRow("no-id") << QByteArray(R"({"jsonrpc":"2.0","result":{}})") << false;
    QTest::newRow("array-params") << QByteArray(R"({"jsonrpc":"2.0","method":"ping","params":[]})") << false;
    QTest::newRow("scalar-result") << QByteArray(R"({"jsonrpc":"2.0","id":"a","result":5})") << false;
    QTest::newRow("fraction-code") << QByteArray(R"({"jsonrpc":"2.0","id":"a","error":{"code":1.5,"message":"x"}})") << false;
    QTest::newRow("overflow-code") << QByteArray(R"({"jsonrpc":"2.0","id":"a","error":{"code":2147483648,"message":"x"}})") << false;
    QTest::newRow("invalid-utf8") << QByteArray("{\"x\":\"\xff\"}") << false;
    QTest::newRow("truncated-utf8") << QByteArray("{\"jsonrpc\":\"2.0\",\"id\":\"a\",\"result\":{}}\xc3") << false;
    QTest::newRow("unpaired-surrogate") << QByteArray(R"({"jsonrpc":"2.0","id":"a","result":{"x":"\ud800"}})") << false;
    QTest::newRow("unicode") << json(resultEnvelope(QStringLiteral("日本語"), {{QStringLiteral("value"), QStringLiteral("✓")}})) << true;
}

void CodecTest::envelopes()
{
    QFETCH(QByteArray, wire); QFETCH(bool, valid); Message message;
    QCOMPARE(!parse(wire, {}, message), valid);
}

void CodecTest::budgets()
{
    Message message; Limits limits;
    limits.frameBytes = 10; QCOMPARE(parse(json(resultEnvelope(QStringLiteral("a"), {})), limits, message).code, Error::LimitExceeded);
    limits = {}; limits.jsonDepth = 2;
    QCOMPARE(parse(json(resultEnvelope(QStringLiteral("a"), {{QStringLiteral("a"), QJsonArray{QJsonArray{1}}}})), limits, message).code, Error::LimitExceeded);
    limits = {}; limits.jsonNodes = 3;
    QCOMPARE(parse(json(resultEnvelope(QStringLiteral("a"), {})), limits, message).code, Error::LimitExceeded);
    limits = {}; limits.idBytes = 2;
    QVERIFY(parse(json(resultEnvelope(QStringLiteral("abc"), {})), limits, message));
}

void CodecTest::versionsAndMetadata()
{
    ServerInfo info;
    QVERIFY(!discovery(fixture("modern-discover"), Version::V20260728, info));
    QCOMPARE(info.version, Version::V20260728);
    QVERIFY(!discovery(fixture("legacy-initialize"), Version::V20251125, info));
    auto value = fixture("legacy-initialize"); value.insert(QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18"));
    QCOMPARE(discovery(value, Version::V20251125, info).code, Error::UnsupportedVersion);
    value = fixture("modern-discover"); value.insert(QStringLiteral("supportedVersions"), QJsonArray{QStringLiteral("2025-11-25")});
    QCOMPARE(discovery(value, Version::V20260728, info).code, Error::UnsupportedVersion);
    value = fixture("modern-call"); value.remove(QStringLiteral("resultType"));
    QVERIFY(resultType(value, Version::V20260728)); QVERIFY(!resultType(value, Version::V20251125));
    value.insert(QStringLiteral("resultType"), QStringLiteral("input_required"));
    QCOMPARE(resultType(value, Version::V20260728).code, Error::UnsupportedInteraction);
    value.insert(QStringLiteral("resultType"), QStringLiteral("unknown")); QVERIFY(resultType(value, Version::V20251125));
    const auto meta = params(Version::V20260728, {}, {}).value(QStringLiteral("_meta")).toObject();
    QCOMPARE(meta.value(QStringLiteral("io.modelcontextprotocol/protocolVersion")).toString(), QStringLiteral("2026-07-28"));
    QVERIFY(meta.value(QStringLiteral("io.modelcontextprotocol/clientCapabilities")).toObject().isEmpty());
    QVERIFY(params(Version::V20251125, {}, {}).isEmpty());
}

void CodecTest::cacheMetadata()
{
    auto value = fixture("modern-discover"); QVERIFY(!cacheable(value, Version::V20260728));
    value.remove(QStringLiteral("ttlMs")); QVERIFY(cacheable(value, Version::V20260728));
    QVERIFY(!cacheable(value, Version::V20251125));
    value.insert(QStringLiteral("ttlMs"), -1); QVERIFY(cacheable(value, Version::V20260728));
    value.insert(QStringLiteral("ttlMs"), 0); value.insert(QStringLiteral("cacheScope"), QStringLiteral("shared"));
    QVERIFY(cacheable(value, Version::V20260728));
}

void CodecTest::toolsAndResources()
{
    CompiledTool compiled;
    QVERIFY(!tool(fixture("modern-tools").value(QStringLiteral("tools")).toArray()[0], Version::V20260728, {}, compiled));
    QVERIFY2(compiled.tool.enabled, qPrintable(compiled.tool.disabledReason));
    QMap<QByteArray,QByteArray> headers;
    QVERIFY(!arguments(compiled, {{QStringLiteral("value"), QStringLiteral("hello")}}, {}, headers));
    QCOMPARE(headers.value("Mcp-Param-Value"), QByteArray("hello"));
    QVERIFY(arguments(compiled, {{QStringLiteral("value"), 4}}, {}, headers));
    QVERIFY(!toolResult(compiled, fixture("modern-call"), Version::V20260728, {}));
    auto result = fixture("modern-call"); result.insert(QStringLiteral("structuredContent"), 5);
    QCOMPARE(toolResult(compiled, result, Version::V20260728, {}).code, Error::InvalidResult);
    result = fixture("modern-call"); result.insert(QStringLiteral("isError"), true);
    QCOMPARE(toolResult(compiled, result, Version::V20260728, {}).code, Error::ToolError);
    QList<ResourceContent> contents;
    QVERIFY(!resources(fixture("modern-resource"), Version::V20260728, {}, contents));
    QCOMPARE(contents.size(), 1); QCOMPARE(contents[0].text, QStringLiteral("[]")); QVERIFY(contents[0].isText);
    result = fixture("modern-resource"); result.insert(QStringLiteral("contents"), QJsonArray{QJsonObject{{QStringLiteral("uri"), QStringLiteral("x")}, {QStringLiteral("text"), QStringLiteral("a")}, {QStringLiteral("blob"), QStringLiteral("b")}}});
    QVERIFY(resources(result, Version::V20260728, {}, contents));
}

void CodecTest::unsupportedSchemas_data()
{
    QTest::addColumn<QByteArray>("schema");
    QTest::newRow("unsupported") << QByteArray(R"({"type":"object","unknownKeyword":true})");
    QTest::newRow("external-ref") << QByteArray(R"({"type":"object","$ref":"https://example.test/schema"})");
    QTest::newRow("bad-header") << QByteArray(R"({"type":"object","properties":{"a":{"type":"string","x-mcp-header":"bad\r\n"}}})");
    QTest::newRow("duplicate-header") << QByteArray(R"({"type":"object","properties":{"a":{"type":"string","x-mcp-header":"A"},"b":{"type":"string","x-mcp-header":"a"}}})");
    QTest::newRow("array-header") << QByteArray(R"({"type":"object","properties":{"a":{"type":"array","items":{"type":"string","x-mcp-header":"A"}}}})");
    QTest::newRow("composition-header") << QByteArray(R"({"type":"object","allOf":[{"properties":{"a":{"type":"string","x-mcp-header":"A"}}}]})");
    QTest::newRow("float-header") << QByteArray(R"({"type":"object","properties":{"a":{"type":"number","x-mcp-header":"A"}}})");
    QTest::newRow("ref-header") << QByteArray(R"({"type":"object","$ref":"#/$defs/a","$defs":{"a":{"properties":{"a":{"type":"string","x-mcp-header":"A"}}}}})");
}

void CodecTest::unsupportedSchemas()
{
    QFETCH(QByteArray, schema); CompiledTool compiled;
    QVERIFY(!tool(QJsonObject{{QStringLiteral("name"), QStringLiteral("disabled")}, {QStringLiteral("inputSchema"), QJsonDocument::fromJson(schema).object()}}, Version::V20260728, {}, compiled));
    QVERIFY(!compiled.tool.enabled); QVERIFY(!compiled.tool.disabledReason.isEmpty());
}

void CodecTest::headerEncoding_data()
{
    QTest::addColumn<QString>("value"); QTest::addColumn<QByteArray>("expected");
    QTest::newRow("plain") << QStringLiteral("alpha beta") << QByteArray("alpha beta");
    QTest::newRow("unicode") << QStringLiteral("✓") << QByteArray("=?base64?4pyT?=");
    QTest::newRow("space") << QStringLiteral(" x ") << QByteArray("=?base64?IHgg?=");
    QTest::newRow("control") << QStringLiteral("a\r\nb") << QByteArray("=?base64?YQ0KYg==?=");
    QTest::newRow("sentinel") << QStringLiteral("=?base64?YQ==?=") << QByteArray("=?base64?PT9iYXNlNjQ/WVE9PT89?=");
}

void CodecTest::headerEncoding() { QFETCH(QString,value); QFETCH(QByteArray,expected); QCOMPARE(headerValue(value),expected); }

void CodecTest::officialSdkFixtures_data()
{
    QTest::addColumn<QString>("prefix"); QTest::addColumn<bool>("legacy");
    QTest::newRow("python-2.3.0") << QStringLiteral("python-2.3.0/") << false;
    QTest::newRow("python-1.30.0") << QStringLiteral("python-1.30.0/") << true;
}
void CodecTest::officialSdkFixtures()
{
    QFETCH(QString,prefix); QFETCH(bool,legacy);
    const auto version = legacy ? Version::V20251125 : Version::V20260728;
    auto load = [&](const char *name) {
        const auto path = (prefix + QString::fromUtf8(name)).toUtf8();
        Message message;
        if (auto error = parse(json(fixture(path.constData())),{},message)) qFatal("Invalid captured SDK envelope: %s",qPrintable(error.message));
        return message.result;
    };
    ServerInfo info; QVERIFY(!discovery(load("opening"),version,info)); QCOMPARE(info.version,version);
    const auto listing = load("tools"); QVERIFY(!resultType(listing,version)); QVERIFY(!cacheable(listing,version));
    CompiledTool echo;
    for (auto value : listing.value(QStringLiteral("tools")).toArray()) {
        CompiledTool compiled; QVERIFY(!tool(value,version,{},compiled)); QVERIFY2(compiled.tool.enabled,qPrintable(compiled.tool.disabledReason));
        if (compiled.tool.name == QLatin1String("echo")) echo = compiled;
    }
    QVERIFY(echo.tool.enabled);
    QMap<QByteArray,QByteArray> headers;
    QVERIFY(!arguments(echo,{{QStringLiteral("value"),QStringLiteral(" ✓ live ")}}, {},headers));
    QVERIFY(!toolResult(echo,load("call"),version,{}));
    QList<ResourceContent> contents; QVERIFY(!resources(load("resource"),version,{},contents));
    QCOMPARE(contents.size(),1); QCOMPARE(contents[0].text,QStringLiteral("resource-value"));
}
void CodecTest::ledgerAccounting()
{
    Limits limits; limits.inFlight = 1; limits.queued = 1; limits.tombstones = 1;
    Ledger ledger(limits); auto id = ledger.freshId(); auto next = ledger.freshId(); QVERIFY(id != next);
    OutboundMessage message; message.id = id;
    QVERIFY(!ledger.insert({message, {}, 100, 1, true}));
    message.id = next; QVERIFY(ledger.insert({message, {}, 100, 1, true}));
    QVERIFY(!ledger.insert({message, {}, 100, 1, false}));
    message.id = ledger.freshId(); QVERIFY(ledger.insert({message, {}, 100, 1, false}));
    QCOMPARE(ledger.pending(), 2); QCOMPARE(ledger.inFlight(), 1);
    QVERIFY(ledger.take(id)); QVERIFY(!ledger.take(id));
    QVERIFY(!ledger.tombstone(id)); QVERIFY(ledger.cancelled(id)); QVERIFY(!ledger.tombstone(id));
    QVERIFY(ledger.tombstone(next)); ledger.clear(); QCOMPARE(ledger.pending(), 0); QCOMPARE(ledger.retained(), 0);
    QVERIFY(ledger.freshId() != id);
}
QTEST_GUILESS_MAIN(CodecTest)
#include "tst_codec.moc"
