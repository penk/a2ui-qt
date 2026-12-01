// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include <core/processing/messageprocessor.h>
#include <core/datamodel/datacontext.h>
#include <QAbstractEventDispatcher>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <QtTest>
#include <thread>

using namespace a2ui;

static QJsonObject envelope(QString kind, QJsonObject body)
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {kind, body}};
}
static QJsonObject call(QString name, QJsonObject args = {})
{
    return {{QStringLiteral("@call"), name}, {QStringLiteral("args"), args}};
}
static QJsonObject create()
{
    return envelope(QStringLiteral("createSurface"), {
        {QStringLiteral("surfaceId"), QStringLiteral("s")},
        {QStringLiteral("catalogId"), QStringLiteral("basic")}});
}
#include "rpc_helpers.h"

class RpcLifetimeTest : public QObject {
    Q_OBJECT
private slots:
    void deletingSurfaceWithdrawsRoutingBeforeCompletion();
    void deletionCompletionDestroysProcessor();
    void surfaceCancellationDestroysOwner();
    void subscriptionSnapshotDestroysOwner();
    void schedulerCancellationDestroysProcessor();
    void handleReplacementCancellationDestroysOwner();
    void peerLossRevokesEveryEnvelope();
    void peerChangeStopsInboundBatch();
    void peerLossDuringInboundFunction();
    void nestedListenerChangeWins();
    void receivedReplyBeatsLaterTimeout();
    void peerLossStillCancelsReceivedReply();
    void inlineContinuationPreservesSuccessor();
    void throwingContinuationUsesDispatcher();
    void unavailableDispatchFailsExplicitly();
    void disposalAtYieldCompletesCancellation();
    void terminalRetryIsBounded_data();
    void terminalRetryIsBounded();
    void actionPeerChangeBeforePublication_data();
    void actionPeerChangeBeforePublication();
    void actionStartedInCancellationUsesCurrentPeer();
    void longDefaultDeadlineRearms();
    void opaqueJsonIsPreserved();
    void genuinePointersAreValidated();
    void barePointersUseSchemaOnlyWhenMalformed();
    void opaqueSafetyLimitsRemain();
    void malformedArgumentBindingAnswersItsCall();
    void invalidOuterFunctionNameMustBeInvalidCall();
};

void RpcLifetimeTest::deletingSurfaceWithdrawsRoutingBeforeCompletion()
{
    RpcFixture f;
    std::optional<RpcResult> following;
    RpcHandle followingHandle;
    auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("first")), [&](RpcResult) {
        followingHandle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("following")),
            [&](RpcResult value) { following = std::move(value); });
    });
    f.remove();
    QCOMPARE(f.calls.size(), 1);
    QVERIFY(following && following->error);
    QCOMPARE(following->error->code, QStringLiteral("CANCELLED"));
}

void RpcLifetimeTest::deletionCompletionDestroysProcessor()
{
    RpcFixture f;
    bool completed = false;
    auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("first")), [&](RpcResult result) {
        completed = true;
        QVERIFY(result.error.has_value());
        QCOMPARE(result.error->code, QStringLiteral("CANCELLED"));
        f.processor.reset();
    });
    f.remove();
    QVERIFY(completed);
    QVERIFY(!f.processor);
    QCOMPARE(f.clock.pending(), 0);
}

void RpcLifetimeTest::surfaceCancellationDestroysOwner()
{
    auto catalog = std::make_shared<const Catalog>(Catalog::basic(QStringLiteral("basic")));
    auto surface = std::make_unique<SurfaceModel>(QStringLiteral("s"),
        QMap<QString, std::shared_ptr<const Catalog>>{{QStringLiteral("basic"), catalog}}, QStringLiteral("basic"));
    detail::SurfaceAccess::setAgentFunctionCaller(*surface, [&](QJsonObject, RpcCompletion) {
        return RpcHandle([&] { surface.reset(); });
    });
    auto binding = DataContext(surface->dataModel(), {}, *surface).subscribeDynamicValue(
        call(QStringLiteral("remote")), {EvaluationUse::Binding}, [](const Evaluation &) {});
    auto lifetime = detail::SurfaceAccess::lifetime(*surface).lock();
    surface->dispose();
    QVERIFY(!surface);
    QVERIFY(!lifetime->owner);
    QCOMPARE(lifetime->evaluatedTextBytes, 0);
}

