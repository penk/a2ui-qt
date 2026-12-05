// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <transport/jsonltransport.h>
#include <transport/transportsession.h>
#include <transport/websockettransport.h>
#include <transport/stdiodevice.h>
#include <core/resolution/noderesolver.h>
#include <core/datamodel/datacontext.h>
#include "../unit/rpc_clock.h"
#include <QBuffer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>
#include <type_traits>
#ifdef Q_OS_UNIX
#include <unistd.h>
#include <fcntl.h>
#endif
#if A2UI_HAS_WEBSOCKETS
#include <QWebSocket>
#include <QWebSocketServer>
#include <QHostAddress>
#endif
using namespace a2ui;
using namespace a2ui::transport;

// Sequential endpoint that can fragment reads and accept only some writes.
class Pipe : public QIODevice {
public:
    QByteArray input, output;
    qint64 allowance = 10000000;
    Pipe() { open(ReadWrite | Unbuffered); }
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return input.size() + QIODevice::bytesAvailable(); }
    void feed(QByteArray data) { input += data; emit readyRead(); }
    void unblock(qint64 count) { allowance = count; emit bytesWritten(0); }
    void eof() { emit readChannelFinished(); }
protected:
    qint64 readData(char *data, qint64 max) override {
        const auto n = qMin(max, qint64(input.size()));
        if (n > 0) {
            memcpy(data, input.constData(), size_t(n));
            input.remove(0, n);
        }
        return n;
    }
    qint64 writeData(const char *data, qint64 size) override {
        const auto n = qMin(size, allowance); output.append(data, n); allowance -= n; return n;
    }
};
static QJsonObject hello(bool inlineCatalogs = true)
{
    return {{QStringLiteral("binding"), QStringLiteral("a2ui-qt/1")}, {QStringLiteral("type"), QStringLiteral("hello")},
        {QStringLiteral("metadata"), QJsonObject{{QStringLiteral("a2uiAgentCapabilities"), QJsonObject{
            {QStringLiteral("1.0"), QJsonObject{{QStringLiteral("acceptsInlineCatalogs"), inlineCatalogs}}}}}}}};
}
static QByteArray line(QJsonObject value) { return QJsonDocument(value).toJson(QJsonDocument::Compact) + '\n'; }
static QJsonObject message(QJsonObject value)
{
    return {{QStringLiteral("binding"), QStringLiteral("a2ui-qt/1")}, {QStringLiteral("type"), QStringLiteral("message")},
        {QStringLiteral("metadata"), QJsonObject{}}, {QStringLiteral("message"), value}};
}
static Catalog customCatalog()
{
    // Deliberately different type names from samples/catalog: capability discovery
    // must work without an agent-side list of customer component names.
    const auto document = QJsonDocument::fromJson(R"({
        "catalogId":"urn:a2ui-qt:transport-test:custom", "protocolVersion":"1.0",
        "components":{
            "CabinDial":{"type":"object", "properties":{
                "component":{"const":"CabinDial"},
                "setpoint":{"$ref":"common_types.json#/$defs/DynamicNumber"},
                "label":{"type":"string"}}, "required":["component","setpoint"]},
            "ChargeReadout":{"type":"object", "properties":{
                "component":{"const":"ChargeReadout"}, "level":{"type":"number"}},
                "required":["component","level"]}
        }
    })").object();
    return Catalog(CatalogApi::fromJson(document));
}
class TransportTest : public QObject {
    Q_OBJECT
private slots:
    void sessionQueuedOrigins();
    void sessionQueuedPeerReplies();
    void sessionDeletedLocalOrigins();
    void sessionUnrelatedLocalErrorDuringInput();
    void sessionLocalCallRefused();
    void singleDeferredCreateStaysOrdered();
    void receiveWaitsForCleanupCompletion();
    void sessionEndpointHandoff();
    void failedSendKeepsReplacement();
    void websocketFailureKeepsReplacement_data();
    void websocketFailureKeepsReplacement();
    void websocketEmptyInputBound();
    void sessionAttachmentConflict();
    void sessionRejectsExistingListener();
    void sessionPreservesLocalSurface();
    void sessionKeepsLocalSurfaceTraffic();
    void peerCannotMutateHostSurface();
    void peerCannotReadHostSurface();
    void stoppedSessionCannotClearReplacement();
    void sessionHandoffDuringCancellation();
    void sessionReadyReentrancy();
    void sessionReadyProperty();
    void sessionContainsSendExceptions_data();
    void sessionContainsSendExceptions();
    void websocketReplacement_data();
    void websocketReplacement();
    void websocketInvalidReplacement();
    void jsonlStartResult();
    void jsonlFairnessAndEof();
    void websocketFinalFrames();
    void websocketInputBound();
    void fragmented();
    void garbage();
    void eof();
    void limits();
    void backpressure();
    void teardown();
    void sessionHandshake();
    void sessionTeardown();
    void sessionRpcRoundTrips();
    void sessionRpcDisconnectReconnect();
    void sessionRpcDisconnectInsideSend();
    void sessionRpcSendDataModelMetadata();
    void stdioDevice();
    void websocket();
    void scripted_data();
    void scripted();
    void disconnectCompletionDestroysSession();
    void stopCompletionDestroysSession();
    void disconnectCompletionDestroysProcessor();
    void deferredCleanupPreservesNextPeer_data();
    void deferredCleanupPreservesNextPeer();
    void nestedCleanupDoesNotPoll_data();
    void nestedCleanupDoesNotPoll();
    void deferredFramesStayOrdered();
    void frameDuringDeferredDeliveryWaits();
    void deferredFramesAreBounded_data();
    void deferredFramesAreBounded();
    void deferredFramesDropOnEpochChange();
    void incomingOwnershipSurvivesListenerChange_data();
    void incomingOwnershipSurvivesListenerChange();
};
void TransportTest::jsonlFairnessAndEof()
{
    // Guards JsonlTransport::framesPerTurn, its queued continuation and the EOF
    // branch waiting for buffered chunks. Replenish from received() so an
    // unbounded read() would consume the entire stream without a timer turn.
    Pipe pipe;
    JsonlTransport transport(&pipe, &pipe);
    constexpr int target = 20000;
    int received = 0, ticks = 0;
    connect(&transport, &Transport::received, this, [&](const QJsonObject &) {
        ++received;
        if (received < target) pipe.feed("{}\n");
    });
    QTimer timer;
    timer.setInterval(0);
    connect(&timer, &QTimer::timeout, this, [&] {
        if (received > 0 && received < target) ++ticks;
    });
    transport.start();
    timer.start();
    pipe.feed("{}\n");
    QVERIFY(received > 0 && received <= 64);
    QTRY_COMPARE_WITH_TIMEOUT(received, target, 10000);
    QVERIFY(ticks > 0);
    timer.stop();
    transport.close();

    Pipe eofPipe;
    JsonlTransport eofTransport(&eofPipe, &eofPipe);
    QSignalSpy got(&eofTransport, &Transport::received);
    QSignalSpy closed(&eofTransport, &Transport::disconnected);
    QSignalSpy diagnostics(&eofTransport, &Transport::diagnostic);
    int deliveredAtClose = -1;
    connect(&eofTransport, &Transport::disconnected, this, [&] { deliveredAtClose = got.size(); });
    eofTransport.start();
    QByteArray bytes;
    for (int i = 0; i < 200; ++i) bytes += line({{QStringLiteral("seq"), i}});
    eofPipe.feed(bytes);
    eofPipe.eof();
    QTRY_COMPARE(closed.size(), 1);
    QCOMPARE(got.size(), 200);
    QCOMPARE(deliveredAtClose, 200);
    QCOMPARE(diagnostics.size(), 0);
    for (int i = 0; i < 200; ++i)
        QCOMPARE(got[i].first().toJsonObject().value(QStringLiteral("seq")).toInt(), i);
}
void TransportTest::websocketFinalFrames()
{
#if A2UI_HAS_WEBSOCKETS
    // Guards dropPeer(true) preserving input, drainInput's bounded continuation,
    // and disconnected() following the final received() exactly once.
    QWebSocketServer server(QStringLiteral("final frames"), QWebSocketServer::NonSecureMode);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    connect(&server, &QWebSocketServer::newConnection, this, [&] {
        auto *peer = server.nextPendingConnection();
        QVERIFY(peer);
        connect(peer, &QWebSocket::disconnected, peer, &QObject::deleteLater);
        for (int i = 0; i < 200; ++i)
            peer->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("seq"), i}}).toJson(QJsonDocument::Compact)));
        peer->close();
    });
    WebSocketTransport client;
    QSignalSpy got(&client, &Transport::received);
    QSignalSpy closed(&client, &Transport::disconnected);
    int deliveredAtClose = -1, ticks = 0;
    connect(&client, &Transport::disconnected, this, [&] { deliveredAtClose = got.size(); });
    QTimer timer;
    timer.setInterval(0);
    connect(&timer, &QTimer::timeout, this, [&] {
        if (!got.isEmpty() && got.size() < 200) ++ticks;
    });
    timer.start();
    QVERIFY(client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort()))));
    QTRY_COMPARE(closed.size(), 1);
    QCOMPARE(got.size(), 200);
    QCOMPARE(deliveredAtClose, 200);
    QVERIFY(ticks > 0);
    for (int i = 0; i < 200; ++i)
        QCOMPARE(got[i].first().toJsonObject().value(QStringLiteral("seq")).toInt(), i);
    client.close();
    QCOMPARE(closed.size(), 1);
#else
    QSKIP("QtWebSockets not configured");
#endif
}
void TransportTest::websocketInputBound()
{
#if A2UI_HAS_WEBSOCKETS
    // Guards the pending-input limit: a burst larger than the queue drops the peer.
    QWebSocketServer server(QStringLiteral("burst"), QWebSocketServer::NonSecureMode);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const auto frame = QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("pad"), QString(100, QLatin1Char('x'))}}).toJson(QJsonDocument::Compact));
    connect(&server, &QWebSocketServer::newConnection, this, [&] {
        auto *peer = server.nextPendingConnection();
        QVERIFY(peer);
        connect(peer, &QWebSocket::disconnected, peer, &QObject::deleteLater);
        for (int i = 0; i < 400; ++i) peer->sendTextMessage(frame);
    });
    Limits limits;
    limits.maxFrameBytes = 1024;
    limits.maxPendingBytes = 2048;
    WebSocketTransport client(limits);
    QSignalSpy got(&client, &Transport::received), closed(&client, &Transport::disconnected), errors(&client, &Transport::diagnostic);
    QVERIFY(client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort()))));
    QTRY_COMPARE(closed.size(), 1);
    QVERIFY(got.size() < 400);
    QVERIFY(!errors.isEmpty());
    QVERIFY(errors.first().first().toString().contains(QLatin1String("queue limit")));
