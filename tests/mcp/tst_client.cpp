// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "testhelpers.h"
#include <core/common/errors.h>
#include <QTimer>
#include <QElapsedTimer>
#include <QThread>
#include <stdexcept>
using namespace a2ui::mcp;
class FakeTransport : public McpTransport {
public:
    QList<OutboundMessage> sent;
    QStringList finished, cancelled;
    Kind mode = Custom;
    bool shut = false;
    bool failCancellation = false;
    Kind kind() const override { return mode; }
    void open() override { shut = false; emit opened(); }
    void send(const OutboundMessage &message) override {
        sent.append(message);
        if (failCancellation && message.method == QLatin1String("notifications/cancelled"))
            emit failed({Error::AuthenticationError,QStringLiteral("fixture identity change")});
    }
    void finish(const QString &id) override { finished.append(id); }
    void cancel(const QString &id) override { cancelled.append(id); }
    void close() override { shut = true; }
    void answer(QJsonObject value, QString exchange = {}) { emit received(json(value), exchange); }
    void result(QJsonObject value) { answer(resultEnvelope(sent.last().id, value)); }
    void remoteError(int code) { answer(errorEnvelope(sent.last().id, code)); }
};
class ClientTest : public QObject {
    Q_OBJECT
    static void ready(McpClient &client, FakeTransport &wire, bool legacy = false)
    {
        client.open();
        wire.result(fixture(legacy ? "legacy-initialize" : "modern-discover"));
        wire.result(fixture(legacy ? "legacy-tools" : "modern-tools"));
        QCOMPARE(client.state(), McpClient::Ready);
    }
private slots:
    void defaultVersionMatchesProject()
    {
        QCOMPARE(ClientOptions().clientInfo.value(QStringLiteral("version")).toString(),QStringLiteral(A2UI_MCP_TEST_VERSION));
    }
    void schemaFailureDisablesOnlyItsTool()
    {
        auto transport=std::make_unique<FakeTransport>();auto wire=transport.get();McpClient client(std::move(transport));
        QSignalSpy errors(&client,&McpClient::errorOccurred);client.open();wire->result(fixture("modern-discover"));
        auto list=fixture("modern-tools");auto good=list.value(QStringLiteral("tools")).toArray()[0].toObject();
        auto schema=good.value(QStringLiteral("inputSchema")).toObject();schema.insert(QStringLiteral("$schema"),QStringLiteral("http://json-schema.org/draft-07/schema#"));good.insert(QStringLiteral("inputSchema"),schema);
        auto bad=good;bad.insert(QStringLiteral("name"),QStringLiteral("disabled"));schema.insert(QStringLiteral("$schema"),QStringLiteral("unsupported"));bad.insert(QStringLiteral("inputSchema"),schema);
        list.insert(QStringLiteral("tools"),QJsonArray{bad,good});wire->result(list);
        QCOMPARE(client.state(),McpClient::Ready);QCOMPARE(client.tools().size(),2);
        QVERIFY(!client.tools()[0].enabled);QVERIFY(client.tools()[0].disabledReason.contains(QStringLiteral("dialect")));QVERIFY(client.tools()[1].enabled);
        bool done=false;const auto sent=wire->sent.size();auto call=client.callTool(QStringLiteral("disabled"),{},[&](Reply reply){QCOMPARE(reply.error.code,Error::UnsupportedSchema);done=true;});
        QTRY_VERIFY(done);QCOMPARE(wire->sent.size(),sent);QCOMPARE(client.state(),McpClient::Ready);QVERIFY(errors.isEmpty());QCOMPARE(client.pendingRequests(),0);client.close();
    }
    void schemaBudget_data()
    {
        QTest::addColumn<bool>("legacy"); QTest::addColumn<bool>("arguments");
        QTest::newRow("modern-result") << false << false;
        QTest::newRow("legacy-result") << true << false;
        QTest::newRow("modern-arguments") << false << true;
        QTest::newRow("legacy-arguments") << true << true;
    }
    void schemaBudget()
    {
        QFETCH(bool, legacy); QFETCH(bool, arguments);
        auto transport = std::make_unique<FakeTransport>(); auto *wire = transport.get();
        ClientOptions options; options.version = legacy ? Version::V20251125 : Version::V20260728;
        options.limits.inFlight = 1;
        if (arguments) options.limits.argumentsBytes = 1024 * 1024;
        McpClient client(std::move(transport), options);
        QSignalSpy errors(&client, &McpClient::errorOccurred);
        client.open(); wire->result(fixture(legacy ? "legacy-initialize" : "modern-discover"));
        auto list = fixture(legacy ? "legacy-tools" : "modern-tools");
        auto tool = list.value(QStringLiteral("tools")).toArray()[0].toObject();
        tool.insert(QStringLiteral("inputSchema"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}});
        tool.insert(QStringLiteral("outputSchema"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}});
        list.insert(QStringLiteral("tools"), QJsonArray{tool}); wire->result(list);
        QCOMPARE(client.state(), McpClient::Ready); QVERIFY(client.tools().first().enabled);
        QJsonArray many;
        for (int i = 0; i < 110000; ++i) many.append(0);
        const QJsonObject large{{QStringLiteral("a"), many}};
        auto normal = fixture(legacy ? "legacy-call" : "modern-call");
        normal.insert(QStringLiteral("structuredContent"), QJsonObject{{QStringLiteral("ok"), true}});
        int rejected = 0, healthy = 0;
        const auto good = [&](Reply reply) { QVERIFY(reply.ok()); ++healthy; };
        RequestHandle blocker;
        if (arguments) blocker = client.callTool(QStringLiteral("echo"), {}, good);
        const auto sent = wire->sent.size();
        bool escaped = false;
        RequestHandle bad;
        try {
            bad = client.callTool(QStringLiteral("echo"), arguments ? large : QJsonObject{}, [&](Reply reply) {
                ++rejected;
                QCOMPARE(reply.error.code, arguments ? Error::LimitExceeded : Error::InvalidResult);
            });
        } catch (const a2ui::A2uiError &) { escaped = true; }
        QVERIFY2(!escaped, "Argument validation escaped the client");
        const auto badId = arguments ? QString{} : wire->sent.last().id;
        auto follow = client.callTool(QStringLiteral("echo"), {}, good);
        if (arguments) {
            QTRY_COMPARE(rejected, 1);
            QCOMPARE(wire->sent.size(), sent);
            wire->result(normal);
            QCOMPARE(healthy, 1);
        } else {
            auto result = fixture(legacy ? "legacy-call" : "modern-call");
            result.insert(QStringLiteral("structuredContent"), large);
            try { wire->answer(resultEnvelope(badId, result)); }
            catch (const a2ui::A2uiError &) { escaped = true; }
            QVERIFY2(!escaped, "Result validation escaped the transport signal");
            QCOMPARE(rejected, 1);
        }
        QCOMPARE(client.pendingRequests(), 1);
        QCOMPARE(wire->sent.last().method, QStringLiteral("tools/call"));
        wire->result(normal);
        QCOMPARE(healthy, arguments ? 2 : 1);
        bad.cancel(); blocker.cancel(); follow.cancel();
        QCOMPARE(rejected, 1); QCOMPARE(client.pendingRequests(), 0);
        QCOMPARE(client.state(), McpClient::Ready); QVERIFY(errors.isEmpty());
    }
    void completionThrows_data()
    {
        QTest::addColumn<int>("mode");
        QTest::newRow("reply") << 0; QTest::newRow("cancel") << 1;
        QTest::newRow("close") << 2; QTest::newRow("deferred") << 3;
        QTest::newRow("failure") << 4; QTest::newRow("timeout") << 5;
    }
    void completionThrows()
    {
        QFETCH(int, mode);
        auto transport = std::make_unique<FakeTransport>(); auto *wire = transport.get();
        ClientOptions options; options.limits.inFlight = 1;
        if (mode == 5) options.limits.callTimeoutMs = 1000;
        McpClient client(std::move(transport), options); ready(client, *wire);
        QSignalSpy errors(&client, &McpClient::errorOccurred);
        int first = 0, second = 0;
        const auto throwing = [&](Reply) { ++first; throw std::runtime_error("private completion detail"); };
        if (mode == 3) client.close();
        auto a = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("one")}}, throwing);
        const auto id = mode == 3 ? QString{} : wire->sent.last().id;
        RequestHandle b;
        if (mode != 3) b = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("two")}}, [&](Reply) { ++second; });
        bool escaped = false;
        try {
            if (mode == 0) wire->result(fixture("modern-call"));
            else if (mode == 1) a.cancel();
            else if (mode == 2) client.close();
            else if (mode == 4) wire->failed({Error::Interrupted, QStringLiteral("fixture interruption")});
        } catch (...) { escaped = true; }
        QVERIFY2(!escaped, "Completion escaped synchronous dispatch");
        QTRY_COMPARE(first, 1);
        int reported = 0;
        for (const auto &row : errors) {
            const auto error = row[0].value<Error>();
            QVERIFY(!error.message.contains(QStringLiteral("private completion detail")));
            if (error.message == QLatin1String("MCP completion failed")) {
                QCOMPARE(error.code, Error::InvalidResult); ++reported;
            }
        }
        QCOMPARE(reported, 1);
        if (mode < 2) {
            QCOMPARE(client.pendingRequests(), 1);
            QVERIFY(wire->sent.last().id != id);
            wire->result(fixture("modern-call"));
            QCOMPARE(second, 1);
        } else if (mode != 3) QTRY_COMPARE(second, 1);
        a.cancel(); b.cancel(); QCOMPARE(first, 1); QCOMPARE(client.pendingRequests(), 0);
        // A callback failure never poisons a later queue, even after close/failure.
        if (client.state() != McpClient::Ready) ready(client, *wire);
        int final = 0;
        auto c = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("ok")}}, [&](Reply reply) { QVERIFY(reply.ok()); ++final; });
        wire->result(fixture("modern-call"));
        QCOMPARE(final, 1); QCOMPARE(client.pendingRequests(), 0);
    }
    void idleClientHasNoActiveTimer()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get();
        McpClient client(std::move(transport)); ready(client,*wire);
        QCOMPARE(client.pendingRequests(),0);
        for (auto timer : client.findChildren<QTimer *>()) QVERIFY(!timer->isActive());
        auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[](Reply) {});
        QCOMPARE(client.findChildren<QTimer *>().size(),1);
        QVERIFY(client.findChild<QTimer *>()->isActive());
        wire->result(fixture("modern-call"));
        QVERIFY(!client.findChild<QTimer *>()->isActive());
    }
    void resourceDecodeIsExplicit()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get();
        McpClient client(std::move(transport)); ready(client,*wire); bool done = false;
        auto call = client.readResource(QStringLiteral("test://bad"),[&](Reply reply) {
            QVERIFY(reply.ok()); QList<ResourceContent> contents;
            QCOMPARE(McpClient::decodeResources(reply,Version::V20260728,contents).code,Error::InvalidResult); done = true;
        });
        wire->result(QJsonObject{{QStringLiteral("resultType"),QStringLiteral("complete")},{QStringLiteral("contents"),42},{QStringLiteral("ttlMs"),0},{QStringLiteral("cacheScope"),QStringLiteral("private")}});
        QVERIFY(done);
    }
    void lifecycle_data() { QTest::addColumn<bool>("legacy"); QTest::newRow("modern") << false; QTest::newRow("legacy") << true; }
    void lifecycle()
    {
        QFETCH(bool, legacy); auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get();
        ClientOptions options; options.version = legacy ? Version::V20251125 : Version::V20260728;
        McpClient client(std::move(transport), options); ready(client, *wire, legacy);
        QCOMPARE(wire->sent[0].method, legacy ? QStringLiteral("initialize") : QStringLiteral("server/discover"));
        QCOMPARE(wire->sent.size(), legacy ? 3 : 2);
        if (legacy) QCOMPARE(wire->sent[1].method, QStringLiteral("notifications/initialized"));
        QCOMPARE(client.tools().size(), 1); QVERIFY(client.tools()[0].enabled);
        int completions = 0; Reply reply;
        auto handle = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("hello")}}, [&](Reply value) { ++completions; reply = value; });
        const auto call = wire->sent.last(); QCOMPARE(call.method, QStringLiteral("tools/call"));
        QVERIFY(!call.id.isEmpty());
        if (!legacy) QCOMPARE(call.parameterHeaders.value("Mcp-Param-Value"), QByteArray("hello"));
        wire->result(fixture(legacy ? "legacy-call" : "modern-call"));
        QCOMPARE(completions, 1); QVERIFY(reply.ok()); QCOMPARE(client.pendingRequests(), 0);
        handle.cancel(); QCOMPARE(completions, 1); QVERIFY(wire->cancelled.isEmpty());
        auto resource = client.readResource(QStringLiteral("a2ui://fixture/layout"), [&](Reply value) { ++completions; reply = value; });
        wire->result(fixture(legacy ? "legacy-resource" : "modern-resource"));
        QList<ResourceContent> contents; QVERIFY(!McpClient::decodeResources(reply, client.serverInfo().version, contents));
        QCOMPARE(contents.size(), 1); QCOMPARE(completions, 2);
        client.close(); QCOMPARE(client.pendingRequests(), 0); QCOMPARE(client.state(), McpClient::Closed);
    }
    void fallback_data()
    {
        QTest::addColumn<int>("code"); QTest::addColumn<bool>("fallback");
        QTest::newRow("method-not-found") << -32601 << true;
        QTest::newRow("invalid-params") << -32602 << true;
        QTest::newRow("version-evidence") << -32022 << false;
        QTest::newRow("capability-evidence") << -32021 << false;
        QTest::newRow("header-evidence") << -32020 << false;
    }
    void fallback()
    {
        QFETCH(int,code); QFETCH(bool,fallback);
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); McpClient client(std::move(transport));
        client.open(); wire->remoteError(code);
        if (fallback) {
            QCOMPARE(wire->sent.last().method, QStringLiteral("initialize"));
            wire->result(fixture("legacy-initialize")); wire->result(fixture("legacy-tools"));
            QCOMPARE(client.state(), McpClient::Ready); QCOMPARE(client.serverInfo().version, Version::V20251125);
        } else { QCOMPARE(client.state(), McpClient::Failed); QCOMPARE(wire->sent.size(), 1); }
    }
    void timeoutProbeAndLateReply()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); ClientOptions options; options.limits.probeTimeoutMs = 10;
        McpClient client(std::move(transport), options); client.open(); const auto probe = wire->sent[0].id;
        QTRY_COMPARE(wire->sent.last().method, QStringLiteral("initialize"));
        wire->answer(resultEnvelope(probe, fixture("modern-discover")));
        wire->result(fixture("legacy-initialize")); wire->result(fixture("legacy-tools"));
        QCOMPARE(client.state(), McpClient::Ready);
    }
    void noHttpTimeoutDowngrade()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); wire->mode = McpTransport::StreamableHttp;
        ClientOptions options; options.limits.openTimeoutMs = 100;
        McpClient client(std::move(transport), options); QSignalSpy errors(&client,&McpClient::errorOccurred); client.open();
        QTRY_COMPARE(client.state(), McpClient::Failed); QCOMPARE(wire->sent.size(), 1);
        QCOMPARE(qvariant_cast<Error>(errors.last()[0]).code,Error::Timeout);
    }
    void invalidDiscovery_data()
    {
        QTest::addColumn<QJsonObject>("value");
        auto value = fixture("modern-discover"); value.remove(QStringLiteral("resultType")); QTest::newRow("missing-type") << value;
        value = fixture("modern-discover"); value.insert(QStringLiteral("supportedVersions"), QJsonArray{QStringLiteral("2025-11-25")}); QTest::newRow("legacy-only-modern-peer") << value;
        value = fixture("modern-discover"); value.insert(QStringLiteral("supportedVersions"), QJsonArray{QStringLiteral("2027-01-01")}); QTest::newRow("future-version") << value;
        value = fixture("modern-discover"); value.insert(QStringLiteral("capabilities"), QJsonArray{}); QTest::newRow("bad-capabilities") << value;
    }
    void invalidDiscovery()
    {
        QFETCH(QJsonObject, value); auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); McpClient client(std::move(transport));
        QSignalSpy errors(&client,&McpClient::errorOccurred); client.open(); wire->result(value);
        QCOMPARE(client.state(), McpClient::Failed); QCOMPARE(wire->sent.size(), 1);
        QCOMPARE(qvariant_cast<Error>(errors.last()[0]).code,
                 value.value(QStringLiteral("supportedVersions")).toArray().contains(QStringLiteral("2026-07-28"))
                    ? Error::InvalidMessage : Error::UnsupportedVersion);
    }
    void paginationAtomic()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); McpClient client(std::move(transport));
        QSignalSpy changed(&client, &McpClient::toolsChanged); client.open(); wire->result(fixture("modern-discover"));
        auto first = fixture("modern-tools"); first.insert(QStringLiteral("nextCursor"), QStringLiteral("page2")); wire->result(first);
        QVERIFY(client.tools().isEmpty()); QCOMPARE(changed.size(), 0);
        QCOMPARE(wire->sent.last().object.value(QStringLiteral("params")).toObject().value(QStringLiteral("cursor")).toString(), QStringLiteral("page2"));
        auto second = fixture("modern-tools"); auto tools = second.value(QStringLiteral("tools")).toArray(); auto tool = tools[0].toObject(); tool.insert(QStringLiteral("name"), QStringLiteral("second")); tools[0] = tool; second.insert(QStringLiteral("tools"), tools);
        wire->result(second); QCOMPARE(client.tools().size(), 2); QCOMPARE(changed.size(), 1); QCOMPARE(client.state(), McpClient::Ready);
    }
    void badPagination_data()
    {
        QTest::addColumn<bool>("repeatCursor"); QTest::newRow("duplicate-name") << false; QTest::newRow("repeated-cursor") << true;
    }
    void badPagination()
    {
        QFETCH(bool,repeatCursor); auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); McpClient client(std::move(transport));
        client.open(); wire->result(fixture("modern-discover"));
        auto page = fixture("modern-tools"); page.insert(QStringLiteral("nextCursor"), QStringLiteral("same")); wire->result(page);
        if (repeatCursor) page.insert(QStringLiteral("tools"), QJsonArray{});
        wire->result(page); QCOMPARE(client.state(), McpClient::Failed); QVERIFY(client.tools().isEmpty()); QCOMPARE(client.pendingRequests(), 0);
    }
    void noCapabilitiesAndEmptyList()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); McpClient client(std::move(transport));
        client.open(); auto discover = fixture("modern-discover"); discover.insert(QStringLiteral("capabilities"), QJsonObject{}); wire->result(discover);
        QCOMPARE(client.state(), McpClient::Ready); QCOMPARE(wire->sent.size(), 1);
        int callbacks = 0;
        auto handle = client.readResource(QStringLiteral("x"), [&](Reply reply) { QCOMPARE(reply.error.code, Error::NotReady); ++callbacks; });
        QTRY_COMPARE(callbacks, 1); QCOMPARE(wire->sent.size(), 1);
        client.close(); client.open(); wire->result(fixture("modern-discover")); auto page = fixture("modern-tools"); page.insert(QStringLiteral("tools"), QJsonArray{}); wire->result(page);
        QCOMPARE(client.state(), McpClient::Ready); QVERIFY(client.tools().isEmpty());
    }
    void cancellation_data()
    {
        QTest::addColumn<bool>("http"); QTest::addColumn<bool>("legacy");
        QTest::newRow("modern-stdio") << false << false; QTest::newRow("legacy-stdio") << false << true;
        QTest::newRow("modern-http") << true << false; QTest::newRow("legacy-http") << true << true;
    }
    void cancellation()
    {
        QFETCH(bool,http); QFETCH(bool,legacy); auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get();
        if (http) wire->mode = McpTransport::StreamableHttp;
        ClientOptions options; options.version = legacy ? Version::V20251125 : Version::V20260728;
        McpClient client(std::move(transport), options); ready(client, *wire, legacy);
        int callbacks = 0; auto handle = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("slow")}}, [&](Reply reply) { ++callbacks; QCOMPARE(reply.error.code, Error::Cancelled); });
        auto id = wire->sent.last().id; auto count = wire->sent.size(); handle.cancel(); handle.cancel();
        QCOMPARE(callbacks, 1); QCOMPARE(wire->cancelled, QStringList{id}); QCOMPARE(client.pendingRequests(), 0);
        QCOMPARE(wire->sent.size(), count + (!http || legacy ? 1 : 0));
        if (!http || legacy) QCOMPARE(wire->sent.last().object.value(QStringLiteral("params")).toObject().value(QStringLiteral("requestId")).toString(), id);
        wire->answer(resultEnvelope(id, fixture(legacy ? "legacy-call" : "modern-call")));
        QCOMPARE(callbacks, 1); QCOMPARE(client.state(), McpClient::Ready);
    }
    void cancellationNotificationFailureStillSettles()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get();
        McpClient client(std::move(transport)); ready(client,*wire); wire->failCancellation = true;
        int count = 0;
        auto handle = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) {
            ++count; QCOMPARE(reply.error.code,Error::Cancelled);
        });
        handle.cancel(); QCOMPARE(count,1); QCOMPARE(client.state(),McpClient::Failed); QCOMPARE(client.pendingRequests(),0);
    }
    void queueCancellationAndLimit()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); ClientOptions options; options.limits.inFlight = 1; options.limits.queued = 1;
        McpClient client(std::move(transport), options); ready(client, *wire);
        int cancelled = 0, rejected = 0;
        auto first = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("one")}}, [](Reply) {});
        const auto size = wire->sent.size();
        auto second = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("two")}}, [&](Reply r) { QCOMPARE(r.error.code, Error::Cancelled); ++cancelled; });
        auto third = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("three")}}, [&](Reply r) { QCOMPARE(r.error.code, Error::LimitExceeded); ++rejected; });
        QTRY_COMPARE(rejected, 1); second.cancel(); QCOMPARE(cancelled, 1); QCOMPARE(wire->sent.size(), size);
        wire->result(fixture("modern-call")); QCOMPARE(client.pendingRequests(), 0);
    }
    void duplicateOrMismatchedId_data()
    {
        QTest::addColumn<int>("mode"); QTest::newRow("duplicate") << 0; QTest::newRow("unknown") << 1; QTest::newRow("number") << 2; QTest::newRow("wrong-exchange") << 3;
    }
    void duplicateOrMismatchedId()
    {
        QFETCH(int,mode); auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); McpClient client(std::move(transport)); ready(client,*wire);
        int callbacks = 0; auto handle = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("hello")}}, [&](Reply) { ++callbacks; });
        const auto id = wire->sent.last().id;
        if (mode == 0) { wire->result(fixture("modern-call")); wire->answer(resultEnvelope(id, fixture("modern-call"))); }
        if (mode == 1) wire->answer(resultEnvelope(QStringLiteral("unknown"), fixture("modern-call")));
        if (mode == 2) wire->answer(resultEnvelope(1, fixture("modern-call")));
        if (mode == 3) wire->answer(resultEnvelope(id, fixture("modern-call")), QStringLiteral("other"));
        QCOMPARE(client.state(), McpClient::Failed); QCOMPARE(callbacks, 1); QCOMPARE(client.pendingRequests(), 0);
    }
    void serverRequests_data() { QTest::addColumn<bool>("legacy"); QTest::newRow("modern") << false; QTest::newRow("legacy") << true; }
    void serverRequests()
    {
        QFETCH(bool,legacy); auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); ClientOptions options; options.version = legacy ? Version::V20251125 : Version::V20260728;
        McpClient client(std::move(transport), options); ready(client,*wire,legacy);
        wire->answer({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), 7}, {QStringLiteral("method"), QStringLiteral("ping")}});
        if (!legacy) { QCOMPARE(client.state(), McpClient::Failed); return; }
        QCOMPARE(wire->sent.last().object.value(QStringLiteral("id")).toInt(), 7); QVERIFY(wire->sent.last().object.contains(QStringLiteral("result")));
        wire->answer({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("method"), QStringLiteral("roots/list")}});
        QCOMPARE(wire->sent.last().object.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32601);
    }
    void noReplayAndHeaderMismatch()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); McpClient client(std::move(transport)); ready(client,*wire);
        int callbacks = 0; auto handle = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("hello")}}, [&](Reply r) { ++callbacks; QCOMPARE(r.error.code, Error::HeaderMismatch); });
        const auto count = wire->sent.size(); wire->remoteError(-32020);
        QCOMPARE(client.state(), McpClient::Failed); QCOMPARE(callbacks,1); QCOMPARE(wire->sent.size(),count); QVERIFY(client.tools().isEmpty());
    }
    void timeoutSettlesOnce()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); ClientOptions options; options.limits.callTimeoutMs = 500;
        McpClient client(std::move(transport),options); ready(client,*wire); int count = 0;
        auto handle = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("hello")}}, [&](Reply r) { ++count; QCOMPARE(r.error.code, Error::Timeout); });
        const auto id = wire->sent.last().id; QTRY_COMPARE(count,1); wire->answer(resultEnvelope(id, fixture("modern-call"))); QCOMPARE(count,1); QCOMPARE(client.pendingRequests(),0);
    }
    void progressMatchesOnlyLiveRequest()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); ClientOptions options;
        options.limits.idleTimeoutMs = 300; options.limits.callTimeoutMs = 3000;
        McpClient client(std::move(transport),options); ready(client,*wire);
        int first = 0,second = 0; Reply result;
        auto a = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { result = reply; ++first; });
        const auto requestA = wire->sent.last(); const auto tokenA = progressToken(requestA.object); QVERIFY(tokenA.isString()); QVERIFY(tokenA != requestA.id);
        auto b = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { QVERIFY(reply.ok()); ++second; });
        const auto requestB = wire->sent.last(); const auto tokenB = progressToken(requestB.object); QVERIFY(tokenB.isString()); QVERIFY(tokenA != tokenB);
        wire->answer(progressEnvelope(tokenA,0));
        QTest::qWait(180); wire->answer(progressEnvelope(tokenB,0));
        QTRY_COMPARE_WITH_TIMEOUT(first,1,1000); QCOMPARE(result.error.code,Error::Timeout); QCOMPARE(second,0);
        wire->answer(progressEnvelope(tokenA,1)); wire->answer(resultEnvelope(requestA.id,fixture("modern-call")));
        wire->answer(resultEnvelope(requestB.id,fixture("modern-call"))); QCOMPARE(second,1); QCOMPARE(client.pendingRequests(),0); QCOMPARE(client.state(),McpClient::Ready);
    }
    void ignoredProgress_data()
    {
        QTest::addColumn<QString>("mode");
        for (const auto name : {"request-id", "unknown-token", "wrong-exchange", "duplicate", "negative", "bad-total", "rate-limit"}) QTest::newRow(name) << QString::fromUtf8(name);
    }
    void ignoredProgress()
    {
        QFETCH(QString,mode); auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); ClientOptions options;
        options.limits.idleTimeoutMs = 300; options.limits.callTimeoutMs = 3000;
        McpClient client(std::move(transport),options); ready(client,*wire); int count = 0;
        auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { QCOMPARE(reply.error.code,Error::Timeout); ++count; });
        const auto request = wire->sent.last(); const auto token = progressToken(request.object);
        QElapsedTimer elapsed; elapsed.start(); wire->answer(progressEnvelope(token,0));
        if (mode == QLatin1String("rate-limit")) {
            QTest::qWait(50);
            for (int i=1;i<=100;++i) wire->answer(progressEnvelope(token,i));
        } else {
            QTest::qWait(220); auto update = progressEnvelope(token,1); QString exchange;
            if (mode == QLatin1String("request-id")) update = progressEnvelope(request.id,1);
            if (mode == QLatin1String("unknown-token")) update = progressEnvelope(QStringLiteral("progress:unknown"),1);
            if (mode == QLatin1String("wrong-exchange")) exchange = QStringLiteral("other");
            if (mode == QLatin1String("duplicate")) update = progressEnvelope(token,0);
            if (mode == QLatin1String("negative")) update = progressEnvelope(token,-1);
            if (mode == QLatin1String("bad-total")) { auto parameters = update.value(QStringLiteral("params")).toObject(); parameters.insert(QStringLiteral("total"),0); update.insert(QStringLiteral("params"),parameters); }
            wire->answer(update,exchange);
        }
        QTRY_COMPARE_WITH_TIMEOUT(count,1,1000); QVERIFY(elapsed.elapsed() < 500); QCOMPARE(client.pendingRequests(),0);
    }
    void lateTrafficCannotReviveDeadline_data()
    {
        QTest::addColumn<bool>("idle"); QTest::addColumn<bool>("progress");
        QTest::newRow("call-progress") << false << true; QTest::newRow("call-result") << false << false;
        QTest::newRow("idle-progress") << true << true; QTest::newRow("idle-result") << true << false;
    }
    void lateTrafficCannotReviveDeadline()
    {
        QFETCH(bool,idle); QFETCH(bool,progress); auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); ClientOptions options;
        options.limits.idleTimeoutMs = 300; options.limits.callTimeoutMs = 500;
        McpClient client(std::move(transport),options); ready(client,*wire); int count = 0;
        auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { QCOMPARE(reply.error.code,Error::Timeout); ++count; });
        const auto request = wire->sent.last(); const auto token = progressToken(request.object);
        if (idle) wire->answer(progressEnvelope(token,0));
        // Delay timer delivery without doing work; a ready read can be queued
        // ahead of the timer when the application's event loop resumes.
        QThread::msleep(idle ? 350 : 550);
        QCOMPARE(count,0);
        wire->answer(progress ? progressEnvelope(token,1) : resultEnvelope(request.id,fixture("modern-call")));
        QCOMPARE(count,1); QCOMPARE(client.pendingRequests(),0); QCOMPARE(client.state(),McpClient::Ready);
    }
    void tombstoneExhaustionCloses()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); ClientOptions options; options.limits.tombstones = 1;
        McpClient client(std::move(transport),options); ready(client,*wire);
        for (int i = 0; i < 2; ++i) { auto handle = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("hello")}}, [](Reply) {}); handle.cancel(); }
        QCOMPARE(client.state(), McpClient::Failed); QCOMPARE(client.pendingRequests(),0);
    }
    void reentrantCloseAndDestruction()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); auto client = std::make_unique<McpClient>(std::move(transport)); ready(*client,*wire);
        int callbacks = 0;
        auto first = client->callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("hello")}}, [&](Reply r) { QVERIFY(r.ok()); ++callbacks; client->close(); });
        const auto id = wire->sent.last().id;
        auto second = client->callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("later")}}, [&](Reply r) { QCOMPARE(r.error.code,Error::Cancelled); ++callbacks; });
        wire->answer(resultEnvelope(id,fixture("modern-call"))); QCOMPARE(callbacks,2); QCOMPARE(client->pendingRequests(),0);
        ready(*client,*wire);
        auto third = client->callTool(QStringLiteral("echo"), {{QStringLiteral("value"), QStringLiteral("hello")}}, [&](Reply r) { QVERIFY(r.ok()); ++callbacks; client.reset(); });
        wire->result(fixture("modern-call")); QVERIFY(!client); third.cancel(); QCOMPARE(callbacks,3);
    }
    void handleMoveTransfersCancellationOwnership()
    {
        int first = 0, second = 0;
        RequestHandle original([&] { ++first; });
        RequestHandle moved(std::move(original)); original.cancel(); QCOMPARE(first,0);
        RequestHandle assigned([&] { ++second; });
        assigned = std::move(moved); moved.cancel(); QCOMPARE(first,0); QCOMPARE(second,1);
        assigned.cancel(); assigned.cancel(); QCOMPARE(first,1);
    }
    void rejectedCallStillSettlesAfterClose()
    {
        auto transport = std::make_unique<FakeTransport>(); McpClient client(std::move(transport));
        int count = 0;
        auto handle = client.callTool(QStringLiteral("unavailable"), {}, [&](Reply r) { ++count; QCOMPARE(r.error.code,Error::NotReady); });
        client.close(); QTRY_COMPARE(count, 1);
    }
    void invalidArgumentNeverDispatches()
    {
        auto transport = std::make_unique<FakeTransport>(); auto wire = transport.get(); McpClient client(std::move(transport)); ready(client,*wire);
        const auto count = wire->sent.size(); int callbacks = 0;
        auto handle = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"), 5}}, [&](Reply r) { QCOMPARE(r.error.code,Error::InvalidArguments); ++callbacks; });
        QTRY_COMPARE(callbacks,1); QCOMPARE(wire->sent.size(),count);
    }
};
QTEST_GUILESS_MAIN(ClientTest)
#include "tst_client.moc"
