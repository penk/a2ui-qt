// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include <core/processing/messageprocessor.h>
#include <core/datamodel/datacontext.h>
#include <core/common/activation.h>
#include <core/resolution/node.h>
#include <QJsonDocument>
#include <QJsonArray>
#include <QtTest/QTest>
#include <core/processing/agentcalls.h>
#include "../conformance/processing_handlers.h"
using namespace a2ui;
static QJsonObject envelope(QString action, QJsonObject body)
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {action, body}};
}
static QJsonObject text(QString id, QJsonValue value)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), value}};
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
static QJsonObject update(QJsonArray components)
{
    return envelope(QStringLiteral("updateComponents"), {
        {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), components}});
}
#include "rpc_helpers.h"
class RpcEvaluationTest : public QObject {
    Q_OBJECT
private slots:
    void valueSnapshotReleasesEvictedChargeOnUnmount()
    {
        RpcFixture f;
        auto binding = f.bind(call(QStringLiteral("remote")));
        f.answer(0, 42);
        const Evaluation saved = binding.value();
        f.processor->cancelAgentCalls(); // Drop the surface cache while the mount lives.
        QVERIFY(f.surface()->dataModel().diagnostics().retainedExternalBytes > 0);
        binding.handle.reset();
        QCOMPARE(saved.value, QJsonValue(42));
        QCOMPARE(f.surface()->dataModel().diagnostics().retainedExternalBytes, 0);
        QCOMPARE(f.surface()->diagnostics().evaluatedTextBytes, 0);
    }

    void earlierSiblingFailureIsSilentAfterLaterSiblingFailed()
    {
        RpcFixture f;
        auto binding = f.bind(QJsonArray{call(QStringLiteral("first")), call(QStringLiteral("second"))});
        QCOMPARE(f.calls.size(), 2);
        f.fail(1);
        QVERIFY(binding.value().failure.has_value());
        QCOMPARE(f.errors.size(), 1);
        const auto firstFailure = binding.value().failure->functionCallId;
        f.fail(0);
        QCOMPARE(f.errors.size(), 1);
        QCOMPARE(binding.value().failure->functionCallId, firstFailure);
    }