#else
    QSKIP("QtWebSockets not configured");
#endif
}

void TransportTest::websocketEmptyInputBound()
{
#if A2UI_HAS_WEBSOCKETS
    QWebSocketServer server(QStringLiteral("empty burst"), QWebSocketServer::NonSecureMode);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    connect(&server, &QWebSocketServer::newConnection, this, [&] {
        auto *peer = server.nextPendingConnection();
        QVERIFY(peer);
        connect(peer, &QWebSocket::disconnected, peer, &QObject::deleteLater);
        for (int i = 0; i < 400; ++i) peer->sendTextMessage(QString{});
    });
    Limits limits;
    limits.maxFrameBytes = 1024;
    limits.maxPendingBytes = 64;
    WebSocketTransport client(limits);
    QSignalSpy closed(&client, &Transport::disconnected), errors(&client, &Transport::diagnostic);
    QVERIFY(client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort()))));
    QTRY_COMPARE(closed.size(), 1);
    bool bounded = false;
    for (const auto &row : errors) bounded |= row.first().toString().contains(QStringLiteral("queue limit"));
    QVERIFY(bounded);
#else
    QSKIP("QtWebSockets not configured");
#endif
}

void TransportTest::websocketFailureKeepsReplacement_data()
{
    QTest::addColumn<QString>("failure");
    QTest::newRow("binary") << QStringLiteral("Binary");
    QTest::newRow("queue") << QStringLiteral("queue limit");
}

void TransportTest::websocketFailureKeepsReplacement()
{
#if A2UI_HAS_WEBSOCKETS
    QFETCH(QString, failure);
    QWebSocketServer server(QStringLiteral("bad peer"), QWebSocketServer::NonSecureMode);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    connect(&server, &QWebSocketServer::newConnection, this, [&] {
        auto *peer = server.nextPendingConnection();
        QVERIFY(peer);
        connect(peer, &QWebSocket::disconnected, peer, &QObject::deleteLater);
        if (failure == QLatin1String("Binary")) peer->sendBinaryMessage(QByteArray("bad"));
        else for (int i = 0; i < 100; ++i) peer->sendTextMessage(QString{});
    });
    WebSocketTransport replacement;
    QVERIFY(replacement.listen());
    Limits limits;
    limits.maxPendingBytes = 256;
    WebSocketTransport client(limits);
    bool replaced = false;
    connect(&client, &Transport::diagnostic, this, [&](QString error) {
        if (replaced || !error.contains(failure)) return;
        replaced = client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(replacement.serverPort())));
    });
    QVERIFY(client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort()))));
    QTRY_VERIFY(replaced);
    QTRY_VERIFY(client.isConnected());
    QTRY_VERIFY(replacement.isConnected());
#else
    QSKIP("QtWebSockets not configured");
#endif
}

void TransportTest::fragmented()
{
    Pipe pipe; JsonlTransport transport(&pipe, &pipe); QSignalSpy got(&transport, &Transport::received);
    transport.start();
    const auto bytes = line({{QStringLiteral("text"), QString::fromUtf8("Cabin 21 °C")}});
    for (const auto byte : bytes) pipe.feed(QByteArray(1, byte));
    QCOMPARE(got.size(), 1); QCOMPARE(got.first().first().toJsonObject().value(QStringLiteral("text")).toString(), QString::fromUtf8("Cabin 21 °C"));
    pipe.feed("{}\r\n{}\n"); QCOMPARE(got.size(), 3);
}
void TransportTest::garbage()
{
    Pipe pipe; JsonlTransport transport(&pipe, &pipe);
    QSignalSpy got(&transport, &Transport::received), errors(&transport, &Transport::diagnostic);
    transport.start();
    pipe.feed(" \r\n\nnope\n[]\n{\"x\":\"\xff\"}\n{}\n");
    QCOMPARE(got.size(), 1); QCOMPARE(errors.size(), 3); QVERIFY(transport.isConnected());
}
void TransportTest::eof()
{
    Pipe pipe; JsonlTransport transport(&pipe, &pipe); QSignalSpy errors(&transport, &Transport::diagnostic);
    QSignalSpy got(&transport, &Transport::received), closed(&transport, &Transport::disconnected);
    transport.start(); pipe.feed("{}\n{\"partial\":"); pipe.eof();
    QCOMPARE(got.size(), 1); QCOMPARE(errors.size(), 1); QCOMPARE(closed.size(), 1);
    QVERIFY(!transport.isConnected()); transport.close(); QCOMPARE(closed.size(), 1);
    transport.start(); pipe.eof(); QCOMPARE(closed.size(), 2); QCOMPARE(errors.size(), 1);
}
void TransportTest::limits()
{
    Pipe pipe; JsonlTransport transport(&pipe, &pipe, {8, 20}); QSignalSpy errors(&transport, &Transport::diagnostic);
    transport.start(); pipe.feed(QByteArray(9, 'x')); QVERIFY(!transport.isConnected()); QCOMPARE(errors.size(), 1);
    transport.start(); pipe.feed("{}\n"); QVERIFY(transport.isConnected());
    QVERIFY(!transport.send({{QStringLiteral("tooLong"), 42}}));
}
void TransportTest::backpressure()
{
    Pipe pipe; pipe.allowance = 1; JsonlTransport transport(&pipe, &pipe, {128, 12});
    transport.start(); QVERIFY(transport.send({})); QVERIFY(transport.send({})); QVERIFY(transport.send({})); QVERIFY(transport.send({}));
    QVERIFY(!transport.send({})); QCOMPARE(transport.pendingBytes(), 11);
    pipe.unblock(2); QCOMPARE(transport.pendingBytes(), 9);
    pipe.unblock(100); QCOMPARE(transport.pendingBytes(), 0); QCOMPARE(pipe.output, QByteArray("{}\n{}\n{}\n{}\n"));
    transport.close(); QVERIFY(!transport.send({}));
}
void TransportTest::teardown()
{
    Pipe pipe;
    auto *transport = new JsonlTransport(&pipe, &pipe);
    QPointer<JsonlTransport> guard(transport);
    connect(transport, &Transport::received, transport, [transport] { delete transport; });
    transport->start(); pipe.feed("{}\n{}\n"); QVERIFY(!guard);
    auto endpoint = std::make_unique<Pipe>();
    JsonlTransport other(endpoint.get(), endpoint.get()); other.start(); endpoint.reset(); QVERIFY(!other.isConnected());
    JsonlTransport closing(&pipe, &pipe); int received = 0;
    connect(&closing, &Transport::received, &closing, [&] { ++received; closing.close(); });
    closing.start(); pipe.feed("{}\n{}\n"); QCOMPARE(received, 1);
}
void TransportTest::sessionHandshake()
{
    Pipe pipe; JsonlTransport transport(&pipe, &pipe); MessageProcessor processor({Catalog::basic()});
    TransportSession session(processor, transport); QSignalSpy sent(&session, &TransportSession::outbound);
    transport.start(); pipe.feed(line(hello(false))); QVERIFY(session.isReady()); QCOMPARE(sent.size(), 1);
    QSignalSpy turns(&session, &TransportSession::turnEnded);
    auto end = hello(); end.insert(QStringLiteral("type"), QStringLiteral("turnEnd"));
    end.insert(QStringLiteral("metadata"), QJsonObject{});
    pipe.feed(line(end)); QCOMPARE(turns.size(), 1); QVERIFY(session.isReady()); QCOMPARE(sent.size(), 1);
    auto capabilities = sent.first().first().toJsonObject().value(QStringLiteral("metadata")).toObject()
        .value(QStringLiteral("a2uiRendererCapabilities")).toObject().value(QStringLiteral("1.0")).toObject();
    QVERIFY(!capabilities.contains(QStringLiteral("inlineCatalogs")));
    const QJsonObject create{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("createSurface"), QJsonObject{
        {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("catalogId"), Catalog::basic().api().id()},
        {QStringLiteral("sendDataModel"), true}, {QStringLiteral("dataModel"), QJsonObject{{QStringLiteral("field"), 7}}}}}};
    pipe.feed(line(message(create)));
    QVERIFY(processor.model().surface(u"s"));
    // An inbound protocol fault must produce a schema-valid error plus metadata.
    const QJsonObject invalid{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("updateDataModel"), QJsonObject{
        {QStringLiteral("surfaceId"), QStringLiteral("missing")}, {QStringLiteral("value"), QJsonObject{}}}}};
    pipe.feed(line(message(invalid)));
    QCOMPARE(sent.size(), 2);
    const auto fault = sent.last().first().toJsonObject();
    validateOutbound(fault.value(QStringLiteral("message")).toObject());
    QVERIFY(fault.value(QStringLiteral("metadata")).toObject().contains(QStringLiteral("a2uiRendererDataModel")));
    transport.close(); QVERIFY(processor.model().surfaceIds().isEmpty());
    transport.start(); pipe.feed(line(hello())); QVERIFY(session.isReady());
    QVERIFY(!sent.last().first().toJsonObject().value(QStringLiteral("metadata")).toObject().contains(QStringLiteral("a2uiRendererDataModel")));
    pipe.feed(line(hello())); QVERIFY(!transport.isConnected());
}
void TransportTest::websocket()
{
#if A2UI_HAS_WEBSOCKETS
    WebSocketTransport server, client; QVERIFY(server.listen());
    QSignalSpy connected(&server, &Transport::connected), got(&server, &Transport::received);
    QUrl url(QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort()));
    QVERIFY(client.open(url)); QTRY_COMPARE(connected.size(), 1);
    QTRY_VERIFY(client.isConnected()); QVERIFY(client.send({{QStringLiteral("seq"), 1}}));
    QTRY_COMPARE(got.size(), 1); client.close(); QTRY_VERIFY(!server.isConnected());
    QVERIFY(client.open(url)); QTRY_COMPARE(connected.size(), 2);
    // The server can accept before the client has seen the handshake reply.
    QTRY_VERIFY(client.isConnected()); QVERIFY(client.send({{QStringLiteral("seq"), 2}})); QTRY_COMPARE(got.size(), 2);
    QCOMPARE(got.last().first().toJsonObject().value(QStringLiteral("seq")).toInt(), 2);
    client.close(); QTRY_VERIFY(!server.isConnected());
    // Browser Origin denied by default.
    QWebSocket browser(QStringLiteral("https://untrusted.invalid"));
    QSignalSpy denied(&browser, &QWebSocket::errorOccurred);
    browser.open(url); QTRY_VERIFY(!denied.isEmpty());
    QVERIFY(!browser.isValid()); QCOMPARE(connected.size(), 2);
    browser.abort();
    WebSocketTransport tiny({32, 1}); QVERIFY(tiny.open(url)); QTRY_VERIFY(tiny.isConnected()); QVERIFY(!tiny.send({}));
    tiny.close(); QTRY_VERIFY(!server.isConnected());
    auto *dying = new WebSocketTransport;
    QPointer<WebSocketTransport> guard(dying);
    QVERIFY(dying->open(url)); QTRY_VERIFY(dying->isConnected()); QTRY_VERIFY(server.isConnected());
    connect(dying, &Transport::received, dying, [dying] { delete dying; });
    QVERIFY(server.send({})); QTRY_VERIFY(!guard);
    QTRY_VERIFY(!server.isConnected());
    QWebSocket raw; raw.open(url); QTRY_VERIFY(raw.isValid()); QTRY_VERIFY(server.isConnected());
    QSignalSpy diagnostics(&server, &Transport::diagnostic);
    raw.sendTextMessage(QStringLiteral("garbage")); QTRY_COMPARE(diagnostics.size(), 1);
    raw.sendTextMessage(QStringLiteral("{}")); QTRY_COMPARE(got.size(), 3);
    raw.sendBinaryMessage(QByteArray("forbidden")); QTRY_VERIFY(!server.isConnected());
    QVERIFY(diagnostics.size() >= 2);
