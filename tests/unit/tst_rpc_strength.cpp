// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include <core/processing/messageprocessor.h>
#include <core/datamodel/datacontext.h>
#include <core/resolution/node.h>
#include <QElapsedTimer>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>
#include <random>
#include <stdexcept>

using namespace a2ui;

static QJsonObject envelope(QString kind, QJsonObject body)
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {kind, body}};
}

static QJsonObject call(QString name, QJsonObject args = {})
{
    return {{QStringLiteral("@call"), name}, {QStringLiteral("args"), args}};
}

static QJsonObject text(QString id, QJsonValue value)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("component"), QStringLiteral("Text")},
        {QStringLiteral("text"), value}};
}

static QJsonObject create(QJsonArray components = {})
{
    QJsonObject body{{QStringLiteral("surfaceId"), QStringLiteral("s")},
        {QStringLiteral("catalogId"), QStringLiteral("basic")}};
    if (!components.isEmpty()) body.insert(QStringLiteral("components"), components);
    return envelope(QStringLiteral("createSurface"), body);
}

static QJsonObject update(QJsonArray components)
{
    return envelope(QStringLiteral("updateComponents"), {{QStringLiteral("surfaceId"), QStringLiteral("s")},
        {QStringLiteral("components"), components}});
}

#include "rpc_helpers.h"

static QJsonObject checkedButton(QJsonObject condition)
{
    return {{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Button")},
        {QStringLiteral("child"), QStringLiteral("label")},
        {QStringLiteral("action"), QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("submit")}}}}},
        {QStringLiteral("@checks"), QJsonArray{QJsonObject{{QStringLiteral("condition"), condition},
            {QStringLiteral("message"), QStringLiteral("Refused")}}}}};
}

class RpcStrengthTest : public QObject {
    Q_OBJECT
private slots:
    void pendingCheckNodeProps();
    void changedCheckArgumentBeforePublication();
    void mountedAnswerRefreshAfterEviction();
    void failedEqualCallRemountRetries();
    void distinctRequestKeys_data();
    void distinctRequestKeys();
    void distinctCatalogKeys();
    void eventEntriesHaveSeparateMemoPositions();
    void completionReplacesActionAtCapacity();
    void actionAdmissionAtCapacity();
    void throwingContinuationSchedulerRecovers();
    void errorTruncationPreservesSurrogates_data();
    void errorTruncationPreservesSurrogates();
    void failedSiblingCancelsUnusedPendingCall();
    void inboundStructuralMutations();
};

// Mutation 1; also covers the pending-state propagation repaired by S4.
void RpcStrengthTest::pendingCheckNodeProps()
{
    RpcFixture f;
    f.processor->processMessages(update({checkedButton(call(QStringLiteral("check"))),
        text(QStringLiteral("label"), QStringLiteral("Submit"))}));
    NodeResolver resolver(*f.surface());
    QVERIFY(resolver.rootNode());
    QCOMPARE(f.calls.size(), 1);
    const auto pending = resolver.rootNode()->props();
    QVERIFY(pending.value(QStringLiteral("isValid")).toBool());
    QVERIFY(pending.value(QStringLiteral("validationErrors")).toStringList().isEmpty());
    QVERIFY(pending.value(QStringLiteral("validationResults")).toList().isEmpty());
    f.answer(0, false);
    QVERIFY(!resolver.rootNode()->props().value(QStringLiteral("isValid")).toBool());
    QCOMPARE(resolver.rootNode()->props().value(QStringLiteral("validationErrors")).toStringList(),
        QStringList{QStringLiteral("Refused")});
}

// Mutation 2: press snapshots must compare the newly committed arguments.
void RpcStrengthTest::changedCheckArgumentBeforePublication()
{
    RpcFixture f;
    f.set(QStringLiteral("/value"), 1);
    f.processor->processMessages(update({checkedButton(call(QStringLiteral("check"),
        {{QStringLiteral("value"), rpcPath(QStringLiteral("/value"))}})),
        text(QStringLiteral("label"), QStringLiteral("Submit"))}));
    NodeResolver resolver(*f.surface());
    QCOMPARE(f.calls.size(), 1);
    f.answer(0, false);
    resolver.rootNode()->invokeAction(u"action", {}, ActivationIntent::UserGesture);
    QCOMPARE(f.actions.size(), 0);
    {
        ReactiveBatch batch(detail::SurfaceAccess::scheduler(*f.surface()));
        f.set(QStringLiteral("/value"), 2);
        QCOMPARE(f.calls.size(), 1);
        resolver.rootNode()->invokeAction(u"action", {}, ActivationIntent::UserGesture);
        QCOMPARE(f.calls.size(), 1);
    }
    QCOMPARE(f.actions.size(), 1);
    QCOMPARE(f.calls.size(), 2);
    QCOMPARE(f.calls[1].toObject().value(QStringLiteral("callFunction")).toObject()
        .value(QStringLiteral("args")).toObject().value(QStringLiteral("value")), QJsonValue(2));
}