void RpcLifetimeTest::subscriptionSnapshotDestroysOwner()
{
    auto surface = std::make_unique<SurfaceModel>(QStringLiteral("standalone"),
        QMap<QString, std::shared_ptr<const Catalog>>{});
    auto observer = std::make_shared<SurfaceLifetime::ResolverObserver>();
    observer->snapshot = [&] {
        surface.reset();
        SubscriptionStats stats;
        stats.quickBridges = 1;
        return stats;
    };
    detail::SurfaceAccess::lifetime(*surface).lock()->resolverObservers.push_back(observer);
    const auto stats = surface->subscriptionStats();
    QVERIFY(!surface);
    QCOMPARE(stats.quickBridges, 1);
}

// A renderer-response chain creates delivery waves without recursive host calls.
static Catalog chainCatalog()
{
    return rpcCatalog({{QStringLiteral("read"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
        return QJsonValue(1);
    }}}, {}, {{QStringLiteral("read"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}});
}
static void chainReply(MessageProcessor &processor)
{
    processor.processMessages(rpcInbound(QStringLiteral("read")));
}

void RpcLifetimeTest::schedulerCancellationDestroysProcessor()
{
    rpc_test::Clock clock;
    std::unique_ptr<MessageProcessor> processor;
    bool disposing = false;
    bool hookSawDisposed = false;
    ProcessorOptions options;
    options.rpcScheduler = [&](std::chrono::milliseconds delay, std::function<void()> callback) {
        if (delay.count() != 0)
            return clock.scheduler()(delay, std::move(callback));
        return RpcHandle([&] {
            if (!disposing)
                return;
            RpcHandle rejected = processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("late")),
                [&](RpcResult result) { hookSawDisposed = result.error && result.error->code == QLatin1String("DISPOSED"); });
            processor.reset();
        });
    };
    processor = std::make_unique<MessageProcessor>(QList<Catalog>{chainCatalog()}, options);
    int sends = 0;
    processor->setOutboundListener([&](QJsonObject) {
        if (++sends <= limits::DrainWaves)
            chainReply(*processor);
    });
    chainReply(*processor);
    QCOMPARE(sends, limits::DrainWaves);
    disposing = true;
    processor->dispose();
    QVERIFY(!processor);
    QVERIFY(hookSawDisposed);
}

void RpcLifetimeTest::handleReplacementCancellationDestroysOwner()
{
    struct Owner { RpcHandle handle; };
    auto owner = std::make_unique<Owner>();
    owner->handle = RpcHandle([&] { owner.reset(); });
    int replacementCancelled = 0;
    RpcHandle replacement([&] { ++replacementCancelled; });
    owner->handle = std::move(replacement);
    QVERIFY(!owner);
    QCOMPARE(replacementCancelled, 1);
}

void RpcLifetimeTest::peerLossRevokesEveryEnvelope()
{
    RpcFixture f(chainCatalog());
    bool newPeer = false;
    QJsonArray leaked;
    f.processor->setOutboundListener([&](QJsonObject message) {
        if (newPeer) {
            leaked.append(message);
            return;
        }
        if (!message.contains(QStringLiteral("callAgentFunction")))
            return;
        chainReply(*f.processor);
        detail::SurfaceAccess::actions(*f.surface()).publish({{QStringLiteral("name"), QStringLiteral("event")},
            {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("sourceComponentId"), QStringLiteral("root")},
            {QStringLiteral("timestamp"), QStringLiteral("2026-12-01T00:00:00Z")}, {QStringLiteral("context"), QJsonObject{}}});
        f.processor->cancelAgentCalls();
        newPeer = true;
    });
    auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), [](RpcResult) {});
    QCOMPARE(leaked.size(), 0);
    chainReply(*f.processor);
    QCOMPARE(leaked.size(), 1);
}

void RpcLifetimeTest::peerChangeStopsInboundBatch()
{
    for (bool replace : {false, true}) {
        RpcFixture f(chainCatalog());
        int responses = 0;
        f.processor->setOutboundListener([&](QJsonObject) {
            ++responses;
            if (replace)
                f.processor->setOutboundListener([&](QJsonObject) { ++responses; });
            else
                f.processor->cancelAgentCalls();
        });
        f.processor->processMessages(QJsonArray{rpcInbound(QStringLiteral("read")), rpcInbound(QStringLiteral("read"))});
        QCOMPARE(responses, 1);
    }
}

