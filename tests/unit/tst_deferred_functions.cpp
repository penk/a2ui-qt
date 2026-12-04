// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include <core/processing/messageprocessor.h>
#include <core/datamodel/datacontext.h>
#include <core/common/activation.h>
#include <core/resolution/node.h>
#include <QJsonArray>
#include <QtTest/QTest>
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
        {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("catalogId"), QStringLiteral("basic")}});
}
#include "rpc_helpers.h"

class DeferredFunctionsTest : public QObject {
    Q_OBJECT
private slots:
    void terminalState_data()
    {
        QTest::addColumn<int>("terminal");
        QTest::newRow("value") << int(DeferredFunctionStatus::Value);
        QTest::newRow("error") << int(DeferredFunctionStatus::Error);
        QTest::newRow("cancelled") << int(DeferredFunctionStatus::Cancelled);
    }
    void terminalState()
    {
        QFETCH(int, terminal);
        int cancelled = 0, deliveries = 0;
        DeferredFunctionResult result([&] { ++cancelled; });
        auto subscription = result.subscribe([&](const DeferredFunctionOutcome &) { ++deliveries; });
        QCOMPARE(result.outcome().status, DeferredFunctionStatus::Pending);
        QCOMPARE(deliveries, 1);
        if (terminal == int(DeferredFunctionStatus::Value)) QVERIFY(result.resolve(QJsonObject{{QStringLiteral("x"), 42}}));
        else if (terminal == int(DeferredFunctionStatus::Error)) QVERIFY(result.reject(QStringLiteral("Failure")));
        else { result.cancellationHandle()(); }
        QCOMPARE(int(result.outcome().status), terminal);
        QCOMPARE(deliveries, 2);
        QCOMPARE(cancelled, terminal == int(DeferredFunctionStatus::Cancelled) ? 1 : 0);
        QVERIFY(!result.resolve(7));
        QVERIFY(!result.reject(QStringLiteral("Late failure")));
        QVERIFY(!result.cancel());
        QCOMPARE(deliveries, 2);
        QCOMPARE(subscription.value(), result.outcome());
    }
    void cancellationHandleDoesNotRetainProducer()
    {
        int cancelled = 0;
        std::function<void()> handle;
        {
            DeferredFunctionResult result([&] { ++cancelled; });
            handle = result.cancellationHandle();
        }
        QCOMPARE(cancelled, 1);
        handle();
        QCOMPARE(cancelled, 1);
    }
    void settlementCanDestroyProducer()
    {
        auto result = std::make_shared<DeferredFunctionResult>();
        auto subscription = result->subscribe([&](const DeferredFunctionOutcome &outcome) {
            if (outcome.status != DeferredFunctionStatus::Pending) result.reset();
        });
        QVERIFY(result->resolve(42));
        QVERIFY(!result);
        QCOMPARE(subscription.value().value, QJsonValue(42));
    }
    void synchronousBindingsHaveNoCallMemory_data()
    {
        QTest::addColumn<QString>("kind");
        QTest::newRow("path") << QStringLiteral("path");
        QTest::newRow("format") << QStringLiteral("format");
        QTest::newRow("nested") << QStringLiteral("nested");
    }
    void synchronousBindingsHaveNoCallMemory()
    {
        QFETCH(QString, kind);
        RpcFixture f;
        f.set(QStringLiteral("/x"), QStringLiteral("first"));
        QJsonValue expression = rpcPath(QStringLiteral("/x"));
        if (kind == QLatin1String("format"))
            expression = call(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("${/x}")}});
        if (kind == QLatin1String("nested"))
            expression = call(QStringLiteral("formatString"), {{QStringLiteral("value"),
                call(QStringLiteral("formatString"), {{QStringLiteral("value"), expression}})}});
        auto binding = f.bind(expression);
        const std::weak_ptr<EvaluationMemory> empty;
        const auto verify = [&](const Evaluation &value) {
            // owner_before also detects an expired allocation; this must be an
            // empty weak handle, not merely a released temporary memory object.
            return !value.callMemory.owner_before(empty) && !empty.owner_before(value.callMemory);
        };
        QVERIFY(verify(binding.value()));
        QCOMPARE(binding.value().value, QJsonValue(QStringLiteral("first")));
        f.set(QStringLiteral("/x"), QStringLiteral("second"));
        QVERIFY(verify(binding.value()));
        QCOMPARE(binding.value().value, QJsonValue(QStringLiteral("second")));
        binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void bindingAcquiresMemoryWhenResultFirstBecomesDeferred()
    {
        int calls = 0;
        auto result = std::make_shared<DeferredFunctionResult>();
        RpcFixture f(rpcCatalog({{QStringLiteral("conditional"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult {
            ++calls;
            if (args.value(QStringLiteral("x")).toInt() == 1) return QJsonValue(1);
            return result;
        }}}));
        f.set(QStringLiteral("/x"), 1);
        auto binding = f.bind(QJsonArray{call(QStringLiteral("conditional"), {{QStringLiteral("x"), rpcPath(QStringLiteral("/x"))}})});
        QVERIFY(binding.value().callMemory.expired());
        QCOMPARE(calls, 1);
        f.set(QStringLiteral("/x"), 2);
        QVERIFY(binding.value().pending);
        QVERIFY(!binding.value().callMemory.expired());
        QCOMPARE(calls, 2);
        QVERIFY(result->resolve(42));
        QCOMPARE(binding.value().value, QJsonValue(QJsonArray{42}));
        QCOMPARE(calls, 2); // The first deferred operation was adopted, not replayed.
        binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void initialDeferredCallCannotMissArgumentWrite()
    {
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &context) -> FunctionResult {
            auto result = std::make_shared<DeferredFunctionResult>(); results.append(result);
            if (results.size() == 1) context.data.set(u"/x", 2);
            return result;
        }}}));
        f.set(QStringLiteral("/x"), 1);
        auto binding = f.bind(call(QStringLiteral("defer"), {{QStringLiteral("x"), rpcPath(QStringLiteral("/x"))}}));
        QCOMPARE(results.size(), 2);
        QCOMPARE(results[0]->outcome().status, DeferredFunctionStatus::Cancelled);
        QVERIFY(results[1]->resolve(42));
        QCOMPARE(binding.value().value, QJsonValue(42));
        binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void pendingBindingWakesOnce()
    {
        int calls = 0, deliveries = 0;
        auto result = std::make_shared<DeferredFunctionResult>();
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            ++calls; return result;
        }}}));
        auto binding = DataContext(f.surface()->dataModel(), {}, *f.surface()).subscribeDynamicValue(
            call(QStringLiteral("defer")), {EvaluationUse::Binding}, [&](const Evaluation &) { ++deliveries; });
        QVERIFY(binding.value().pending);
        QVERIFY(binding.value().value.isNull());
        QCOMPARE(calls, 1);
        QCOMPARE(deliveries, 1);
        QCOMPARE(f.surface()->subscriptionStats().functions, 1);
        QVERIFY(result->resolve(42));
        QCOMPARE(binding.value().value, QJsonValue(42));
        QVERIFY(!binding.value().pending);
        QCOMPARE(calls, 1);
        QCOMPARE(deliveries, 2);
        QVERIFY(!result->resolve(43));
        QCOMPARE(deliveries, 2);
        binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        QCOMPARE(f.surface()->dataModel().diagnostics().retainedExternalBytes, 0);
        QCOMPARE(f.surface()->diagnostics().evaluatedTextBytes, 0);
        QVERIFY(f.errors.isEmpty());
    }
    void settledNullStillWakes()
    {
        int deliveries = 0;
        auto result = std::make_shared<DeferredFunctionResult>();
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }}}));
        auto binding = DataContext(f.surface()->dataModel(), {}, *f.surface()).subscribeDynamicValue(
            call(QStringLiteral("defer")), {EvaluationUse::Check}, [&](const Evaluation &) { ++deliveries; });
        QVERIFY(result->resolve(QJsonValue(QJsonValue::Null)));
        QCOMPARE(deliveries, 2);
        QVERIFY(!binding.value().pending);
        QVERIFY(binding.value().value.isNull());
    }
    void failureStopsParentAndCancelsSibling()
    {
        int parents = 0, cancels = 0;
        auto first = std::make_shared<DeferredFunctionResult>();
        auto second = std::make_shared<DeferredFunctionResult>([&] { ++cancels; });
        RpcFixture f(rpcCatalog({
            {QStringLiteral("first"), [first](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return first; }},
            {QStringLiteral("second"), [second](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return second; }},
            {QStringLiteral("parent"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++parents; return QJsonValue(1); }}
        }));
        auto binding = f.bind(call(QStringLiteral("parent"), {{QStringLiteral("a"), call(QStringLiteral("first"))}, {QStringLiteral("b"), call(QStringLiteral("second"))}}));
        QVERIFY(binding.value().pending);
        QCOMPARE(f.surface()->subscriptionStats().functions, 2);
        QVERIFY(first->reject(QStringLiteral("Deferred failed")));
        QVERIFY(binding.value().failure);
        QCOMPARE(binding.value().failure->code, QStringLiteral("EXPRESSION_ERROR"));
        QCOMPARE(f.errors.size(), 1);
        QCOMPARE(cancels, 1);
        QCOMPARE(parents, 0);
        QVERIFY(!second->resolve(42));
        QCOMPARE(f.errors.size(), 1);
        binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void releaseCancelsAndDropsLateCallbacks()
    {
        int cancels = 0, deliveries = 0;
        auto result = std::make_shared<DeferredFunctionResult>([&] { ++cancels; });
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }}}));
        auto binding = DataContext(f.surface()->dataModel(), {}, *f.surface()).subscribeDynamicValue(
            call(QStringLiteral("defer")), {EvaluationUse::Binding}, [&](const Evaluation &) { ++deliveries; });
        const auto snapshot = binding.value();
        const auto memory = snapshot.callMemory.lock(); // External snapshots must not own work.
        binding.handle.reset();
        QCOMPARE(cancels, 1);
        QVERIFY(!result->resolve(42));
        QCOMPARE(deliveries, 1);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        QVERIFY(memory->deferredCalls.empty());
    }
    void explicitCancellationIsSilentAndTerminal()
    {
        int calls = 0;
        auto result = std::make_shared<DeferredFunctionResult>();
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++calls; return result; }}}));
        f.set(QStringLiteral("/x"), 1);
        auto binding = f.bind(QJsonArray{call(QStringLiteral("defer")), rpcPath(QStringLiteral("/x"))});
        QVERIFY(result->cancel());
        QVERIFY(binding.value().cancelled);
        QVERIFY(!binding.value().pending);
        f.set(QStringLiteral("/x"), 2);
        QCOMPARE(calls, 1);
        QVERIFY(f.errors.isEmpty());
        binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void argumentChangeCancelsOldInvocation()
    {
        int calls = 0, cancels = 0;
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            ++calls; auto result = std::make_shared<DeferredFunctionResult>([&] { ++cancels; }); results.append(result); return result;
        }}}));
        f.set(QStringLiteral("/x"), 1);
        auto binding = f.bind(call(QStringLiteral("defer"), {{QStringLiteral("x"), rpcPath(QStringLiteral("/x"))}}));
        f.set(QStringLiteral("/x"), 2);
        QCOMPARE(calls, 2);
        QCOMPARE(cancels, 1);
        QVERIFY(!results[0]->resolve(11));
        QVERIFY(results[1]->resolve(22));
        QCOMPARE(binding.value().value, QJsonValue(22));
        binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void independentSubscriptionsDoNotShareOrReplay()
    {
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            auto result = std::make_shared<DeferredFunctionResult>(); results.append(result); return result;
        }}}));
        auto first = f.bind(call(QStringLiteral("defer")));
        auto second = f.bind(call(QStringLiteral("defer")));
        QCOMPARE(results.size(), 2);
        first.handle.reset();
        QCOMPARE(results[0]->outcome().status, DeferredFunctionStatus::Cancelled);
        QVERIFY(results[1]->resolve(42));
        QCOMPARE(second.value().value, QJsonValue(42));
        auto third = f.bind(call(QStringLiteral("defer")));
        QCOMPARE(results.size(), 3);
        QVERIFY(third.value().pending);
        second.handle.reset(); third.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void actionResumesWithFrozenArgumentsPerPress()
    {
        int before = 0, after = 0;
        QJsonArray received;
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        RpcFixture f(rpcCatalog({
            {QStringLiteral("before"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return QJsonValue(++before); }},
            {QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &context) -> FunctionResult {
                Q_ASSERT(context.evaluation.use == EvaluationUse::Action);
                auto result = std::make_shared<DeferredFunctionResult>(); results.append(result); return result;
            }},
            {QStringLiteral("after"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { ++after; received.append(args); return QJsonValue(); }}
        }));
        f.set(QStringLiteral("/x"), 10);
        const auto expression = call(QStringLiteral("after"), {{QStringLiteral("a"), call(QStringLiteral("before"))},
            {QStringLiteral("b"), call(QStringLiteral("defer"))}, {QStringLiteral("c"), rpcPath(QStringLiteral("/x"))}});
        f.action(expression); f.action(expression);
        QCOMPARE(before, 2);
        QCOMPARE(after, 0);
        QCOMPARE(results.size(), 2);
        QCOMPARE(f.surface()->subscriptionStats().functions, 2);
        f.set(QStringLiteral("/x"), 99);
        QVERIFY(results[1]->resolve(22));
        QVERIFY(results[0]->resolve(11));
        QCOMPARE(after, 2);
        QCOMPARE(before, 2);
        QCOMPARE(received[0].toObject().value(QStringLiteral("a")), QJsonValue(2));
        QCOMPARE(received[1].toObject().value(QStringLiteral("a")), QJsonValue(1));
        QCOMPARE(received[0].toObject().value(QStringLiteral("c")), QJsonValue(10));
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
        f.action(expression);
        QCOMPARE(results.size(), 3);
        QVERIFY(results[2]->resolve(33));
        QCOMPARE(after, 3);
    }
    void activatedParentRefusesPendingArgument()
    {
        int effects = 0;
        auto result = std::make_shared<DeferredFunctionResult>();
        RpcFixture f(rpcCatalog({
            {QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }},
            {QStringLiteral("effect"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++effects; return QJsonValue(); }}
        }, {}, {{QStringLiteral("effect"), QJsonObject{{QStringLiteral("requiresUserActivation"), true}}}}));
        f.action(call(QStringLiteral("effect"), {{QStringLiteral("x"), call(QStringLiteral("defer"))}}));
        QCOMPARE(effects, 0);
        QVERIFY(result->resolve(42));
        QCOMPARE(effects, 0);
        QCOMPARE(f.errors.size(), 1);
        QVERIFY(f.errors[0].toObject().value(QStringLiteral("message")).toString().contains(QStringLiteral("activation")));
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void deferredEffectAdmittedOnlyDuringGesture()
    {
        int effects = 0;
        QList<bool> activation;
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        RpcFixture f(rpcCatalog({{QStringLiteral("effect"), [&](const QJsonObject &, FunctionInvocationContext &context) -> FunctionResult {
            ++effects; activation.append(context.evaluation.userActivated && UserActivationScope::active());
            auto result = std::make_shared<DeferredFunctionResult>(); results.append(result); return result;
        }}}, {}, {{QStringLiteral("effect"), QJsonObject{{QStringLiteral("requiresUserActivation"), true}}}}));
        auto binding = f.bind(call(QStringLiteral("effect")));
        QCOMPARE(effects, 0);
        f.action(call(QStringLiteral("effect"))); f.action(call(QStringLiteral("effect")));
        QCOMPARE(effects, 2);
        QCOMPARE(activation, QList<bool>({true, true}));
        QVERIFY(results[0]->resolve(1)); QVERIFY(results[1]->resolve(2));
        QCOMPARE(effects, 2);
        binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void actionFailureAndCancellationStopEffects_data()
    {
        QTest::addColumn<bool>("cancel");
        QTest::newRow("failure") << false;
        QTest::newRow("cancellation") << true;
    }
    void actionFailureAndCancellationStopEffects()
    {
        QFETCH(bool, cancel);
        int effects = 0;
        auto result = std::make_shared<DeferredFunctionResult>();
        RpcFixture f(rpcCatalog({
            {QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }},
            {QStringLiteral("effect"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++effects; return QJsonValue(); }}
        }));
        f.action(call(QStringLiteral("effect"), {{QStringLiteral("x"), call(QStringLiteral("defer"))}}));
        if (cancel) QVERIFY(result->cancel());
        else QVERIFY(result->reject(QStringLiteral("Failed")));
        QCOMPARE(effects, 0);
        QCOMPARE(f.errors.size(), cancel ? 0 : 1);
        if (!cancel) QCOMPARE(f.errors[0].toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("EXECUTION_ERROR")));
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
    }
    void deletionCancelsBindingsAndActionsWithWeakIdentity()
    {
        int cancels = 0;
        InvocationOrigin origin;
        std::optional<DataContext> savedData;
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &context) -> FunctionResult {
            origin = context.origin; savedData = context.data;
            auto result = std::make_shared<DeferredFunctionResult>([&] { ++cancels; }); results.append(result); return result;
        }}}));
        auto binding = f.bind(call(QStringLiteral("defer")));
        f.action(call(QStringLiteral("defer")));
        QVERIFY(origin.active());
        QCOMPARE(origin.surfaceId(), QStringLiteral("s"));
        QVERIFY(origin.sameSurface(DataContext(f.surface()->dataModel(), {}, *f.surface()).invocationOrigin()));
        f.surface()->dispose();
        QCOMPARE(cancels, 2);
        QVERIFY(!origin.active());
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        for (const auto &result : results) QVERIFY(!result->resolve(42));
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, savedData->set(u"/late", 42));
        f.remove();
        f.processor->processMessages(create());
        const auto replacement = DataContext(f.surface()->dataModel(), {}, *f.surface()).invocationOrigin();
        QVERIFY(replacement.active());
        QVERIFY(!origin.sameSurface(replacement));
        QVERIFY(!InvocationOrigin{}.sameSurface(InvocationOrigin{}));
        QVERIFY(f.errors.isEmpty());
    }
    void resultCallbackMayDeleteProcessor()
    {
        auto result = std::make_shared<DeferredFunctionResult>();
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }}}));
        auto binding = DataContext(f.surface()->dataModel(), {}, *f.surface()).subscribeDynamicValue(
            call(QStringLiteral("defer")), {EvaluationUse::Binding}, [&](const Evaluation &evaluation) {
                if (!evaluation.pending) f.processor.reset();
            });
        QVERIFY(result->resolve(42));
        QVERIFY(!f.processor);
        QVERIFY(!binding.handle.active());
    }
    void cancellationCallbackMayDeleteProcessor()
    {
        RpcFixture *fixture = nullptr;
        auto result = std::make_shared<DeferredFunctionResult>([&] { fixture->processor.reset(); });
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }}}));
        fixture = &f;
        auto binding = f.bind(call(QStringLiteral("defer")));
        binding.handle.reset();
        QVERIFY(!f.processor);
        QVERIFY(!result->resolve(42));
    }
    void disposalInsideImplementationCancelsReturnedWork()
    {
        RpcFixture *fixture = nullptr;
        int cancels = 0;
        auto result = std::make_shared<DeferredFunctionResult>([&] { ++cancels; });
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            fixture->surface()->dispose(); return result;
        }}}));
        fixture = &f;
        auto binding = f.bind(call(QStringLiteral("defer")));
        QCOMPARE(cancels, 1);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        QVERIFY(!binding.handle.active());
    }
    void supersessionCancellationMayReleaseBinding()
    {
        StateSubscription<Evaluation> binding;
        int calls = 0;
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            ++calls;
            auto result = std::make_shared<DeferredFunctionResult>([&] { binding.handle.reset(); });
            results.append(result); return result;
        }}}));
        f.set(QStringLiteral("/x"), 1);
        binding = f.bind(call(QStringLiteral("defer"), {{QStringLiteral("x"), rpcPath(QStringLiteral("/x"))}}));
        f.set(QStringLiteral("/x"), 2);
        QCOMPARE(calls, 1);
        QVERIFY(!binding.handle.active());
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        QVERIFY(!results[0]->resolve(42));
        QVERIFY(f.errors.isEmpty());
    }
    void mountedNodeChecksWakeAndUnmountCancels()
    {
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            auto result = std::make_shared<DeferredFunctionResult>(); results.append(result); return result;
        }}}));
        const QJsonObject button{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Button")},
            {QStringLiteral("child"), QStringLiteral("label")},
            {QStringLiteral("action"), QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("submit")}}}}},
            {QStringLiteral("@checks"), QJsonArray{QJsonObject{{QStringLiteral("condition"), call(QStringLiteral("defer"))}}}}};
        const QJsonObject label{{QStringLiteral("id"), QStringLiteral("label")}, {QStringLiteral("component"), QStringLiteral("Text")},
            {QStringLiteral("text"), QStringLiteral("Go")}};
        f.processor->processMessages(envelope(QStringLiteral("updateComponents"), {
            {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{button, label}}}));
        NodeResolver resolver(*f.surface());
        QCOMPARE(results.size(), 1);
        QVERIFY(resolver.rootNode()->props().value(QStringLiteral("isValid")).toBool());
        QCOMPARE(resolver.subscriptionStats().functions, 1);
        QVERIFY(results[0]->resolve(false));
        QVERIFY(!resolver.rootNode()->props().value(QStringLiteral("isValid")).toBool());
        QVERIFY(!resolver.rootNode()->invokeAction(QStringLiteral("action")));
        QCOMPARE(results.size(), 1); // Press-time checks read their mounted invocation.
        QVERIFY(f.actions.isEmpty());
        resolver.dispose();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        NodeResolver remount(*f.surface());
        QCOMPARE(results.size(), 2);
        remount.dispose();
        QCOMPARE(results[1]->outcome().status, DeferredFunctionStatus::Cancelled);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void pressWithChangedCheckArgumentsDoesNotDispatch()
    {
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            auto result = std::make_shared<DeferredFunctionResult>(); results.append(result); return result;
        }}}));
        f.set(QStringLiteral("/x"), 1);
        const QJsonObject condition = call(QStringLiteral("defer"), {{QStringLiteral("x"), rpcPath(QStringLiteral("/x"))}});
        const QJsonObject button{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Button")},
            {QStringLiteral("child"), QStringLiteral("label")},
            {QStringLiteral("action"), QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("submit")}}}}},
            {QStringLiteral("@checks"), QJsonArray{QJsonObject{{QStringLiteral("condition"), condition}}}}};
        const QJsonObject label{{QStringLiteral("id"), QStringLiteral("label")}, {QStringLiteral("component"), QStringLiteral("Text")},
            {QStringLiteral("text"), QStringLiteral("Go")}};
        f.processor->processMessages(envelope(QStringLiteral("updateComponents"), {
            {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{button, label}}}));
        NodeResolver resolver(*f.surface());
        QVERIFY(results[0]->resolve(false));
        {
            ReactiveBatch batch(detail::SurfaceAccess::scheduler(*f.surface()));
            f.set(QStringLiteral("/x"), 2);
            QVERIFY(resolver.rootNode()->invokeAction(QStringLiteral("action")));
            QCOMPARE(results.size(), 1);
        }
        QCOMPARE(results.size(), 2);
        QCOMPARE(f.actions.size(), 1);
        QVERIFY(f.errors.isEmpty());
        resolver.dispose();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void eventEntriesAwaitInOrder()
    {
        auto first = std::make_shared<DeferredFunctionResult>();
        auto message = std::make_shared<DeferredFunctionResult>();
        int effects = 0;
        RpcFixture f(rpcCatalog({
            {QStringLiteral("first"), [first](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return first; }},
            {QStringLiteral("message"), [message](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return message; }},
            {QStringLiteral("effect"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return QJsonValue(++effects); }}
        }));
        const QJsonObject context{{QStringLiteral("a"), call(QStringLiteral("first"))},
                                  {QStringLiteral("b"), call(QStringLiteral("effect"))}};
        const QJsonObject event{{QStringLiteral("name"), QStringLiteral("submit")},
                                {QStringLiteral("context"), context},
                                {QStringLiteral("userMessage"), call(QStringLiteral("message"))}};
        f.surface()->dispatchAction({{QStringLiteral("event"), event}}, QStringLiteral("source"));
        QCOMPARE(effects, 0);
        QVERIFY(first->resolve(42));
        QCOMPARE(effects, 1);
        QVERIFY(f.actions.isEmpty());
        QVERIFY(message->resolve(QStringLiteral("Done")));
        QCOMPARE(f.actions.size(), 1);
        QCOMPARE(effects, 1);
        QCOMPARE(f.actions[0].toObject().value(QStringLiteral("context")).toObject().value(QStringLiteral("a")), QJsonValue(42));
        QCOMPARE(f.actions[0].toObject().value(QStringLiteral("userMessage")), QJsonValue(QStringLiteral("Done")));
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void agentAndDeferredArgumentsComposeWithoutReplay()
    {
        int effects = 0;
        auto result = std::make_shared<DeferredFunctionResult>();
        QJsonObject received;
        RpcFixture f(rpcCatalog({
            {QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }},
            {QStringLiteral("effect"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { ++effects; received = args; return QJsonValue(); }}
        }));
        f.action(call(QStringLiteral("effect"), {{QStringLiteral("a"), call(QStringLiteral("remote"))}, {QStringLiteral("b"), call(QStringLiteral("defer"))}}));
        QCOMPARE(f.calls.size(), 1);
        QVERIFY(result->resolve(QJsonObject{{QStringLiteral("x"), 42}}));
        QCOMPARE(effects, 0);
        QCOMPARE(f.calls.size(), 1);
        f.answer(0, 7);
        QCOMPARE(effects, 1);
        QCOMPARE(received.value(QStringLiteral("a")), QJsonValue(7));
        QCOMPARE(received.value(QStringLiteral("b")).toObject().value(QStringLiteral("x")), QJsonValue(42));
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void deferredOutputUsesSurfaceBudgets()
    {
        auto result = std::make_shared<DeferredFunctionResult>();
        ProcessorOptions options; options.limits.maxEvaluatedTextBytes = 512;
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }}}), options);
        auto binding = f.bind(call(QStringLiteral("defer")));
        QVERIFY(binding.value().pending);
        QVERIFY(result->resolve(QString(1024, QLatin1Char('x'))));
        QVERIFY(binding.value().failure);
        QCOMPARE(f.errors.size(), 1);
        binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        QCOMPARE(f.surface()->diagnostics().evaluatedTextBytes, 0);
        QCOMPARE(f.surface()->dataModel().diagnostics().retainedExternalBytes, 0);
    }
    void waitingLimitCancelsExcessDeferredWorkAndAllowsLocalStreams()
    {
        QList<std::shared_ptr<DeferredFunctionResult>> results;
        auto stream = std::make_shared<StateSource<QJsonValue>>(7);
        int effects = 0;
        RpcFixture f(rpcCatalog({
            {QStringLiteral("defer"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
                auto result = std::make_shared<DeferredFunctionResult>(); results.append(result); return result;
            }},
            {QStringLiteral("stream"), [stream](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return stream; }},
            {QStringLiteral("effect"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult {
                effects += args.value(QStringLiteral("x")).toInt(); return QJsonValue();
            }}
        }));
        for (int i = 0; i <= limits::WaitingActions; ++i) f.action(call(QStringLiteral("defer")));
        QCOMPARE(results.size(), limits::WaitingActions + 1);
        QCOMPARE(results.last()->outcome().status, DeferredFunctionStatus::Cancelled);
        QCOMPARE(f.surface()->subscriptionStats().functions, limits::WaitingActions);
        QCOMPARE(f.errors.size(), 1);
        f.action(call(QStringLiteral("effect"), {{QStringLiteral("x"), call(QStringLiteral("stream"))}}));
        QCOMPARE(effects, 7);
        QCOMPARE(f.errors.size(), 1);
        f.surface()->dispose();
        for (const auto &result : results) QCOMPARE(result->outcome().status, DeferredFunctionStatus::Cancelled);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
    }
    void cancellationContainsHostException()
    {
        int cancellations = 0;
        DeferredFunctionResult result([&] { ++cancellations; throw std::runtime_error("Cancellation callback failed"); });
        QTest::ignoreMessage(QtWarningMsg, "A2UI reactive callback failed");
        QVERIFY(result.cancel());
        QCOMPARE(cancellations, 1);
        QCOMPARE(result.outcome().status, DeferredFunctionStatus::Cancelled);
        QVERIFY(!result.cancel());
        QCOMPARE(cancellations, 1);
    }
    void contextsThatCannotWaitRefuse_data()
    {
        QTest::addColumn<int>("use");
        QTest::newRow("one-shot") << int(EvaluationUse::OneShot);
        QTest::newRow("template-part") << int(EvaluationUse::TemplatePart);
        QTest::newRow("agent-rpc") << int(EvaluationUse::AgentCall);
    }
    void contextsThatCannotWaitRefuse()
    {
        QFETCH(int, use);
        int cancels = 0;
        auto result = std::make_shared<DeferredFunctionResult>([&] { ++cancels; });
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }}}));
        auto evaluation = DataContext(f.surface()->dataModel(), {}, *f.surface()).resolveDynamicValue(
            call(QStringLiteral("defer")), {EvaluationUse(use)});
        QVERIFY(evaluation.failure);
        QVERIFY(evaluation.failure->message.contains(QStringLiteral("cannot wait")));
        QCOMPARE(cancels, 1);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void inboundRpcRefusesPendingLocalResult()
    {
        auto result = std::make_shared<DeferredFunctionResult>();
        RpcFixture f(rpcCatalog({
            {QStringLiteral("echo"), rpcEcho},
            {QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }}
        }, {}, {
            {QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}},
            {QStringLiteral("defer"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}
        }));
        f.processor->processMessages(rpcInbound(QStringLiteral("echo"), {{QStringLiteral("x"), 42}}, QStringLiteral("s"), QStringLiteral("echo-id")));
        QCOMPARE(f.responses.size(), 1);
        QCOMPARE(f.responses[0].toObject().value(QStringLiteral("value")).toObject().value(QStringLiteral("x")), QJsonValue(42));
        f.processor->processMessages(rpcInbound(QStringLiteral("defer"), {}, QStringLiteral("s"), QStringLiteral("deferred-id")));
        QCOMPARE(f.responses.size(), 2);
        const auto error = f.responses[1].toObject().value(QStringLiteral("error")).toObject();
        QCOMPARE(error.value(QStringLiteral("code")), QJsonValue(QStringLiteral("EXECUTION_ERROR")));
        QVERIFY(error.value(QStringLiteral("message")).toString().contains(QStringLiteral("cannot wait")));
        QVERIFY(!result->resolve(42));
        QCOMPARE(f.responses.size(), 2);
    }
    void alreadySettledResultsComposeSynchronously()
    {
        auto result = std::make_shared<DeferredFunctionResult>();
        QVERIFY(result->resolve(42));
        RpcFixture f(rpcCatalog({{QStringLiteral("defer"), [result](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return result; }}}));
        const auto evaluation = DataContext(f.surface()->dataModel(), {}, *f.surface()).resolveDynamicValue(call(QStringLiteral("defer")));
        QCOMPARE(evaluation.value, QJsonValue(42));
        QVERIFY(!evaluation.failure);
        QVERIFY(!evaluation.pending);
    }
    void synchronousContextReadsAndInterpolationsStayFresh()
    {
        QJsonArray observed;
        RpcFixture f(rpcCatalog({{QStringLiteral("local"), [&](const QJsonObject &, FunctionInvocationContext &context) -> FunctionResult {
            observed.append(context.read(u"/x"));
            context.data.set(u"/x", 2);
            observed.append(context.read(u"/x"));
            observed.append(context.interpolate(QStringLiteral("${snapshot(x:3)}")));
            observed.append(context.interpolate(QStringLiteral("${snapshot(x:7)}")));
            return QJsonValue();
        }}, {QStringLiteral("snapshot"), [](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult {
            return args.value(QStringLiteral("x"));
        }}}));
        f.set(QStringLiteral("/x"), 1);
        f.action(call(QStringLiteral("local")));
        QCOMPARE(observed, QJsonArray({1, 2, QStringLiteral("3"), QStringLiteral("7")}));
        QVERIFY(f.errors.isEmpty());
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void localStreamsKeepImmediateActionSemantics()
    {
        int effects = 0;
        auto stream = std::make_shared<StateSource<QJsonValue>>(7);
        RpcFixture f(rpcCatalog({
            {QStringLiteral("stream"), [stream](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { return stream; }},
            {QStringLiteral("effect"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { effects += args.value(QStringLiteral("x")).toInt(); return QJsonValue(); }}
        }));
        f.action(call(QStringLiteral("effect"), {{QStringLiteral("x"), call(QStringLiteral("stream"))}}));
        QCOMPARE(effects, 7);
        stream->set(9);
        QCOMPARE(effects, 7);
        f.action(call(QStringLiteral("effect"), {{QStringLiteral("x"), call(QStringLiteral("stream"))}}));
        QCOMPARE(effects, 16);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
};
QTEST_GUILESS_MAIN(DeferredFunctionsTest)
#include "tst_deferred_functions.moc"