// Mutation 3: an evicted mounted answer survives a real dependency refresh.
void RpcStrengthTest::mountedAnswerRefreshAfterEviction()
{
    RpcFixture f;
    f.set(QStringLiteral("/label"), QStringLiteral("before"));
    const QJsonObject expression{{QStringLiteral("answer"), call(QStringLiteral("remote"))},
        {QStringLiteral("label"), rpcPath(QStringLiteral("/label"))}};
    auto original = f.bind(expression);
    f.answer(0, 17);
    for (int i = 0; i <= limits::RpcCacheEntries; ++i) {
        auto other = f.bind(call(QStringLiteral("evict"), {{QStringLiteral("i"), i}}));
        f.answer(f.calls.size() - 1, i);
    }
    const auto sent = f.calls.size();
    f.set(QStringLiteral("/label"), QStringLiteral("after"));
    QCOMPARE(f.calls.size(), sent);
    QVERIFY(!original.value().pending);
    QCOMPARE(original.value().value.toObject().value(QStringLiteral("answer")), QJsonValue(17));
    QCOMPARE(original.value().value.toObject().value(QStringLiteral("label")), QJsonValue(QStringLiteral("after")));
}

// Mutation 4: keep the failed mount alive while mounting an equal call.
void RpcStrengthTest::failedEqualCallRemountRetries()
{
    RpcFixture f;
    auto failed = f.bind(call(QStringLiteral("remote")));
    f.fail(0);
    QVERIFY(failed.value().failure);
    auto retry = f.bind(call(QStringLiteral("remote")));
    QCOMPARE(f.calls.size(), 2);
    QVERIFY(retry.value().pending);
    QVERIFY(f.id(0) != f.id(1));
    f.answer(1, 23);
    QCOMPARE(retry.value().value, QJsonValue(23));
    QVERIFY(failed.value().failure);
}

void RpcStrengthTest::actionAdmissionAtCapacity()
{
    RpcFixture f;
    auto button = checkedButton(QJsonObject{});
    button.remove(QStringLiteral("@checks"));
    button.insert(QStringLiteral("action"), QJsonObject{{QStringLiteral("functionCall"), call(QStringLiteral("remote"))}});
    f.processor->processMessages(update({button, text(QStringLiteral("label"), QStringLiteral("Go"))}));
    NodeResolver resolver(*f.surface());
    for (int i = 0; i < limits::WaitingActions; ++i)
        QVERIFY(resolver.rootNode()->invokeAction(u"action"));
    QCOMPARE(f.calls.size(), limits::WaitingActions);
    QVERIFY(!resolver.rootNode()->invokeAction(u"action"));
    QCOMPARE(f.calls.size(), limits::WaitingActions);
    QCOMPARE(f.errors.last().toObject().value(QStringLiteral("code")).toString(), QStringLiteral("EXPRESSION_ERROR"));
    // Admission survives a later remote failure and frees its waiting slot.
    f.fail(0);
    QVERIFY(resolver.rootNode()->invokeAction(u"action"));
    QCOMPARE(f.calls.size(), limits::WaitingActions + 1);
    button.insert(QStringLiteral("action"), QJsonObject{{QStringLiteral("functionCall"), call(QStringLiteral("openUrl"))}});
    f.processor->processMessages(update({button, text(QStringLiteral("label"), QStringLiteral("Go"))}));
    QVERIFY(resolver.rootNode()->invokeAction(u"action")); // Accepted, then fails evaluation.
}

// Mutations 5-7: exact fractional values, Unicode and array positions matter.
void RpcStrengthTest::distinctRequestKeys_data()
{
    QTest::addColumn<QJsonValue>("first");
    QTest::addColumn<QJsonValue>("second");
    QTest::newRow("nested-fractions") << QJsonValue(QJsonArray{QJsonArray{1.25}})
        << QJsonValue(QJsonArray{QJsonArray{1.75}});
    QTest::newRow("unicode-normalization") << QJsonValue(QString::fromUtf8("\xc3\xa9"))
        << QJsonValue(QString::fromUtf8("e\xcc\x81"));
    QTest::newRow("array-tail") << QJsonValue(QJsonArray{1, 2}) << QJsonValue(QJsonArray{1, 3});
    QTest::newRow("array-permutation") << QJsonValue(QJsonArray{1, 2, 3}) << QJsonValue(QJsonArray{1, 3, 2});
}