void RpcLifetimeTest::peerLossDuringInboundFunction()
{
    MessageProcessor *processor = nullptr;
    bool revoke = true;
    RpcFixture f(rpcCatalog({{QStringLiteral("read"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
        if (std::exchange(revoke, false)) processor->cancelAgentCalls();
        return QJsonValue(QStringLiteral("old peer result"));
    }}}, {}, {{QStringLiteral("read"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
    processor = f.processor.get();
    chainReply(*processor);
    QCOMPARE(f.responses.size(), 0);
    chainReply(*processor);
    QCOMPARE(f.responses.size(), 1);
}

void RpcLifetimeTest::nestedListenerChangeWins()
{
    RpcFixture f;
    RpcHandle intermediate;
    std::optional<RpcResult> result;
    int sends = 0;
    auto first = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("first")), [&](RpcResult) {
        f.processor->setOutboundListener([&](QJsonObject) { ++sends; });
        intermediate = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("intermediate")),
            [&](RpcResult value) { result = std::move(value); });
    });
    f.processor->setOutboundListener([](QJsonObject) {});
    auto fresh = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("fresh")), [](RpcResult) {});
    QCOMPARE(sends, 2);
    f.processor->cancelAgentCalls();
    QVERIFY(result && result->error);
    QCOMPARE(result->error->code, QStringLiteral("CANCELLED"));
}

void RpcLifetimeTest::receivedReplyBeatsLaterTimeout()
{
    RpcFixture f;
    std::optional<RpcResult> result;
    f.processor->setOutboundListener([&](QJsonObject message) {
        f.record(message);
        f.answer(0, 7);
        f.clock.advance(30000);
    });
    auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")),
        [&](RpcResult value) { result = std::move(value); });
    QVERIFY(result);
    QVERIFY(!result->error);
    QCOMPARE(result->value, QJsonValue(7));
}

void RpcLifetimeTest::peerLossStillCancelsReceivedReply()
{
    RpcFixture f;
    std::optional<RpcResult> result;
    f.processor->setOutboundListener([&](QJsonObject message) {
        f.record(message);
        f.answer(0, 7);
        f.processor->cancelAgentCalls();
    });
    auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")),
        [&](RpcResult value) { result = std::move(value); });
    QVERIFY(result && result->error);
    QCOMPARE(result->error->code, QStringLiteral("CANCELLED"));
}

void RpcLifetimeTest::inlineContinuationPreservesSuccessor()
{
    rpc_test::Clock clock;
    ProcessorOptions options;
    int continuations = 0;
    options.rpcScheduler = [&](std::chrono::milliseconds delay, std::function<void()> callback) {
        if (++continuations == 1) {
            callback();
            return RpcHandle{};
        }
        return clock.scheduler()(delay, std::move(callback));
    };
    MessageProcessor processor({chainCatalog()}, options);
    int sends = 0;
    constexpr int target = 3 * limits::DrainWaves + 1;
    processor.setOutboundListener([&](QJsonObject) {
        if (++sends < target)
            chainReply(processor);
    });
    chainReply(processor);
    for (int i = 0; i < 5; ++i)
        clock.advance(0);
    QCOMPARE(sends, target);
    QCOMPARE(clock.pending(), 0);
}

void RpcLifetimeTest::throwingContinuationUsesDispatcher()
{
    ProcessorOptions options;
    options.rpcScheduler = [](std::chrono::milliseconds, std::function<void()>) -> RpcHandle {
        throw std::runtime_error("scheduler unavailable");
    };
    MessageProcessor processor({chainCatalog()}, options);
    int sends = 0;
    constexpr int target = limits::DrainWaves + 1;
    processor.setOutboundListener([&](QJsonObject) {
        if (++sends < target)
            chainReply(processor);
    });
    chainReply(processor);
    QTRY_COMPARE(sends, target);
}

