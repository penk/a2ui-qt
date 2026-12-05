// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <a2a/codec.h>
#include <core/processing/processoraccess.h>
#include <QFile>
#include <QJsonDocument>
#include <QtTest>
#include <random>

using namespace a2ui::a2a;
static QByteArray fixture(const char *name)
{
    QFile file(QString::fromUtf8(A2UI_A2A_FIXTURES) + QLatin1Char('/') + QString::fromUtf8(name));
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot open codec fixture");
    return file.readAll();
}
static QJsonObject object(QByteArray bytes) { return QJsonDocument::fromJson(bytes).object(); }
static QJsonObject message(QJsonArray parts, QString id = QStringLiteral("m"))
{
    return {{QStringLiteral("kind"), QStringLiteral("message")}, {QStringLiteral("role"), QStringLiteral("agent")},
        {QStringLiteral("messageId"), id}, {QStringLiteral("contextId"), QStringLiteral("c")}, {QStringLiteral("parts"), parts}};
}
static QJsonObject ui()
{
    return object(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})");
}
static QJsonArray decodeSse(QByteArray bytes, qsizetype split)
{
    SseDecoder decoder;
    QJsonArray events;
    const auto consume = [&](SseEvent event) { events.append(QString::fromUtf8(event.data)); };
    decoder.feed(QByteArrayView(bytes).first(split), consume);
    decoder.feed(QByteArrayView(bytes).sliced(split), consume);
    decoder.finish();
    return events;
}
static QJsonArray capturedTrace(const QByteArray &bytes)
{
    QJsonArray result;
    for (auto line : bytes.split('\n')) {
        if (line.endsWith('\r')) line.chop(1);
        if (line.startsWith("data: ")) result.append(QString::fromUtf8(line.sliced(6)));
    }
    return result;
}
template<class F> static bool fails(F run, Error expected = Error::Malformed)
{
    try { run(); } catch (const CodecError &error) { return error.code() == expected; }
    return false;
}
class CodecTest : public QObject {
    Q_OBJECT
private slots:
    void originalRows();
    void sseGrammar();
    void capturedPartitions_data();
    void capturedPartitions();
    void captures();
    void rpcValidation();
    void cardNegotiation();
    void modernCards();
    void nativeRequestsAndReplies();
    void nativeEvents();
    void nativeParts();
    void nativeLimits();
    void sdkCaptures_data();
    void sdkCaptures();
    void cardSecurity();
    void outgoingMetadata();
    void orderedParts();
    void identities();
    void malformedEvents();
    void limits();
    void deterministicInput();
    void messageContinuation();
    void pendingBudget();
    void exactLimits();
    void largeNestedData();
    void duplicateCalls();
    void statusAndArtifactValidation();
    void listContinuesThroughCoreError();
    void tinyEvents();
    void malformedModel();
};
void CodecTest::originalRows()
{
    const auto rows = QJsonDocument::fromJson(fixture("extension-rows.json")).array();
    QCOMPARE(rows.size(), 11);
    QSet<QString> names;
    int applicable = 0, adapted = 0, skipped = 0;
    for (const auto &row : rows) {
        const auto value = row.toObject();
        names.insert(value.value(QStringLiteral("name")).toString());
        const auto status = value.value(QStringLiteral("status")).toString();
        applicable += status == QLatin1String("applicable");
        adapted += status == QLatin1String("adapted");
        skipped += status == QLatin1String("skipped");
        QVERIFY(!value.value(QStringLiteral("reason")).toString().isEmpty());
    }
    QCOMPARE(names.size(), 11); QCOMPARE(applicable, 1); QCOMPARE(adapted, 1); QCOMPARE(skipped, 9);
    QVERIFY(isA2uiPart(dataPart(ui())));
    AgentCard card; card.a2ui = true;
    QVERIFY(!activate(card, {QStringLiteral("other")}));
}
void CodecTest::sseGrammar()
{
    const QByteArray bytes = QByteArray::fromHex("efbbbf") +
        ": comment\r\nunknown: ignored\rdata: first\rdata:  second\nid: cursor\nretry: 12\n\n"
        "event: ignored\ndata: hidden\n\nevent: message\ndata:\n\ndata: unterminated";
    for (qsizetype split = 0; split <= bytes.size(); ++split) {
        SseDecoder decoder; QList<SseEvent> events;
        auto consume = [&](SseEvent event) { events.append(event); };
        decoder.feed(QByteArrayView(bytes).first(split), consume);
        decoder.feed(QByteArrayView(bytes).sliced(split), consume); decoder.finish();
        QCOMPARE(events.size(), 2);
        QCOMPARE(events[0].data, QByteArray("first\n second"));
        QCOMPARE(events[0].id, QStringLiteral("cursor"));
        QCOMPARE(events[0].retry, std::optional<quint64>(12));
        QCOMPARE(events[1].data, QByteArray());
        QCOMPARE(decoder.retainedBytes(), 0);
    }
    const auto unicode = QByteArray("data: ") + QString::fromUtf8("Grüße 🌍").toUtf8() + "\n\n";
    for (qsizetype split = 0; split <= unicode.size(); ++split)
        QCOMPARE(decodeSse(unicode, split), QJsonArray{QString::fromUtf8("Grüße 🌍")});
    SseDecoder bad;
    QVERIFY(fails([&] { bad.feed(QByteArray("data: \xff\n\n"), [](SseEvent) {}); }));
    SseDecoder truncated;
    truncated.feed(QByteArray("data: \xc3"), [](SseEvent) {});
    QVERIFY(fails([&] { truncated.finish(); }));
}
void CodecTest::capturedPartitions_data()
{
    QTest::addColumn<QString>("file");
    for (const auto *name : {"newsletter.sse", "rpc.sse", "resub-error.sse", "plain.sse", "renderer-call.sse", "interrupted.sse"})
        QTest::newRow(name) << QString::fromUtf8(name);
    const auto sources = object(fixture("sdk/sources.json")).value(QStringLiteral("entities")).toArray();
    for (const auto &row : sources) {
        const auto name = QStringLiteral("sdk/") + row.toObject().value(QStringLiteral("file")).toString();
        if (name.endsWith(QLatin1String(".sse"))) QTest::newRow(qPrintable(name)) << name;
    }
}
void CodecTest::capturedPartitions()
{
    QFETCH(QString, file);
    const auto bytes = fixture(file.toUtf8().constData());
    const auto expected = capturedTrace(bytes); QVERIFY(!expected.isEmpty());
    QCOMPARE(decodeSse(bytes, 0), expected);
    for (qsizetype split = 0; split <= bytes.size(); ++split) QCOMPARE(decodeSse(bytes, split), expected);
    SseDecoder decoder; QJsonArray actual;
    for (const auto byte : bytes) decoder.feed(QByteArrayView(&byte, 1), [&](SseEvent event) { actual.append(QString::fromUtf8(event.data)); });
    decoder.finish(); QCOMPARE(actual, expected);
}
void CodecTest::captures()
{
    struct Sample { const char *file; int texts, envelopes; bool complete; };
    for (const auto &sample : {Sample{"newsletter.sse", 1, 1, true}, {"rpc.sse", 0, 1, true},
                             {"plain.sse", 1, 0, true}, {"renderer-call.sse", 1, 1, true},
                             {"interrupted.sse", 0, 0, false}}) {
        IdentityLedger identities; EventDecoder decoder(QStringLiteral("c1"), true, identities);
        SseDecoder sse; int texts = 0, envelopes = 0;
        sse.feed(fixture(sample.file), [&](SseEvent data) {
            const auto reply = decodeReply(data.data, u"r1", true);
            QVERIFY(!reply.errorCode);
            const auto event = decoder.decode(reply.result);
            for (const auto &item : event.items) {
                texts += item.kind == Item::Text;
                envelopes += item.kind == Item::Envelope;
            }
        });
        sse.finish(); QCOMPARE(texts, sample.texts); QCOMPARE(envelopes, sample.envelopes);
        QCOMPARE(decoder.completeAtEof(), sample.complete);
    }
    const auto error = decodeReply(fixture("array-error.json"), u"r1", false);
    QCOMPARE(error.errorCode, std::optional<qint32>(-32602));
    IdentityLedger identities; EventDecoder decoder(QStringLiteral("c1"), true, identities);
    const auto task = decoder.decode(decodeReply(fixture("task.json"), u"r1", false).result);
    QCOMPARE(task.kind, Event::Task); QVERIFY(task.items.isEmpty()); QVERIFY(decoder.completeAtEof());
}
void CodecTest::rpcValidation()
{
    for (const auto *bad : {R"([])", R"({"jsonrpc":"2.0","id":"r"})", R"({"jsonrpc":"1.0","id":"r","result":{}})",
        R"({"jsonrpc":"2.0","id":"other","result":{}})", R"({"jsonrpc":"2.0","id":1,"result":{}})",
        R"({"jsonrpc":"2.0","id":"r","result":{},"error":{}})", R"({"jsonrpc":"2.0","id":"r","result":[]})",
        R"({"jsonrpc":"2.0","id":"r","error":{"code":1.5,"message":"x"}})",
        R"({"jsonrpc":"2.0","id":"r","error":{"code":1,"message":1}})",
        R"({"jsonrpc":"2.0","id":"r","id":"r","result":{}})",
        R"({"jsonrpc":"2.0","id":"r","result":{"kind":"message"},"method":"x"})"})
        QVERIFY2(fails([&] { decodeReply(QByteArrayView(bad), u"r", false); }), bad);
    const auto reply = decodeReply(R"({"jsonrpc":"2.0","id":"r","error":{"code":-1,"message":"x","data":null}})", u"r", false);
    QCOMPARE(reply.errorCode, std::optional<qint32>(-1)); QVERIFY(reply.errorData.isNull());
}
void CodecTest::cardNegotiation()
{
    const auto bytes = fixture("card.json"); const auto card = decodeCard(bytes);
    QVERIFY(!decodeCardError(bytes));
    QCOMPARE(decodeCardError(R"({"jsonrpc":"2.0","id":null,"error":{"code":-32009,"message":"remote"}})"), std::optional<qint32>(-32009));
    QVERIFY(card.a2ui); QVERIFY(!card.acceptsInlineCatalogs);
    QVERIFY(activate(card, {extensionUri()})); QVERIFY(!activate(card, {}));
    auto json = object(bytes); json.insert(QStringLiteral("protocolVersion"), QStringLiteral("1.0"));
    QVERIFY(fails([&] { decodeCard(QJsonDocument(json).toJson()); }, Error::UnsupportedVersion));
    json.insert(QStringLiteral("protocolVersion"), QStringLiteral("0.3.0"));
    json.insert(QStringLiteral("preferredTransport"), QStringLiteral("HTTP+JSON"));
    json.insert(QStringLiteral("additionalInterfaces"), QJsonArray{object(R"({"transport":"JSONRPC","url":"https://[::1]/alt","protocolVersion":"0.3.0"})")});
    QCOMPARE(decodeCard(QJsonDocument(json).toJson()).endpoint.path(), QStringLiteral("/alt"));
    json = object(bytes); auto caps = json.value(QStringLiteral("capabilities")).toObject();
    caps.insert(QStringLiteral("extensions"), QJsonArray{object(R"({"uri":"other","required":true})")}); json.insert(QStringLiteral("capabilities"), caps);
    QVERIFY(fails([&] { decodeCard(QJsonDocument(json).toJson()); }, Error::UnsupportedExtension));
    caps.insert(QStringLiteral("extensions"), QJsonArray{object(R"({"uri":"https://a2ui.org/a2a-extension/a2ui/v1.0","params":{"1.0":{}}})")}); json.insert(QStringLiteral("capabilities"), caps);
    QVERIFY(fails([&] { decodeCard(QJsonDocument(json).toJson()); }));
    caps.insert(QStringLiteral("extensions"), QJsonArray{object(R"({"uri":"https://a2ui.org/a2a-extension/a2ui/v0.9"})")}); json.insert(QStringLiteral("capabilities"), caps);
    QVERIFY(!decodeCard(QJsonDocument(json).toJson()).a2ui);
    caps.insert(QStringLiteral("streaming"), false); json.insert(QStringLiteral("capabilities"), caps);
    QVERIFY(fails([&] { decodeCard(QJsonDocument(json).toJson()); }, Error::UnsupportedStreaming));
}
void CodecTest::modernCards()
{
    const auto base = object(R"({"version":"99.0","capabilities":{"streaming":true},"supportedInterfaces":[{"protocolVersion":"1.0.1","protocolBinding":"JSONRPC","url":"https://agent.test/v1","tenant":"acme"},{"protocolVersion":"0.3.0","protocolBinding":"JSONRPC","url":"https://agent.test/v03"}]})");
    const auto decode = [](QJsonObject card) { return decodeCard(QJsonDocument(card).toJson()); };
    auto selected = decode(base);
    QCOMPARE(selected.wireVersion, WireVersion::V10); QCOMPARE(selected.tenant, QStringLiteral("acme"));
    auto card = base; auto interfaces = card.value(QStringLiteral("supportedInterfaces")).toArray();
    auto reversed = QJsonArray{interfaces[1], interfaces[0]}; card.insert(QStringLiteral("supportedInterfaces"), reversed);
    QCOMPARE(decode(card).wireVersion, WireVersion::V03); QVERIFY(decode(card).tenant.isEmpty());
    auto rest = interfaces[0].toObject(); rest.insert(QStringLiteral("protocolBinding"), QStringLiteral("HTTP+JSON"));
    card.insert(QStringLiteral("supportedInterfaces"), QJsonArray{rest, interfaces[1]});
    QCOMPARE(decode(card).wireVersion, WireVersion::V03);
    for (const auto *binding : {"HTTP+JSON", "GRPC"}) {
        rest.insert(QStringLiteral("protocolBinding"), QString::fromUtf8(binding));
        card.insert(QStringLiteral("supportedInterfaces"), QJsonArray{rest});
        QVERIFY(fails([&] { decode(card); }, Error::UnsupportedBinding));
    }
    auto bad = interfaces[0].toObject(); bad.insert(QStringLiteral("protocolVersion"), QStringLiteral("2.0"));
    card.insert(QStringLiteral("supportedInterfaces"), QJsonArray{bad});
    QVERIFY(fails([&] { decode(card); }, Error::UnsupportedVersion));
    bad.remove(QStringLiteral("protocolVersion")); card.insert(QStringLiteral("supportedInterfaces"), QJsonArray{bad});
    QVERIFY(fails([&] { decode(card); }));
    card.insert(QStringLiteral("supportedInterfaces"), QJsonArray{}); QVERIFY(fails([&] { decode(card); }));
    card.remove(QStringLiteral("supportedInterfaces")); QVERIFY(fails([&] { decode(card); }, Error::UnsupportedVersion));
    selected = decodeCard(QJsonDocument(base).toJson(), {}, [](const QUrl &url) { return url.path() == QLatin1String("/v03"); });
    QCOMPARE(selected.wireVersion, WireVersion::V03);
    card = base; card.insert(QStringLiteral("protocolVersion"), QStringLiteral("0.3.0"));
    QCOMPARE(decode(card).wireVersion, WireVersion::V10); // JS hybrid card
    card = object(fixture("card.json")); card.insert(QStringLiteral("protocolVersion"), QStringLiteral("0.3"));
    QCOMPARE(decode(card).wireVersion, WireVersion::V03);
}
void CodecTest::cardSecurity()
{
    const auto base = object(R"({"capabilities":{"streaming":true},"supportedInterfaces":[{"protocolVersion":"1.0","protocolBinding":"JSONRPC","url":"https://agent.test/rpc"}],"securitySchemes":{"token":{"httpAuthSecurityScheme":{"scheme":"Bearer"}},"key":{"apiKeySecurityScheme":{"name":"x-key","in":"header"}}},"securityRequirements":[{"schemes":{"token":{}}}]})");
    const auto decode = [](QJsonObject card) { return decodeCard(QJsonDocument(card).toJson()); };
    QVERIFY(decode(base).requiresBearer);
    auto card = base; card.insert(QStringLiteral("securityRequirements"), QJsonArray{object(R"({"schemes":{"token":{"list":[]}}})")});
    QVERIFY(decode(card).requiresBearer);
    card.insert(QStringLiteral("securityRequirements"), QJsonArray{object(R"({"schemes":{"token":{},"key":{}}})")});
    QVERIFY(fails([&] { decode(card); }, Error::UnsupportedBinding));
    card.insert(QStringLiteral("securityRequirements"), QJsonArray{QJsonObject{}, object(R"({"schemes":{"key":{}}})")});
    QVERIFY(!decode(card).requiresBearer);
    card.insert(QStringLiteral("securityRequirements"), QJsonArray{QJsonObject{}, object(R"({"schemes":{"token":[]}})")});
    QVERIFY(fails([&] { decode(card); })); // don't skip malformed after anonymous
    card = base; card.insert(QStringLiteral("security"), QJsonArray{}); QVERIFY(fails([&] { decode(card); }));
    card = base; card.remove(QStringLiteral("securityRequirements"));
    card.insert(QStringLiteral("securitySchemes"), object(R"({"token":{"type":"http","scheme":"bearer"}})"));
    QVERIFY(fails([&] { decode(card); })); // don't ignore malformed unused schemes
    card.insert(QStringLiteral("protocolVersion"), QStringLiteral("0.3.0"));
    card.insert(QStringLiteral("security"), QJsonArray{object(R"({"token":[]})")});
    QVERIFY(decode(card).requiresBearer); QCOMPARE(decode(card).wireVersion, WireVersion::V10);
    card.insert(QStringLiteral("security"), QJsonArray{QJsonObject{}, object(R"({"token":{}})")});
    QVERIFY(fails([&] { decode(card); }));
    card = base;
    card.insert(QStringLiteral("securitySchemes"), object(R"({"token":{"type":"http","scheme":"bearer","httpAuthSecurityScheme":{"scheme":"Bearer","description":"","bearerFormat":""}}})"));
    card.insert(QStringLiteral("security"), QJsonArray{object(R"({"token":[]})")});
    card.insert(QStringLiteral("protocolVersion"), QStringLiteral("0.3"));
    QVERIFY(decode(card).requiresBearer); // Python SDK's equivalent merged schemas
    auto schemes = card.value(QStringLiteral("securitySchemes")).toObject(); auto token = schemes.value(QStringLiteral("token")).toObject();
    token.insert(QStringLiteral("scheme"), QStringLiteral("basic")); schemes.insert(QStringLiteral("token"), token);
    card.insert(QStringLiteral("securitySchemes"), schemes); QVERIFY(fails([&] { decode(card); }));
    card = base; card.insert(QStringLiteral("protocolVersion"), QStringLiteral("0.3"));
    QVERIFY(decode(card).requiresBearer); // explicit modern security schema on a hybrid

}
void CodecTest::nativeRequestsAndReplies()
{
    const auto wire = WireVersion::V10;
    const auto offer = makeOffer(AgentCard{}, object(R"({"1.0":{"supportedCatalogIds":[]}})"), {}, true, true);
    const auto request = object(makeRequest(QStringLiteral("r"), QStringLiteral("m"), QStringLiteral("c"),
        {textPart(QStringLiteral("hello")), dataPart(object(R"({"version":"1.0","rendererFunctionResponse":{"functionCallId":"f","value":null}})"))},
        offer, {}, QStringLiteral("t"), {}, wire, QStringLiteral("tenant")));
    const auto nativeRequest = object(makeRequest(QStringLiteral("r"), QStringLiteral("m"), QStringLiteral("c"),
        {textPart(QStringLiteral("hello"), wire)}, offer, {}, {}, {}, wire));
    QVERIFY(!nativeRequest.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject().contains(QStringLiteral("kind")));
    QCOMPARE(request.value(QStringLiteral("method")), QJsonValue(QStringLiteral("SendStreamingMessage")));
    const auto params = request.value(QStringLiteral("params")).toObject(); QCOMPARE(params.value(QStringLiteral("tenant")), QJsonValue(QStringLiteral("tenant")));
    QVERIFY(!params.contains(QStringLiteral("configuration")));
    const auto msg = params.value(QStringLiteral("message")).toObject(); QVERIFY(!msg.contains(QStringLiteral("kind")));
    QCOMPARE(msg.value(QStringLiteral("role")), QJsonValue(QStringLiteral("ROLE_USER")));
    QCOMPARE(msg.value(QStringLiteral("taskId")), QJsonValue(QStringLiteral("t")));
    const auto parts = msg.value(QStringLiteral("parts")).toArray();
    QVERIFY(!parts[0].toObject().contains(QStringLiteral("kind")));
    QVERIFY(parts[1].toObject().value(QStringLiteral("data")).isObject());
    QCOMPARE(parts[1].toObject().value(QStringLiteral("mediaType")), QJsonValue(QStringLiteral("application/a2ui+json")));
    QVERIFY(isA2uiPart(parts[1].toObject(), wire));
    const auto decode = [&](QJsonObject result, ReplyShape shape = ReplyShape::Stream) {
        return decodeReply(QJsonDocument(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), QStringLiteral("r")}, {QStringLiteral("result"), result}}).toJson(), u"r", true, {}, wire, shape);
    };
    const auto task = object(R"({"id":"t","contextId":"c","status":{"state":"TASK_STATE_COMPLETED"}})");
    QCOMPARE(decode({{QStringLiteral("task"), task}}).result.value(QStringLiteral("task")).toObject(), task);
    QCOMPARE(decode(task, ReplyShape::Task).result, task);
    QVERIFY(fails([&] { decode(task); }));
    QVERIFY(fails([&] { decode({{QStringLiteral("task"), task}}, ReplyShape::Task); }));
    QVERIFY(fails([&] { decode({{QStringLiteral("task"), task}, {QStringLiteral("message"), QJsonObject{}}}); }));
    QVERIFY(fails([&] { decode({{QStringLiteral("message"), QJsonValue::Null}}); }));
    const auto error = decodeReply(R"({"jsonrpc":"2.0","id":"r","error":{"code":-32009,"message":"remote secret","data":[{"@type":"type.googleapis.com/a2a.VersionNotSupportedError","supportedVersions":["1.0"]}]}})", u"r", true, {}, wire);
    QCOMPARE(error.errorCode.value(), -32009); QVERIFY(error.errorData.isArray());
}
void CodecTest::nativeEvents()
{
    const auto wire = WireVersion::V10;
    const auto initial = object(R"({"task":{"id":"t","contextId":"c","status":{"state":"TASK_STATE_WORKING"}}})");
    const auto status = [](QString state) {
        QJsonObject content{{QStringLiteral("taskId"), QStringLiteral("t")}, {QStringLiteral("contextId"), QStringLiteral("c")},
            {QStringLiteral("status"), QJsonObject{{QStringLiteral("state"), state}}}};
        return QJsonObject{{QStringLiteral("statusUpdate"), content}};
    };
    for (const auto *name : {"COMPLETED", "FAILED", "CANCELED", "REJECTED", "INPUT_REQUIRED", "AUTH_REQUIRED"}) {
        IdentityLedger identities; EventDecoder decoder(QStringLiteral("c"), true, identities, {}, wire);
        QCOMPARE(decoder.decode(initial).state, QStringLiteral("working")); QVERIFY(!decoder.completeAtEof());
        const auto state = QStringLiteral("TASK_STATE_") + QString::fromUtf8(name);
        const auto event = decoder.decode(status(state)); QCOMPARE(event.wireState, state); QVERIFY(decoder.completeAtEof());
        QCOMPARE(event.finishesTurn, state != QLatin1String("TASK_STATE_INPUT_REQUIRED")); QVERIFY(!event.final);
    }
    IdentityLedger identities; EventDecoder decoder(QStringLiteral("c"), true, identities, {}, wire);
    QVERIFY(fails([&] { decoder.decode(status(QStringLiteral("TASK_STATE_WORKING"))); })); // no initial task
    EventDecoder bare(QStringLiteral("c"), false, identities, {}, wire);
    QCOMPARE(bare.decode(initial.value(QStringLiteral("task")).toObject(), true).kind, Event::Task);
    EventDecoder omitted(QStringLiteral("c"), false, identities, {}, wire);
    const auto unknown = omitted.decode(object(R"({"task":{"id":"t","contextId":"c","status":{}}})"));
    QCOMPARE(unknown.state, QStringLiteral("unknown")); QCOMPARE(unknown.wireState, QStringLiteral("TASK_STATE_UNSPECIFIED")); QVERIFY(!omitted.completeAtEof());
    for (const auto *bad : {R"({"message":{"messageId":"m","role":"ROLE_AGENT","parts":[{"text":"hello"}]}})",
        R"({"message":{"messageId":"m","contextId":"wrong","role":"ROLE_AGENT","parts":[{"text":"hello"}]}})",
        R"({"message":{"messageId":"m","contextId":"c","role":"agent","parts":[{"text":"hello"}]}})",
        R"({"task":{"id":"t","contextId":"c","status":{"state":"working"}}})",
        R"({"task":{"kind":"task","id":"t","contextId":"c","status":{"state":"TASK_STATE_WORKING"}}})",
        R"({"task":{"id":"t","contextId":"c","final":false,"status":{"state":"TASK_STATE_WORKING"}}})"}) {
        IdentityLedger ledger; EventDecoder invalid(QStringLiteral("c"), true, ledger, {}, wire);
        QVERIFY2(fails([&] { invalid.decode(object(bad)); }), bad);
    }
    EventDecoder direct(QStringLiteral("c"), false, identities, {}, wire);
    const auto msg = object(R"({"message":{"messageId":"direct","contextId":"c","role":"ROLE_AGENT","parts":[{"text":"hello"}]}})");
    QCOMPARE(direct.decode(msg).items[0].text, QStringLiteral("hello")); QVERIFY(direct.completeAtEof());
    QVERIFY(fails([&] { direct.decode(msg); }));
    EventDecoder bound(QStringLiteral("c"), false, identities, {}, wire); bound.decode(initial);
    auto wrong = status(QStringLiteral("TASK_STATE_WORKING")); auto content = wrong.value(QStringLiteral("statusUpdate")).toObject();
    content.insert(QStringLiteral("taskId"), QStringLiteral("other")); wrong.insert(QStringLiteral("statusUpdate"), content);
    QVERIFY(fails([&] { bound.decode(wrong); }));
}
void CodecTest::nativeParts()
{
    const auto wire = WireVersion::V10;
    const auto decode = [&](QJsonArray parts) {
        IdentityLedger identities; EventDecoder decoder(QStringLiteral("c"), true, identities, {}, wire);
        auto msg = message(parts); msg.remove(QStringLiteral("kind")); msg.insert(QStringLiteral("role"), QStringLiteral("ROLE_AGENT"));
        return decoder.decode({{QStringLiteral("message"), msg}});
    };
    for (int mime = 0; mime < 3; ++mime) {
        auto part = dataPart(ui(), wire);
        if (mime == 0) part.remove(QStringLiteral("metadata"));
        if (mime == 1) part.remove(QStringLiteral("mediaType"));
        QCOMPARE(decode({part}).items.size(), 1);
        part.insert(QStringLiteral("data"), QJsonArray{ui(), ui()}); QCOMPARE(decode({part}).items.size(), 2);
    }
    auto part = dataPart(ui(), wire); part.insert(QStringLiteral("mediaType"), QStringLiteral("application/json"));
    QVERIFY(fails([&] { decode({part}); }));
    IdentityLedger echoIds; EventDecoder echo(QStringLiteral("c"), false, echoIds, {}, wire);
    auto user = message({part}); user.remove(QStringLiteral("kind")); user.insert(QStringLiteral("role"), QStringLiteral("ROLE_USER"));
    QVERIFY(fails([&] { echo.decode({{QStringLiteral("message"), user}}); }));
    for (const auto *bad : {R"({"text":"x","data":null})", R"({"raw":"eA==","url":"https://example.test/x"})",
        R"({})", R"({"kind":"text","text":"x"})", R"({"content":{"text":"x"}})", R"({"text":"x","metadata":null})"})
        QVERIFY2(fails([&] { decode({object(bad)}); }), bad);
    for (const auto &value : {QJsonValue(QJsonValue::Null), QJsonValue(true), QJsonValue(1.0), QJsonValue(QStringLiteral("x"))}) {
        QCOMPARE(decode({QJsonObject{{QStringLiteral("data"), value}}}).items.size(), 0); // broader A2A Value
        part = dataPart(ui(), wire); part.insert(QStringLiteral("data"), value);
        QVERIFY(fails([&] { decode({part}); })); // invalid A2UI payload
    }
    const QJsonArray files{object(R"({"url":"https://example.test/file"})"), object(R"({"raw":"eA=="})")};
    const auto ignoredFiles = decode(files);
    QCOMPARE(ignoredFiles.items.size(), 0);
    const auto numbers = decode({dataPart(object(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","value":[9007199254740991,9007199254740992,9007199254740993]}})"), wire)});
    QCOMPARE(numbers.items.size(), 1);
    const auto array = numbers.items[0].envelope.value(QStringLiteral("updateDataModel")).toObject().value(QStringLiteral("value")).toArray();
    QCOMPARE(array[0].toInteger(), qint64(9007199254740991)); QCOMPARE(array[2].toInteger(), qint64(9007199254740993));
}
void CodecTest::nativeLimits()
{
    const auto wrapper = object(R"({"task":{"id":"t","contextId":"c","status":{"state":"TASK_STATE_WORKING"},"metadata":{"padding":"xxxxxxxx"}}})");
    const auto bytes = QJsonDocument(wrapper).toJson(QJsonDocument::Compact).size();
    for (int delta : {-1, 0, 1}) {
        Limits limits; limits.eventBytes = bytes + delta; IdentityLedger ledger;
        EventDecoder decoder(QStringLiteral("c"), false, ledger, limits, WireVersion::V10);
        QCOMPARE(fails([&] { decoder.decode(wrapper); }, Error::Limit), delta < 0);
    }
    for (int count : {1000, 1001}) {
        QJsonArray history;
        for (int i = 0; i < count; ++i) history.append(QJsonObject{});
        auto task = wrapper.value(QStringLiteral("task")).toObject(); task.insert(QStringLiteral("history"), history);
        IdentityLedger ledger; EventDecoder decoder(QStringLiteral("c"), false, ledger, {}, WireVersion::V10);
        QCOMPARE(fails([&] { decoder.decode({{QStringLiteral("task"), task}}); }, Error::Limit), count > 1000);
    }

}
void CodecTest::sdkCaptures_data()
{
    QTest::addColumn<QJsonObject>("source");
    for (const auto &row : object(fixture("sdk/sources.json")).value(QStringLiteral("entities")).toArray()) {
        const auto source = row.toObject();
        QTest::newRow(qPrintable(source.value(QStringLiteral("file")).toString())) << source;
    }
}
void CodecTest::sdkCaptures()
{
    QFETCH(QJsonObject, source);
    const auto name = QStringLiteral("sdk/") + source.value(QStringLiteral("file")).toString();
    const auto bytes = fixture(name.toUtf8().constData());
    const auto wire = source.value(QStringLiteral("wire")) == QLatin1String("1.0") ? WireVersion::V10 : WireVersion::V03;
    if (source.value(QStringLiteral("kind")) == QLatin1String("card")) {
        const auto card = decodeCard(bytes); QCOMPARE(card.wireVersion, wire);
        QCOMPARE(card.endpoint.port(), 8000); QVERIFY(card.a2ui); return;
    }
    const auto rpc = source.value(QStringLiteral("rpcId")).toString();
    const bool control = source.value(QStringLiteral("control")).toBool();
    const bool streamed = source.value(QStringLiteral("kind")) == QLatin1String("sse");
    IdentityLedger ledger;
    EventDecoder decoder(source.value(QStringLiteral("contextId")).toString(), true, ledger, {}, wire);
    int events = 0, texts = 0, envelopes = 0;
    const auto consume = [&](QByteArray data) {
        ++events;
        const auto reply = decodeReply(data, rpc, streamed, {}, wire, control ? ReplyShape::Task : ReplyShape::Stream);
        const auto error = source.value(QStringLiteral("error"));
        if (!error.isNull()) {
            QCOMPARE(reply.errorCode.value(), error.toInt());
            if (wire == WireVersion::V10) {
                QVERIFY(reply.errorData.isArray());
                QVERIFY(reply.errorData.toArray()[0].toObject().value(QStringLiteral("@type")).isString());
            }
            return;
        }
        QVERIFY(!reply.errorCode);
        const auto event = decoder.decode(reply.result, control);
        if (control) { QCOMPARE(event.kind, Event::Task); return; }
        for (const auto &item : event.items) {
            texts += item.kind == Item::Text; envelopes += item.kind == Item::Envelope;
            if (rpc == QLatin1String("values") && item.kind == Item::Envelope) {
                const auto numbers = item.envelope.value(QStringLiteral("updateDataModel")).toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("numbers")).toArray();
                QCOMPARE(numbers.size(), 3); QCOMPARE(numbers[0].toDouble(), 9007199254740991.0);
                QCOMPARE(numbers[2].toDouble(), 9007199254740992.0); // already rounded by the SDK
            }
        }
    };
    if (streamed) { SseDecoder sse; sse.feed(bytes, [&](SseEvent event) { consume(event.data); }); sse.finish(); }
    else consume(bytes);
    QCOMPARE(events, source.value(QStringLiteral("events")).toInt());
    QCOMPARE(texts, source.value(QStringLiteral("texts")).toInt());
    QCOMPARE(envelopes, source.value(QStringLiteral("envelopes")).toInt());
    if (source.value(QStringLiteral("error")).isNull()) QCOMPARE(decoder.completeAtEof(), source.value(QStringLiteral("complete")).toBool());
}
void CodecTest::outgoingMetadata()
{
    const auto caps = object(R"({"1.0":{"supportedCatalogIds":["known","inline","private"],"inlineCatalogs":[{"catalogId":"known"},{"catalogId":"inline"},{"catalogId":"private"}]},"0.9":{}})");
    AgentCard card; card.a2ui = true; card.acceptsInlineCatalogs = true; card.supportedCatalogIds = {QStringLiteral("known")};
    const auto offer = makeOffer(card, caps, {QStringLiteral("known"), QStringLiteral("inline")});
    QCOMPARE(offer.capabilities.keys(), QStringList{QStringLiteral("1.0")});
    QCOMPARE(offer.capabilities.value(QStringLiteral("1.0")).toObject().value(QStringLiteral("inlineCatalogs")).toArray(), QJsonArray{object(R"({"catalogId":"inline"})")});
    const auto model = object(R"({"version":"1.0","surfaces":{"s":{"value":null}}})");
    const auto bytes = makeRequest(QStringLiteral("r"), QStringLiteral("m"), QStringLiteral("c"), {textPart(QStringLiteral("hello")), dataPart(object(R"({"version":"1.0","rendererFunctionResponse":{"functionCallId":"f","value":null}})"))}, offer, model, QStringLiteral("paused"));
    const auto request = object(bytes); QCOMPARE(request.value(QStringLiteral("method")).toString(), QStringLiteral("message/stream"));
    const auto msg = request.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
    QCOMPARE(msg.value(QStringLiteral("taskId")).toString(), QStringLiteral("paused"));
    const auto metadata = msg.value(QStringLiteral("metadata")).toObject();
    QCOMPARE(metadata.value(QStringLiteral("a2uiRendererCapabilities")).toObject(), offer.capabilities);
    QCOMPARE(metadata.value(QStringLiteral("a2uiRendererDataModel")).toObject(), model);
    QVERIFY(msg.value(QStringLiteral("parts")).toArray()[1].toObject().value(QStringLiteral("data")).isObject());
    auto withdrawn = makeOffer(card, caps, {}, false); withdrawn.conversationUi = true;
    const auto next = object(makeRequest(QStringLiteral("r2"), QStringLiteral("m2"), QStringLiteral("c"), {textPart(QStringLiteral("text"))}, withdrawn, model));
    const auto nextMeta = next.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("metadata")).toObject();
    QVERIFY(!nextMeta.contains(QStringLiteral("a2uiRendererCapabilities"))); QVERIFY(nextMeta.contains(QStringLiteral("a2uiRendererDataModel")));
    AgentCard plain;
    QVERIFY(!makeOffer(plain, caps, {}).ui);
    const auto unadvertised = makeOffer(plain, caps, {}, true, true);
    QVERIFY(unadvertised.ui); QVERIFY(!unadvertised.advertised);
    QVERIFY(!unadvertised.capabilities.value(QStringLiteral("1.0")).toObject().contains(QStringLiteral("inlineCatalogs")));
    const auto plainRequest = object(makeRequest(QStringLiteral("r"), QStringLiteral("m"), QStringLiteral("c"), {textPart(QStringLiteral("hi"))}, {}, model));
    QVERIFY(plainRequest.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("metadata")).toObject().isEmpty());
}
void CodecTest::orderedParts()
{
    IdentityLedger ledger; EventDecoder decoder(QStringLiteral("c"), true, ledger);
    auto list = dataPart(ui()); list.insert(QStringLiteral("data"), QJsonArray{ui(), 42, QJsonArray{ui()}, QJsonObject{}, ui()});
    auto legacy = list; legacy.insert(QStringLiteral("metadata"), object(R"({"mimeType":"application/json+a2ui"})"));
    const auto event = decoder.decode(message({textPart(QStringLiteral("before")), list, legacy, textPart(QStringLiteral("after"))}));
    QCOMPARE(event.items.size(), 7);
    QCOMPARE(event.items[0].text, QStringLiteral("before"));
    QCOMPARE(event.items[1].kind, Item::Envelope); QCOMPARE(event.items[2].kind, Item::InvalidItem);
    QCOMPARE(event.items[3].kind, Item::InvalidItem); QCOMPARE(event.items[4].kind, Item::Envelope);
    QVERIFY(event.items[4].envelope.isEmpty()); QCOMPARE(event.items[5].envelope, ui());
    QCOMPARE(event.items[6].text, QStringLiteral("after"));
    IdentityLedger plainLedger; EventDecoder plain(QStringLiteral("c"), false, plainLedger);
    const auto ignored = plain.decode(message({dataPart(ui()), textPart(QStringLiteral("text"))}));
    QCOMPARE(ignored.items.size(), 2);
    QCOMPARE(ignored.items[0].kind, Item::UnrequestedUi); QVERIFY(ignored.items[0].envelope.isEmpty());
    QCOMPARE(ignored.items[1].kind, Item::Text); QCOMPARE(ignored.items[1].text, QStringLiteral("text"));
    auto echo = message({dataPart(ui())}, QStringLiteral("echo")); echo.insert(QStringLiteral("role"), QStringLiteral("user"));
    QVERIFY(decoder.decode(echo).items.isEmpty());
}
void CodecTest::identities()
{
    IdentityLedger ledger;
    QCOMPARE(ledger.rememberMessage(QStringLiteral("c"), {}, QStringLiteral("m"), {textPart(QStringLiteral("a"))}), 0);
    QCOMPARE(ledger.rememberMessage(QStringLiteral("c"), {}, QStringLiteral("m"), {textPart(QStringLiteral("a"))}), 1);
    QCOMPARE(ledger.rememberMessage(QStringLiteral("c"), {}, QStringLiteral("m"), {textPart(QStringLiteral("a")), dataPart(ui())}), 1);
    QVERIFY(fails([&] { ledger.rememberMessage(QStringLiteral("c"), {}, QStringLiteral("m"), {textPart(QStringLiteral("b"))}); }, Error::IdentityConflict));
    QVERIFY(ledger.rememberCall(QStringLiteral("f"), ui())); QVERIFY(!ledger.rememberCall(QStringLiteral("f"), ui()));
    ledger.rememberResult(QStringLiteral("f"), object(R"({"value":null})"));
    QVERIFY(ledger.callResult(u"f")->value(QStringLiteral("value")).isNull());
    QVERIFY(fails([&] { ledger.rememberCall(QStringLiteral("f"), {}); }, Error::IdentityConflict));
}
void CodecTest::malformedEvents()
{
    for (const auto *bytes : {R"({"kind":"task","id":"t","contextId":"c","status":{"state":"nonsense"}})",
        R"({"kind":"status-update","taskId":"t","contextId":"c","final":"yes","status":{"state":"working"}})",
        R"({"kind":"message","messageId":"m","role":"agent","parts":"text"})",
        R"({"kind":"message","messageId":"m","role":"agent","contextId":"other","parts":[]})",
        R"({"kind":"status-update","taskId":"t","contextId":"c","status":{"state":"working","message":{"kind":"message","role":"agent","messageId":"m","taskId":"other","parts":[]}}})"}) {
        IdentityLedger ledger; EventDecoder decoder(QStringLiteral("c"), true, ledger);
        QVERIFY2(fails([&] { decoder.decode(object(bytes)); }), bytes);
    }
    IdentityLedger ledger; EventDecoder decoder(QStringLiteral("c"), true, ledger);
    auto final = object(R"({"kind":"status-update","taskId":"t","contextId":"c","final":true,"status":{"state":"input-required"}})");
    auto status = final.value(QStringLiteral("status")).toObject(); status.insert(QStringLiteral("message"), message({textPart(QStringLiteral("answer"))})); final.insert(QStringLiteral("status"), status);
    QCOMPARE(decoder.decode(final).items.size(), 1); QVERIFY(decoder.completeAtEof());
    QVERIFY(decoder.decode(final).items.isEmpty());
}
void CodecTest::limits()
{
    Limits limits; limits.lineBytes = 8; limits.eventBytes = 16; limits.exchangeBytes = 24;
    SseDecoder decoder(limits);
    QVERIFY(fails([&] { decoder.feed(QByteArray("data: 123\n\n"), [](SseEvent) {}); }, Error::Limit));
    limits.lineBytes = 32; limits.eventBytes = 8; SseDecoder event(limits);
    QVERIFY(fails([&] { event.feed(QByteArray("data: 123\n\n"), [](SseEvent) {}); }, Error::Limit));
    limits.eventBytes = 32; SseDecoder comments(limits);
    QVERIFY(fails([&] { comments.feed(QByteArray(25, ':'), [](SseEvent) {}); }, Error::Limit));
    limits = {}; limits.identityEntries = 1; IdentityLedger ledger(limits);
    ledger.rememberMessage(QStringLiteral("c"), {}, QStringLiteral("m"), {});
    QVERIFY(fails([&] { ledger.rememberCall(QStringLiteral("f"), {}); }, Error::Limit));
    limits = {}; limits.identityBytes = 8; IdentityLedger small(limits);
    QVERIFY(fails([&] { small.rememberMessage(QStringLiteral("c"), {}, QStringLiteral("m"), {}); }, Error::Limit));
    limits = {}; limits.idBytes = 1; IdentityLedger ids(limits);
    QVERIFY(fails([&] { ids.rememberMessage(QStringLiteral("cc"), {}, QStringLiteral("m"), {}); }, Error::Limit));
    limits = {}; limits.outgoingBytes = 10;
    QVERIFY(fails([&] { makeRequest(QStringLiteral("r"), QStringLiteral("m"), QStringLiteral("c"), {}, {}, {}, {}, limits); }, Error::Limit));
    limits = {}; limits.depth = 2;
    QVERIFY(fails([&] { decodeReply(R"({"jsonrpc":"2.0","id":"r","result":{"a":{"b":{}}}})", u"r", false, limits); }, Error::Limit));
    limits = {}; limits.pendingBytes = 128;
    IdentityLedger retained; EventDecoder output(QStringLiteral("c"), true, retained, limits);
    QVERIFY(fails([&] { output.decode(message({textPart(QStringLiteral("too large"))})); }, Error::Limit));
}
void CodecTest::deterministicInput()
{
    std::mt19937 random(0xa2a030);
    const auto captured = fixture("newsletter.sse"); const auto expected = capturedTrace(captured);
    QVERIFY(!expected.isEmpty());
    for (int run = 0; run < 100; ++run) {
        SseDecoder decoder; QJsonArray actual;
        for (qsizetype offset = 0; offset < captured.size();) {
            const auto count = qMin<qsizetype>(1 + random() % 127, captured.size() - offset);
            decoder.feed(QByteArrayView(captured).sliced(offset, count), [&](SseEvent event) { actual.append(QString::fromUtf8(event.data)); }); offset += count;
        }
        decoder.finish(); QCOMPARE(actual, expected);
    }
    for (int run = 0; run < 500; ++run) {
        auto bytes = captured;
        bytes[qsizetype(random() % unsigned(bytes.size()))] = char(random() % 256);
        IdentityLedger identities; EventDecoder events(QStringLiteral("c1"), true, identities);
        SseDecoder decoder;
        try {
            decoder.feed(bytes, [&](SseEvent event) {
                const auto reply = decodeReply(event.data, u"r1", true);
                if (!reply.errorCode) events.decode(reply.result);
            });
            decoder.finish();
        } catch (const CodecError &) {}
        QVERIFY(identities.retainedBytes() <= Limits{}.identityBytes);
        QVERIFY(decoder.retainedBytes() <= Limits{}.eventBytes + Limits{}.lineBytes + Limits{}.idBytes);
    }
    for (int run = 0; run < 2000; ++run) {
        QByteArray bytes; const auto length = random() % 512;
        for (unsigned i = 0; i < length; ++i) bytes.append(char(random() % 256));
        try { SseDecoder decoder; decoder.feed(bytes, [](SseEvent) {}); decoder.finish(); } catch (const CodecError &) {}
        try { decodeReply(bytes, u"r", true); } catch (const CodecError &) {}
        try { decodeCard(bytes); } catch (const CodecError &) {}
    }
}
void CodecTest::messageContinuation()
{
    IdentityLedger ledger; EventDecoder decoder(QStringLiteral("c"), true, ledger);
    const auto first = message({textPart(QStringLiteral("a"))});
    QCOMPARE(decoder.decode(first).items.size(), 1);
    QVERIFY(decoder.completeAtEof());
    QCOMPARE(decoder.decode(message({textPart(QStringLiteral("a")), dataPart(ui())})).items.size(), 1);
    QCOMPARE(decoder.decode(message({textPart(QStringLiteral("a"))}, QStringLiteral("next"))).items.size(), 1);
    QVERIFY(fails([&] { decoder.decode(message({textPart(QStringLiteral("conflict"))})); }, Error::IdentityConflict));
}
void CodecTest::pendingBudget()
{
    Limits limits; limits.pendingBytes = 192; limits.queuedEntries = 2;
    PendingQueue queue(limits);
    QVERIFY(queue.append(QByteArray())); QVERIFY(queue.append(QByteArray(64, 'x')));
    QCOMPARE(queue.entries(), 2); QCOMPARE(queue.retainedBytes(), 192);
    QVERIFY(!queue.append(QByteArray())); QCOMPARE(queue.take(), QByteArray());
    QVERIFY(!queue.append(QByteArray(65, 'x'))); QCOMPARE(queue.retainedBytes(), 128);
    QCOMPARE(queue.take(), QByteArray(64, 'x')); QCOMPARE(queue.retainedBytes(), 0);
    QVERIFY(queue.append(QByteArray(128, 'x'))); QVERIFY(!queue.append(QByteArray()));
    queue.clear(); QCOMPARE(queue.entries(), 0); QCOMPARE(queue.retainedBytes(), 0);
}
void CodecTest::exactLimits()
{
    for (qsizetype bound : {qsizetype(7), qsizetype(8), qsizetype(9)}) {
        Limits limits; limits.lineBytes = bound;
        SseDecoder decoder(limits);
        const bool rejected = fails([&] { decoder.feed(QByteArray("data: 12\n\n"), [](SseEvent) {}); }, Error::Limit);
        QCOMPARE(rejected, bound < 8);
        limits = {}; limits.exchangeBytes = bound;
        SseDecoder total(limits);
        QCOMPARE(fails([&] { total.feed(QByteArray(8, ':'), [](SseEvent) {}); }, Error::Limit), bound < 8);
    }
    auto card = fixture("card.json");
    for (qsizetype delta : {-1, 0, 1}) {
        Limits limits; limits.cardBytes = card.size() + delta;
        QCOMPARE(fails([&] { decodeCard(card, limits); }, Error::Limit), delta < 0);
    }
    const QByteArray json = R"({"jsonrpc":"2.0","id":"r","error":{"code":1,"message":"x"}})";
    for (qsizetype delta : {-1, 0, 1}) {
        Limits limits; limits.jsonBytes = json.size() + delta;
        QCOMPARE(fails([&] { decodeReply(json, u"r", false, limits); }, Error::Limit), delta < 0);
    }
    Limits limits; limits.listItems = 2;
    IdentityLedger ledger(limits); EventDecoder decoder(QStringLiteral("c"), true, ledger, limits);
    QVERIFY(fails([&] { decoder.decode(message({textPart(QStringLiteral("a")), textPart(QStringLiteral("b")), textPart(QStringLiteral("c"))})); }, Error::Limit));
    const auto wire = makeRequest(QStringLiteral("r"), QStringLiteral("m"), QStringLiteral("c"), {textPart(QStringLiteral("x"))}, {});
    for (qsizetype delta : {-1, 0, 1}) {
        limits = {}; limits.outgoingBytes = wire.size() + delta;
        QCOMPARE(fails([&] { makeRequest(QStringLiteral("r"), QStringLiteral("m"), QStringLiteral("c"), {textPart(QStringLiteral("x"))}, {}, {}, {}, limits); }, Error::Limit), delta < 0);
    }
}
void CodecTest::largeNestedData()
{
    QJsonArray rows;
    QJsonObject columns;
    for (int i = 0; i < 5000; ++i) {
        rows.append(QJsonObject{{QStringLiteral("id"), i}});
        columns.insert(QStringLiteral("c%1").arg(i), i);
    }
    const QJsonObject update{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("updateDataModel"),
        QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")},
            {QStringLiteral("value"), QJsonObject{{QStringLiteral("rows"), rows}, {QStringLiteral("columns"), columns}}}}}};
    const QJsonObject reply{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), QStringLiteral("r")},
        {QStringLiteral("result"), message({dataPart(update)})}};
    const auto decoded = decodeReply(QJsonDocument(reply).toJson(QJsonDocument::Compact), u"r", true);
    IdentityLedger ledger;
    EventDecoder decoder(QStringLiteral("c"), true, ledger);
    const auto event = decoder.decode(decoded.result);
    QCOMPARE(event.items.size(), 1);
    QCOMPARE(event.items.first().envelope, update);
}
void CodecTest::duplicateCalls()
{
    IdentityLedger ledger; EventDecoder decoder(QStringLiteral("c"), true, ledger);
    const auto call = object(R"({"version":"1.0","callRendererFunction":{"functionCallId":"f","callFunction":{"@call":"notify","catalogId":"basic","args":{}}}})");
    QCOMPARE(decoder.decode(message({dataPart(call)})).items.size(), 1);
    QVERIFY(decoder.decode(message({dataPart(call)}, QStringLiteral("again"))).items.isEmpty());
    auto conflicting = call; auto body = call.value(QStringLiteral("callRendererFunction")).toObject();
    body.insert(QStringLiteral("surfaceId"), QStringLiteral("other")); conflicting.insert(QStringLiteral("callRendererFunction"), body);
    QVERIFY(fails([&] { decoder.decode(message({dataPart(conflicting)}, QStringLiteral("conflict"))); }, Error::IdentityConflict));
}
void CodecTest::statusAndArtifactValidation()
{
    for (const auto *bytes : {R"({"kind":"artifact-update","taskId":"t","contextId":"c","artifact":{"artifactId":"a"}})",
        R"({"kind":"message","messageId":"m","role":"agent","parts":[{"kind":"text","text":"x","data":{}}]})",
        R"({"kind":"message","messageId":"m","role":"agent","parts":[],"status":{"state":"completed"}})"}) {
        IdentityLedger ledger; EventDecoder decoder(QStringLiteral("c"), true, ledger);
        QVERIFY2(fails([&] { decoder.decode(object(bytes)); }), bytes);
    }
    IdentityLedger ledger; EventDecoder decoder(QStringLiteral("c"), true, ledger);
    const auto artifact = decoder.decode(object(R"({"kind":"artifact-update","taskId":"t","contextId":"c","append":true,"lastChunk":true,"artifact":{"artifactId":"a","parts":[{"kind":"text","text":"ignored"}]}})"));
    QVERIFY(artifact.items.isEmpty()); QVERIFY(artifact.append); QVERIFY(artifact.lastChunk); QVERIFY(!decoder.completeAtEof());
    auto unknown = object(R"({"kind":"status-update","taskId":"t","contextId":"c","status":{"state":"unknown"}})");
    auto status = unknown.value(QStringLiteral("status")).toObject(); status.insert(QStringLiteral("message"), message({dataPart(ui())})); unknown.insert(QStringLiteral("status"), status);
    QVERIFY(decoder.decode(unknown).items.isEmpty());
    QVERIFY(decoder.decode(message({dataPart(ui())})).items.isEmpty());
}
void CodecTest::listContinuesThroughCoreError()
{
    const auto first = object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic"}})");
    const auto invalid = object(R"({"version":"1.0","updateDataModel":{"surfaceId":"missing","value":{"n":2}}})");
    const auto last = object(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","value":{"n":3}}})");
    auto part = dataPart(first); part.insert(QStringLiteral("data"), QJsonArray{first, invalid, last});
    a2ui::MessageProcessor processor({a2ui::Catalog::basic(QStringLiteral("basic"))});
    QJsonArray errors;
    processor.setOutboundListener([&](QJsonObject error) { a2ui::validateOutbound(error); errors.append(error); });
    IdentityLedger ledger; EventDecoder decoder(QStringLiteral("c"), true, ledger);
    const auto event = decoder.decode(message({part})); QCOMPARE(event.items.size(), 3);
    for (const auto &item : event.items) {
        try { a2ui::detail::ProcessorAccess::processPeerBytes(processor, QJsonDocument(item.envelope).toJson(QJsonDocument::Compact)); }
        catch (const a2ui::A2uiError &) {}
    }
    QCOMPARE(errors.size(), 1);
    QCOMPARE(errors[0].toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(), QStringLiteral("INTEGRITY_ERROR"));
    QCOMPARE(processor.model().surface(u"s")->dataModel().jsonSnapshot().toObject().value(QStringLiteral("n")).toInt(), 3);
}
void CodecTest::tinyEvents()
{
    SseDecoder decoder; int count = 0;
    QByteArray bytes;
    for (int i = 0; i < 10000; ++i) bytes.append("data: x\n\n");
    decoder.feed(bytes, [&](SseEvent event) { QCOMPARE(event.data, QByteArray("x")); ++count; });
    QCOMPARE(count, 10000); QCOMPARE(decoder.retainedBytes(), 0);
    QCOMPARE(decoder.receivedBytes(), bytes.size()); decoder.finish();
}
void CodecTest::malformedModel()
{
    Offer offer; offer.conversationUi = true;
    for (const auto *bytes : {R"({"version":"1.0","surfaces":{"s":[]}})",
        R"({"version":"1.0","surfaces":{},"extra":1})", R"({"version":"0.9","surfaces":{}})"})
        QVERIFY(fails([&] { makeRequest(QStringLiteral("r"), QStringLiteral("m"), QStringLiteral("c"), {textPart(QStringLiteral("x"))}, offer, object(bytes)); }));
}
QTEST_GUILESS_MAIN(CodecTest)
#include "tst_codec.moc"