#else
    QSKIP("QtWebSockets not configured");
#endif
}
void TransportTest::sessionTeardown()
{
    for (const bool destroy : {false, true}) {
        Pipe pipe; JsonlTransport transport(&pipe, &pipe, {4096, 1024});
        MessageProcessor processor({Catalog::basic()});
        auto session = std::make_unique<TransportSession>(processor, transport);
        transport.start(); pipe.feed(line(hello(false)));
        processor.processMessages(QJsonDocument::fromJson(R"({"version":"1.0","createSurface":{"surfaceId":"s","sendDataModel":true}})").object());
        auto *surface = processor.model().surface(u"s"); QVERIFY(surface);
        QPointer<SurfaceModel> lifetime(surface);
        if (destroy) {
            connect(session.get(), &TransportSession::outbound, this, [&](QJsonObject) { session.reset(); });
        } else {
            pipe.allowance = 0;
            QVERIFY(transport.send({{QStringLiteral("padding"), QString(900, QLatin1Char('x'))}}));
        }
        surface->report({QStringLiteral("ValidationError"), QStringLiteral("VALIDATION_FAILED"),
            QStringLiteral("Invalid component"), QStringLiteral("s"), {}, {}, {}});
        QTRY_VERIFY(!lifetime); // Cleanup follows the Core callback, never inside it.
        QVERIFY(processor.model().surfaceIds().isEmpty());
        QVERIFY(!transport.isConnected());
    }
}
static Catalog sessionRpcCatalog()
{
    auto document = QJsonDocument::fromJson(R"({"catalogId":"urn:session:rpc","protocolVersion":"1.0","functions":{
        "echo":{"parameters":{"type":"object"},"returnType":"any","allowedCallers":"rendererOrAgent"},
        "lookup":{"parameters":{"type":"object"},"returnType":"any","allowedCallers":"rendererOrAgent"}
    }})").object();
    return Catalog(CatalogApi::fromJson(document), {{QStringLiteral("echo"), [](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { return args.value(QStringLiteral("value")); }}});
}
static QJsonObject sessionRpcCall(QString name)
{
    return {{QStringLiteral("@call"), name}, {QStringLiteral("catalogId"), QStringLiteral("urn:session:rpc")}, {QStringLiteral("args"), QJsonObject{}}};
}
static QJsonObject sessionRpcCreate()
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("createSurface"), QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("catalogId"), QStringLiteral("urn:session:rpc")}, {QStringLiteral("dataModel"), QJsonObject{{QStringLiteral("local"), 11}}}}}};
}
static QJsonObject sessionRpcAnswer(QString id, QJsonValue value)
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("agentFunctionResponse"), QJsonObject{{QStringLiteral("functionCallId"), id}, {QStringLiteral("value"), value}}}};
}
void TransportTest::sessionRpcRoundTrips()
{
    Pipe pipe; JsonlTransport transport(&pipe, &pipe); rpc_test::Clock clock;
    ProcessorOptions options; options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options); TransportSession session(processor, transport);
    QSignalSpy sent(&session, &TransportSession::outbound), diagnostics(&session, &TransportSession::diagnostic);
    transport.start(); pipe.feed(line(hello(false))); pipe.feed(line(message(sessionRpcCreate())));
    auto request = sessionRpcCall(QStringLiteral("echo"));
    request.insert(QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/local")}}}});
    pipe.feed(line(message({{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("callRendererFunction"), QJsonObject{{QStringLiteral("functionCallId"), QStringLiteral("peer-call")}, {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("callFunction"), request}}}})));
    QCOMPARE(sent.size(), 2);
    const auto response = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject(); validateOutbound(response);
    QCOMPARE(response.value(QStringLiteral("rendererFunctionResponse")).toObject(), (QJsonObject{{QStringLiteral("functionCallId"), QStringLiteral("peer-call")}, {QStringLiteral("value"), 11}}));
    std::optional<RpcResult> answer;
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [&](RpcResult r) { answer = r; });
    QCOMPARE(sent.size(), 3); QVERIFY(!answer);
    const auto call = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("callAgentFunction")).toObject();
    const auto id = call.value(QStringLiteral("functionCallId")).toString(); QVERIFY(!id.isEmpty());
    QCOMPARE(call.value(QStringLiteral("callFunction")), QJsonValue(sessionRpcCall(QStringLiteral("lookup"))));
    pipe.feed(line(message(sessionRpcAnswer(id, 21)))); QVERIFY(answer && !answer->error); QCOMPARE(answer->value, QJsonValue(21));
    auto *surface = processor.model().surface(u"s"); QVERIFY(surface);
    auto binding = DataContext(surface->dataModel(), {}, *surface).subscribeDynamicValue(sessionRpcCall(QStringLiteral("lookup")), {EvaluationUse::Binding}, [](const Evaluation &) {});
    QCOMPARE(sent.size(), 4); QVERIFY(binding.value().pending);
    const auto declarative = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("functionCallId")).toString();
    pipe.feed(line(message(sessionRpcAnswer(declarative, 77)))); QCOMPARE(binding.value().value, QJsonValue(77));
    // Inspect the actual JSONL bytes received by the peer, including framing.
    const auto lines = pipe.output.split('\n'); int frames = 0;
    for (const auto &bytes : lines) if (!bytes.isEmpty()) {
        QJsonParseError error; const auto frame = QJsonDocument::fromJson(bytes, &error).object();
        QCOMPARE(error.error, QJsonParseError::NoError); QCOMPARE(frame.value(QStringLiteral("binding")), QJsonValue(QStringLiteral("a2ui-qt/1")));
        if (frame.contains(QStringLiteral("message"))) validateOutbound(frame.value(QStringLiteral("message")).toObject());
        ++frames;
    }
    QCOMPARE(frames, 4); QCOMPARE(diagnostics.size(), 0); QCOMPARE(processor.rpc().pendingCallCount(), 0); QCOMPARE(clock.pending(), 0);
    binding.handle.reset(); QCOMPARE(surface->subscriptionStats().total(), 0);
}
void TransportTest::sessionRpcDisconnectReconnect()
{
    Pipe pipe; JsonlTransport transport(&pipe, &pipe); rpc_test::Clock clock;
    ProcessorOptions options; options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options); TransportSession session(processor, transport);
    QSignalSpy sent(&session, &TransportSession::outbound);
    transport.start(); pipe.feed(line(hello(false))); pipe.feed(line(message(sessionRpcCreate())));
    std::optional<RpcResult> cancelled;
    auto raw = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [&](RpcResult r) { cancelled = r; });
    const auto oldId = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("functionCallId")).toString();
    auto *surface = processor.model().surface(u"s"); QPointer<SurfaceModel> oldSurface(surface);
    auto oldBinding = DataContext(surface->dataModel(), {}, *surface).subscribeDynamicValue(sessionRpcCall(QStringLiteral("lookup")), {EvaluationUse::Binding}, [](const Evaluation &) {});
    const auto oldBindingId = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("functionCallId")).toString();
    transport.close(); QVERIFY(!session.isReady()); QVERIFY(cancelled && cancelled->error); QCOMPARE(cancelled->error->code, QStringLiteral("CANCELLED"));
    QCOMPARE(processor.rpc().pendingCallCount(), 0); QCOMPARE(processor.rpc().pendingRequestBytes(), 0); QCOMPARE(clock.pending(), 0);
    QVERIFY(processor.model().surfaceIds().isEmpty());
    if (oldSurface) { QCOMPARE(oldSurface->subscriptionStats().total(), 0); QCOMPARE(oldSurface->dataModel().diagnostics().retainedExternalBytes, 0); }
    transport.start(); pipe.feed(line(hello(false))); QVERIFY(session.isReady()); pipe.feed(line(message(sessionRpcCreate())));
    surface = processor.model().surface(u"s"); QVERIFY(surface);
    auto fresh = DataContext(surface->dataModel(), {}, *surface).subscribeDynamicValue(sessionRpcCall(QStringLiteral("lookup")), {EvaluationUse::Binding}, [](const Evaluation &) {});
    QVERIFY(fresh.value().pending);
    const auto newId = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("functionCallId")).toString();
    QVERIFY(!newId.isEmpty() && newId != oldId && newId != oldBindingId);
    pipe.feed(line(message(sessionRpcAnswer(oldId, 900)))); pipe.feed(line(message(sessionRpcAnswer(oldBindingId, 901))));
    QVERIFY(fresh.value().pending); QVERIFY(fresh.value().value.isNull()); QCOMPARE(processor.rpc().pendingCallCount(), 1);
    pipe.feed(line(message(sessionRpcAnswer(newId, 8)))); QCOMPARE(fresh.value().value, QJsonValue(8));
    pipe.feed(line(message(sessionRpcAnswer(oldBindingId, 902)))); QCOMPARE(fresh.value().value, QJsonValue(8));
    fresh.handle.reset(); QCOMPARE(surface->subscriptionStats().total(), 0); QCOMPARE(clock.pending(), 0);
}
void TransportTest::sessionRpcDisconnectInsideSend()
{
    Pipe pipe; JsonlTransport transport(&pipe, &pipe); rpc_test::Clock clock;
    ProcessorOptions options; options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options); TransportSession session(processor, transport);
    transport.start(); pipe.feed(line(hello(false))); pipe.feed(line(message(sessionRpcCreate())));
    bool inside = false; std::optional<RpcResult> cancelled;
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction"))) return;
        transport.close(); inside = true; QVERIFY(processor.model().surface(u"s")); // lost defers destructive Core work.
    });
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [&](RpcResult r) { cancelled = r; });
    QVERIFY(inside);
    // Peer loss revokes at once; only the surface deletion waits for the callback to unwind.
    QVERIFY(cancelled);
    QCoreApplication::processEvents();
    QVERIFY(cancelled && cancelled->error); QCOMPARE(cancelled->error->code, QStringLiteral("CANCELLED"));
    QVERIFY(processor.model().surfaceIds().isEmpty()); QCOMPARE(clock.pending(), 0); QCOMPARE(processor.rpc().pendingRequestBytes(), 0);
}
void TransportTest::stdioDevice()
{
#ifdef Q_OS_UNIX
    struct Fds {
        int input[2]{-1, -1}, output[2]{-1, -1};
        ~Fds() { for (int fd : {input[0], input[1], output[0], output[1]}) if (fd >= 0) ::close(fd); }
    } fds;
    QCOMPARE(::pipe(fds.input), 0); QCOMPARE(::pipe(fds.output), 0);
    const int inputFlags = ::fcntl(fds.input[0], F_GETFL), outputFlags = ::fcntl(fds.output[1], F_GETFL);
    StdioDevice device(fds.input[0], fds.output[1]); QVERIFY(device.start());
    JsonlTransport transport(&device, &device); QSignalSpy got(&transport, &Transport::received);
    transport.start(); transport.close(); device.close();
    QCOMPARE(::fcntl(fds.input[0], F_GETFL), inputFlags);
    QCOMPARE(::fcntl(fds.output[1], F_GETFL), outputFlags);
    QVERIFY(device.start()); transport.start();
    QCOMPARE(::write(fds.input[1], "{}\n", 3), 3);
    QTRY_COMPARE(got.size(), 1);
    QVERIFY(transport.send({})); char bytes[3]; QCOMPARE(::read(fds.output[0], bytes, 3), 3);
    QCOMPARE(QByteArray(bytes, 3), QByteArray("{}\n"));
    transport.close(); device.close();
    QCOMPARE(::fcntl(fds.input[0], F_GETFL), inputFlags);
    QCOMPARE(::fcntl(fds.output[1], F_GETFL) & O_NONBLOCK, outputFlags & O_NONBLOCK);
    QVERIFY(device.start()); transport.start();
    ::close(fds.output[0]); fds.output[0] = -1;
    QVERIFY(!transport.send({})); QVERIFY(!transport.isConnected()); // EPIPE, no signal crash.
    device.close();
    QCOMPARE(::fcntl(fds.input[0], F_GETFL), inputFlags);
    // Darwin sets an internal pipe status bit after a write; check the flag we
    // changed, while initialization teardown above checks all original flags.
    QCOMPARE(::fcntl(fds.output[1], F_GETFL) & O_NONBLOCK, outputFlags & O_NONBLOCK);
#ifdef F_GETNOSIGPIPE
    QCOMPARE(::fcntl(fds.output[1], F_GETNOSIGPIPE), 0);
#endif
    QVERIFY(device.start()); transport.start();
    ::close(fds.input[1]); fds.input[1] = -1;
    QTRY_VERIFY(!transport.isConnected());
#else
    QSKIP("Unix stdio adapter");
#endif
}
void TransportTest::scripted_data()
{
    QTest::addColumn<bool>("ws");
    QTest::newRow("stdio") << false;
#if A2UI_HAS_WEBSOCKETS
    QTest::newRow("websocket") << true;
#endif
}
namespace {
// Killing only the uv wrapper would orphan the Python agent it starts, so give
// it the chance to forward termination even when an assertion returns early.
class AgentProcess : public QProcess {
public:
    ~AgentProcess() override {
        if (state() != NotRunning) { terminate(); if (!waitForFinished(3000)) { kill(); waitForFinished(3000); } }
    }
};
}
void TransportTest::scripted()
{
    QFETCH(bool, ws);
    QTemporaryDir temp;
    AgentProcess agent;
    agent.setProgram(QStringLiteral(A2UI_AGENT_RUNNER));
    QStringList args{QStringLiteral("--scripted")};
    const auto ready = temp.filePath(QStringLiteral("ready"));
    if (ws) args << QStringLiteral("--port") << QStringLiteral("0") << QStringLiteral("--ready-file") << ready;
    else args << QStringLiteral("--stdio");
    agent.setArguments(args); agent.start(); QVERIFY(agent.waitForStarted());
    // Keep the subprocess and endpoint alive until after session teardown.
    std::unique_ptr<Transport> transport;
    if (ws) {
#if A2UI_HAS_WEBSOCKETS
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready) || agent.state() == QProcess::NotRunning, 30000);
        QVERIFY2(QFile::exists(ready), agent.readAllStandardError().constData());
        QFile file(ready); QVERIFY(file.open(QIODevice::ReadOnly));
        auto socket = std::make_unique<WebSocketTransport>();
        QVERIFY(socket->open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(QString::fromUtf8(file.readAll())))));
        transport = std::move(socket);