void RpcLifetimeTest::unavailableDispatchFailsExplicitly()
{
    bool raised = false;
    bool cancelled = true;
    bool disposed = false;
    QSet<QString> cancelledIds;
    int cancellations = 0;
    constexpr int accepted = 5;
    std::thread worker([&] {
        ProcessorOptions options;
        options.rpcScheduler = [](std::chrono::milliseconds delay, std::function<void()>) -> RpcHandle {
            if (delay.count() == 0) throw A2uiStateError(QStringLiteral("No scheduler"));
            return {};
        };
        MessageProcessor processor({chainCatalog()}, options);
        processor.processMessages(create());
        int sends = 0;
        processor.setOutboundListener([&](QJsonObject message) {
            if (!message.contains(QStringLiteral("callAgentFunction")) && ++sends < limits::DrainWaves + 1)
                chainReply(processor);
        });
        std::vector<RpcHandle> pending;
        for (int i = 0; i < accepted; ++i)
            pending.push_back(processor.callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")),
                [&](RpcResult result) {
                    ++cancellations;
                    cancelled &= result.error && result.error->code == QLatin1String("CANCELLED")
                        && !cancelledIds.contains(result.functionCallId);
                    cancelledIds.insert(result.functionCallId);
                }));
        try {
            chainReply(processor);
        } catch (const A2uiStateError &) {
            raised = true;
        }
        auto rejected = processor.callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")),
            [&](RpcResult result) {
                disposed = result.error && result.error->code == QLatin1String("DISPOSED");
            });
    });
    worker.join();
    QVERIFY(raised);
    QVERIFY(cancelled);
    QCOMPARE(cancellations, accepted);
    QCOMPARE(cancelledIds.size(), accepted);
    QVERIFY(disposed);
}

void RpcLifetimeTest::disposalAtYieldCompletesCancellation()
{
    rpc_test::Clock clock;
    ProcessorOptions options;
    options.rpcScheduler = clock.scheduler();
    auto processor = std::make_unique<MessageProcessor>(QList<Catalog>{chainCatalog()}, options);
    processor->processMessages(create());
    int completions = 0;
    int sends = 0;
    RpcHandle pending;
    processor->setOutboundListener([&](QJsonObject message) {
        if (message.contains(QStringLiteral("callAgentFunction")))
            return;
        if (++sends < limits::DrainWaves)
            chainReply(*processor);
        else
            processor.reset();
    });
    pending = processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")),
        [&](RpcResult result) {
            ++completions;
            QVERIFY(result.error.has_value());
            QCOMPARE(result.error->code, QStringLiteral("CANCELLED"));
        });
    chainReply(*processor);
    clock.advance(0);
    QVERIFY(!processor);
    QCOMPARE(completions, 1);
    QCOMPARE(clock.pending(), 0);
}

void RpcLifetimeTest::terminalRetryIsBounded_data()
{
    QTest::addColumn<bool>("destroyProcessor");
    QTest::newRow("dispose") << false;
    QTest::newRow("processor destruction") << true;
}

void RpcLifetimeTest::terminalRetryIsBounded()
{
    QFETCH(bool, destroyProcessor);
    RpcFixture f;
    auto *rpc = &f.processor->rpc();
    constexpr int accepted = 5;
    QSet<QString> completed;
    int retries = 0;
    std::function<void(RpcResult)> retry;
    retry = [&](RpcResult result) {
        QVERIFY(result.error);
        QCOMPARE(result.error->code, QStringLiteral("DISPOSED"));
        ++retries;
        (void)rpc->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("retry")), retry);
    };
    std::vector<RpcHandle> handles;
    for (int i = 0; i < accepted; ++i) {
        handles.push_back(f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")),
            [&](RpcResult result) {
                QVERIFY(!completed.contains(result.functionCallId));
                completed.insert(result.functionCallId);
                QVERIFY(result.error);
                QCOMPARE(result.error->code, QStringLiteral("CANCELLED"));
                if (completed.size() == 1)
                    (void)rpc->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("retry")), retry);
            }));
    }
    QCOMPARE(f.processor->rpc().pendingCallCount(), accepted);
    QTest::failOnWarning();
    QTest::ignoreMessage(QtWarningMsg, "A2UI RPC terminal drain wave limit exceeded; disposed retries stopped");
    if (destroyProcessor) f.processor.reset();
    else f.processor->dispose();
    QCOMPARE(completed.size(), accepted);
    QCOMPARE(retries, limits::DrainWaves - 1);
    QCOMPARE(f.clock.pending(), 0);
    if (f.processor) {
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
        QCOMPARE(f.processor->rpc().pendingRequestBytes(), 0);
    }
    QCoreApplication::processEvents();
    QCOMPARE(completed.size(), accepted);
    QCOMPARE(retries, limits::DrainWaves - 1);
}