    void pendingMountCountsItsRpcSubscription()
    {
        RpcFixture f;
        const QJsonObject root{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), call(QStringLiteral("remote"))}};
        f.processor->processMessages(envelope(QStringLiteral("updateComponents"),
            {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{root}}}));
        NodeResolver resolver(*f.surface());
        QCOMPARE(f.calls.size(), 1);
        QCOMPARE(f.surface()->subscriptionStats().functions, 1);
        QCOMPARE(resolver.subscriptionStats().functions, 1);
        QCOMPARE(resolver.rootNode()->subscriptionStats().functions, 1);
    }

    void cancelledUnansweredCheckKeepsItsPendingPressSemantics()
    {
        RpcFixture f;
        const QJsonObject rule{{QStringLiteral("condition"), call(QStringLiteral("check"))}};
        const QJsonObject action{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("submit")}}}};
        const QJsonObject button{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Button")}, {QStringLiteral("child"), QStringLiteral("label")},
                                 {QStringLiteral("action"), action}, {QStringLiteral("@checks"), QJsonArray{rule}}};
        const QJsonObject label{{QStringLiteral("id"), QStringLiteral("label")}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), QStringLiteral("Go")}};
        f.processor->processMessages(envelope(QStringLiteral("updateComponents"),
            {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{button, label}}}));
        NodeResolver resolver(*f.surface());
        QCOMPARE(f.calls.size(), 1);
        f.processor->cancelAgentCalls(); // The check has never returned a refusal.
        QVERIFY(resolver.rootNode()->props().value(QStringLiteral("isValid")).toBool());
        resolver.rootNode()->invokeAction(QStringLiteral("action"));
        QCOMPARE(f.calls.size(), 1);
        QCOMPARE(f.actions.size(), 1);
    }

    void firstSendMayChangeItsOwnModelArgument()
    {
        RpcFixture f;
        f.set(QStringLiteral("/argument"), 1);
        f.processor->setOutboundListener([&](QJsonObject message) {
            f.record(message);
            if (f.calls.size() == 1)
                f.set(QStringLiteral("/argument"), 2);
        });
        auto binding = f.bind(call(QStringLiteral("lookup"), {{QStringLiteral("value"), rpcPath(QStringLiteral("/argument"))}}));
        QCOMPARE(f.surface()->dataModel().get(JsonPointer::parse(QStringLiteral("/argument"))), QJsonValue(2));
        QCOMPARE(f.calls.size(), 2);
        f.answer(1, QStringLiteral("new"));
        QCOMPARE(binding.value().value, QJsonValue(QStringLiteral("new")));
    }

    void streamSubscriptionFailureAllowsLaterRecovery()
    {
        auto live = std::make_shared<StateSource<QJsonValue>>(QJsonValue(1));
        auto closed = std::make_shared<StateSource<QJsonValue>>(QJsonValue(2));
        closed->dispose();
        RpcFixture f(rpcCatalog({{QStringLiteral("pick"), [=](const QJsonObject &args,
                FunctionInvocationContext &) -> FunctionResult {
            return args.value(QStringLiteral("closed")).toBool() ? closed : live;
        }}}));
        f.set(QStringLiteral("/closed"), false);
        auto binding = f.bind(call(QStringLiteral("pick"), {{QStringLiteral("closed"), rpcPath(QStringLiteral("/closed"))}}));
        QCOMPARE(binding.value().value, QJsonValue(1));
        f.set(QStringLiteral("/closed"), true);
        f.set(QStringLiteral("/closed"), false);
        live->set(3);
        QCOMPARE(binding.value().value, QJsonValue(3));
    }

    void localFailureAbandonsDeferredSibling()
    {
        RpcFixture f;
        auto binding = f.bind(QJsonArray{call(QStringLiteral("first")), rpcQualified(QStringLiteral("second"), {}, QStringLiteral("missing"))});
        QVERIFY(binding.value().failure.has_value());
        QCOMPARE(f.calls.size(), 0);
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
    }

    void throwingCallerSettlesReentrantSubscriber()
    {
        RpcFixture f;
        std::optional<StateSubscription<Evaluation>> joined;
        detail::SurfaceAccess::setAgentFunctionCaller(*f.surface(), [&](QJsonObject, RpcCompletion) -> RpcHandle {
            joined.emplace(f.bind(call(QStringLiteral("shared"))));
            throw std::runtime_error("host send failed");
        });
        auto first = f.bind(call(QStringLiteral("shared")));
        QVERIFY(first.value().failure.has_value());
        QVERIFY(joined.has_value());
        QVERIFY(!joined->value().pending);
        QVERIFY(joined->value().failure.has_value());
    }

    void repeatedCallerCompletionCannotReplaceCachedAnswer()
    {
        RpcFixture f;
        RpcCompletion respond;
        detail::SurfaceAccess::setAgentFunctionCaller(*f.surface(), [&](QJsonObject, RpcCompletion done) {
            respond = std::move(done);
            return RpcHandle{};
        });
        auto first = f.bind(call(QStringLiteral("shared")));
        RpcResult result;
        result.functionCallId = QStringLiteral("invocation");
        result.value = 4;
        respond(result);
        QCOMPARE(first.value().value, QJsonValue(4));
        result.value = 9;
        respond(result);
        auto later = f.bind(call(QStringLiteral("shared")));
        QCOMPARE(later.value().value, QJsonValue(4));
    }

    void resolverDisposalDuringFirstRequestLeavesNoMount()
    {
        RpcFixture f;
        NodeResolver resolver(*f.surface());
        QVERIFY(!resolver.rootNode());
        f.processor->setOutboundListener([&](QJsonObject message) {
            f.record(message);
            if (message.contains(QStringLiteral("callAgentFunction")))
                resolver.dispose();
        });
        const QJsonObject root{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), call(QStringLiteral("lookup"))}};
        f.processor->processMessages(envelope(QStringLiteral("updateComponents"),
            {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{root}}}));
        QCOMPARE(f.calls.size(), 1);
        QVERIFY(!resolver.rootNode());
        QCOMPARE(f.surface()->subscriptionStats().functions, 0);
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
    }

    void synchronousFailureMustOverridePending()
    {
        RpcFixture f(rpcCatalog({{QStringLiteral("agentOnly"), rpcEcho}}, {}, {
            {QStringLiteral("agentOnly"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
        const auto condition = call(QStringLiteral("and"), {{QStringLiteral("values"), QJsonArray{
            call(QStringLiteral("remote")), call(QStringLiteral("agentOnly"))}}});
        auto binding = f.bind(condition, EvaluationUse::Check);
        QVERIFY(binding.value().failure);
        QVERIFY2(!binding.value().pending, "A known synchronous failure must not be presented as a pending check");
    }

    void synchronousFailureMustBlockPress()
    {
        RpcFixture f(rpcCatalog({{QStringLiteral("boom"), [](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { throw A2uiExpressionError(QStringLiteral("boom")); }}}));
        const auto condition = call(QStringLiteral("and"), {{QStringLiteral("values"), QJsonArray{
            call(QStringLiteral("remote")), call(QStringLiteral("boom"))}}});
        const QJsonObject button{
            {QStringLiteral("id"), QStringLiteral("root")},
            {QStringLiteral("component"), QStringLiteral("Button")},
            {QStringLiteral("child"), QStringLiteral("label")},
            {QStringLiteral("action"), QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("submit")}}}}},
            {QStringLiteral("@checks"), QJsonArray{QJsonObject{{QStringLiteral("condition"), condition}}}}};
        const QJsonObject label{{QStringLiteral("id"), QStringLiteral("label")},
            {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), QStringLiteral("Submit")}};
        f.processor->processMessages(envelope(QStringLiteral("updateComponents"), {
            {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{button, label}}}));
        NodeResolver resolver(*f.surface());
        QVERIFY(resolver.rootNode());
        QCOMPARE(f.calls.size(), 0);
        QVERIFY(!resolver.rootNode()->props().value(QStringLiteral("isValid")).toBool());
        QCOMPARE(resolver.rootNode()->props().value(QStringLiteral("validationErrors")).toList(),
                 QVariantList{QStringLiteral("boom")});
        resolver.rootNode()->invokeAction(QStringLiteral("action"), {}, ActivationIntent::UserGesture);
        QCOMPARE(f.actions.size(), 0);
    }

    void caughtTemplateBoundaryMustStillFailAgentCall()
    {
        int forbiddenRuns = 0;
        RpcFixture f(rpcCatalog({
            {QStringLiteral("blocked"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
                ++forbiddenRuns;
                return QJsonValue(QStringLiteral("private"));
            }},
            {QStringLiteral("renderWithFallback"), [](const QJsonObject &args, FunctionInvocationContext &context) -> FunctionResult {
                try { return context.formatString(args.value(QStringLiteral("value"))); }
                catch (const A2uiError &) { return QJsonValue(QStringLiteral("fallback")); }
            }}}, {}, {{QStringLiteral("renderWithFallback"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("agentOnly")}}}}));
        f.processor->processMessages(rpcInbound(QStringLiteral("renderWithFallback"), {
            {QStringLiteral("value"), QStringLiteral("${blocked()}")}}, QStringLiteral("s")));
        QCOMPARE(forbiddenRuns, 0);
        QCOMPARE(f.responses.size(), 1);
        const auto response = f.responses[0].toObject();
        QVERIFY(!response.contains(QStringLiteral("value")));
        QCOMPARE(response.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")), QJsonValue(QStringLiteral("INVALID_FUNCTION_CALL")));
    }

    void schemaOnlyDynamicNumberMatchesLocal()
    {
        const auto schema = QJsonDocument::fromJson("{\"type\":\"object\",\"properties\":{\"n\":{\"$ref\":\"common_types.json#/$defs/DynamicNumber\"}},\"required\":[\"n\"]}").object();
        RpcFixture f(rpcCatalog({{QStringLiteral("local"), rpcEcho}}, {{QStringLiteral("remote"), schema}}, {{QStringLiteral("local"), QJsonObject{{QStringLiteral("parameters"), schema}}}}));
        f.set(QStringLiteral("/n"), QStringLiteral("42"));
        auto local = f.bind(call(QStringLiteral("local"), {{QStringLiteral("n"), rpcPath(QStringLiteral("/n"))}}));
        QVERIFY(!local.value().failure);
        QCOMPARE(local.value().value.toObject().value(QStringLiteral("n")), QJsonValue(42));
        auto remote = f.bind(call(QStringLiteral("remote"), {{QStringLiteral("n"), rpcPath(QStringLiteral("/n"))}}));
        QVERIFY2(!remote.value().failure, remote.value().failure ? qPrintable(remote.value().failure->message) : "");
        QCOMPARE(f.calls.size(), 1);
        QCOMPARE(f.calls[0].toObject().value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("args")).toObject().value(QStringLiteral("n")), QJsonValue(42));
    }

    void schemaOnlyDynamicBooleanMatchesLocal()
    {
        const auto schema = QJsonDocument::fromJson("{\"type\":\"object\",\"properties\":{\"flag\":{\"$ref\":\"common_types.json#/$defs/DynamicBoolean\"}},\"required\":[\"flag\"]}").object();
        RpcFixture f(rpcCatalog({{QStringLiteral("local"), rpcEcho}}, {{QStringLiteral("remote"), schema}}, {{QStringLiteral("local"), QJsonObject{{QStringLiteral("parameters"), schema}}}}));
        f.set(QStringLiteral("/validation"), QJsonObject{{QStringLiteral("valid"), false}});
        const auto args = QJsonObject{{QStringLiteral("flag"), rpcPath(QStringLiteral("/validation"))}};
        auto local = f.bind(call(QStringLiteral("local"), args));
        QVERIFY(!local.value().failure);
        QCOMPARE(local.value().value.toObject().value(QStringLiteral("flag")), QJsonValue(false));
        auto remote = f.bind(call(QStringLiteral("remote"), args));
        QVERIFY2(!remote.value().failure, remote.value().failure ? qPrintable(remote.value().failure->message) : "");
        QCOMPARE(f.calls.size(), 1);
        QCOMPARE(f.calls[0].toObject().value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("args")).toObject().value(QStringLiteral("flag")), QJsonValue(false));
    }

    // Coercion applies to evaluated values, not to a literal of the wrong type.
    void schemaOnlyWrongLiteralMatchesLocal()
    {
        const auto schema = QJsonDocument::fromJson("{\"type\":\"object\",\"properties\":{\"flag\":{\"$ref\":\"common_types.json#/$defs/DynamicBoolean\"}},\"required\":[\"flag\"]}").object();
        RpcFixture f(rpcCatalog({{QStringLiteral("local"), rpcEcho}}, {{QStringLiteral("remote"), schema}}, {{QStringLiteral("local"), QJsonObject{{QStringLiteral("parameters"), schema}}}}));
        const auto args = QJsonObject{{QStringLiteral("flag"), QStringLiteral("yes")}};
        auto local = f.bind(call(QStringLiteral("local"), args));
        QVERIFY(local.value().failure);
        auto remote = f.bind(call(QStringLiteral("remote"), args));
        QVERIFY(remote.value().failure);
        QCOMPARE(f.calls.size(), 0);
    }

    void failedCallSurvivesEarlierLocalFailure()
    {
        RpcFixture f(rpcCatalog({{QStringLiteral("guard"), [](const QJsonObject &a, FunctionInvocationContext &) -> FunctionResult {
            if (a.value(QStringLiteral("bad")).toBool()) throw A2uiExpressionError(QStringLiteral("local failure"));
            return QJsonValue(1);
        }}}));
        f.set(QStringLiteral("/bad"), false);
        auto b = f.bind(QJsonObject{{QStringLiteral("a"), call(QStringLiteral("guard"), {{QStringLiteral("bad"), rpcPath(QStringLiteral("/bad"))}})}, {QStringLiteral("z"), call(QStringLiteral("remote"))}});
        QCOMPARE(f.calls.size(), 1);
         f.fail(0);
         QVERIFY(b.value().failure);
        f.set(QStringLiteral("/bad"), true);
         QVERIFY(b.value().failure);
        f.set(QStringLiteral("/bad"), false);
        QCOMPARE(f.calls.size(), 1); // The remote call's own arguments never changed.
        QVERIFY(b.value().failure);
    }

    void failedRemoteCheckStillBlocksAfterLocalError()
    {
        RpcFixture f(rpcCatalog({{QStringLiteral("guard"), [](const QJsonObject &a, FunctionInvocationContext &) -> FunctionResult {
            if (a.value(QStringLiteral("bad")).toBool()) throw A2uiExpressionError(QStringLiteral("local failure"));
            return QJsonValue(true);
        }}}));
        f.set(QStringLiteral("/bad"), false);
        const auto condition = call(QStringLiteral("and"), {{QStringLiteral("values"), QJsonArray{call(QStringLiteral("guard"), {{QStringLiteral("bad"), rpcPath(QStringLiteral("/bad"))}}), call(QStringLiteral("remote"))}}});
        const QJsonObject button{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Button")}, {QStringLiteral("child"), QStringLiteral("label")}, {QStringLiteral("action"), QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("submit")}}}}}, {QStringLiteral("@checks"), QJsonArray{QJsonObject{{QStringLiteral("condition"), condition}}}}};
        f.processor->processMessages(update({button, text(QStringLiteral("label"), QStringLiteral("Submit"))}));
        NodeResolver resolver(*f.surface());
         QCOMPARE(f.calls.size(), 1);
         f.fail(0);
        resolver.rootNode()->invokeAction(QStringLiteral("action"));
         QCOMPARE(f.actions.size(), 0);
        f.set(QStringLiteral("/bad"), true);
         f.set(QStringLiteral("/bad"), false);
        resolver.rootNode()->invokeAction(QStringLiteral("action"));
        QCOMPARE(f.actions.size(), 0);
    }

    void snapshotDoesNotKeepUnmountedPendingCallAlive()
    {
        RpcFixture f;
        auto binding = f.bind(call(QStringLiteral("remote")));
        const Evaluation snapshot = binding.value();
        QCOMPARE(f.processor->rpc().pendingCallCount(), 1);
        binding.handle.reset();
        QVERIFY(snapshot.pending); // A retained public value snapshot is allowed.
        QVERIFY(snapshot.callMemory.expired());
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
        QCOMPARE(f.clock.pending(), 0);
        QCOMPARE(f.surface()->dataModel().diagnostics().retainedExternalBytes, 0);
    }

    void snapshotDoesNotKeepUnmountedFailedCallCharged()
    {
        RpcFixture f;
        auto binding = f.bind(call(QStringLiteral("remote")));
        f.fail(0);
        const Evaluation snapshot = binding.value();
        QVERIFY(snapshot.failure);
        binding.handle.reset();
        QVERIFY(snapshot.callMemory.expired());
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
        QCOMPARE(f.surface()->dataModel().diagnostics().retainedExternalBytes, 0);
        QCOMPARE(f.surface()->diagnostics().evaluatedTextBytes, 0);
    }

    void remoteDynamicDefaultIsResolved()
    {
        const auto schema = QJsonDocument::fromJson("{\"type\":\"object\",\"properties\":{\"n\":{\"$ref\":\"common_types.json#/$defs/DynamicNumber\",\"default\":{\"@path\":\"/n\"}}}}").object();
        RpcFixture f(rpcCatalog({}, {{QStringLiteral("remote"), schema}}));
        f.set(QStringLiteral("/n"), 42);
        auto remote = f.bind(call(QStringLiteral("remote")));
        QVERIFY(!remote.value().failure);
         QCOMPARE(f.calls.size(), 1);
        QCOMPARE(f.calls[0].toObject().value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("args")).toObject().value(QStringLiteral("n")), QJsonValue(42));
    }
    void longAnsweredEventAlwaysFinishes()
    {
        RpcFixture f;
        QJsonObject context;
        for (int i = 0; i < 250; ++i)
            context.insert(QStringLiteral("entry%1").arg(i, 3, 10, QLatin1Char('0')), call(QStringLiteral("remote"), {{QStringLiteral("n"), i}}));
        f.processor->setOutboundListener([&](QJsonObject message) {
            f.record(message);
            if (message.contains(QStringLiteral("callAgentFunction")))
                f.answer(f.calls.size() - 1, true);
        });
        f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("complete")}, {QStringLiteral("context"), context}}}}, QStringLiteral("source"));
        QTRY_VERIFY(f.actions.size() == 1 || !f.errors.isEmpty());
        if (f.actions.isEmpty())
            QVERIFY(f.errors.first().toObject().value(QStringLiteral("message")).toString().contains(QStringLiteral("drain wave limit")));
        QCOMPARE(f.surface()->subscriptionStats().functions, 0);
        QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
    }

    void replacedActionCannotDispatchFromOldPress()
    {
        RpcFixture *fixture = nullptr;
        bool replace = false;
        auto button = [](QString name) {
            return QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Button")}, {QStringLiteral("child"), QStringLiteral("label")},
                {QStringLiteral("action"), QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), name}}}}},
                {QStringLiteral("@checks"), QJsonArray{QJsonObject{{QStringLiteral("condition"), call(QStringLiteral("predicate"))}}}}};
        };
        RpcFixture f(rpcCatalog({{QStringLiteral("predicate"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            if (std::exchange(replace, false))
                fixture->processor->processMessages(update({button(QStringLiteral("new"))}));
            return QJsonValue(true);
        }}}));
        fixture = &f;
        f.processor->processMessages(update({button(QStringLiteral("old")), text(QStringLiteral("label"), QStringLiteral("Go"))}));
        NodeResolver resolver(*f.surface());
        replace = true;
        resolver.rootNode()->invokeAction(QStringLiteral("action"));
        QCOMPARE(f.actions.size(), 0);
        resolver.rootNode()->invokeAction(QStringLiteral("action"));
        QCOMPARE(f.actions.size(), 1);
        QCOMPARE(f.actions.first().toObject().value(QStringLiteral("name")), QJsonValue(QStringLiteral("new")));
    }

    void resolverDestroyedDuringFirstRequestLeavesNoMount()
    {
        RpcFixture f;
        auto resolver = std::make_unique<NodeResolver>(*f.surface());
        f.processor->setOutboundListener([&](QJsonObject message) {
            f.record(message);
            if (message.contains(QStringLiteral("callAgentFunction")))
                resolver.reset();
        });
        f.processor->processMessages(update({text(QStringLiteral("root"), call(QStringLiteral("lookup")))}));
        QVERIFY(!resolver);
        QCOMPARE(f.surface()->subscriptionStats().functions, 0);
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
    }

    void ambientActivationIsClearedAndRestored()
    {
        QList<bool> ambient;
        RpcFixture f(rpcCatalog({{QStringLiteral("observe"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            ambient.append(UserActivationScope::active());
            return QJsonValue(true);
        }}}, {}, {{QStringLiteral("observe"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}}));
        UserActivationScope gesture(true);
        auto passive = f.bind(call(QStringLiteral("observe")));
        QCOMPARE(ambient, QList<bool>{false});
        QVERIFY(UserActivationScope::active());
        f.processor->processMessages(rpcInbound(QStringLiteral("observe")));
        QCOMPARE(ambient, (QList<bool>{false, false}));
        QVERIFY(UserActivationScope::active());
        f.action(call(QStringLiteral("observe"), {{QStringLiteral("wait"), call(QStringLiteral("remote"))}}));
        f.answer(0, true);
        QCOMPARE(ambient, (QList<bool>{false, false, false}));
        QVERIFY(UserActivationScope::active());
    }

    // A gesture on the stack must not lend itself to work it did not start.
    void hostCallbacksDoNotInheritAGesture()
    {
        RpcFixture f;
        f.set(QStringLiteral("/value"), 1);
        QList<bool> seen;
        auto binding = DataContext(f.surface()->dataModel(), {}, *f.surface()).subscribeDynamicValue(
            rpcPath(QStringLiteral("/value")), {EvaluationUse::Binding},
            [&](const Evaluation &) { seen.append(UserActivationScope::active()); });
        bool completed = false, resumedActive = true;
        f.surface()->dispatchAction({{QStringLiteral("functionCall"), call(QStringLiteral("remote"))}}, QStringLiteral("source"),
            ActionDispatchOptions{QVariant{}, [&](QJsonValue) { completed = true; resumedActive = UserActivationScope::active(); }}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
        {
            UserActivationScope gesture(true);
            f.set(QStringLiteral("/value"), 2);
            f.answer(0, 7);
            QVERIFY(UserActivationScope::active());
        }
        QVERIFY(seen.size() >= 2);
        QVERIFY(!seen.last());
        QVERIFY(completed);
        QVERIFY(!resumedActive);
    }

    void routingHandlerObservesNodeMessages()
    {
        conformance::Registry registry;
        conformance::registerProcessingHandlers(registry);
        conformance::Case test;
        test.suite = QStringLiteral("core/agent_function_routing.yaml");
        test.id = QStringLiteral("node_messages");
        test.data = QJsonDocument::fromJson("{\"action\":\"route_agent_function\",\"protocolVersion\":\"1.0\",\"catalogs\":[{\"catalogId\":\"routing\"}],\"surface\":{\"catalogId\":\"routing\"},\"steps\":[{\"as\":\"check\",\"evaluate\":{\"@call\":\"remote\"},\"expectOutbound\":[{\"@call\":\"remote\",\"catalogId\":\"routing\",\"args\":{}}],\"expectValues\":[true],\"expectValidationErrors\":[[]]},{\"respond\":{\"call\":0,\"value\":false},\"expectValues\":[false],\"expectValidationErrors\":[[\"Check failed\"]]}]}").object();
        const auto handler = registry.handler(test);
        QVERIFY(handler);
        try {
            QCOMPARE((*handler)(test).status, QStringLiteral("passed"));
        } catch (const std::exception &error) {
            QFAIL(error.what());
        }
    }

    void snapshotDoesNotOwnLastMountOnDestruction()
    {
        RpcFixture f;
        Evaluation saved;
        {
            auto mount = f.bind(call(QStringLiteral("remote")));
            saved = mount.value();
        }
        QVERIFY(saved.pending);
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
        QCOMPARE(f.surface()->dataModel().diagnostics().retainedExternalBytes, 0);
    }

    void cancelledChecksPreserveAllThreeOutcomes()
    {
        for (int outcome = 0; outcome < 3; ++outcome) {
            RpcFixture f;
            const auto condition = call(QStringLiteral("remote"));
            auto mount = f.bind(condition, EvaluationUse::Check);
            if (outcome == 0) f.answer(0, true);
            if (outcome == 1) f.fail(0);
            f.processor->cancelAgentCalls();
            EvaluationOptions options{EvaluationUse::Check};
            options.remoteSnapshot = true;
            options.memory = mount.value().callMemory.lock();
            DataContext data(f.surface()->dataModel(), {}, *f.surface());
            const auto props = data.evaluateChecks({QJsonObject{{QStringLiteral("condition"), condition}}}, options);
            QCOMPARE(props.value(QStringLiteral("isValid")).toBool(), outcome != 1);
            QCOMPARE(f.calls.size(), 1);
            const auto changed = call(QStringLiteral("remote"), {{QStringLiteral("n"), 2}});
            QVERIFY(data.evaluateChecks({QJsonObject{{QStringLiteral("condition"), changed}}}, options).value(QStringLiteral("isValid")).toBool());
            QCOMPARE(f.calls.size(), 1);
        }
    }

    void dynamicDefaultActionDoesNotRepeatEarlierEffects()
    {
        int effects = 0;
        const auto schema = QJsonDocument::fromJson("{\"type\":\"object\",\"properties\":{\"n\":{\"$ref\":\"common_types.json#/$defs/DynamicNumber\",\"default\":{\"@call\":\"effect\"}},\"wait\":{} }}").object();
        RpcFixture f(rpcCatalog({{QStringLiteral("effect"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            ++effects;
            return QJsonValue(42);
        }}}, {{QStringLiteral("remote"), schema}}));
        f.action(call(QStringLiteral("remote"), {{QStringLiteral("wait"), call(QStringLiteral("nested"))}}));
        QCOMPARE(effects, 1);
        QCOMPARE(f.calls.size(), 1);
        f.answer(0, true);
        QCOMPARE(effects, 1);
        QCOMPARE(f.calls.size(), 2);
        QCOMPARE(f.calls.last().toObject().value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("args")).toObject().value(QStringLiteral("n")), QJsonValue(42));
        f.answer(1, true);
        QCOMPARE(f.surface()->diagnostics().retainedActionBytes, 0);
    }

    void nodeDestroyedDuringReplacementDoesNotReturnDanglingRoot()
    {
        RpcFixture f;
        f.processor->processMessages(update({text(QStringLiteral("root"), QStringLiteral("initial"))}));
        NodeResolver resolver(*f.surface());
        f.processor->setOutboundListener([&](QJsonObject message) {
            f.record(message);
            if (message.contains(QStringLiteral("callAgentFunction")))
                delete resolver.rootNode();
        });
        f.processor->processMessages(update({text(QStringLiteral("root"), call(QStringLiteral("lookup")))}));
        QVERIFY(!resolver.rootNode());
        QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
        QCOMPARE(f.surface()->subscriptionStats().functions, 0);
    }

};
QTEST_GUILESS_MAIN(RpcEvaluationTest)
#include "tst_rpc_evaluation.moc"