void RpcStrengthTest::distinctRequestKeys()
{
    QFETCH(QJsonValue, first);
    QFETCH(QJsonValue, second);
    RpcFixture f;
    const auto a = call(QStringLiteral("remote"), {{QStringLiteral("value"), first}});
    const auto b = call(QStringLiteral("remote"), {{QStringLiteral("value"), second}});
    auto left = f.bind(a);
    auto right = f.bind(b);
    QCOMPARE(f.calls.size(), 2);
    QVERIFY(f.id(0) != f.id(1));
    f.answer(0, QStringLiteral("left"));
    QVERIFY(right.value().pending);
    f.answer(1, QStringLiteral("right"));
    QCOMPARE(left.value().value, QJsonValue(QStringLiteral("left")));
    QCOMPARE(right.value().value, QJsonValue(QStringLiteral("right")));
    auto cachedLeft = f.bind(a);
    auto cachedRight = f.bind(b);
    QCOMPARE(f.calls.size(), 2);
    QCOMPARE(cachedLeft.value().value, QJsonValue(QStringLiteral("left")));
    QCOMPARE(cachedRight.value().value, QJsonValue(QStringLiteral("right")));
}

// Mutation 8: the surface must have both catalogs at creation time.
void RpcStrengthTest::distinctCatalogKeys()
{
    RpcFixture f;
    auto document = Catalog::basic(QStringLiteral("other")).api().document();
    f.processor->addCatalog(Catalog(CatalogApi::fromJson(document)));
    f.remove();
    f.processor->processMessages(create());
    auto first = f.bind(rpcQualified(QStringLiteral("remote")));
    auto second = f.bind(rpcQualified(QStringLiteral("remote"), {}, QStringLiteral("other")));
    QCOMPARE(f.calls.size(), 2);
    f.answer(0, QStringLiteral("basic-answer"));
    QVERIFY(second.value().pending);
    f.answer(1, QStringLiteral("other-answer"));
    QCOMPARE(first.value().value, QJsonValue(QStringLiteral("basic-answer")));
    QCOMPARE(second.value().value, QJsonValue(QStringLiteral("other-answer")));
    auto cached = f.bind(rpcQualified(QStringLiteral("remote"), {}, QStringLiteral("other")));
    QCOMPARE(cached.value().value, QJsonValue(QStringLiteral("other-answer")));
    QCOMPARE(f.calls.size(), 2);
}

// Mutation 9: use map order deliberately; declared event order is F4's scope.
void RpcStrengthTest::eventEntriesHaveSeparateMemoPositions()
{
    RpcFixture f(rpcCatalog({{QStringLiteral("local"), [](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult {
        return args.value(QStringLiteral("value"));
    }}}));
    f.set(QStringLiteral("/a"), QStringLiteral("first"));
    f.set(QStringLiteral("/b"), QStringLiteral("second"));
    f.set(QStringLiteral("/c"), QStringLiteral("message"));
    const QJsonObject context{{QStringLiteral("aRemote"), call(QStringLiteral("remote"))},
        {QStringLiteral("bLocal"), call(QStringLiteral("local"), {{QStringLiteral("value"), rpcPath(QStringLiteral("/a"))}})},
        {QStringLiteral("cLocal"), call(QStringLiteral("local"), {{QStringLiteral("value"), rpcPath(QStringLiteral("/b"))}})}};
    f.surface()->dispatchAction({{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("memo")},
        {QStringLiteral("context"), context}, {QStringLiteral("userMessage"), call(QStringLiteral("local"),
            {{QStringLiteral("value"), rpcPath(QStringLiteral("/c"))}})}}}}, QStringLiteral("source"));
    QCOMPARE(f.calls.size(), 1);
    f.answer(0, QStringLiteral("remote"));
    QCOMPARE(f.actions.size(), 1);
    const auto action = f.actions.first().toObject();
    QCOMPARE(action.value(QStringLiteral("context")), QJsonValue(QJsonObject{
        {QStringLiteral("aRemote"), QStringLiteral("remote")}, {QStringLiteral("bLocal"), QStringLiteral("first")},
        {QStringLiteral("cLocal"), QStringLiteral("second")}}));
    QCOMPARE(action.value(QStringLiteral("userMessage")), QJsonValue(QStringLiteral("message")));
}