void RpcLifetimeTest::actionPeerChangeBeforePublication_data()
{
    QTest::addColumn<QString>("where");
    QTest::addColumn<bool>("replaceListener");
    for (const auto &where : {QStringLiteral("timestamp"), QStringLiteral("evaluation"), QStringLiteral("publication")}) {
        QTest::newRow(qPrintable(where + QStringLiteral(" cancel"))) << where << false;
        QTest::newRow(qPrintable(where + QStringLiteral(" replace"))) << where << true;
    }
}

void RpcLifetimeTest::actionPeerChangeBeforePublication()
{
    QFETCH(QString, where);
    QFETCH(bool, replaceListener);
    MessageProcessor *processor = nullptr;
    QJsonArray nextPeer;
    int transitions = 0;
    const auto changePeer = [&] {
        ++transitions;
        if (replaceListener) processor->setOutboundListener([&](QJsonObject message) { nextPeer.append(message); });
        else processor->cancelAgentCalls();
    };
    ProcessorOptions options;
    options.host.timestamp = [&] {
        if (where == QLatin1String("timestamp")) changePeer();
        return QStringLiteral("2026-12-01T00:00:00Z");
    };
    RpcFixture f(rpcCatalog({{QStringLiteral("local"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
        if (where == QLatin1String("evaluation")) changePeer();
        return QJsonValue(7);
    }}}), options);
    processor = f.processor.get();
    const auto lifetime = detail::SurfaceAccess::lifetime(*f.surface()).lock();
    Subscription mutation;
    if (where == QLatin1String("publication")) {
        // A notification preceding the action can change the peer while the
        // action waits in the surface scheduler's notification queue.
        mutation = f.surface()->dataModel().subscribe(JsonPointer::parse(u"/trigger"), [&](const QJsonValue &value) { if (!value.isUndefined()) changePeer(); }).handle;
    }
    {
        ReactiveBatch batch(detail::SurfaceAccess::scheduler(*f.surface()));
        if (where == QLatin1String("publication")) f.set(QStringLiteral("/trigger"), 1);
        f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{
            {QStringLiteral("name"), QStringLiteral("oldPeer")},
            {QStringLiteral("context"), QJsonObject{{QStringLiteral("value"), call(QStringLiteral("local"))}}}}}}, QStringLiteral("source"));
    }
    QCOMPARE(transitions, 1);
    QVERIFY(f.actions.isEmpty());
    QVERIFY(nextPeer.isEmpty());
    QVERIFY(f.errors.isEmpty());
    QVERIFY(lifetime->actions.empty());
    QCOMPARE(lifetime->actionBytes, 0);
    QCOMPARE(lifetime->actionSubscriptions, 0);
    // New actions and local function completions keep their normal semantics.
    where = QStringLiteral("done");
    QJsonValue completed;
    f.surface()->dispatchAction({{QStringLiteral("functionCall"), call(QStringLiteral("local"))}},
        QStringLiteral("source"), ActionDispatchOptions{QVariant{}, [&](QJsonValue value) { completed = value; }}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
    QCOMPARE(completed, QJsonValue(7));
    f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("newPeer")}}}}, QStringLiteral("source"));
    QCOMPARE(replaceListener ? nextPeer.size() : f.actions.size(), 1);
}

void RpcLifetimeTest::actionStartedInCancellationUsesCurrentPeer()
{
    RpcFixture f;
    int completions = 0;
    auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")),
        [&](RpcResult result) {
            ++completions;
            QVERIFY(result.error);
            QCOMPARE(result.error->code, QStringLiteral("CANCELLED"));
            f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{
                {QStringLiteral("name"), QStringLiteral("currentPeer")}}}}, QStringLiteral("source"));
        });
    f.processor->cancelAgentCalls();
    QCOMPARE(completions, 1);
    QCOMPARE(f.actions.size(), 1);
    QCOMPARE(f.actions.first().toObject().value(QStringLiteral("name")), QJsonValue(QStringLiteral("currentPeer")));
    QVERIFY(f.errors.isEmpty());
    QVERIFY(detail::SurfaceAccess::lifetime(*f.surface()).lock()->actions.empty());
}

void RpcLifetimeTest::longDefaultDeadlineRearms()
{
    bool fired = false;
    auto *dispatcher = QAbstractEventDispatcher::instance();
    const auto oldTimers = dispatcher->findChildren<QTimer *>();
    auto handle = defaultRpcScheduler()(std::chrono::hours(24 * 30), [&] { fired = true; });
    auto timers = dispatcher->findChildren<QTimer *>();
    for (auto *timer : oldTimers)
        timers.removeAll(timer);
    QCOMPARE(timers.size(), 1);
    auto *timer = timers.first();
    QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
    QVERIFY(!fired);
    QVERIFY(timer->isActive());
    handle.reset();
    QVERIFY(!timer->isActive());
}