#endif
    } else transport = std::make_unique<JsonlTransport>(&agent, &agent);
    MessageProcessor processor({Catalog::basic(), customCatalog()});
    TransportSession session(processor, *transport);
    QStringList diagnostics;
    connect(&session, &TransportSession::diagnostic, &session, [&](const QString &error) { diagnostics << error; });
    QSignalSpy outbound(&session, &TransportSession::outbound);
    // Each agent turn ends with one turnEnd: the first reply, the action and the two reports.
    QSignalSpy turns(&session, &TransportSession::turnEnded);
    if (!ws) static_cast<JsonlTransport *>(transport.get())->start();
    QTRY_VERIFY_WITH_TIMEOUT(!processor.model().surfaceIds().isEmpty() || agent.state() == QProcess::NotRunning, 30000);
    QVERIFY2(!processor.model().surfaceIds().isEmpty(), agent.readAllStandardError().constData());
    const auto firstId = processor.model().surfaceIds().first();
    auto *surface = processor.model().surface(firstId);
    QSet<QString> customTypes;
    for (const auto &component : surface->componentsModel().snapshot())
        if (component.catalog->api().id() == customCatalog().api().id()) customTypes.insert(component.type);
    QCOMPARE(customTypes, (QSet<QString>{QStringLiteral("CabinDial"), QStringLiteral("ChargeReadout")}));
    NodeResolver resolver(*surface);
    auto child = [&](QStringView id) -> ComponentNode * {
        auto *children = resolver.rootNode()->children();
        for (int row=0; row<children->rowCount(); ++row) if (children->at(row)->componentId()==id) return children->at(row);
        return nullptr;
    };
    auto field = child(u"destination");
    auto button = child(u"submit");
    QVERIFY(field); QVERIFY(button);
    field->write(u"value", QStringLiteral("Harbor"));
    button->invokeAction(u"action", {}, ActivationIntent::UserGesture);
    QTRY_VERIFY(surface->dataModel().get(JsonPointer::parse(u"/status")).toString().contains(QLatin1String("Harbor")));
    QTRY_COMPARE(turns.size(), 2);
    const auto sent = outbound.last().first().toJsonObject();
    validateOutbound(sent.value(QStringLiteral("message")).toObject());
    QCOMPARE(sent.value(QStringLiteral("message")).toObject().value(QStringLiteral("action")).toObject()
        .value(QStringLiteral("context")).toObject().value(QStringLiteral("destination")).toString(), QStringLiteral("Harbor"));
    auto metadata = sent.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("a2uiRendererDataModel")).toObject();
    QCOMPARE(metadata.value(QStringLiteral("surfaces")).toObject().value(firstId).toObject().value(QStringLiteral("trip")).toObject()
        .value(QStringLiteral("destination")).toString(), QStringLiteral("Harbor"));
    // Generic reports still use the ordered transport path. They do not ask
    // the sample agent to replace a surface or start a reply loop.
    for (int i=0; i<2; ++i)
        surface->report({QStringLiteral("ValidationError"), QStringLiteral("VALIDATION_FAILED"), QStringLiteral("Invalid component"), firstId, {}, {}, {}});
    QTRY_COMPARE(turns.size(), 4);
    QCOMPARE(processor.model().surfaceIds(),QStringList{firstId});
    QCOMPARE(surface->dataModel().get(JsonPointer::parse(u"/trip/destination")).toString(),QStringLiteral("Harbor"));
    QCOMPARE(outbound.at(outbound.size()-2).first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(),QStringLiteral("VALIDATION_FAILED"));
    QCOMPARE(outbound.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(),QStringLiteral("VALIDATION_FAILED"));
    QVERIFY2(diagnostics.isEmpty(), qPrintable(diagnostics.join(QLatin1Char('\n'))));
    // Every outbound protocol message is checked against the actual upstream schema.
    SchemaValidator validator;
    auto registry = SchemaRegistry::bundled();
    const auto schema = validator.compile(registry.resolve(QUrl(QStringLiteral("https://a2ui.org/specification/v1_0/renderer_to_agent.json"))), registry);
    for (const auto &row : outbound) {
        const auto value = row.first().toJsonObject();
        if (value.value(QStringLiteral("type")) == QLatin1String("message"))
            QVERIFY(validator.validate(schema, value.value(QStringLiteral("message")), true).isEmpty());
    }
    resolver.dispose(); session.stop(); QVERIFY(processor.model().surfaceIds().isEmpty());
    agent.terminate(); if (!agent.waitForFinished(3000)) { agent.kill(); QVERIFY(agent.waitForFinished()); }
    qInfo().noquote() << (ws ? "WebSocket" : "stdio") << "scripted: created, edited Harbor, invoked planTrip, received model, generic errors leave the surface intact";
}
// A synchronous endpoint makes callback ownership and reconnect order explicit.
class LifetimeTransport : public Transport {
public:
    bool active = true;
    Limits limits;
    Limits frameLimits() const override { return limits; }
    bool send(const QJsonObject &) override { return active; }
    bool isConnected() const override { return active; }
    qint64 pendingBytes() const override { return 0; }
    void close() override {
        if (!std::exchange(active, false)) return;
        emit disconnected();
    }
    void reopen() {
        active = true;
        emit connected();
    }
    void feed(QJsonObject frame) { emit received(std::move(frame)); }
};


void TransportTest::sessionQueuedOrigins()
{
    MessageProcessor processor({sessionRpcCatalog()});
    processor.processMessages(sessionRpcCreate());
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    QSignalSpy sent(&session, &TransportSession::outbound);
    bool triggered = false;
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject) {
        if (std::exchange(triggered, true)) return;
        // Both errors enter the Core delivery queue behind the active send.
        transport.feed(message(sessionRpcCreate()));
        processor.model().surface(u"s")->report({QStringLiteral("ExpressionError"), QStringLiteral("EXPRESSION_ERROR"),
            QStringLiteral("host-local"), {}, {}, {}, {}});
        processor.model().surface(u"s")->dispatchAction(
            {{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("local")}}}}, QStringLiteral("root"));
        processor.model().deleteSurface(u"s");
    });
    transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}}));
    QCOMPARE(sent.size(), 2);
    const auto error = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("error")).toObject();
    QCOMPARE(error.value(QStringLiteral("surfaceId")).toString(), QStringLiteral("s"));
    QVERIFY(error.value(QStringLiteral("message")).toString().contains(QStringLiteral("already exists")));
}