// Mutation 10: the callback must see its slot and quota already released.
void RpcStrengthTest::completionReplacesActionAtCapacity()
{
    RpcFixture f;
    bool completed = false;
    qsizetype slotsAtCompletion = -1;
    qsizetype bytesAtCompletion = -1;
    const auto lifetime = detail::SurfaceAccess::lifetime(*f.surface()).lock();
    f.surface()->dispatchAction({{QStringLiteral("functionCall"), call(QStringLiteral("remote"),
        {{QStringLiteral("i"), 0}})}}, QStringLiteral("source"), ActionDispatchOptions{QVariant{}, [&](QJsonValue value) {
        completed = value == QJsonValue(7);
        slotsAtCompletion = qsizetype(lifetime->actions.size());
        bytesAtCompletion = f.surface()->diagnostics().retainedActionBytes;
        f.action(call(QStringLiteral("replacement")));
    }}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
    for (int i = 1; i < limits::WaitingActions; ++i)
        f.action(call(QStringLiteral("remote"), {{QStringLiteral("i"), i}}));
    QCOMPARE(f.calls.size(), limits::WaitingActions);
    const auto totalBytes = f.surface()->diagnostics().retainedActionBytes;
    f.answer(0, 7);
    QVERIFY(completed);
    QCOMPARE(slotsAtCompletion, limits::WaitingActions - 1);
    QVERIFY(bytesAtCompletion < totalBytes);
    QCOMPARE(f.calls.size(), limits::WaitingActions + 1);
    QCOMPARE(f.processor->rpc().pendingCallCount(), limits::WaitingActions);
    QVERIFY(f.errors.isEmpty());
    f.remove();
    QCOMPARE(lifetime->actionBytes, 0);
    QCOMPARE(f.clock.pending(), 0);
}

// Mutation 13: inject only continuation failure; ordinary timeout timers work.
void RpcStrengthTest::throwingContinuationSchedulerRecovers()
{
    rpc_test::Clock clock;
    const auto timer = clock.scheduler();
    int schedulerFailures = 0;
    ProcessorOptions options;
    options.rpcScheduler = [&](std::chrono::milliseconds delay, std::function<void()> run) {
        if (delay.count() == 0) {
            ++schedulerFailures;
            throw std::runtime_error("injected continuation scheduler failure");
        }
        return timer(delay, std::move(run));
    };
    MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))}, options);
    processor.processMessages(create());
    int sent = 0;
    int completed = 0;
    int failed = 0;
    QSet<QString> sentIds, completedIds;
    constexpr int target = 160;
    std::vector<RpcHandle> handles;
    processor.setOutboundListener([&](QJsonObject message) {
        validateOutbound(message);
        const auto request = message.value(QStringLiteral("callAgentFunction")).toObject();
        if (request.isEmpty()) return;
        ++sent;
        const auto id = request.value(QStringLiteral("functionCallId")).toString();
        QVERIFY(!sentIds.contains(id));
        sentIds.insert(id);
        processor.processMessages(envelope(QStringLiteral("agentFunctionResponse"), {
            {QStringLiteral("functionCallId"), request.value(QStringLiteral("functionCallId"))},
            {QStringLiteral("value"), 1}}));
    });
    std::function<void(RpcResult)> next;
    next = [&](RpcResult result) {
        if (result.error) { ++failed; return; }
        QCOMPARE(result.value, QJsonValue(1));
        QVERIFY(!completedIds.contains(result.functionCallId));
        completedIds.insert(result.functionCallId);
        ++completed;
        if (completed < target)
            handles.push_back(processor.callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), next));
    };
    handles.push_back(processor.callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")), next));
    QVERIFY(schedulerFailures > 0);
    QVERIFY(completed > 0 && completed < target);
    // Recovery must make progress using the dispatcher alone, without any
    // unrelated send to restart the queue.
    QTRY_COMPARE(completed, target);
    QCOMPARE(failed, 0);
    QCOMPARE(sent, target);
    QCOMPARE(handles.size(), size_t(target));
    QCOMPARE(sentIds, completedIds);
    QCOMPARE(processor.rpc().pendingCallCount(), 0);
    QCOMPARE(processor.rpc().pendingRequestBytes(), 0);
    QCOMPARE(clock.pending(), 0);
}

// Mutation 14: cover both cutting a pair and retaining a whole pair at the cap.
void RpcStrengthTest::errorTruncationPreservesSurrogates_data()
{
    QTest::addColumn<int>("prefix");
    QTest::newRow("cut-after-high") << int(limits::RpcErrorMessageUnits - 1);
    QTest::newRow("complete-pair-at-limit") << int(limits::RpcErrorMessageUnits - 2);
}

