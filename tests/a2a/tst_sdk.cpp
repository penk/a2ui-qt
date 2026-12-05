// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <a2a/a2asession.h>
#include "../quick/pipeline.h"
#include "../conformance/e2e_helpers.h"
#include "recordingproxy.h"
#include <QProcess>
#include <QDir>
#include <QFile>

using namespace quicktest;
using namespace a2ui::a2a;
class SdkTest : public QObject {
    Q_OBJECT
private slots:
    void workflow_data()
    {
        QTest::addColumn<QString>("runtime"); QTest::addColumn<QString>("wire");
        QTest::addColumn<bool>("advertised"); QTest::addColumn<bool>("allowUi");
        QTest::addColumn<bool>("nonStreaming");
        for (const auto *runtime : {"python", "js"}) for (const auto *wire : {"1.0", "0.3"}) for (bool nonStreaming : {false,true}) {
            const auto prefix = QByteArray(runtime) + '-' + wire + (nonStreaming ? "-send" : "");
            QTest::newRow((prefix + "-advertised").constData()) << QString::fromUtf8(runtime) << QString::fromUtf8(wire) << true << false << nonStreaming;
            QTest::newRow((prefix + "-unadvertised").constData()) << QString::fromUtf8(runtime) << QString::fromUtf8(wire) << false << false << nonStreaming;
            QTest::newRow((prefix + "-opt-in").constData()) << QString::fromUtf8(runtime) << QString::fromUtf8(wire) << false << true << nonStreaming;
        }
    }
    void workflow()
    {
        QFETCH(QString, runtime); QFETCH(QString, wire); QFETCH(bool, advertised); QFETCH(bool, allowUi); QFETCH(bool,nonStreaming);
        QTcpServer reserve; QVERIFY(reserve.listen(QHostAddress::LocalHost)); const auto port = reserve.serverPort(); reserve.close();
        QProcess agent;
        QStringList args;
        if (runtime == QLatin1String("python")) {
            agent.setProgram(QStringLiteral(A2UI_A2A_V1_PYTHON));
            args << QStringLiteral(A2UI_A2A_AGENT_DIR "/python_agent.py");
        } else {
            agent.setProgram(QStringLiteral(A2UI_A2A_LIVE_NODE));
            args << QStringLiteral(A2UI_A2A_V1_JS_DIR "/js_agent.mjs");
        }
        args << QStringLiteral("--port") << QString::number(port) << QStringLiteral("--wire") << wire;
        if (nonStreaming) args << QStringLiteral("--non-streaming");
        if (!advertised) args << QStringLiteral("--unadvertised");
        agent.setArguments(args); agent.start(); QVERIFY(agent.waitForStarted());
        RecordingProxy proxy;
        const QString name = runtime + QLatin1Char('-') + wire + (nonStreaming ? QStringLiteral("-send") : QString{}) + (advertised ? QStringLiteral("-advertised") : allowUi ? QStringLiteral("-opt-in") : QStringLiteral("-unadvertised"));
        QJsonArray outcomes, statuses;
        const auto stop = qScopeGuard([&] {
            agent.terminate(); if (!agent.waitForFinished(3000)) { agent.kill(); agent.waitForFinished(3000); }
            QDir().mkpath(QStringLiteral(A2UI_A2A_LIVE_RESULTS));
            QFile output(QStringLiteral(A2UI_A2A_LIVE_RESULTS) + QLatin1Char('/') + name + QStringLiteral(".log"));
            if (output.open(QIODevice::WriteOnly)) output.write(agent.readAllStandardOutput() + agent.readAllStandardError());
            QJsonArray exchanges;
            for (const auto &exchange : std::as_const(proxy.exchanges))
                exchanges.append(QJsonObject{{QStringLiteral("request"), QString::fromUtf8(exchange.request)}, {QStringLiteral("response"), QString::fromUtf8(exchange.response)}});
            QFile capture(QStringLiteral(A2UI_A2A_LIVE_RESULTS) + QLatin1Char('/') + name + QStringLiteral(".json"));
            if (capture.open(QIODevice::WriteOnly)) capture.write(QJsonDocument(QJsonObject{{QStringLiteral("exchanges"), exchanges},
                {QStringLiteral("outcomes"), outcomes}, {QStringLiteral("statuses"), statuses}}).toJson());
        });
        QTRY_VERIFY_WITH_TIMEOUT(([&] { QTcpSocket socket; socket.connectToHost(QHostAddress::LocalHost, port); return socket.waitForConnected(10); })(), 10000);
        QVERIFY2(agent.state() == QProcess::Running, agent.readAllStandardError().constData());
        int effects = 0;
        auto base = Catalog::basic(); auto doc = base.api().document();
        auto defs = doc.value(QStringLiteral("$defs")).toObject(); defs.remove(QStringLiteral("anyFunction")); doc.insert(QStringLiteral("$defs"), defs);
        auto functions = doc.value(QStringLiteral("functions")).toObject();
        functions.insert(QStringLiteral("lookup"), json(R"({"returnType":"number","parameters":{"type":"object"}})"));
        functions.insert(QStringLiteral("notify"), json(R"({"returnType":"string","allowedCallers":"agentOnly","parameters":{"type":"object"}})"));
        doc.insert(QStringLiteral("functions"), functions);
        QMap<QString, FunctionImplementation> implementations;
        for (const auto &key : base.api().functions().keys()) implementations.insert(key, *base.implementation(key));
        implementations.insert(QStringLiteral("notify"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            ++effects; return QJsonValue(QStringLiteral("saved"));
        });
        Pipeline p(false, Catalog(CatalogApi::fromJson(doc), implementations)); p.processor->setOutboundListener({});
        Options options; options.cardUrl = QUrl(QStringLiteral("http://127.0.0.1:%1/.well-known/agent-card.json").arg(port));
        options.allowLoopbackHttp = true; options.offerUnadvertisedA2ui = allowUi;
        options.httpProxy = HttpProxy{QStringLiteral("127.0.0.1"), proxy.serverPort()};
        A2aSession session(*p.processor, options);
        QSignalSpy done(&session, &A2aSession::turnFinished), failures(&session, &A2aSession::failure);
        QString text; bool progressive = false;
        connect(&session, &A2aSession::textReceived, &session, [&](const QString &, const QString &value) { text += value; if (value == QLatin1String("progress one")) progressive = done.isEmpty(); });
        connect(&session, &A2aSession::turnFinished, &session, [&](const QString &turn, A2aSession::Outcome outcome) {
            outcomes.append(QJsonObject{{QStringLiteral("turn"), turn}, {QStringLiteral("outcome"), int(outcome)}});
        });
        connect(&session, &A2aSession::taskStatus, &session, [&](const QString &task, const QString &state) {
            statuses.append(QJsonObject{{QStringLiteral("taskId"), task}, {QStringLiteral("state"), state}});
            QCOMPARE(state.startsWith(QLatin1String("TASK_STATE_")), wire == QLatin1String("1.0"));
        });
        connect(&session, &A2aSession::failure, &session, [](const QString &, A2aSession::Layer layer, int code, const QString &reason) { qInfo() << layer << code << reason; });
        session.open(); QTRY_COMPARE_WITH_TIMEOUT(session.state(), A2aSession::Ready, 5000);
        if (!advertised && !allowUi) {
            QVERIFY(!session.sendText(QStringLiteral("unsolicited")).isEmpty());
            QTRY_COMPARE(done.size(), 1); QCOMPARE(done[0][1].value<A2aSession::Outcome>(), A2aSession::Completed);
            QCOMPARE(failures.size(), 1); QCOMPARE(failures[0][1].value<A2aSession::Layer>(), A2aSession::Binding);
            QCOMPARE(text, QStringLiteral("plain reply")); QVERIFY(p.processor->model().surfaceIds().isEmpty());
        } else {
            QVERIFY(!session.sendText(QStringLiteral("form")).isEmpty());
            QTRY_VERIFY(text.contains(QStringLiteral("progress one"))); QVERIFY(progressive);
            QTRY_COMPARE(done.size(), 1); QCOMPARE(session.state(), A2aSession::InputRequired);
            QCOMPARE(done[0][1].value<A2aSession::Outcome>(), A2aSession::NeedsInput);
            auto *surface = p.processor->model().surface(u"decision"); QVERIFY(surface);
            const auto task = session.taskId(); QVERIFY(!task.isEmpty());
            QTRY_VERIFY2(p.node(QStringLiteral("choice")), QJsonDocument(p.errors).toJson().constData());
            QCOMPARE(conformance::e2e::renderedText(p, QStringLiteral("label")), conformance::e2e::markdownText(QStringLiteral("Choose a destination")));
            QVERIFY(p.input(QStringLiteral("choice"), QStringLiteral("Berlin")));
            QCOMPARE(surface->dataModel().jsonSnapshot().toObject().value(QStringLiteral("choice")), QJsonValue(QStringLiteral("Berlin")));
            QVERIFY(p.click(QStringLiteral("submit"))); QTRY_COMPARE(done.size(), 2);
            QCOMPARE(done[1][1].value<A2aSession::Outcome>(), A2aSession::Completed); QCOMPARE(session.state(), A2aSession::Ready);
            QCOMPARE(p.processor->model().surface(u"decision"), surface);
            QTRY_COMPARE(conformance::e2e::renderedText(p, QStringLiteral("label")), conformance::e2e::markdownText(QStringLiteral("Accepted Berlin")));
            QVERIFY(!session.sendText(QStringLiteral("rpc")).isEmpty()); QTRY_COMPARE(effects, 1);
            bool returned = false;
            QJsonObject call{{QStringLiteral("@call"), QStringLiteral("lookup")}, {QStringLiteral("catalogId"), base.api().id()}};
            auto handle = p.processor->callAgentFunction(QStringLiteral("decision"), call, [&](RpcResult result) {
                QVERIFY(!result.error); QCOMPARE(result.value, QJsonValue(23)); returned = true;
            });
            QTRY_VERIFY(returned); QTRY_COMPARE(done.size(), 3); QCOMPARE(session.state(), A2aSession::Ready);
            QVERIFY(!session.sendText(QStringLiteral("plain"), false).isEmpty()); QTRY_COMPARE(done.size(), 4);
            QCOMPARE(p.processor->model().surface(u"decision"), surface); QCOMPARE(effects, 1);
            QVERIFY(!session.sendText(QStringLiteral("wait")).isEmpty()); QTRY_VERIFY(!session.taskId().isEmpty());
            QTRY_VERIFY(text.contains(QStringLiteral("waiting"))); QVERIFY(session.cancelTask()); QTRY_COMPARE(done.size(), 5);
            QCOMPARE(done[4][1].value<A2aSession::Outcome>(), A2aSession::Cancelled); QCOMPARE(session.state(), A2aSession::Ready);
            if (!nonStreaming) {
                text.clear(); QVERIFY(!session.sendText(QStringLiteral("wait")).isEmpty());
                QTRY_VERIFY(text.contains(QStringLiteral("waiting"))); const auto interrupted = session.taskId();
                proxy.interruptStreams(); QTRY_COMPARE(session.state(), A2aSession::Interrupted);
                QCOMPARE(done.size(), 6); QCOMPARE(done[5][1].value<A2aSession::Outcome>(), A2aSession::Incomplete);
                QVERIFY(p.processor->model().surfaceIds().isEmpty()); const auto posts = proxy.posts.size();
                QVERIFY(session.observeInterruptedTask()); QTRY_COMPARE(session.state(), A2aSession::Interrupted);
                QCOMPARE(proxy.posts.size(), posts + 1); QVERIFY(p.processor->model().surfaceIds().isEmpty());
                QCOMPARE(statuses.last().toObject().value(QStringLiteral("taskId")), QJsonValue(interrupted));
                // Exactly one stream request answered the form; the action carried the same task.
                const auto action = proxy.posts[1].body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
                QCOMPARE(action.value(QStringLiteral("taskId")), QJsonValue(task));
                QCOMPARE(failures.size(), 1); QCOMPARE(failures[0][1].value<A2aSession::Layer>(), A2aSession::Network);
            } else QCOMPARE(failures.size(),0);
        }
        for (const auto &post : std::as_const(proxy.posts)) {
            QVERIFY(post.headers.toLower().contains("a2a-version: " + wire.toUtf8()));
            const auto params = post.body.value(QStringLiteral("params")).toObject();
            QCOMPARE(params.value(QStringLiteral("tenant")).toString(), wire == QLatin1String("1.0") ? QStringLiteral("qt-test") : QString{});
            if (wire == QLatin1String("1.0")) QVERIFY(!post.headers.toLower().contains("x-a2a-extensions:"));
        }
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join(QLatin1Char('\n'))));
        QVERIFY(p.errors.isEmpty()); session.close();
        int sends=0,polls=0;
        for (const auto &post : std::as_const(proxy.posts)) {
            const auto method=post.body.value(QStringLiteral("method")).toString();
            if (method == (wire == QLatin1String("1.0") ? QStringLiteral("GetTask") : QStringLiteral("tasks/get"))) ++polls;
            if (method == (wire == QLatin1String("1.0") ? QStringLiteral("SendMessage") : QStringLiteral("message/send"))) ++sends;
            if (nonStreaming) QVERIFY(method != QStringLiteral("message/stream") && method != QStringLiteral("SendStreamingMessage"));
        }
        if (nonStreaming) { QVERIFY(sends>0); if (advertised || allowUi) QVERIFY(polls>0); }
        qInfo().noquote() << "A2A_SDK_RESULT" << QJsonDocument(QJsonObject{{QStringLiteral("runtime"),runtime},{QStringLiteral("wire"),wire},
            {QStringLiteral("mode"),nonStreaming ? QStringLiteral("send") : QStringLiteral("stream")},{QStringLiteral("advertised"),advertised},
            {QStringLiteral("sendRequests"),sends},{QStringLiteral("getRequests"),polls},{QStringLiteral("effects"),effects},
            {QStringLiteral("surfacesAfterClose"),p.processor->model().surfaceIds().size()}}).toJson(QJsonDocument::Compact);
    }
};
QTEST_MAIN(SdkTest)
#include "tst_sdk.moc"