void TransportTest::sessionQueuedPeerReplies()
{
    MessageProcessor processor({sessionRpcCatalog()});
    processor.processMessages(sessionRpcCreate());
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    QSignalSpy sent(&session, &TransportSession::outbound);
    bool triggered = false;
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject) {
        if (std::exchange(triggered, true)) return;
        transport.feed(message(sessionRpcCreate()));
        transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")},
            {QStringLiteral("callRendererFunction"), QJsonObject{{QStringLiteral("functionCallId"), QStringLiteral("peer-call")},
                {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("callFunction"), sessionRpcCall(QStringLiteral("echo"))}}}}));
    });
    transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}}));
    QCOMPARE(sent.size(), 3);
    const auto error = sent[1].first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("error")).toObject();
    QCOMPARE(error.value(QStringLiteral("surfaceId")).toString(), QStringLiteral("s"));
    QVERIFY(error.value(QStringLiteral("message")).toString().contains(QStringLiteral("already exists")));
    const auto response = sent[2].first().toJsonObject().value(QStringLiteral("message")).toObject();
    validateOutbound(response);
    QCOMPARE(response.value(QStringLiteral("rendererFunctionResponse")).toObject().value(QStringLiteral("functionCallId")).toString(), QStringLiteral("peer-call"));
}

void TransportTest::sessionDeletedLocalOrigins()
{
    MessageProcessor processor({sessionRpcCatalog()});
    processor.processMessages(sessionRpcCreate());
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    QSignalSpy sent(&session, &TransportSession::outbound);
    bool triggered = false;
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject) {
        if (std::exchange(triggered, true)) return;
        auto *local = processor.model().surface(u"s");
        local->report({QStringLiteral("ExpressionError"), QStringLiteral("EXPRESSION_ERROR"),
            QStringLiteral("local error"), {}, QStringLiteral("local-call"), {}, {}});
        const QJsonObject payload{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("go")}}}};
        QVERIFY(local->dispatchAction(payload, QStringLiteral("root")));
        processor.model().deleteSurface(u"s");
        transport.feed(message(sessionRpcCreate()));
        QVERIFY(processor.model().surface(u"s")->dispatchAction(payload, QStringLiteral("root")));
    });
    transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}}));
    QCOMPARE(sent.size(), 2); // Initial peer error, then the new surface's action.
    QVERIFY(sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().contains(QStringLiteral("action")));
}

void TransportTest::sessionUnrelatedLocalErrorDuringInput()
{
    MessageProcessor processor({sessionRpcCatalog()});
    processor.processMessages(sessionRpcCreate());
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    QSignalSpy sent(&session, &TransportSession::outbound);
    connect(&processor.model(), &SurfaceGroupModel::surfaceAdded, this, [&](SurfaceModel *) {
        processor.model().surface(u"s")->report({QStringLiteral("ExpressionError"), QStringLiteral("EXPRESSION_ERROR"),
            QStringLiteral("unrelated local error"), {}, {}, {}, {}});
    });
    auto fresh = sessionRpcCreate();
    auto body = fresh.value(QStringLiteral("createSurface")).toObject();
    body.insert(QStringLiteral("surfaceId"), QStringLiteral("remote"));
    fresh.insert(QStringLiteral("createSurface"), body);
    transport.feed(message(fresh));
    QCOMPARE(sent.size(), 0);
    QVERIFY(processor.model().surface(u"remote"));
}

void TransportTest::sessionLocalCallRefused()
{
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options);
    processor.processMessages(sessionRpcCreate());
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    std::optional<RpcResult> result;
    auto handle = processor.rpc().callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")),
        [&](RpcResult value) { result = std::move(value); });
    QVERIFY(result);
    QVERIFY(result->error);
    QCOMPARE(result->error->code, QStringLiteral("NO_LISTENER"));
    QCOMPARE(processor.rpc().pendingCallCount(), 0);
    QCOMPARE(clock.pending(), 0);
}

void TransportTest::sessionEndpointHandoff()
{
    for (const bool reuseEndpoint : {false, true}) {
        MessageProcessor processor({sessionRpcCatalog()}), other({sessionRpcCatalog()});
        LifetimeTransport endpoint, second;
        TransportSession old(processor, endpoint);
        endpoint.feed(hello(false));
        endpoint.feed(message(sessionRpcCreate()));
        std::unique_ptr<TransportSession> next;
        auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")),
            [&](RpcResult) {
                next = std::make_unique<TransportSession>(reuseEndpoint ? other : processor, reuseEndpoint ? endpoint : second);
            });
        old.stop();
        QVERIFY(next);
        QCOMPARE(endpoint.isConnected(), reuseEndpoint);
        QVERIFY(second.isConnected());
    }
}

class ReplacingSendTransport : public LifetimeTransport {
public:
    std::function<void()> replace;
    bool throws = false;
    bool send(const QJsonObject &) override {
        if (auto callback = std::exchange(replace, {})) {
            callback();
            if (throws) throw std::runtime_error("Failed old endpoint");
            return false;
        }
        return active;
    }
};
void TransportTest::failedSendKeepsReplacement()
{
    for (const bool throws : {false, true}) {
        MessageProcessor processor({sessionRpcCatalog()});
        ReplacingSendTransport transport;
        transport.throws = throws;
        TransportSession session(processor, transport);
        transport.feed(hello(false));
        transport.replace = [&] { transport.close(); transport.reopen(); transport.feed(hello(false)); };
        transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}}));
        QTRY_VERIFY(session.isReady());
        QVERIFY(transport.isConnected());
    }
}

void TransportTest::sessionAttachmentConflict()
{
    MessageProcessor processor({Catalog::basic()});
    LifetimeTransport first;
    LifetimeTransport second;
    TransportSession owner(processor, first);
    first.feed(hello(false));
    QSignalSpy sent(&owner, &TransportSession::outbound);
    bool refused = false;
    try {
        TransportSession conflict(processor, second);
    } catch (const A2uiStateError &error) {
        refused = true;
        QVERIFY(QString::fromUtf8(error.what()).contains(QStringLiteral("session"), Qt::CaseInsensitive));
    }
    QVERIFY(refused);
    QVERIFY(first.isConnected());
    QVERIFY(second.isConnected());
    first.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}}));
    QCOMPARE(sent.size(), 1);
}

void TransportTest::sessionRejectsExistingListener()
{
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options);
    processor.processMessages(sessionRpcCreate());
    int sent = 0;
    bool cancelled = false;
    processor.setOutboundListener([&](QJsonObject) { ++sent; });
    auto pending = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")),
        [&](RpcResult) { cancelled = true; });
    LifetimeTransport transport;
    bool refused = false;
    try {
        TransportSession conflict(processor, transport);
    } catch (const A2uiStateError &error) {
        refused = true;
        QVERIFY(QString::fromUtf8(error.what()).contains(QStringLiteral("listener"), Qt::CaseInsensitive));
    }
    QVERIFY(refused);
    QVERIFY(!cancelled);
    QCOMPARE(clock.pending(), 1);
    QVERIFY(transport.isConnected());
    auto second = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    QCOMPARE(sent, 2);
}

void TransportTest::sessionPreservesLocalSurface()
{
    MessageProcessor processor({sessionRpcCatalog()});
    auto localMessage = sessionRpcCreate();
    auto localBody = localMessage.value(QStringLiteral("createSurface")).toObject();
    localBody.insert(QStringLiteral("sendDataModel"), true);
    localMessage.insert(QStringLiteral("createSurface"), localBody);
    processor.processMessages(localMessage);
    QPointer<SurfaceModel> local(processor.model().surface(u"s"));
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    auto fresh = sessionRpcCreate();
    auto body = fresh.value(QStringLiteral("createSurface")).toObject();
    body.insert(QStringLiteral("surfaceId"), QStringLiteral("remote"));
    body.insert(QStringLiteral("sendDataModel"), true);
    fresh.insert(QStringLiteral("createSurface"), body);
    transport.feed(message(fresh));
    QVERIFY(processor.model().surface(u"remote"));
    QSignalSpy sent(&session, &TransportSession::outbound);
    transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}}));
    QCOMPARE(sent.size(), 1);
    const auto models = sent.first().first().toJsonObject().value(QStringLiteral("metadata")).toObject()
        .value(QStringLiteral("a2uiRendererDataModel")).toObject().value(QStringLiteral("surfaces")).toObject();
    QCOMPARE(models.keys(), QStringList{QStringLiteral("remote")});
    session.stop();
    QCOMPARE(processor.model().surface(u"s"), local.data());
    QVERIFY(local && !local->isDisposed());
    QVERIFY(!processor.model().surface(u"remote"));
}