void RpcStrengthTest::errorTruncationPreservesSurrogates()
{
    QFETCH(int, prefix);
    RpcFixture f;
    std::optional<RpcResult> result;
    auto handle = f.processor->callAgentFunction(QStringLiteral("s"), rpcQualified(QStringLiteral("remote")),
        [&](RpcResult r) { result = std::move(r); });
    const auto pair = QString::fromUtf8("\xf0\x9f\x98\x80");
    f.fail(0, QString(prefix, QLatin1Char('x')) + pair + QStringLiteral("tail"));
    QVERIFY(result && result->error);
    const auto expected = QString(prefix, QLatin1Char('x'))
        + (prefix + pair.size() <= limits::RpcErrorMessageUnits ? pair : QString{});
    QCOMPARE(result->error->message, expected);
    QVERIFY(rpcJsonBytes(result->error->message, 20000) > 0);
}

// Mutation 15: assert cleanup before an unused sibling gets any reply.
void RpcStrengthTest::failedSiblingCancelsUnusedPendingCall()
{
    RpcFixture f;
    auto binding = f.bind(QJsonObject{{QStringLiteral("a"), call(QStringLiteral("first"))},
        {QStringLiteral("b"), call(QStringLiteral("unused"))}});
    QCOMPARE(f.calls.size(), 2);
    QCOMPARE(f.clock.pending(), 2);
    f.fail(0);
    QVERIFY(binding.value().failure);
    QCOMPARE(f.processor->rpc().pendingCallCount(), 0);
    QCOMPARE(f.processor->rpc().pendingRequestBytes(), 0);
    QCOMPARE(f.clock.pending(), 0);
    const auto errors = f.errors.size();
    f.answer(1, 99);
    QCOMPARE(f.errors.size(), errors);
    QVERIFY(binding.value().failure);
}

