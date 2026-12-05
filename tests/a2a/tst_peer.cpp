// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/peerlifetime.h>
#include <core/processing/processoraccess.h>
#include <transport/transportsession.h>
#include <QTimer>
#include <QtTest>
#include "../unit/rpc_clock.h"

using namespace a2ui;
using namespace a2ui::detail;
static QJsonObject create()
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("createSurface"),
        QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("catalogId"), QStringLiteral("basic")}}}};
}
static QJsonObject call()
{
    return {{QStringLiteral("@call"), QStringLiteral("lookup")}, {QStringLiteral("catalogId"), QStringLiteral("basic")}};
}
class Endpoint : public transport::Transport {
public:
    bool send(const QJsonObject &) override { return true; }
    void close() override {}
    bool isConnected() const override { return false; }
    qint64 pendingBytes() const override { return 0; }
};
// A separate binding uses the same ownership helper without TransportSession.
class OtherSession : public QObject {
public:
    explicit OtherSession(MessageProcessor &processor) : peer(std::make_shared<PeerLifetime>(processor, *this)) {
        peer->installListener([](QJsonObject) {});
    }
    ~OtherSession() override { peer->revoke(true); }
    std::shared_ptr<PeerLifetime> peer;
};
class PeerTest : public QObject {
    Q_OBJECT
private slots:
    void ticketExpiryAndReuse();
    void ticketPeerAndDestruction();
    void crossTypeOwnership();
    void cleanupIdentityAndDepth();
    void incomingOwnership();
};
void PeerTest::incomingOwnership()
{
    MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
    processor.processMessages(create());
    const QPointer<SurfaceModel> host(processor.model().surface(u"s"));
    QObject endpoint;
    auto peer = std::make_shared<PeerLifetime>(processor, endpoint);
    QJsonArray errors;
    peer->installListener([&](QJsonObject value) { errors.append(value); });
    for (const auto &operation : {QStringLiteral("updateDataModel"), QStringLiteral("updateComponents"), QStringLiteral("deleteSurface")}) {
        QJsonObject body{{QStringLiteral("surfaceId"), QStringLiteral("s")}};
        if (operation == QLatin1String("updateDataModel")) body.insert(QStringLiteral("value"), QJsonObject{{QStringLiteral("x"), 1}});
        if (operation == QLatin1String("updateComponents")) body.insert(QStringLiteral("components"), QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), QStringLiteral("agent")}}});
        const auto bytes = QJsonDocument(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {operation, body}}).toJson();
        QVERIFY_THROWS_EXCEPTION(A2uiIntegrityError, ProcessorAccess::processPeerBytes(processor, bytes));
        QCOMPARE(processor.model().surface(u"s"), host.data());
        QVERIFY(!host->isDisposed());
        QCOMPARE(host->dataModel().jsonSnapshot(), QJsonValue(QJsonObject{}));
    }
    QCOMPARE(errors.size(), 3);
    peer->revoke(true);
}
void PeerTest::ticketExpiryAndReuse()
{
    rpc_test::Clock clock; ProcessorOptions options; options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))}, options);
    processor.processMessages(create());
    InvocationTicket captured;
    processor.setOutboundListener([&](QJsonObject envelope) {
        const auto id = envelope.value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("functionCallId")).toString();
        captured = ProcessorAccess::invocationTicket(processor, id);
        QVERIFY(ProcessorAccess::isCurrent(processor, captured));
    });
    CallOptions explicitId; explicitId.functionCallId = QStringLiteral("same"); explicitId.timeout = std::chrono::milliseconds(10);
    auto first = processor.callAgentFunction(QStringLiteral("s"), call(), [](RpcResult) {}, explicitId);
    const auto old = captured; QVERIFY(ProcessorAccess::isCurrent(processor, old));
    clock.advance(10); QVERIFY(!ProcessorAccess::isCurrent(processor, old));
    auto second = processor.callAgentFunction(QStringLiteral("s"), call(), [](RpcResult) {}, explicitId);
    QVERIFY(ProcessorAccess::isCurrent(processor, captured)); QVERIFY(!ProcessorAccess::isCurrent(processor, old));
    first.reset(); QVERIFY(ProcessorAccess::isCurrent(processor, captured));
    second.reset(); QVERIFY(!ProcessorAccess::isCurrent(processor, captured));
    auto third = processor.callAgentFunction(QStringLiteral("s"), call(), [](RpcResult) {}, explicitId);
    QVERIFY(ProcessorAccess::isCurrent(processor, captured));
    processor.processMessages(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("agentFunctionResponse"),
        QJsonObject{{QStringLiteral("functionCallId"), QStringLiteral("same")}, {QStringLiteral("value"), QJsonValue::Null}}}});
    QVERIFY(!ProcessorAccess::isCurrent(processor, captured));
}
void PeerTest::ticketPeerAndDestruction()
{
    auto processor = std::make_unique<MessageProcessor>(QList<Catalog>{Catalog::basic(QStringLiteral("basic"))});
    processor->processMessages(create()); processor->setOutboundListener([](QJsonObject) {});
    auto handle = processor->callAgentFunction(QStringLiteral("s"), call(), [](RpcResult) {}, {{}, QStringLiteral("same")});
    auto ticket = ProcessorAccess::invocationTicket(*processor, u"same"); QVERIFY(ProcessorAccess::isCurrent(*processor, ticket));
    MessageProcessor other; QVERIFY(!ProcessorAccess::isCurrent(other, ticket));
    processor->cancelAgentCalls(); QVERIFY(!ProcessorAccess::isCurrent(*processor, ticket));
    auto next = processor->callAgentFunction(QStringLiteral("s"), call(), [](RpcResult) {}, {{}, QStringLiteral("same")});
    ticket = ProcessorAccess::invocationTicket(*processor, u"same"); QVERIFY(ProcessorAccess::isCurrent(*processor, ticket));
    processor->setOutboundListener([](QJsonObject) {}); QVERIFY(!ProcessorAccess::isCurrent(*processor, ticket));
    processor.reset(); QVERIFY(!ProcessorAccess::isCurrent(other, ticket)); handle.reset(); next.reset();
}
void PeerTest::crossTypeOwnership()
{
    MessageProcessor processor; Endpoint endpoint;
    {
        transport::TransportSession first(processor, endpoint);
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, OtherSession second(processor));
        // Exclusive binding ownership also survives an application listener change.
        processor.setOutboundListener({});
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, OtherSession second(processor));
    }
    {
        OtherSession first(processor);
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, transport::TransportSession second(processor, endpoint));
        processor.setOutboundListener({});
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, transport::TransportSession second(processor, endpoint));
    }
    transport::TransportSession replacement(processor, endpoint);
}
void PeerTest::cleanupIdentityAndDepth()
{
    MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))});
    auto owner = std::make_unique<OtherSession>(processor);
    processor.processMessages(create());
    const auto peer = owner->peer; ++peer->callbacks->depth;
    const auto cleanup = peer->prepareCleanup(); bool completed = false;
    cleanup->completed = [&] { completed = true; }; cleanup->schedule();
    owner.reset();
    QCoreApplication::processEvents(); QVERIFY(!completed);
    processor.model().deleteSurface(u"s"); processor.processMessages(create());
    const QPointer<SurfaceModel> replacement(processor.model().surface(u"s"));
    peer->callbacks->leave();
    QTRY_VERIFY(completed); QCOMPARE(processor.model().surface(u"s"), replacement.data());
}
QTEST_GUILESS_MAIN(PeerTest)
#include "tst_peer.moc"