void TransportTest::sessionKeepsLocalSurfaceTraffic()
{
    MessageProcessor processor({sessionRpcCatalog()});
    processor.processMessages(sessionRpcCreate());
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    auto fresh = sessionRpcCreate();
    auto body = fresh.value(QStringLiteral("createSurface")).toObject();
    body.insert(QStringLiteral("surfaceId"), QStringLiteral("remote"));
    fresh.insert(QStringLiteral("createSurface"), body);
    transport.feed(message(fresh));
    QSignalSpy sent(&session, &TransportSession::outbound);
    const auto press = [&](QStringView surface) {
        processor.model().surface(surface)->dispatchAction(
            QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("go")}}}},
            QStringLiteral("root"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
    };
    const auto request = [&](const QString &surface) {
        return processor.callAgentFunction(surface, sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    };
    const auto error = [&](QStringView surface) {
        processor.model().surface(surface)->dispatchAction(QJsonObject{{QStringLiteral("functionCall"),
            QJsonObject{{QStringLiteral("@call"), QStringLiteral("absent")}}}},
            QStringLiteral("root"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
    };
    press(u"s");
    error(u"s");
    auto local = request(QStringLiteral("s"));
    QCOMPARE(sent.size(), 0);
    press(u"remote");
    QCOMPARE(sent.size(), 1);
    error(u"remote");
    QCOMPARE(sent.size(), 2);
    auto remote = request(QStringLiteral("remote"));
    QCOMPARE(sent.size(), 3);
    // The host's own mistake about its surface stays local, also inside agent input.
    QVERIFY_THROWS_EXCEPTION(A2uiError, processor.processMessages(sessionRpcCreate()));
    QCOMPARE(sent.size(), 3);
    const auto nested = connect(&processor.model(), &SurfaceGroupModel::surfaceAdded, this, [&](SurfaceModel *) {
        QVERIFY(processor.tryProcessBytes(QJsonDocument(sessionRpcCreate()).toJson()));
    });
    body.insert(QStringLiteral("surfaceId"), QStringLiteral("second"));
    fresh.insert(QStringLiteral("createSurface"), body);
    transport.feed(message(fresh));
    QVERIFY(processor.model().surface(u"second"));
    disconnect(nested);
    QCOMPARE(sent.size(), 3);
    // The agent's own mistake about a host surface is still answered.
    transport.feed(message(sessionRpcCreate()));
    QCOMPARE(sent.size(), 4);
    const auto reply = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject();
    QCOMPARE(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("surfaceId")).toString(), QStringLiteral("s"));
}


void TransportTest::peerCannotMutateHostSurface()
{
    MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
    const auto host = QJsonDocument::fromJson(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic","dataModel":{"x":"host"},"components":[{"id":"root","component":"Text","text":"host"}]}})").object();
    processor.processMessages(host);
    const QPointer<SurfaceModel> original(processor.model().surface(u"s"));
    const auto components = original->componentsModel().snapshot();
    const auto data = original->dataModel().jsonSnapshot();
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    QSignalSpy sent(&session, &TransportSession::outbound);
    const auto send = [&](QString operation, QJsonObject body) {
        transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}, {operation, body}}));
    };
    for (const auto &operation : {QStringLiteral("updateDataModel"), QStringLiteral("updateComponents"), QStringLiteral("deleteSurface")}) {
        const auto body = [&](QString id) {
            QJsonObject value{{QStringLiteral("surfaceId"), id}};
            if (operation == QLatin1String("updateDataModel")) {
                value.insert(QStringLiteral("path"), QStringLiteral("/x")); value.insert(QStringLiteral("value"), QStringLiteral("agent"));
            } else if (operation == QLatin1String("updateComponents"))
                value.insert(QStringLiteral("components"), QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), QStringLiteral("agent")}}});
            return value;
        };
        const auto before = sent.size();
        send(operation, body(QStringLiteral("s")));
        QCOMPARE(sent.size(), before + 1);
        auto denied = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("error")).toObject();
        send(operation, body(QStringLiteral("unknown")));
        QCOMPARE(sent.size(), before + 2);
        auto unknown = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("error")).toObject();
        QCOMPARE(denied.value(QStringLiteral("code")), unknown.value(QStringLiteral("code")));
        QCOMPARE(denied.value(QStringLiteral("message")).toString().replace(QStringLiteral(": s"), QStringLiteral(": unknown")),
            unknown.value(QStringLiteral("message")).toString());
        QCOMPARE(processor.model().surface(u"s"), original.data());
        QVERIFY(!original->isDisposed());
        QCOMPARE(original->componentsModel().snapshot(), components);
        QCOMPARE(original->dataModel().jsonSnapshot(), data);
    }
    const auto before = sent.size();
    transport.feed(message(host));
    QCOMPARE(sent.size(), before + 1);
    const auto collision = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("error")).toObject();
    QVERIFY(collision.value(QStringLiteral("message")).toString().contains(QStringLiteral("Surface already exists")));
    QCOMPARE(processor.model().surface(u"s"), original.data());
    QVERIFY(!original->isDisposed());
    // Host input still has full authority while the peer is attached.
    processor.processMessages(QJsonDocument::fromJson(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/x","value":"host edit"}})").object());
    QCOMPARE(original->dataModel().get(JsonPointer::parse(u"/x")), QJsonValue(QStringLiteral("host edit")));
    QCOMPARE(sent.size(), before + 1);
    session.stop();
    QCoreApplication::processEvents();
    QCOMPARE(processor.model().surface(u"s"), original.data());
    QVERIFY(!original->isDisposed());
}

void TransportTest::peerCannotReadHostSurface()
{
    MessageProcessor processor({sessionRpcCatalog()});
    processor.processMessages(sessionRpcCreate());
    auto *host = processor.model().surface(u"s");
    host->dataModel().set(JsonPointer::parse(u"/secret"), QStringLiteral("s3"));
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    QSignalSpy sent(&session, &TransportSession::outbound);
    auto call = sessionRpcCall(QStringLiteral("echo"));
    call.insert(QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/secret")}}}});
    for (const auto &id : {QStringLiteral("s"), QStringLiteral("unknown")}) {
        const auto before = sent.size();
        transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("callRendererFunction"),
            QJsonObject{{QStringLiteral("surfaceId"), id}, {QStringLiteral("functionCallId"), id}, {QStringLiteral("callFunction"), call}}}}));
        QCOMPARE(sent.size(), before + 1);
        const auto response = sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("rendererFunctionResponse")).toObject();
        validateOutbound(sent.last().first().toJsonObject().value(QStringLiteral("message")).toObject());
        QVERIFY(!response.contains(QStringLiteral("value")));
        const auto error = response.value(QStringLiteral("error")).toObject();
        QCOMPARE(error.value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_FUNCTION_CALL")));
        QCOMPARE(error.value(QStringLiteral("message")), QJsonValue(QStringLiteral("Surface not found: ") + id));
        QVERIFY(!QJsonDocument(response).toJson().contains("s3"));
    }
    session.stop(); QCoreApplication::processEvents();
    QCOMPARE(processor.model().surface(u"s"), host);
    QJsonObject local;
    processor.setOutboundListener([&](QJsonObject response) { local = response; });
    processor.processMessages(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("callRendererFunction"),
        QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("functionCallId"), QStringLiteral("host-direct")}, {QStringLiteral("callFunction"), call}}}});
    QCOMPARE(local.value(QStringLiteral("rendererFunctionResponse")).toObject().value(QStringLiteral("value")), QJsonValue(QStringLiteral("s3")));
    QCOMPARE(sent.size(), 2);
    QCOMPARE(host->dataModel().get(JsonPointer::parse(u"/secret")), QJsonValue(QStringLiteral("s3")));
}

void TransportTest::stoppedSessionCannotClearReplacement()
{
    MessageProcessor processor({sessionRpcCatalog()});
    LifetimeTransport transport;
    auto old = std::make_unique<TransportSession>(processor, transport);
    transport.feed(hello(false));
    old->stop();
    TransportSession next(processor, transport);
    transport.reopen();
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    QSignalSpy sent(&next, &TransportSession::outbound);
    transport.close();
    transport.reopen();
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    old.reset();
    QVERIFY(next.isReady());
    QVERIFY(transport.isConnected());
    QVERIFY(processor.model().surface(u"s"));
    const auto before = sent.size();
    transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}}));
    QCOMPARE(sent.size(), before + 1);
}

void TransportTest::sessionHandoffDuringCancellation()
{
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options);
    LifetimeTransport transport;
    auto old = std::make_unique<TransportSession>(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    std::unique_ptr<TransportSession> next;
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")),
        [&](RpcResult result) {
            QVERIFY(result.error);
            QCOMPARE(result.error->code, QStringLiteral("CANCELLED"));
            QVERIFY(!old->isReady());
            next = std::make_unique<TransportSession>(processor, transport);
            transport.feed(hello(false));
            auto fresh = sessionRpcCreate();
            auto body = fresh.value(QStringLiteral("createSurface")).toObject();
            body.insert(QStringLiteral("surfaceId"), QStringLiteral("new"));
            fresh.insert(QStringLiteral("createSurface"), body);
            transport.feed(message(fresh));
        });
    old->stop();
    old.reset();
    QVERIFY(next && next->isReady());
    QVERIFY(transport.isConnected());
    QVERIFY(!processor.model().surface(u"s"));
    QVERIFY(processor.model().surface(u"new"));
    QSignalSpy sent(next.get(), &TransportSession::outbound);
    transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}}));
    QCOMPARE(sent.size(), 1);
    QCOMPARE(clock.pending(), 0);
}

void TransportTest::sessionReadyReentrancy()
{
    for (const bool readyEdge : {false, true}) {
        for (const bool destroy : {false, true}) {
            MessageProcessor processor;
            LifetimeTransport transport;
            auto session = std::make_unique<TransportSession>(processor, transport);
            bool entered = false;
            connect(session.get(), &TransportSession::readyChanged, this, [&] {
                if (!session || session->isReady() != readyEdge || std::exchange(entered, true)) return;
                if (destroy) session.reset();
                else session->stop();
            });
            transport.feed(hello(false));
            if (!readyEdge) transport.close();
            QVERIFY(entered);
            QVERIFY(!transport.isConnected());
            if (destroy) QVERIFY(!session);
            else QVERIFY(!session->isReady());
        }
    }
}

void TransportTest::sessionReadyProperty()
{
    MessageProcessor processor;
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    const auto index = session.metaObject()->indexOfProperty("ready");
    QVERIFY(index >= 0);
    const auto property = session.metaObject()->property(index);
    QCOMPARE(property.metaType(), QMetaType::fromType<bool>());
    QVERIFY(property.hasNotifySignal());
    QSignalSpy changed(&session, property.notifySignal());
    QStringList order;
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (frame.value(QStringLiteral("type")) != QLatin1String("hello")) return;
        QVERIFY(!session.isReady());
        order.append(QStringLiteral("hello queued"));
    });
    connect(&session, &TransportSession::readyChanged, this, [&] {
        order.append(session.isReady() ? QStringLiteral("ready") : QStringLiteral("not ready"));
    });
    transport.feed(hello(false));
    QCOMPARE(order, QStringList({QStringLiteral("hello queued"), QStringLiteral("ready")}));
    QCOMPARE(session.property("ready").toBool(), true);
    QCOMPARE(changed.size(), 1);
    transport.close();
    QCOMPARE(session.property("ready").toBool(), false);
    QCOMPARE(changed.size(), 2);
    session.stop();
    QCOMPARE(changed.size(), 2);
}

void TransportTest::sessionContainsSendExceptions_data()
{
    QTest::addColumn<bool>("standard");
    QTest::addColumn<bool>("duringHello");
    QTest::addColumn<bool>("destroy");
    QTest::newRow("hello standard") << true << true << false;
    QTest::newRow("hello unknown") << false << true << false;
    QTest::newRow("outbound standard") << true << false << false;
    QTest::newRow("outbound unknown") << false << false << false;
    QTest::newRow("diagnostic destroys session") << true << true << true;
}

