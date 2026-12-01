// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QJsonDocument>
#include "../quick/pipeline.h"
#include "../conformance/e2e_helpers.h"
#include <transport/jsonltransport.h>
#include <transport/transportsession.h>
#include <QProcess>
#include <QMetaProperty>
#include <QTemporaryDir>
#include <sys/stat.h>
#include <algorithm>
#include <stdexcept>

using namespace quicktest;
using namespace a2ui::transport;
using namespace conformance;
namespace {
void require(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}
class AgentProcess : public QProcess {
public:
    bool expectedExit = false;
    QByteArray stderrText;
    AgentProcess()
    {
        connect(this, &QProcess::readyReadStandardError, this, [this] { stderrText += readAllStandardError(); });
    }
    void check()
    {
        stderrText += readAllStandardError();
        if (!stderrText.isEmpty()) throw std::runtime_error("Agent stderr: " + stderrText.toStdString());
        if (!expectedExit && state() == NotRunning)
            throw std::runtime_error(QStringLiteral("Agent exited: code %1, status %2: %3")
                .arg(exitCode()).arg(int(exitStatus())).arg(errorString()).toStdString());
    }
    ~AgentProcess() override
    {
        expectedExit = true;
        if (state() != NotRunning) {
            terminate();
            if (!waitForFinished(3000)) { kill(); waitForFinished(3000); }
        }
    }
};
class TextRecorder : public QObject {
    Q_OBJECT
public:
    QPointer<QQuickItem> label;
    bool becameNonempty = false;
public slots:
    void record()
    {
        if (label && !e2e::markdownText(label->property("text").toString()).value(QStringLiteral("text")).toString().isEmpty())
            becameNonempty = true;
    }
};
static MessageProcessor &releaseReplayListener(Pipeline &pipeline)
{
    pipeline.processor->setOutboundListener({});
    return *pipeline.processor;
}
// Keep the process/FIFO alive beyond the real session's teardown.
struct Pair {
    std::unique_ptr<Pipeline> ownedPipeline;
    Pipeline &p;
    QTemporaryDir directory;
    AgentProcess agent;
    QFile control;
    JsonlTransport transport{&agent, &agent};
    TransportSession session{releaseReplayListener(p), transport};
    QJsonArray inbound, frames;
    QStringList diagnostics, schemaErrors;
    QList<QUrl> urls;
    int turns = 0;
    ~Pair()
    {
        // Callbacks must finish while their recording sinks still exist.
        session.stop();
        try { agent.check(); }
        catch (const std::exception &error) { QTest::qFail(error.what(), __FILE__, __LINE__); }
        p.host.setOpenUrlHandler({});
        QObject::disconnect(&session, nullptr, &session, nullptr);
    }
    Pair(const QString &scenario, const QString &format, Pipeline *existing = nullptr)
        : ownedPipeline(existing ? nullptr : std::make_unique<Pipeline>()), p(existing ? *existing : *ownedPipeline)
    {
        p.clearEvents();
        require(directory.isValid(), "Cannot create control directory");
        const auto fifo = directory.filePath(QStringLiteral("control"));
        require(::mkfifo(QFile::encodeName(fifo).constData(), 0600) == 0, "Cannot create control FIFO");
        control.setFileName(fifo);
        require(control.open(QIODevice::ReadWrite | QIODevice::Unbuffered), "Cannot open control FIFO");
        p.host.setOpenUrlHandler([this](const QUrl &url) { urls << url; });
        QObject::connect(&session, &TransportSession::outbound, &session, [this](const QJsonObject &frame) {
            frames << frame;
            const auto message = frame.value(QStringLiteral("message"));
            if (message.isObject()) {
                try { validateOutbound(message.toObject()); }
                catch (const std::exception &error) { schemaErrors << QString::fromUtf8(error.what()); }
                p.outbound << message;
            }
        });
        QObject::connect(&session, &TransportSession::inbound, &session, [this](const QJsonObject &message) { inbound << message; });
        QObject::connect(&session, &TransportSession::turnEnded, &session, [this] { ++turns; });
        QObject::connect(&session, &TransportSession::diagnostic, &session, [this](const QString &message) { diagnostics << message; });
        agent.setProgram(QStringLiteral(A2UI_E2E_AGENT));
        agent.setArguments({QStringLiteral("--scenario"), scenario, QStringLiteral("--format"), format,
            QStringLiteral("--rpc-delay-ms"), QStringLiteral("10"), QStringLiteral("--control-fifo"), fifo,
            QStringLiteral("--rpc-log"), directory.filePath(QStringLiteral("rpc.log"))});
        agent.start();
        if (!agent.waitForStarted()) agent.check();
        agent.check();
        QObject::connect(&agent, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), &session,
            [this] { transport.finishInput(); });
        transport.start();
    }
    void checkAgent() { agent.check(); }
    void injectReply(const QJsonObject &message)
    {
        release("reply " + QJsonDocument(message).toJson(QJsonDocument::Compact));
    }
    void release(const QByteArray &command)
    {
        checkAgent();
        const auto line = command + '\n';
        require(control.write(line) == line.size() && control.flush(), "Cannot release peer barrier");
    }
    void assertNegotiation()
    {
        checkAgent();
        require(session.isReady() && !frames.isEmpty(), "Session did not negotiate");
        const auto hello = frames.first().toObject();
        const auto metadata = hello.value(QStringLiteral("metadata")).toObject();
        const auto capabilities = metadata.value(QStringLiteral("a2uiRendererCapabilities")).toObject();
        require(hello.value(QStringLiteral("type")) == QLatin1String("hello"), "Renderer did not send hello first");
        require(capabilities.keys() == QStringList{QStringLiteral("1.0")}, "Unexpected renderer protocol version");
        require(capabilities.value(QStringLiteral("1.0")).toObject().value(QStringLiteral("supportedCatalogIds"))
            == QJsonArray{Catalog::basic().api().id()}, "Renderer advertised a different catalog");
        require(!metadata.contains(QStringLiteral("a2uiClientCapabilities")), "Renderer advertised legacy capabilities");
    }
    QJsonObject text(const QString &id)
    {
        checkAgent();
        return e2e::renderedText(p, id);
    }
    QJsonArray messages(const QString &key) const
    {
        QJsonArray result;
        for (const auto &envelope : p.outbound) {
            const auto body = envelope.toObject().value(key);
            if (body.isObject()) result << body;
        }
        return result;
    }
    QJsonObject call(const QString &name) const
    {
        for (const auto &raw : messages(QStringLiteral("callAgentFunction"))) {
            const auto call = raw.toObject();
            if (call.value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("@call")) == name) return call;
        }
        return {};
    }
    QJsonObject response(const QJsonValue &id) const
    {
        for (const auto &raw : inbound) {
            const auto reply = raw.toObject().value(QStringLiteral("agentFunctionResponse")).toObject();
            if (reply.value(QStringLiteral("functionCallId")) == id) return reply;
        }
        return {};
    }
};
void formats()
{
    QTest::addColumn<QString>("format");
    QTest::newRow("direct_json") << QStringLiteral("direct_json");
    QTest::newRow("express") << QStringLiteral("express");
}
// Live YAML goes through the same converter helpers as the golden corpus.
QJsonObject liveScenario(const QString &name)
{
    return readJson(QStringLiteral(A2UI_LIVE_FIXTURES "/") + name + QStringLiteral(".json")).toArray().first().toObject();
}
void exerciseAgentFunctions(Pair &pair, int initialTurns = 0)
{
    auto &p = pair.p;
    QTRY_VERIFY_WITH_TIMEOUT((pair.checkAgent(), p.item(QStringLiteral("price"))), 30000);
    QTRY_VERIFY((pair.checkAgent(), p.item(QStringLiteral("failBtn")) && p.item(QStringLiteral("failBtn"))->height() > 0));
    QTRY_COMPARE((pair.checkAgent(), pair.messages(QStringLiteral("callAgentFunction")).size()), 2);
    pair.assertNegotiation();
    QCOMPARE(pair.text(QStringLiteral("priceLabel")), e2e::markdownText(QStringLiteral("Price of sku-100:")));
    QCOMPARE(pair.text(QStringLiteral("sibling")), e2e::markdownText(QStringLiteral("Sibling still renders")));
    QCOMPARE(pair.text(QStringLiteral("price")), e2e::markdownText(QString{}));
    QCOMPARE(pair.text(QStringLiteral("broken")), e2e::markdownText(QString{}));
    QCOMPARE(pair.turns, initialTurns); // Pending state is held until explicitly released.
    const auto lookup = pair.call(QStringLiteral("lookupPrice"));
    const auto failing = pair.call(QStringLiteral("failingLookup"));
    QVERIFY(!lookup.isEmpty()); QVERIFY(!failing.isEmpty());
    QCOMPARE(lookup.value(QStringLiteral("surfaceId")), QJsonValue(QStringLiteral("prices")));
    QCOMPARE(lookup.value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("args")),
        QJsonValue(json(R"({"sku":"sku-100"})")));
    QVERIFY(lookup.value(QStringLiteral("functionCallId")) != failing.value(QStringLiteral("functionCallId")));
    pair.release("release-rpc");
    QTRY_COMPARE(pair.text(QStringLiteral("price")), e2e::markdownText(QStringLiteral("$10.00")));
    QTRY_COMPARE((pair.checkAgent(), pair.messages(QStringLiteral("error")).size()), 1);
    const auto answer = pair.response(lookup.value(QStringLiteral("functionCallId")));
    QCOMPARE(answer.value(QStringLiteral("value")), QJsonValue(QStringLiteral("$10.00")));
    QVERIFY(!answer.contains(QStringLiteral("error")));
    QVERIFY(pair.response(failing.value(QStringLiteral("functionCallId"))).value(QStringLiteral("error")).isObject());
    const auto reported = pair.messages(QStringLiteral("error")).first().toObject();
    QCOMPARE(reported.value(QStringLiteral("code")), QJsonValue(QStringLiteral("EXPRESSION_ERROR")));
    QCOMPARE(reported.value(QStringLiteral("functionCallId")), failing.value(QStringLiteral("functionCallId")));
    QCOMPARE(pair.text(QStringLiteral("broken")), e2e::markdownText(QString{}));
    QCOMPARE(pair.text(QStringLiteral("sibling")), e2e::markdownText(QStringLiteral("Sibling still renders")));
    QCOMPARE(pair.turns, initialTurns); // Both RPC replies arrived while the turn was streaming.
    const auto scenario = liveScenario(QStringLiteral("agent_functions"));
    e2e::assertScenario(scenario);
    e2e::assertViewTrees(p, scenario.value(QStringLiteral("turns")).toArray().first().toObject().value(QStringLiteral("expectViewTree")).toObject());
    pair.release("release-turn");
    QTRY_COMPARE((pair.checkAgent(), pair.turns), initialTurns + 1);
    p.clearEvents();
    QVERIFY(p.click(QStringLiteral("failBtn")));
    QTRY_COMPARE((pair.checkAgent(), pair.messages(QStringLiteral("callAgentFunction")).size()), 1);
    QTRY_COMPARE((pair.checkAgent(), pair.messages(QStringLiteral("error")).size()), 1);
    const auto actionCall = pair.call(QStringLiteral("failingLookup"));
    QVERIFY(actionCall.value(QStringLiteral("functionCallId")) != failing.value(QStringLiteral("functionCallId")));
    const auto actionError = pair.messages(QStringLiteral("error")).first().toObject();
    QCOMPARE(actionError.value(QStringLiteral("code")), QJsonValue(QStringLiteral("EXPRESSION_ERROR")));
    QCOMPARE(actionError.value(QStringLiteral("functionCallId")), actionCall.value(QStringLiteral("functionCallId")));
    QVERIFY(pair.response(actionCall.value(QStringLiteral("functionCallId"))).value(QStringLiteral("error")).isObject());
    // Arrival of this response/error is the completion barrier, not a timer.
    QCOMPARE(p.outbound.size(), 2);
    QVERIFY(pair.messages(QStringLiteral("action")).isEmpty());
    QVERIFY(p.surface && p.surface->ready() && p.surface->isVisible());
    QCOMPARE(p.processor->model().surfaceIds(), QStringList{QStringLiteral("prices")});
    QVERIFY2(pair.schemaErrors.isEmpty(), qPrintable(pair.schemaErrors.join(QLatin1Char('\n'))));
    QVERIFY2(pair.diagnostics.isEmpty(), qPrintable(pair.diagnostics.join(QLatin1Char('\n'))));
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join(QLatin1Char('\n'))));
}

}
class UpstreamE2eTest : public QObject {
    Q_OBJECT
private slots:
    void markdownComparison()
    {
        e2e::assertMarkdownText(QStringLiteral("Price of sku\\-100\\:"), QStringLiteral("Price of sku-100:"));
        e2e::assertMarkdownText(QStringLiteral("### Welcome back!"), QStringLiteral("### Welcome back!"));
        e2e::assertMarkdownText(QStringLiteral("*emphasis* and **strong**"), QStringLiteral("*emphasis* and **strong**"));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertMarkdownText(QStringLiteral("Wrong"), QStringLiteral("Right")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertMarkdownText(QStringLiteral("Welcome back!"), QStringLiteral("### Welcome back!")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertMarkdownText(QStringLiteral("\\#\\#\\# Welcome back!"), QStringLiteral("### Welcome back!")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertMarkdownText(QStringLiteral("emphasis and **strong**"), QStringLiteral("*emphasis* and **strong**")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertMarkdownText(QStringLiteral("*emphasis* and strong"), QStringLiteral("*emphasis* and **strong**")));
    }
    void optionalEventExpectations()
    {
        Pipeline p;
        const auto error = json(R"({"code":"EXPRESSION_ERROR","surfaceId":"links","message":"Failed"})");
        p.errors << error;
        e2e::assertTurnEvents(p, {}); // Absent expectation is not an empty assertion.
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertTurnEvents(p, json(R"({"expectErrors":[]})")));
        p.clearEvents();
        p.outbound << QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("error"), error}};
        e2e::assertTurnEvents(p, {});
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertTurnEvents(p, json(R"({"expectErrors":[]})")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertTurnEvents(p, json(R"({"expectOutbound":[]})")));
        p.clearEvents();
        e2e::assertTurnEvents(p, json(R"({"expectErrors":[],"expectOutbound":[]})"));
    }
    void activationExpectations()
    {
        const auto scenario = liveScenario(QStringLiteral("user_activation"));
        for (const auto &operation : {QStringLiteral("user_gesture"), QStringLiteral("user_input"), QStringLiteral("programmatic_invoke")}) {
            auto changed = scenario;
            auto turns = changed.value(QStringLiteral("turns")).toArray();
            auto turn = turns.first().toObject();
            QJsonObject op{{QStringLiteral("op"), operation}, {QStringLiteral("surfaceId"), QStringLiteral("links")},
                {QStringLiteral("targetNode"), QStringLiteral("openBtn")}};
            const auto update = [&] {
                turn[QStringLiteral("uiOps")] = QJsonArray{op};
                turns[0] = turn; changed[QStringLiteral("turns")] = turns;
            };
            update(); e2e::assertScenario(changed);
            op[QStringLiteral("userActivation")] = operation != QLatin1String("programmatic_invoke");
            update(); e2e::assertScenario(changed);
            op[QStringLiteral("userActivation")] = operation == QLatin1String("programmatic_invoke");
            update(); QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertScenario(changed));
        }
    }
    void agentDiagnosticFailures()
    {
        for (const bool stderrOutput : {false, true}) {
            AgentProcess process;
            process.setProgram(QStringLiteral("/bin/sh"));
            process.setArguments({QStringLiteral("-c"), stderrOutput
                ? QStringLiteral("printf 'peer diagnostic\\n' >&2; exit 7") : QStringLiteral("exit 7")});
            process.start(); QVERIFY(process.waitForStarted());
            QTRY_COMPARE(process.state(), QProcess::NotRunning);
            QString failure;
            try { process.check(); }
            catch (const std::exception &error) { failure = QString::fromUtf8(error.what()); }
            QVERIFY2(failure.contains(stderrOutput ? QStringLiteral("peer diagnostic") : QStringLiteral("code 7")), qPrintable(failure));
        }
    }
    void harnessRejectsUnknownKeys()
    {
        auto scenario = liveScenario(QStringLiteral("user_activation"));
        e2e::assertScenario(scenario);
        auto changed = scenario;
        changed.insert(QStringLiteral("unhandledScenario"), true);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertScenario(changed));
        auto turns = scenario.value(QStringLiteral("turns")).toArray();
        auto turn = turns.first().toObject();
        turn.insert(QStringLiteral("unhandledTurn"), true);
        turns[0] = turn; changed = scenario; changed[QStringLiteral("turns")] = turns;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertScenario(changed));
        turn.remove(QStringLiteral("unhandledTurn"));
        turn[QStringLiteral("uiOps")] = QJsonArray{json(R"({"op":"user_gesture","surfaceId":"links","targetNode":"openBtn","unhandledOp":true})")};
        turns[0] = turn; changed[QStringLiteral("turns")] = turns;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertScenario(changed));
        // Outbound matching is exhaustive; extra valid envelopes still fail.
        const auto error = json(R"({"version":"1.0","error":{"code":"EXPRESSION_ERROR","surfaceId":"links","message":"Failed"}})");
        const auto expected = json(R"({"version":"1.0","error":{"code":"EXPRESSION_ERROR","surfaceId":"links","message":{"$match":"any"}}})");
        e2e::assertOutbound({error}, {expected});
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertOutbound({error, error}, {expected}));
        auto extra = error;
        auto body = extra.value(QStringLiteral("error")).toObject();
        body.insert(QStringLiteral("path"), QStringLiteral("/unexpected"));
        extra[QStringLiteral("error")] = body;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::assertOutbound({extra}, {expected}));
    }
    void agentFunctions_data() { formats(); }
    void agentFunctions()
    {
        QFETCH(QString, format);
        try {
            Pair pair(QStringLiteral("agent_functions"), format);
            exerciseAgentFunctions(pair);
        } catch (const std::exception &error) { QFAIL(error.what()); }
    }
    void agentFunctionsReconnect_data() { formats(); }
    void agentFunctionsReconnect()
    {
        QFETCH(QString, format);
        try {
            Pipeline p;
            auto *const processor = p.processor.get();
            QString oldCallId;
            TextRecorder retiredText;
            QPointer<QQuickItem> oldLabel;
            {
                Pair pair(QStringLiteral("agent_functions"), format, &p);
                QTRY_VERIFY_WITH_TIMEOUT((pair.checkAgent(), p.item(QStringLiteral("price"))), 30000);
                QTRY_COMPARE((pair.checkAgent(), pair.messages(QStringLiteral("callAgentFunction")).size()), 2);
                QCOMPARE(pair.text(QStringLiteral("price")), e2e::markdownText(QString{}));
                oldCallId = pair.call(QStringLiteral("lookupPrice")).value(QStringLiteral("functionCallId")).toString();
                QVERIFY(!oldCallId.isEmpty());
                oldLabel = p.item(QStringLiteral("price"))->property("contentItem").value<QQuickItem *>();
                retiredText.label = oldLabel;
                const int textProperty = oldLabel->metaObject()->indexOfProperty("text");
                QVERIFY(textProperty >= 0);
                const auto notify = oldLabel->metaObject()->property(textProperty).notifySignal();
                const auto record = retiredText.metaObject()->method(retiredText.metaObject()->indexOfSlot("record()"));
                QVERIFY(QObject::connect(oldLabel, notify, &retiredText, record, Qt::DirectConnection));
                QCOMPARE(pair.turns, 0); // RPC and stream completion remain held.
                pair.agent.expectedExit = true;
                pair.agent.kill(); // run_agent.sh execs Python: this is the peer PID.
                QTRY_COMPARE(pair.agent.state(), QProcess::NotRunning);
                QTRY_VERIFY(p.processor->model().surfaceIds().isEmpty());
                QTRY_VERIFY(!oldLabel); // The documented session-loss path unmounts.
                QVERIFY(!retiredText.becameNonempty);
                QVERIFY(!pair.session.isReady());
                QVERIFY2(pair.diagnostics.isEmpty(), qPrintable(pair.diagnostics.join(QLatin1Char('\n'))));
            }
            QCOMPARE(p.processor.get(), processor);
            Pair pair(QStringLiteral("agent_functions"), format, &p);
            QTRY_VERIFY_WITH_TIMEOUT((pair.checkAgent(), p.item(QStringLiteral("price"))), 30000);
            QTRY_COMPARE((pair.checkAgent(), pair.messages(QStringLiteral("callAgentFunction")).size()), 2);
            pair.assertNegotiation();
            const auto newCallId = pair.call(QStringLiteral("lookupPrice")).value(QStringLiteral("functionCallId")).toString();
            QVERIFY(newCallId != oldCallId);
            const auto foreignId = QStringLiteral("foreign-") + oldCallId;
            QVERIFY(newCallId != foreignId);
            for (const auto &id : {oldCallId, foreignId}) {
                const int before = pair.turns;
                pair.injectReply(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")},
                    {QStringLiteral("agentFunctionResponse"), QJsonObject{{QStringLiteral("functionCallId"), id},
                        {QStringLiteral("value"), QStringLiteral("must not render")}}}});
                QTRY_COMPARE((pair.checkAgent(), pair.turns), before + 1);
                QVERIFY(!pair.response(id).isEmpty()); // The actual session received it.
                QCOMPARE(pair.text(QStringLiteral("price")), e2e::markdownText(QString{}));
                QVERIFY(!retiredText.becameNonempty);
                QVERIFY(!oldLabel);
                QCOMPARE(p.processor.get(), processor);
            }
            // Exercise every success, failure and action assertion on the new
            // session too; the two injected replies account for its markers.
            exerciseAgentFunctions(pair, 2);
            QVERIFY(!retiredText.becameNonempty);
        } catch (const std::exception &error) { QFAIL(error.what()); }
    }
    void userActivation_data() { formats(); }
    void userActivation()
    {
        QFETCH(QString, format);
        try {
            Pair pair(QStringLiteral("user_activation"), format);
            auto &p = pair.p;
            QTRY_VERIFY_WITH_TIMEOUT((pair.checkAgent(), p.item(QStringLiteral("openBtn")) && p.item(QStringLiteral("openBtn"))->height() > 0), 30000);
            pair.assertNegotiation();
            const auto scenario = liveScenario(QStringLiteral("user_activation"));
            e2e::assertScenario(scenario);
            const auto turns = scenario.value(QStringLiteral("turns")).toArray();
            e2e::assertViewTrees(p, turns[0].toObject().value(QStringLiteral("expectViewTree")).toObject());
            pair.release("release-turn"); QTRY_COMPARE((pair.checkAgent(), pair.turns), 1);
            QVERIFY(p.click(QStringLiteral("openBtn")));
            QTRY_COMPARE((pair.checkAgent(), pair.urls), QList<QUrl>{QUrl(QStringLiteral("https://a2ui.org/opened"))});
            QVERIFY(p.outbound.isEmpty());
            pair.release("next-turn");
            QTRY_VERIFY((pair.checkAgent(), p.item(QStringLiteral("autoOpen"))));
            QTRY_COMPARE((pair.checkAgent(), pair.messages(QStringLiteral("error")).size()), 1);
            QCOMPARE(pair.text(QStringLiteral("autoOpen")), e2e::markdownText(QString{}));
            e2e::assertViewTrees(p, turns[1].toObject().value(QStringLiteral("expectViewTree")).toObject());
            e2e::assertOutbound(p.outbound, turns[1].toObject().value(QStringLiteral("expectOutbound")).toArray());
            const auto message = pair.messages(QStringLiteral("error")).first().toObject().value(QStringLiteral("message")).toString();
            QVERIFY(message.contains(QLatin1String("openUrl")));
            QVERIFY(message.contains(QLatin1String("activation"), Qt::CaseInsensitive));
            pair.release("release-turn"); QTRY_COMPARE((pair.checkAgent(), pair.turns), 2);
            QCOMPARE(pair.urls, QList<QUrl>{QUrl(QStringLiteral("https://a2ui.org/opened"))});
            QCOMPARE(p.processor->model().surfaceIds(), QStringList{QStringLiteral("links")});
            QVERIFY(p.surface && p.surface->ready());
            QVERIFY2(pair.schemaErrors.isEmpty(), qPrintable(pair.schemaErrors.join(QLatin1Char('\n'))));
            QVERIFY2(pair.diagnostics.isEmpty(), qPrintable(pair.diagnostics.join(QLatin1Char('\n'))));
            QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join(QLatin1Char('\n'))));
        } catch (const std::exception &error) { QFAIL(error.what()); }
    }
    void missingSurfaceErrorDetails()
    {
        try {
            const auto cases = loadCases(QStringLiteral(A2UI_INDEX), QStringLiteral("e2e"));
            const auto found = std::find_if(cases.cbegin(), cases.cend(), [](const Case &test) {
                return test.id == QLatin1String("missing_surface_error");
            });
            QVERIFY(found != cases.cend());
            Pipeline p;
            const auto turns = found->data.value(QStringLiteral("turns")).toArray();
            const auto broken = turns.first().toObject();
            // MessageProcessor's documented rejection path throws and emits
            // the fixture's error envelope; both observations are required.
            QVERIFY(e2e::processTurnWire(p, broken));
            e2e::assertOutbound(p.outbound, broken.value(QStringLiteral("expectOutbound")).toArray());
            const auto error = p.outbound.first().toObject().value(QStringLiteral("error")).toObject();
            QCOMPARE(error.value(QStringLiteral("code")), QJsonValue(QStringLiteral("INTEGRITY_ERROR")));
            QVERIFY(error.value(QStringLiteral("message")).toString().contains(QLatin1String("missing")));
            e2e::assertViewTrees(p, broken.value(QStringLiteral("expectViewTree")).toObject());
            e2e::assertViewTrees(p, turns[1].toObject().value(QStringLiteral("expectViewTree")).toObject());
            QVERIFY(p.processor->model().surfaceIds().isEmpty());
            QVERIFY(views(p.window.contentItem()).isEmpty());
            auto unexpected = broken;
            unexpected.remove(QStringLiteral("expectOutbound"));
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, e2e::processTurnWire(p, unexpected));
        } catch (const std::exception &error) { QFAIL(error.what()); }
    }
};
QTEST_MAIN(UpstreamE2eTest)
#include "tst_upstream_e2e.moc"