// Each mutation starts from a real v1.0 envelope. The category cycles guarantee
// coverage; the seeds vary values, envelope kinds, wrappers and entry points.
void RpcStrengthTest::inboundStructuralMutations()
{
    QElapsedTimer elapsed;
    elapsed.start();
    const auto objectSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}};
    const auto catalog = rpcCatalog({{QStringLiteral("echo"), rpcEcho}},
        {{QStringLiteral("remote"), objectSchema}},
        {{QStringLiteral("echo"), QJsonObject{{QStringLiteral("allowedCallers"), QStringLiteral("rendererOrAgent")}}}});
    int steps = 0;
    int checkedCalls = 0;
    int byteSteps = 0;
    int valueSteps = 0;
    for (const quint32 seed : {0xa2b17011U, 0x5eed1024U}) {
        std::mt19937 random(seed);
        rpc_test::Clock clock;
        ProcessorOptions options;
        options.rpcScheduler = clock.scheduler();
        MessageProcessor processor({catalog}, options);
        std::vector<std::unique_ptr<NodeResolver>> resolvers;
        QList<QPointer<SurfaceModel>> surfaces;
        QString outboundFailure;
        QMap<QString, int> responses;
        QStringList requestIds;
        processor.setOutboundListener([&](QJsonObject message) {
            try {
                // This compiles and checks the bundled renderer_to_agent.json,
                // with its negotiated-catalog FunctionCall placeholder bound.
                validateOutbound(message);
            } catch (const std::exception &error) {
                if (outboundFailure.isEmpty()) outboundFailure = QString::fromUtf8(error.what());
            } catch (...) {
                if (outboundFailure.isEmpty()) outboundFailure = QStringLiteral("Unknown outbound validation exception");
            }
            if (message.contains(QStringLiteral("rendererFunctionResponse"))) {
                const auto id = message.value(QStringLiteral("rendererFunctionResponse")).toObject()
                    .value(QStringLiteral("functionCallId")).toString();
                ++responses[id];
            }
            if (message.contains(QStringLiteral("callAgentFunction")))
                requestIds.append(message.value(QStringLiteral("callAgentFunction")).toObject()
                    .value(QStringLiteral("functionCallId")).toString());
        });
        connect(&processor.model(), &SurfaceGroupModel::surfaceAdded, this, [&](SurfaceModel *surface) {
            surfaces.append(surface);
            resolvers.push_back(std::make_unique<NodeResolver>(*surface));
        });
        const auto initial = [&] {
            auto message = create({text(QStringLiteral("root"), call(QStringLiteral("remote"),
                {{QStringLiteral("value"), rpcPath(QStringLiteral("/value"))}}))});
            auto body = message.value(QStringLiteral("createSurface")).toObject();
            body.insert(QStringLiteral("dataModel"), QJsonObject{{QStringLiteral("value"), 1},
                {QStringLiteral("rows"), QJsonArray{QStringLiteral("a"), QStringLiteral("b")}}});
            message.insert(QStringLiteral("createSurface"), body);
            return message;
        };
        // Return a violation instead of throwing/asserting in a callback: the
        // delivery layer intentionally catches host callback exceptions.
        const auto submit = [&](QJsonValue value, bool bytes, QByteArray raw = {}) -> QString {
            QStringList expected;
            QJsonValue parsed = value;
            if (!raw.isEmpty()) {
                const auto document = QJsonDocument::fromJson(raw);
                parsed = document.isArray() ? QJsonValue(document.array()) : QJsonValue(document.object());
            }
            try {
                for (const auto &message : parseAll(parsed)) {
                    if (const auto *request = std::get_if<CallRendererFunctionMessage>(&message))
                        expected.append(request->functionCallId);
                }
            } catch (const A2uiError &) {
                // A structurally invalid envelope has no response obligation.
            } catch (const std::exception &error) {
                return QStringLiteral("parseAll escaped A2uiError: ") + QString::fromUtf8(error.what());
            } catch (...) {
                return QStringLiteral("parseAll escaped an unknown exception");
            }
            const auto before = responses;
            try {
                if (bytes) {
                    ++byteSteps;
                    if (raw.isEmpty()) {
                        if (value.isArray()) raw = QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact);
                        else raw = QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact);
                    }
                    processor.processBytes(raw);
                } else {
                    ++valueSteps;
                    processor.processMessages(value);
                }
            } catch (const A2uiError &) {
            } catch (const std::exception &error) {
                return QStringLiteral("Inbound path escaped A2uiError: ") + QString::fromUtf8(error.what());
            } catch (...) {
                return QStringLiteral("Inbound path escaped an unknown exception");
            }
            if (!outboundFailure.isEmpty()) return outboundFailure;
            QMap<QString, int> obligations;
            for (const auto &id : expected) ++obligations[id];
            for (auto it = obligations.begin(); it != obligations.end(); ++it) {
                checkedCalls += it.value();
                if (responses.value(it.key()) - before.value(it.key()) != it.value())
                    return QStringLiteral("Expected exactly %1 response(s) for %2; got %3")
                        .arg(it.value()).arg(it.key()).arg(responses.value(it.key()) - before.value(it.key()));
            }
            for (auto it = responses.begin(); it != responses.end(); ++it) {
                if (it.value() - before.value(it.key()) != obligations.value(it.key()))
                    return QStringLiteral("Unexpected/duplicate renderer response for ") + it.key();
            }
            if (processor.rpc().pendingCallCount() > limits::PendingAgentCalls
                || processor.rpc().pendingRequestBytes() > limits::PendingRequestBytes
                || clock.pending() > limits::PendingAgentCalls + 1)
                return QStringLiteral("Processor pending/timer budget exceeded");
            // DFS paths only retain one active path, not every visited sibling.
            if (processor.diagnostics().inspectionPathBytes > options.limits.maxBytes * 4)
                return QStringLiteral("Inspection path budget exceeded");
            for (const auto &surface : surfaces) {
                if (!surface) continue;
                const auto data = surface->dataModel().diagnostics();
                const auto diagnostics = surface->diagnostics();
                if (data.accountedBytes < 0 || data.accountedBytes > options.limits.maxDataModelBytes
                    || data.retainedExternalBytes < 0 || data.retainedExternalBytes > options.limits.maxDataModelBytes
                    || diagnostics.evaluatedTextBytes < 0 || diagnostics.evaluatedTextBytes > options.limits.maxEvaluatedTextBytes
                    || diagnostics.retainedActionBytes < 0 || diagnostics.retainedActionBytes > limits::WaitingActionBytes
                    || surface->subscriptionStats().total() > limits::Listeners)
                    return QStringLiteral("Surface diagnostics exceeded a budget");
                if (const auto lifetime = detail::SurfaceAccess::lifetime(*surface).lock()) {
                    if (lifetime->actions.size() > size_t(limits::WaitingActions))
                        return QStringLiteral("Waiting action slot budget exceeded");
                    if (lifetime->agentCalls && (lifetime->agentCalls->answers.size() > size_t(limits::RpcCacheEntries)
                        || lifetime->agentCalls->bytes > limits::RpcCacheBytes))
                        return QStringLiteral("Answer cache budget exceeded");
                }
                if (surface->isDisposed() && (surface->subscriptionStats().total() != 0
                    || data.accountedBytes != 0 || data.retainedExternalBytes != 0
                    || diagnostics.evaluatedTextBytes != 0 || diagnostics.retainedActionBytes != 0))
                    return QStringLiteral("Deleted surface retained subscriptions or bytes");
            }
            for (const auto &resolver : resolvers) {
                if (resolver->diagnostics().mountedNodeCount > limits::MountedNodes
                    || resolver->subscriptionStats().total() > limits::Listeners)
                    return QStringLiteral("Resolver node/subscription budget exceeded");
            }
            return {};
        };
        auto failure = submit(initial(), false);
        QVERIFY2(failure.isEmpty(), qPrintable(failure));
        QVERIFY(!resolvers.empty());
        QVERIFY(resolvers.back()->rootNode());
        for (int step = 0; step < 144; ++step) {
            const auto id = QStringLiteral("fuzz-%1-%2").arg(seed).arg(step);
            const QJsonObject dataUpdate = envelope(QStringLiteral("updateDataModel"), {
                {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), QStringLiteral("/value")},
                {QStringLiteral("value"), int(random() % 100)}});
            const auto rpc = rpcInbound(QStringLiteral("echo"), {{QStringLiteral("value"), int(random() % 100)}},
                QStringLiteral("s"), id);
            const QJsonObject deletion = envelope(QStringLiteral("deleteSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}});
            const QList<QJsonObject> bases{initial(), dataUpdate, update({text(QStringLiteral("root"), rpcPath(QStringLiteral("/value")))}),
                deletion, rpc, envelope(QStringLiteral("agentFunctionResponse"), {
                    {QStringLiteral("functionCallId"), QStringLiteral("unknown-%1").arg(random())}, {QStringLiteral("value"), 1}})};
            QJsonValue input = bases[int(random() % quint32(bases.size()))];
            QByteArray raw;
            const int category = step % 18;
            switch (category) {
            case 0: {
                auto object = input.toObject();
                object.insert(QStringLiteral("version"), QJsonArray{1, 0});
                input = object;
                break;
            }
            case 1: {
                auto object = input.toObject();
                object.remove(QStringLiteral("version"));
                input = object;
                break;
            }
            case 2: {
                auto object = input.toObject();
                object.insert(QStringLiteral("unexpected"), int(random()));
                input = object;
                break;
            }
            case 3: {
                QJsonValue nested(int(random() % 100));
                for (int depth = 0; depth < 55 + int(random() % 5); ++depth) nested = QJsonArray{nested};
                auto object = dataUpdate;
                auto body = object.value(QStringLiteral("updateDataModel")).toObject();
                body.insert(QStringLiteral("value"), nested);
                object.insert(QStringLiteral("updateDataModel"), body);
                input = object;
                break;
            }
            case 4:
                input = rpcInbound(QStringLiteral("echo"), {{QStringLiteral("value"), QString(70000 + int(random() % 100), QLatin1Char('x'))}}, QStringLiteral("s"), id);
                break;
            case 5:
                input = update({text(QStringLiteral("root"), QStringLiteral("one")), text(QStringLiteral("root"), QStringLiteral("two"))});
                break;
            case 6: {
                const QStringList paths{QStringLiteral("/bad~2escape"), QStringLiteral("/__proto__/x"), QStringLiteral("/constructor"), QStringLiteral("relative")};
                auto object = dataUpdate;
                auto body = object.value(QStringLiteral("updateDataModel")).toObject();
                body.insert(QStringLiteral("path"), paths[int(random() % quint32(paths.size()))]);
                object.insert(QStringLiteral("updateDataModel"), body);
                input = object;
                break;
            }
            case 7:
                // Escapes exercise the JSON decoder, not a prebuilt QString.
                raw = "{\"version\":\"1.0\",\"callRendererFunction\":{\"functionCallId\":\"" + id.toUtf8()
                    + "\",\"surfaceId\":\"s\",\"callFunction\":{\"@call\":\"echo\",\"catalogId\":\"basic\",\"args\":{\"value\":\""
                    + (random() % 2 ? "\\ud800" : "\\udfff") + "\"}}}}";
                break;
            case 8: {
                auto object = input.toObject();
                object.insert(QStringLiteral("version"), QStringLiteral("%1.0").arg(2 + random() % 10));
                input = object;
                break;
            }
            case 9:
                input = envelope(QStringLiteral("agentFunctionResponse"), {
                    {QStringLiteral("functionCallId"), QStringLiteral("random-%1").arg(random())},
                    {QStringLiteral("value"), QJsonArray{int(random() % 20), QStringLiteral("late")}}});
                break;
            case 10:
                // Sequential lifecycle operations, including repeated creation.
                input = QJsonArray{deletion, initial()};
                break;
            case 11:
                input = rpcInbound(QStringLiteral("echo"), {{QStringLiteral("value"), call(QStringLiteral("formatString"),
                    {{QStringLiteral("value"), QStringLiteral("${remote(value: 1)} ${/missing} ${@index()}")}})}}, QStringLiteral("s"), id);
                break;
            case 12:
                input = rpcInbound(QStringLiteral("echo"), {{QStringLiteral("value"), call(QStringLiteral("remote"))}}, QStringLiteral("s"), id);
                break;
            case 13:
                input = QJsonArray{rpc, rpc};
                break;
            case 14: {
                auto object = rpc;
                auto body = object.value(QStringLiteral("callRendererFunction")).toObject();
                auto function = body.value(QStringLiteral("callFunction")).toObject();
                function.insert(QStringLiteral("args"), QJsonArray{1, QStringLiteral("wrong-type")});
                body.insert(QStringLiteral("callFunction"), function);
                object.insert(QStringLiteral("callRendererFunction"), body);
                input = object;
                break;
            }
            case 15: {
                const QJsonObject root{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Column")},
                    {QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), QStringLiteral("row")}, {QStringLiteral("path"), QStringLiteral("/rows")}}}};
                input = update({root, text(QStringLiteral("row"), call(QStringLiteral("remote"),
                    {{QStringLiteral("value"), rpcPath(QStringLiteral(""))}}))});
                break;
            }
            case 16: {
                QString responseId = QStringLiteral("unknown");
                if (!requestIds.isEmpty()) responseId = requestIds[int(random() % quint32(requestIds.size()))];
                input = envelope(QStringLiteral("agentFunctionResponse"), {{QStringLiteral("functionCallId"), responseId},
                    {QStringLiteral("value"), QStringLiteral("settled")}});
                break;
            }
            case 17:
                input = rpcInbound(QStringLiteral("formatString"), {{QStringLiteral("value"), QStringLiteral("${broken(")}}, QStringLiteral("s"), id);
                break;
            }
            const bool bytes = !raw.isEmpty() || random() % 2;
            if (raw.isEmpty()) {
                if (random() % 3 == 0) input = QJsonArray{input};
                else if (random() % 3 == 0) input = QJsonObject{{QStringLiteral("messages"), QJsonArray{input}}};
            }
            failure = submit(input, bytes, raw);
            const auto encoded = raw.isEmpty()
                ? QJsonDocument(QJsonArray{input}).toJson(QJsonDocument::Compact) : raw;
            const auto reproducer = QStringLiteral("seed=%1 step=%2 category=%3 entry=%4: %5\ninput=%6")
                .arg(seed).arg(step).arg(category).arg(bytes ? QStringLiteral("processBytes") : QStringLiteral("processMessages"))
                .arg(failure, QString::fromUtf8(encoded));
            QVERIFY2(failure.isEmpty(), qPrintable(reproducer));
            ++steps;
        }
        for (const auto &surfaceId : processor.model().surfaceIds()) {
            failure = submit(envelope(QStringLiteral("deleteSurface"), {{QStringLiteral("surfaceId"), surfaceId}}), false);
            QVERIFY2(failure.isEmpty(), qPrintable(failure));
        }
        QVERIFY(processor.model().surfaceIds().isEmpty());
        QCOMPARE(processor.rpc().pendingCallCount(), 0);
        QCOMPARE(processor.rpc().pendingRequestBytes(), 0);
        QCOMPARE(clock.pending(), 0);
        for (const auto &resolver : resolvers) {
            QCOMPARE(resolver->subscriptionStats().total(), 0);
            QCOMPARE(resolver->diagnostics().mountedNodeCount, 0);
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        for (const auto &surface : surfaces) QVERIFY(surface.isNull());
    }
    QCOMPARE(steps, 288);
    QVERIFY(checkedCalls > 0);
    QVERIFY(byteSteps > 0);
    QVERIFY(valueSteps > 0);
    qInfo() << "Inbound structural mutations:" << steps << "steps," << checkedCalls
        << "well-formed calls," << byteSteps << "byte inputs," << valueSteps << "value inputs," << elapsed.elapsed() << "ms";
}

QTEST_GUILESS_MAIN(RpcStrengthTest)
#include "tst_rpc_strength.moc"