void TransportTest::sessionContainsSendExceptions()
{
    QFETCH(bool, standard);
    QFETCH(bool, duringHello);
    QFETCH(bool, destroy);
    class ThrowingTransport : public LifetimeTransport {
    public:
        bool standard = false;
        bool fail = true;
        bool send(const QJsonObject &) override {
            if (!fail) return active;
            if (standard) throw std::runtime_error("send failed");
            throw 7;
        }
    } transport;
    transport.standard = standard;
    MessageProcessor processor;
    auto session = std::make_unique<TransportSession>(processor, transport);
    QSignalSpy diagnostics(session.get(), &TransportSession::diagnostic);
    if (destroy) connect(session.get(), &TransportSession::diagnostic, this, [&] { session.reset(); });
    bool escaped = false;
    try {
        transport.fail = duringHello;
        transport.feed(hello(false));
        if (!duringHello) {
            QVERIFY(session->isReady());
            transport.fail = true;
            transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")}}));
        }
    } catch (...) {
        escaped = true;
    }
    QVERIFY(!escaped);
    QVERIFY(!diagnostics.isEmpty());
    if (destroy) QVERIFY(!session);
    else QVERIFY(!session->isReady());
    QVERIFY(!transport.isConnected());
}

void TransportTest::websocketInvalidReplacement()
{
#if A2UI_HAS_WEBSOCKETS
    WebSocketTransport server;
    WebSocketTransport client;
    QVERIFY(server.listen());
    const QUrl url(QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort()));
    QVERIFY(client.open(url));
    QTRY_VERIFY(client.isConnected() && server.isConnected());
    QSignalSpy disconnected(&client, &Transport::disconnected);
    QSignalSpy got(&server, &Transport::received);
    QVERIFY(!client.open(QUrl(QStringLiteral("https://invalid.example"))));
    QVERIFY(client.isConnected());
    QCOMPARE(disconnected.size(), 0);
    QVERIFY(!client.listen(server.serverPort()));
    QVERIFY(client.isConnected());
    QCOMPARE(disconnected.size(), 0);
    QVERIFY(client.send({}));
    QTRY_COMPARE(got.size(), 1);
#else
    QSKIP("QtWebSockets not configured");
#endif
}

void TransportTest::websocketReplacement_data()
{
    QTest::addColumn<bool>("listener");
    QTest::addColumn<bool>("destroy");
    QTest::newRow("open reentered") << false << false;
    QTest::newRow("listen reentered") << true << false;
    QTest::newRow("open destroyed") << false << true;
    QTest::newRow("listen destroyed") << true << true;
}

void TransportTest::websocketReplacement()
{
#if A2UI_HAS_WEBSOCKETS
    QFETCH(bool, listener);
    QFETCH(bool, destroy);
    bool entered = false;
    quint16 replacementPort = 0;
    WebSocketTransport server;
    QVERIFY(server.listen());
    const QUrl url(QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort()));
    auto client = std::make_unique<WebSocketTransport>();
    QVERIFY(client->open(url));
    QTRY_VERIFY(client->isConnected() && server.isConnected());
    connect(client.get(), &Transport::disconnected, this, [&] {
        if (std::exchange(entered, true)) return;
        if (destroy) {
            client.reset();
        } else {
            QVERIFY(client->listen());
            replacementPort = client->serverPort();
        }
    });
    const bool accepted = listener ? client->listen() : client->open(url);
    QVERIFY(entered);
    QVERIFY(!accepted);
    if (destroy) {
        QVERIFY(!client);
    } else {
        QCOMPARE(client->serverPort(), replacementPort);
        QVERIFY(replacementPort != 0);
        WebSocketTransport peer;
        QVERIFY(peer.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(replacementPort))));
        QTRY_VERIFY(peer.isConnected() && client->isConnected());
    }
#else
    QSKIP("QtWebSockets not configured");
#endif
}

void TransportTest::jsonlStartResult()
{
    Pipe pipe;
    JsonlTransport transport(&pipe, &pipe);
    QVERIFY((std::is_same_v<decltype(transport.start()), bool>));
    QSignalSpy connected(&transport, &Transport::connected);
    transport.start();
    transport.start();
    QCOMPARE(connected.size(), 1);
    JsonlTransport invalid(nullptr, nullptr);
    QSignalSpy diagnostic(&invalid, &Transport::diagnostic);
    invalid.start();
    QCOMPARE(diagnostic.size(), 1);
    QVERIFY(!invalid.isConnected());
}

void TransportTest::disconnectCompletionDestroysSession()
{
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options);
    LifetimeTransport transport;
    auto session = std::make_unique<TransportSession>(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    bool completed = false;
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")),
        [&](RpcResult result) {
            completed = true;
            QVERIFY(result.error.has_value());
            QCOMPARE(result.error->code, QStringLiteral("CANCELLED"));
            session.reset();
        });
    transport.close();
    QVERIFY(completed);
    QVERIFY(!session);
    QVERIFY(processor.model().surfaceIds().isEmpty());
    QCOMPARE(clock.pending(), 0);
}

void TransportTest::stopCompletionDestroysSession()
{
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options);
    LifetimeTransport transport;
    auto session = std::make_unique<TransportSession>(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")),
        [&](RpcResult) { session.reset(); });
    session->stop();
    QVERIFY(!session);
    QVERIFY(!transport.isConnected());
    QVERIFY(processor.model().surfaceIds().isEmpty());
    QCOMPARE(clock.pending(), 0);
}

void TransportTest::disconnectCompletionDestroysProcessor()
{
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    auto processor = std::make_unique<MessageProcessor>(QList<Catalog>{sessionRpcCatalog()}, options);
    LifetimeTransport transport;
    auto session = std::make_unique<TransportSession>(*processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    connect(session.get(), &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction")))
            transport.close();
    });
    auto handle = processor->callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")),
        [&](RpcResult) {
            session.reset();
            processor.reset();
        });
    QCoreApplication::processEvents();
    QVERIFY(!session);
    QVERIFY(!processor);
    QCOMPARE(clock.pending(), 0);
}

void TransportTest::deferredCleanupPreservesNextPeer_data()
{
    QTest::addColumn<bool>("replaceSession");
    QTest::newRow("retained session") << false;
    QTest::newRow("replacement session") << true;
}

void TransportTest::deferredCleanupPreservesNextPeer()
{
    QFETCH(bool, replaceSession);
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options);
    LifetimeTransport transport;
    auto session = std::make_unique<TransportSession>(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    connect(session.get(), &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction"))) return;
        transport.close();
        if (replaceSession) {
            session.reset();
            session = std::make_unique<TransportSession>(processor, transport);
        }
        transport.reopen();
        transport.feed(hello(false));
        auto fresh = sessionRpcCreate();
        auto body = fresh.value(QStringLiteral("createSurface")).toObject();
        body.insert(QStringLiteral("surfaceId"), QStringLiteral("nextPeer"));
        fresh.insert(QStringLiteral("createSurface"), body);
        transport.feed(message(fresh));
    });
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    QCoreApplication::processEvents();
    QVERIFY(processor.model().surface(u"nextPeer"));
    QVERIFY(!processor.model().surface(u"s"));
    QVERIFY(session->isReady());
    QCOMPARE(session->status(), QStringLiteral("Connected · A2UI 1.0"));
    QCOMPARE(clock.pending(), 0);
}

namespace {
class NestedLoopProbe : public QObject {
public:
    QEventLoop loop;
    int turns = 0, wakeups = 0;
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Timer || event->type() == QEvent::MetaCall) ++wakeups;
        return false;
    }
    bool event(QEvent *event) override {
        if (event->type() != QEvent::User) return QObject::event(event);
        if (++turns < 32) QCoreApplication::postEvent(this, new QEvent(QEvent::User));
        else loop.quit();
        return true;
    }
    void run() {
        QCoreApplication::instance()->installEventFilter(this);
        QCoreApplication::postEvent(this, new QEvent(QEvent::User));
        loop.exec();
        QCoreApplication::instance()->removeEventFilter(this);
    }
};
}
void TransportTest::nestedCleanupDoesNotPoll_data()
{
    QTest::addColumn<int>("destroy");
    QTest::newRow("retained") << 0;
    QTest::newRow("session destroyed") << 1;
    QTest::newRow("processor and session destroyed") << 2;
}
void TransportTest::nestedCleanupDoesNotPoll()
{
    QFETCH(int, destroy);
    QCoreApplication::processEvents();
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    auto processor = std::make_unique<MessageProcessor>(QList<Catalog>{sessionRpcCatalog()}, options);
    LifetimeTransport transport;
    auto session = std::make_unique<TransportSession>(*processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    QPointer<SurfaceModel> oldSurface(processor->model().surface(u"s"));
    NestedLoopProbe probe;
    bool entered = false;
    connect(session.get(), &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction"))) return;
        entered = true;
        transport.close();
        if (!destroy) {
            transport.reopen();
            transport.feed(hello(false));
            auto fresh = sessionRpcCreate();
            auto body = fresh.value(QStringLiteral("createSurface")).toObject();
            body.insert(QStringLiteral("surfaceId"), QStringLiteral("nextPeer"));
            fresh.insert(QStringLiteral("createSurface"), body);
            transport.feed(message(fresh));
        }
        if (destroy) session.reset();
        if (destroy == 2) processor.reset();
        probe.run();
        if (destroy != 2) QVERIFY(oldSurface); // Never synchronously cleaned in Core.
    });
    int completions = 0;
    auto handle = processor->callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")),
        [&](RpcResult result) {
            ++completions;
            QVERIFY(result.error);
            QCOMPARE(result.error->code, QStringLiteral("CANCELLED"));
        });
    QVERIFY(entered);
    QCOMPARE(probe.turns, 32);
    // Count event delivery, independently of modal-loop duration or CPU speed.
    QCOMPARE(probe.wakeups, 0);
    QCOMPARE(completions, 1);
    QCoreApplication::processEvents();
    if (!destroy) {
        QVERIFY(!processor->model().surface(u"s"));
        QVERIFY(processor->model().surface(u"nextPeer"));
        QVERIFY(session->isReady());
    } else if (processor) QVERIFY(processor->model().surfaceIds().isEmpty());
    QCOMPARE(clock.pending(), 0);
}

void TransportTest::deferredFramesStayOrdered()
{
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options);
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    QStringList order;
    connect(&session, &TransportSession::inbound, this, [&](QJsonObject frame) {
        if (frame.contains(QStringLiteral("createSurface"))) order.append(QStringLiteral("create"));
        else if (frame.contains(QStringLiteral("updateDataModel"))) order.append(QStringLiteral("update"));
    });
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction"))) return;
        transport.close(); transport.reopen();
        transport.feed(hello(false));
        transport.feed(message(sessionRpcCreate()));
    });
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    QVERIFY(order.isEmpty());
    // This arrives after Core unwinds, before posted cleanup or frame delivery.
    transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")},
        {QStringLiteral("updateDataModel"), QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")},
            {QStringLiteral("path"), QStringLiteral("/value")}, {QStringLiteral("value"), 42}}}}));
    QCoreApplication::processEvents();
    QCOMPARE(order, (QStringList{QStringLiteral("create"), QStringLiteral("update")}));
    QVERIFY(session.isReady());
    auto *surface = processor.model().surface(u"s");
    QVERIFY(surface);
    QCOMPARE(surface->dataModel().get(JsonPointer::parse(u"/value")), QJsonValue(42));
}