void RpcLifetimeTest::opaqueJsonIsPreserved()
{
    const QJsonObject opaque{{QStringLiteral("path"), QStringLiteral("/home/~account")},
        {QStringLiteral("@path"), QStringLiteral("literal ~ value")},
        {QStringLiteral("nested"), QJsonObject{{QStringLiteral("path"), QStringLiteral("~bad")}}}};
    RpcFixture f(rpcCatalog({{QStringLiteral("echo"), rpcEcho}}, {}, {
        {QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
    auto binding = f.bind(call(QStringLiteral("remote")));
    f.answer(0, opaque);
    QCOMPARE(binding.value().value, QJsonValue(opaque));
    QVERIFY(!binding.value().pending);
    // Inbound static args are opaque even when they resemble binding syntax.
    f.processor->processMessages(rpcInbound(QStringLiteral("echo"), {{QStringLiteral("payload"), QJsonObject{{QStringLiteral("path"), QStringLiteral("~bad")}}}}));
    QCOMPARE(f.responses.last().toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("payload")).toObject().value(QStringLiteral("path")), QJsonValue(QStringLiteral("~bad")));
    f.set(QStringLiteral("/opaque"), opaque);
    QCOMPARE(f.surface()->dataModel().get(JsonPointer::parse(u"/opaque")), QJsonValue(opaque));
    f.remove();
    auto initial = create();
    auto body = initial.value(QStringLiteral("createSurface")).toObject();
    body.insert(QStringLiteral("dataModel"), QJsonObject{{QStringLiteral("opaque"), opaque}});
    initial.insert(QStringLiteral("createSurface"), body);
    f.processor->processMessages(initial);
    QCOMPARE(f.surface()->dataModel().get(JsonPointer::parse(u"/opaque")), QJsonValue(opaque));
}

void RpcLifetimeTest::genuinePointersAreValidated()
{
    RpcFixture f;
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, f.set(QStringLiteral("/~bad"), 1));
    const auto component = QJsonObject{{QStringLiteral("id"), QStringLiteral("root")},
        {QStringLiteral("component"), QStringLiteral("Text")},
        {QStringLiteral("text"), rpcPath(QStringLiteral("/~bad"))}};
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, f.processor->processMessages(envelope(QStringLiteral("updateComponents"), {
        {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{component}}})));
    const auto row = QJsonObject{{QStringLiteral("id"), QStringLiteral("root")},
        {QStringLiteral("component"), QStringLiteral("Row")},
        {QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), QStringLiteral("item")},
            {QStringLiteral("path"), QStringLiteral("/~bad")}}}};
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, f.processor->processMessages(envelope(QStringLiteral("updateComponents"), {
        {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{row}}})));
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, parseAll(QJsonObject{
        {QStringLiteral("messages"), QJsonArray{}},
        {QStringLiteral("ignored"), QJsonObject{{QStringLiteral("path"), QStringLiteral("/~bad")}}}}));
}