void TransportTest::frameDuringDeferredDeliveryWaits()
{
    MessageProcessor processor({sessionRpcCatalog()});
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    const auto write = [](int value) {
        return message({{QStringLiteral("version"), QStringLiteral("1.0")},
            {QStringLiteral("updateDataModel"), QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")},
                {QStringLiteral("path"), QStringLiteral("/value")}, {QStringLiteral("value"), value}}}});
    };
    QList<int> order;
    connect(&session, &TransportSession::inbound, this, [&](QJsonObject frame) {
        // A nested event loop may deliver a later frame while the queue drains.
        if (frame.contains(QStringLiteral("createSurface"))) transport.feed(write(2));
        else order.append(frame.value(QStringLiteral("updateDataModel")).toObject().value(QStringLiteral("value")).toInt());
    });
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction"))) return;
        transport.close();
        transport.reopen();
        transport.feed(hello(false));
        transport.feed(message(sessionRpcCreate()));
        transport.feed(write(1));
    });
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    QCoreApplication::processEvents();
    QCOMPARE(order, (QList<int>{1, 2}));
}


void TransportTest::singleDeferredCreateStaysOrdered()
{
    MessageProcessor processor({sessionRpcCatalog()});
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    bool entered = false;
    connect(&session, &TransportSession::inbound, this, [&](QJsonObject frame) {
        if (!frame.contains(QStringLiteral("createSurface"))) return;
        entered = true;
        transport.feed(message({{QStringLiteral("version"), QStringLiteral("1.0")},
            {QStringLiteral("updateDataModel"), QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")},
                {QStringLiteral("path"), QStringLiteral("/value")}, {QStringLiteral("value"), 42}}}}));
        NestedLoopProbe probe;
        probe.run();
    });
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction"))) return;
        transport.close(); transport.reopen();
        transport.feed(hello(false));
        transport.feed(message(sessionRpcCreate()));
    });
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    QTRY_VERIFY(entered);
    QTRY_VERIFY(processor.model().surface(u"s"));
    QTRY_COMPARE(processor.model().surface(u"s")->dataModel().get(JsonPointer::parse(u"/value")), QJsonValue(42));
}

void TransportTest::receiveWaitsForCleanupCompletion()
{
    MessageProcessor processor({sessionRpcCatalog()});
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    auto second = sessionRpcCreate();
    auto body = second.value(QStringLiteral("createSurface")).toObject();
    body.insert(QStringLiteral("surfaceId"), QStringLiteral("second"));
    second.insert(QStringLiteral("createSurface"), body);
    transport.feed(message(second));
    int duringCleanup = 0;
    bool removing = false;
    connect(&session, &TransportSession::inbound, this, [&](QJsonObject) { if (removing) ++duringCleanup; });
    connect(&processor.model(), &SurfaceGroupModel::surfaceRemoved, this, [&](const QString &) {
        removing = true;
        NestedLoopProbe probe;
        probe.run();
        QVERIFY(!session.isReady());
        QVERIFY(probe.wakeups <= 1); // One parked wakeup is allowed, repeated polling is not.
        removing = false;
    });
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction"))) return;
        transport.close(); transport.reopen();
        transport.feed(hello(false));
        transport.feed(message(sessionRpcCreate()));
    });
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    QTRY_VERIFY(session.isReady());
    QCOMPARE(duringCleanup, 0);
    QVERIFY(processor.model().surface(u"s"));
    QVERIFY(!processor.model().surface(u"second"));
    disconnect(&processor.model(), nullptr, this, nullptr);
}

void TransportTest::deferredFramesAreBounded_data()
{
    QTest::addColumn<bool>("frameLimit");
    QTest::newRow("pending bytes") << false;
    QTest::newRow("frame bytes") << true;
}
void TransportTest::deferredFramesAreBounded()
{
    QFETCH(bool, frameLimit);
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options);
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    QSignalSpy diagnostics(&session, &TransportSession::diagnostic);
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction"))) return;
        transport.close(); transport.reopen();
        const auto bytes = QJsonDocument(hello(false)).toJson(QJsonDocument::Compact).size();
        transport.limits.maxPendingBytes = bytes;
        if (frameLimit) transport.limits.maxFrameBytes = bytes - 1;
        transport.feed(hello(false));
        if (!frameLimit) transport.feed(hello(false));
    });
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    QCOMPARE(diagnostics.size(), 1);
    QCOMPARE(diagnostics.first().first().toString(), QStringLiteral("Session input queue limit exceeded"));
    QVERIFY(!transport.isConnected());
    QCoreApplication::processEvents();
    QVERIFY(!session.isReady());
    QVERIFY(processor.model().surfaceIds().isEmpty());
}

void TransportTest::deferredFramesDropOnEpochChange()
{
    MessageProcessor processor({sessionRpcCatalog()});
    LifetimeTransport transport;
    TransportSession session(processor, transport);
    transport.feed(hello(false));
    transport.feed(message(sessionRpcCreate()));
    connect(&session, &TransportSession::outbound, this, [&](QJsonObject frame) {
        if (!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction"))) return;
        transport.close(); transport.reopen();
        transport.feed(hello(false));
        transport.feed(message(sessionRpcCreate()));
        transport.close(); transport.reopen(); // Supersedes both queued frames.
    });
    auto handle = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    QCoreApplication::processEvents();
    QVERIFY(!session.isReady());
    QVERIFY(processor.model().surfaceIds().isEmpty());
    transport.feed(hello(false));
    QVERIFY(session.isReady());
}

void TransportTest::sessionRpcSendDataModelMetadata()
{
    Pipe pipe;
    JsonlTransport transport(&pipe, &pipe);
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({sessionRpcCatalog()}, options);
    TransportSession session(processor, transport);
    QSignalSpy sent(&session, &TransportSession::outbound);
    transport.start();
    pipe.feed(line(hello(false)));
    auto creation = sessionRpcCreate();
    auto body = creation.value(QStringLiteral("createSurface")).toObject();
    body.insert(QStringLiteral("sendDataModel"), true);
    creation.insert(QStringLiteral("createSurface"), body);
    pipe.feed(line(message(creation)));
    QVERIFY(session.isReady());
    auto *surface = processor.model().surface(u"s");
    QVERIFY(surface);
    surface->dataModel().set(JsonPointer::parse(u"/local"), 21);
    auto pending = processor.callAgentFunction(QStringLiteral("s"), sessionRpcCall(QStringLiteral("lookup")), [](RpcResult) {});
    QCOMPARE(sent.size(), 2);
    const auto outboundCall = sent.last().first().toJsonObject();
    QVERIFY(outboundCall.value(QStringLiteral("message")).toObject().contains(QStringLiteral("callAgentFunction")));
    const QJsonObject firstModel{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("surfaces"), QJsonObject{
        {QStringLiteral("s"), QJsonObject{{QStringLiteral("local"), 21}}}}}};
    QCOMPARE(outboundCall.value(QStringLiteral("metadata")).toObject()
        .value(QStringLiteral("a2uiRendererDataModel")), QJsonValue(firstModel));
    surface->dataModel().set(JsonPointer::parse(u"/local"), 42);
    auto request = sessionRpcCall(QStringLiteral("echo"));
    request.insert(QStringLiteral("args"), QJsonObject{{QStringLiteral("value"),
        QJsonObject{{QStringLiteral("@path"), QStringLiteral("/local")}}}});
    pipe.feed(line(message({{QStringLiteral("version"), QStringLiteral("1.0")},
        {QStringLiteral("callRendererFunction"), QJsonObject{
            {QStringLiteral("functionCallId"), QStringLiteral("metadata-response")},
            {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("callFunction"), request}}}})));
    QCOMPARE(sent.size(), 3);
    const auto outboundResponse = sent.last().first().toJsonObject();
    const auto response = outboundResponse.value(QStringLiteral("message")).toObject();
    validateOutbound(response);
    QCOMPARE(response.value(QStringLiteral("rendererFunctionResponse")).toObject().value(QStringLiteral("value")), QJsonValue(42));
    const QJsonObject secondModel{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("surfaces"), QJsonObject{
        {QStringLiteral("s"), QJsonObject{{QStringLiteral("local"), 42}}}}}};
    QCOMPARE(outboundResponse.value(QStringLiteral("metadata")).toObject()
        .value(QStringLiteral("a2uiRendererDataModel")), QJsonValue(secondModel));
    int rpcFrames = 0;
    for (const auto &bytes : pipe.output.split('\n')) {
        if (bytes.isEmpty()) continue;
        const auto frame = QJsonDocument::fromJson(bytes).object();
        const auto payload = frame.value(QStringLiteral("message")).toObject();
        if (!payload.contains(QStringLiteral("callAgentFunction"))
            && !payload.contains(QStringLiteral("rendererFunctionResponse"))) continue;
        validateOutbound(payload);
        QCOMPARE(frame.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("a2uiRendererDataModel")),
            QJsonValue(payload.contains(QStringLiteral("callAgentFunction")) ? firstModel : secondModel));
        ++rpcFrames;
    }
    QCOMPARE(rpcFrames, 2);
    session.stop();
    QCOMPARE(processor.rpc().pendingCallCount(), 0);
    QCOMPARE(clock.pending(), 0);
}

void TransportTest::incomingOwnershipSurvivesListenerChange_data()
{
    QTest::addColumn<bool>("clear");
    QTest::newRow("replacement") << false;
    QTest::newRow("cleared") << true;
}
void TransportTest::incomingOwnershipSurvivesListenerChange()
{
    QFETCH(bool, clear);
    MessageProcessor processor({sessionRpcCatalog()});
    processor.processMessages(sessionRpcCreate());
    const QPointer<SurfaceModel> host(processor.model().surface(u"s"));
    LifetimeTransport transport; TransportSession session(processor, transport);
    transport.feed(hello(false)); QVERIFY(session.isReady());
    QJsonObject answer;
    if (clear) processor.setOutboundListener({});
    else processor.setOutboundListener([&](QJsonObject value) { answer = value; });
    transport.feed(message(QJsonDocument::fromJson(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/local","value":"agent"}})").object()));
    QCOMPARE(processor.model().surface(u"s"), host.data());
    QCOMPARE(host->dataModel().get(JsonPointer::parse(u"/local")), QJsonValue(11));
    if (!clear) QVERIFY(answer.contains(QStringLiteral("error")));
    session.stop(); QCoreApplication::processEvents();
    QCOMPARE(processor.model().surface(u"s"), host.data());
}

QTEST_GUILESS_MAIN(TransportTest)
#include "tst_transport.moc"