void RpcLifetimeTest::barePointersUseSchemaOnlyWhenMalformed()
{
    auto document = Catalog::basic(QStringLiteral("basic")).api().document();
    auto components = document.value(QStringLiteral("components")).toObject();
    components.insert(QStringLiteral("Box"), QJsonDocument::fromJson(R"({
        "type":"object", "properties":{
            "component":{"const":"Box"},
            "content":{"oneOf":[{"type":"string"},{"type":"object","properties":{
                "items":{"$ref":"common_types.json#/$defs/ChildList"},
                "literal":{"type":"object","properties":{"path":{"type":"string"}}}
            }}]}
        }, "required":["component","content"]
    })").object());
    document.insert(QStringLiteral("components"), components);
    // The published union would leave the new component out.
    auto defs = document.value(QStringLiteral("$defs")).toObject();
    defs.remove(QStringLiteral("anyComponent"));
    document.insert(QStringLiteral("$defs"), defs);
    RpcFixture f{Catalog(CatalogApi::fromJson(document))};
    const auto component = [](QString path) {
        return QJsonObject{{QStringLiteral("id"), QStringLiteral("root")},
            {QStringLiteral("component"), QStringLiteral("Box")},
            {QStringLiteral("content"), QJsonObject{
                {QStringLiteral("items"), QJsonObject{{QStringLiteral("componentId"), QStringLiteral("item")}, {QStringLiteral("path"), path}}},
                {QStringLiteral("literal"), QJsonObject{{QStringLiteral("path"), QStringLiteral("/~bad")}}}}}};
    };
    const auto send = [&](QJsonObject object) {
        f.processor->processMessages(envelope(QStringLiteral("updateComponents"), {
            {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{object}}}));
    };
    // An ordinary path property must remain literal, even when malformed.
    send(component(QStringLiteral("/rows")));
    const auto previous = f.surface()->componentsModel().get(u"root")->properties;
    try {
        send(component(QStringLiteral("/~bad")));
        QFAIL("Malformed nested ChildList path was accepted");
    } catch (const A2uiValidationError &error) {
        QCOMPARE(error.info().path.value_or(QString{}), QStringLiteral("/components/0/content/items/path"));
    }
    QCOMPARE(f.surface()->componentsModel().get(u"root")->properties, previous);
    // Opaque metadata must not cause the schema-aware pointer walk to reject it.
    auto plain = component(QStringLiteral("/rows"));
    auto content = plain.value(QStringLiteral("content")).toObject();
    content.remove(QStringLiteral("literal"));
    plain.insert(QStringLiteral("content"), content);
    plain.insert(QStringLiteral("@metadata"), QJsonObject{{QStringLiteral("extensions"), QJsonObject{
        {QStringLiteral("opaque"), QJsonObject{{QStringLiteral("path"), QStringLiteral("/~bad")}}}}}});
    send(plain);
}

void RpcLifetimeTest::opaqueSafetyLimitsRemain()
{
    const QString invalidUnicode(QChar(0xd800));
    const auto response = [&](QJsonValue value) {
        return envelope(QStringLiteral("agentFunctionResponse"), {
            {QStringLiteral("functionCallId"), QStringLiteral("opaque")}, {QStringLiteral("value"), value}});
    };
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, parseAll(response(invalidUnicode)));
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, parseAll(rpcInbound(QStringLiteral("echo"), {
        {QStringLiteral("payload"), QJsonObject{{invalidUnicode, 1}}}})));
    QJsonValue deep = 1;
    for (int i = 0; i < 103; ++i)
        deep = QJsonArray{deep};
    QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, parseAll(response(deep)));
    ProcessorOptions options;
    options.limits.maxNodes = 32;
    options.limits.maxBytes = 1024;
    RpcFixture f(Catalog::basic(QStringLiteral("basic")), options);
    QJsonArray many;
    for (int i = 0; i < 40; ++i)
        many.append(0);
    QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, f.processor->processMessages(response(many)));
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, f.processor->processMessages(response(QString(2000, QLatin1Char('x')))));
}

// A bad binding in call arguments belongs to that call's answer.
void RpcLifetimeTest::malformedArgumentBindingAnswersItsCall()
{
    RpcFixture f(rpcCatalog({{QStringLiteral("echo"), rpcEcho}}, {}, {
        {QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
    f.processor->processMessages(rpcInbound(QStringLiteral("echo"), {
        {QStringLiteral("value"), rpcPath(QStringLiteral("/~bad"))}}, QStringLiteral("s")));
    QCOMPARE(f.responses.size(), 1);
    QVERIFY(f.responses.first().toObject().value(QStringLiteral("error")).isObject());
    QCOMPARE(f.errors.size(), 0);
}

void RpcLifetimeTest::invalidOuterFunctionNameMustBeInvalidCall()
{
    for (const auto &name : {QStringLiteral("not-a-function"), QString{}, QStringLiteral("@unknown")}) {
        RpcFixture f;
        try {
            f.processor->processMessages(rpcInbound(name));
        } catch (const A2uiValidationError &) {
        }
        QCOMPARE(f.responses.size() + f.errors.size(), 1);
        const auto error = f.responses.isEmpty() ? f.errors.first().toObject()
            : f.responses.first().toObject().value(QStringLiteral("error")).toObject();
        QCOMPARE(error.value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_FUNCTION_CALL")));
    }
}

QTEST_GUILESS_MAIN(RpcLifetimeTest)
#include "tst_rpc_lifetime.moc"
