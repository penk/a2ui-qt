// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <a2a/a2asession.h>
#include "../quick/pipeline.h"
#include "../conformance/e2e_helpers.h"
#include <QProcess>
#include <QTcpServer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QDir>
#include <QFile>
#include <QElapsedTimer>
#include "recordingproxy.h"
#if A2UI_A2A_VIEWER_TESTS
#include "../../tools/a2ui-viewer/viewersession.h"
#include "../../tools/a2ui-viewer/jsonlines.h"
#include <QQmlApplicationEngine>
#include <QQmlContext>
#endif

using namespace quicktest;
using namespace conformance;
using namespace a2ui::a2a;
class LiveTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
#if A2UI_A2A_VIEWER_TESTS
        qmlRegisterType<JsonLines>("A2uiViewer.Models", 1, 0, "JsonLines");
#endif
    }
#if defined(A2UI_A2A_DECISION_SOURCE)
    void retainedDecisionForm();
#endif
    void scenarios_data()
    {
        QTest::addColumn<QString>("runtime"); QTest::addColumn<QString>("format"); QTest::addColumn<QString>("scenario");
        for (const auto &runtime : {QStringLiteral("python"), QStringLiteral("typescript")})
            for (const auto &format : {QStringLiteral("direct_json"), QStringLiteral("express")})
                for (const auto &scenario : {QStringLiteral("newsletter_signup"), QStringLiteral("login_form_action"),
                    QStringLiteral("restaurant_list_booking"), QStringLiteral("missing_surface_error"),
                    QStringLiteral("agent_functions"), QStringLiteral("user_activation")})
                    QTest::newRow(qPrintable(runtime + QLatin1Char('-') + format + QLatin1Char('-') + scenario)) << runtime << format << scenario;
    }
    void scenarios()
    {
        QFETCH(QString, runtime); QFETCH(QString, format); QFETCH(QString, scenario);
        QTcpServer reserve; QVERIFY(reserve.listen(QHostAddress::LocalHost)); const auto port = reserve.serverPort(); reserve.close();
        QProcess agent;
        agent.setWorkingDirectory(QStringLiteral(A2UI_A2A_LIVE_SOURCE));
        QStringList args;
        if (runtime == QLatin1String("python")) {
            agent.setProgram(QStringLiteral(A2UI_A2A_LIVE_PYTHON));
            args = {QStringLiteral("-m"), QStringLiteral("a2ui_e2e_agent"), QStringLiteral("--host"), QStringLiteral("localhost")};
        } else {
            agent.setProgram(QStringLiteral(A2UI_A2A_LIVE_NODE));
            args = {QStringLiteral("e2e/agents/typescript/dist/src/main.js")};
        }
        args << QStringLiteral("--port") << QString::number(port) << QStringLiteral("--format") << format
            << QStringLiteral("--scenario-dir") << QStringLiteral("conformance/e2e") << QStringLiteral("--scenario-dir") << QStringLiteral("e2e/web/scenarios")
            << QStringLiteral("--chunk-delay-ms") << QStringLiteral("100") << QStringLiteral("--rpc-delay-ms") << QStringLiteral("250");
        agent.setArguments(args); agent.start(); QVERIFY(agent.waitForStarted());
        const auto stop = qScopeGuard([&] {
            agent.terminate(); if (!agent.waitForFinished(3000)) { agent.kill(); agent.waitForFinished(3000); }
            QDir().mkpath(QStringLiteral(A2UI_A2A_LIVE_RESULTS));
            QFile output(QStringLiteral(A2UI_A2A_LIVE_RESULTS) + QLatin1Char('/') + runtime + QLatin1Char('-') + format + QLatin1Char('-') + scenario + QStringLiteral(".log"));
            if (output.open(QIODevice::WriteOnly)) output.write(agent.readAllStandardOutput() + agent.readAllStandardError());
        });
        QNetworkAccessManager probe; probe.setProxy(QNetworkProxy::NoProxy);
        const QUrl base(QStringLiteral("http://localhost:%1").arg(port));
        bool listening = false;
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            QTcpSocket socket; socket.connectToHost(QHostAddress::LocalHost, port); listening = socket.waitForConnected(10); return listening;
        })(), 30000);
        QVERIFY2(agent.state() == QProcess::Running, agent.readAllStandardError().constData());
        std::optional<Catalog> extraCatalog;
        if (scenario == QLatin1String("agent_functions")) {
            auto basic = Catalog::basic();
            auto document = basic.api().document();
            auto defs = document.value(QStringLiteral("$defs")).toObject(); defs.remove(QStringLiteral("anyFunction")); document.insert(QStringLiteral("$defs"), defs);
            auto functions = document.value(QStringLiteral("functions")).toObject();
            functions.insert(QStringLiteral("lookupPrice"), json(R"({"returnType":"string","parameters":{"type":"object","properties":{"sku":{"type":"string"}},"required":["sku"]}})"));
            functions.insert(QStringLiteral("failingLookup"), json(R"({"returnType":"string","parameters":{"type":"object"}})"));
            document.insert(QStringLiteral("functions"), functions);
            QMap<QString, FunctionImplementation> implementations;
            for (const auto &name : basic.api().functions().keys()) implementations.insert(name, *basic.implementation(name));
            extraCatalog = Catalog(CatalogApi::fromJson(document), implementations);
        }
        Pipeline p(false, extraCatalog); p.processor->setOutboundListener({});
        const bool extra = scenario == QLatin1String("agent_functions") || scenario == QLatin1String("user_activation");
        const auto data = readJson(QStringLiteral(A2UI_A2A_FIXTURE_ROOT) + (extra ? QStringLiteral("/live/") : QStringLiteral("/e2e/")) + scenario + QStringLiteral(".json")).toArray().first().toObject();
        e2e::assertScenario(data);
        RecordingProxy proxy;
        Options options; options.cardUrl = base.resolved(QUrl(QStringLiteral("/.well-known/agent-card.json"))); options.allowLoopbackHttp = true;
        options.httpProxy = HttpProxy{QStringLiteral("127.0.0.1"), proxy.serverPort()};
        A2aSession session(*p.processor, options);
        QSignalSpy finished(&session, &A2aSession::turnFinished), failures(&session, &A2aSession::failure);
        QString text; QElapsedTimer clock; clock.start(); qint64 firstText = -1, firstSurface = -1, final = -1;
        connect(&session, &A2aSession::textReceived, &session, [&](const QString &, const QString &fragment) { text += fragment; if (firstText < 0) firstText = clock.elapsed(); });
        connect(&p.processor->model(), &SurfaceGroupModel::surfaceAdded, &session, [&](SurfaceModel *) { if (firstSurface < 0) firstSurface = clock.elapsed(); });
        connect(&session, &A2aSession::turnFinished, &session, [&](const QString &, A2aSession::Outcome outcome) { QCOMPARE(outcome, A2aSession::Completed); final = clock.elapsed(); });
        connect(&session, &A2aSession::failure, &session, [](const QString &, A2aSession::Layer layer, int code, const QString &reason) {
            qInfo() << "failure" << layer << code << reason;
        });
        session.open(); QTRY_COMPARE_WITH_TIMEOUT(session.state(), A2aSession::Ready, 10000);
        bool previousAction = false; int expectedTurns = 0;
        for (const auto &raw : data.value(QStringLiteral("turns")).toArray()) {
            const auto turn = raw.toObject(); p.clearEvents();
            if (!previousAction) QVERIFY(!session.sendText(turn.value(QStringLiteral("userText")).toString()).isEmpty());
            ++expectedTurns;
            QTRY_VERIFY_WITH_TIMEOUT(finished.size() >= expectedTurns, 30000);
            e2e::assertViewTrees(p, turn.value(QStringLiteral("expectViewTree")).toObject());
            if (scenario == QLatin1String("agent_functions")) {
                QTRY_COMPARE(e2e::renderedText(p, QStringLiteral("price")), e2e::markdownText(QStringLiteral("$10.00")));
                QCOMPARE(e2e::renderedText(p, QStringLiteral("sibling")), e2e::markdownText(QStringLiteral("Sibling still renders")));
            }
            const int actionsBefore = p.actions.size();
            for (const auto &op : turn.value(QStringLiteral("uiOps")).toArray()) e2e::applyUiOp(p, op.toObject());
            previousAction = p.actions.size() > actionsBefore;
            if (scenario == QLatin1String("user_activation") && expectedTurns == 1) {
                QVERIFY(p.click(QStringLiteral("openBtn"))); QCOMPARE(p.urlOpens, 1); QVERIFY(p.actions.isEmpty());
            }
            const auto models = turn.value(QStringLiteral("expectDataModel")).toObject();
            for (auto it = models.begin(); it != models.end(); ++it) {
                QVERIFY(p.processor->model().surface(it.key())); QCOMPARE(p.processor->model().surface(it.key())->dataModel().jsonSnapshot(), it.value());
            }
        }
        if (scenario == QLatin1String("missing_surface_error")) {
            QTRY_VERIFY(text.contains(QStringLiteral("Sorry"), Qt::CaseInsensitive));
            QTRY_VERIFY(finished.size() >= 2);
        }
        if (scenario == QLatin1String("agent_functions")) {
            QTRY_VERIFY(finished.size() >= 2);
            p.clearEvents(); QVERIFY(p.click(QStringLiteral("failBtn")));
            QTRY_VERIFY(!p.errors.isEmpty()); QTRY_VERIFY(finished.size() >= 3);
            QVERIFY(p.actions.isEmpty());
        }
        if (scenario == QLatin1String("user_activation")) QTRY_VERIFY(finished.size() >= 3);
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        if (scenario == QLatin1String("user_activation")) QCOMPARE(p.urlOpens, 1);
        if (scenario == QLatin1String("newsletter_signup")) {
            const auto identities = p.processor->model().surfaceIds();
            const auto previousText = text.size(); const auto before = finished.size();
            QVERIFY(!session.sendText(QStringLiteral("Reply with text only."), false).isEmpty());
            QTRY_VERIFY(finished.size() == before + 1); QTRY_COMPARE(session.state(), A2aSession::Ready);
            QVERIFY(text.size() > previousText); QCOMPARE(p.processor->model().surfaceIds(), identities);
            e2e::assertViewTrees(p, data.value(QStringLiteral("turns")).toArray().last().toObject().value(QStringLiteral("expectViewTree")).toObject());
        }
        if (firstSurface >= 0) { QVERIFY(firstText >= 0); QVERIFY(firstText <= firstSurface); QVERIFY(firstSurface <= final); }
        for (const auto &failure : failures) QCOMPARE(failure[1].value<A2aSession::Layer>(), A2aSession::Core);
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join(QLatin1Char('\n'))));
        QVERIFY(!proxy.posts.isEmpty());
        QJsonArray outbound, recordedPosts;
        for (const auto &post : std::as_const(proxy.posts)) {
            recordedPosts.append(post.body);
            const auto msg = post.body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
            if (msg.isEmpty()) continue;
            const auto meta = msg.value(QStringLiteral("metadata")).toObject();
            const auto caps = meta.value(QStringLiteral("a2uiRendererCapabilities")).toObject();
            if (!caps.isEmpty()) QCOMPARE(caps.keys(), QStringList{QStringLiteral("1.0")});
            for (const auto &part : msg.value(QStringLiteral("parts")).toArray()) {
                const auto dataPart = part.toObject().value(QStringLiteral("data"));
                if (!dataPart.isObject()) continue;
                const auto envelope = dataPart.toObject(); validateOutbound(envelope); outbound.append(envelope);
                const auto action = envelope.value(QStringLiteral("action")).toObject();
                const auto models = data.value(QStringLiteral("turns")).toArray().first().toObject().value(QStringLiteral("expectDataModel")).toObject();
                const auto surface = action.value(QStringLiteral("surfaceId")).toString();
                if (!surface.isEmpty() && models.contains(surface))
                    QCOMPARE(meta.value(QStringLiteral("a2uiRendererDataModel")).toObject().value(QStringLiteral("surfaces")).toObject().value(surface), models.value(surface));
            }
        }
        if (scenario != QLatin1String("agent_functions")) {
            QJsonArray expected;
            for (const auto &turn : data.value(QStringLiteral("turns")).toArray())
                for (const auto &envelope : turn.toObject().value(QStringLiteral("expectOutbound")).toArray()) expected.append(envelope);
            e2e::assertOutbound(outbound, expected);
        } else {
            int calls = 0, errors = 0;
            for (const auto &envelope : std::as_const(outbound)) {
                if (envelope.toObject().contains(QStringLiteral("callAgentFunction"))) ++calls;
                if (envelope.toObject().contains(QStringLiteral("error"))) ++errors;
                QVERIFY(!envelope.toObject().contains(QStringLiteral("action")));
            }
            QCOMPARE(calls, 3); QCOMPARE(errors, 2);
        }
        auto *reply = probe.get(QNetworkRequest(base.resolved(QUrl(QStringLiteral("/e2e/log")))));
        QSignalSpy read(reply, &QNetworkReply::finished); QTRY_VERIFY(!read.isEmpty()); QCOMPARE(reply->error(), QNetworkReply::NoError);
        const auto log = reply->readAll(); reply->deleteLater(); QVERIFY(!log.isEmpty());
        const auto records = QJsonDocument::fromJson(log).array();
        QVERIFY(!records.isEmpty());
        QCOMPARE(records.first().toObject().value(QStringLiteral("version")), QJsonValue(QStringLiteral("1.0")));
        QCOMPARE(records.first().toObject().value(QStringLiteral("format")), QJsonValue(format));
        QCOMPARE(records.first().toObject().value(runtime == QLatin1String("python") ? QStringLiteral("a2ui_enabled") : QStringLiteral("a2uiEnabled")), QJsonValue(true));
        QVERIFY(records.first().toObject().value(QStringLiteral("chunks")).toInt() > 1);
        if (scenario == QLatin1String("newsletter_signup"))
            QCOMPARE(records.last().toObject().value(runtime == QLatin1String("python") ? QStringLiteral("a2ui_enabled") : QStringLiteral("a2uiEnabled")), QJsonValue(false));
        const auto name = runtime + QLatin1Char('-') + format + QLatin1Char('-') + scenario;
        QDir().mkpath(QStringLiteral(A2UI_A2A_LIVE_RESULTS));
        QFile result(QStringLiteral(A2UI_A2A_LIVE_RESULTS) + QLatin1Char('/') + name + QStringLiteral(".json")); QVERIFY(result.open(QIODevice::WriteOnly));
        result.write(QJsonDocument(QJsonObject{{QStringLiteral("posts"), recordedPosts}, {QStringLiteral("agentLog"), QJsonDocument::fromJson(log).isArray() ? QJsonValue(QJsonDocument::fromJson(log).array()) : QJsonValue(QJsonDocument::fromJson(log).object())},
            {QStringLiteral("firstTextMs"), firstText}, {QStringLiteral("firstSurfaceMs"), firstSurface}, {QStringLiteral("finalMs"), final}}).toJson());
        qInfo().noquote() << name << "text=" << firstText << "surface=" << firstSurface << "final=" << final;
        session.close();
#if A2UI_A2A_VIEWER_TESTS
        if (runtime == QLatin1String("python") && format == QLatin1String("direct_json") && scenario == QLatin1String("newsletter_signup")) {
            ViewerSession viewer; QStringList warnings;
            QQmlApplicationEngine engine; engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
            A2uiHost host; host.configure(&engine); A2uiBasicCatalog::createCatalog(&engine);
            connect(&engine, &QQmlEngine::warnings, &engine, [&](const QList<QQmlError> &list) {
                for (const auto &warning : list) warnings.append(warning.toString());
            });
            auto *context = engine.rootContext(); context->setContextProperty(QStringLiteral("viewerSession"), &viewer);
            context->setContextProperty(QStringLiteral("initialWidth"), 1280); context->setContextProperty(QStringLiteral("initialHeight"), 800);
            context->setContextProperty(QStringLiteral("initialAppearance"), 1); context->setContextProperty(QStringLiteral("integratedSurface"), true);
            engine.load(QUrl::fromLocalFile(QStringLiteral(A2UI_SOURCE_DIR "/tools/a2ui-viewer/Main.qml")));
            QVERIFY2(!engine.rootObjects().isEmpty(), qPrintable(warnings.join(QLatin1Char('\n'))));
            auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(window);
            viewer.connectA2a(options, data.value(QStringLiteral("turns")).toArray().first().toObject().value(QStringLiteral("userText")).toString());
            QTRY_VERIFY(viewer.surface() && view(window->contentItem(), QStringLiteral("emailInput")));
            QTRY_COMPARE(viewer.connectionStatus(), QStringLiteral("Ready"));
            const auto *field = view(window->contentItem(), QStringLiteral("emailInput"));
            QVERIFY(field->implementation()); QVERIFY(field->width() > 0 && field->height() > 0);
            QCOMPARE(viewer.errorCount(), 0); QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join(QLatin1Char('\n'))));
            viewer.reset();
            qInfo("viewer A2A: newsletter surface and native input rendered without errors");
        }
#endif
    }
};
#if defined(A2UI_A2A_DECISION_SOURCE)
void LiveTest::retainedDecisionForm()
{
    QTcpServer reserve; QVERIFY(reserve.listen(QHostAddress::LocalHost)); const auto port = reserve.serverPort(); reserve.close();
    QProcess agent; agent.setWorkingDirectory(QStringLiteral(A2UI_A2A_DECISION_SOURCE "/samples/agent/adk/decision_playground"));
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto *key : {"GEMINI_API_KEY", "GOOGLE_API_KEY", "GOOGLE_APPLICATION_CREDENTIALS", "GOOGLE_GENAI_USE_VERTEXAI", "JEV_API_KEY", "A2UI_DECISION_AUTH"})
        environment.remove(QString::fromLatin1(key));
    environment.insert(QStringLiteral("A2UI_DECISION_BACKEND"), QStringLiteral("mock"));
    environment.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1")); agent.setProcessEnvironment(environment);
    agent.start(QStringLiteral(A2UI_A2A_DECISION_PYTHON), {QStringLiteral("__main__.py"), QStringLiteral("--mode"), QStringLiteral("cascade"),
        QStringLiteral("--host"), QStringLiteral("localhost"), QStringLiteral("--port"), QString::number(port)});
    QVERIFY(agent.waitForStarted());
    const auto stop = qScopeGuard([&] {
        agent.terminate(); if (!agent.waitForFinished(3000)) { agent.kill(); agent.waitForFinished(3000); }
        QDir().mkpath(QStringLiteral(A2UI_A2A_LIVE_RESULTS));
        QFile log(QStringLiteral(A2UI_A2A_LIVE_RESULTS "/decision-form.log"));
        if (log.open(QIODevice::WriteOnly)) log.write(agent.readAllStandardOutput() + agent.readAllStandardError());
    });
    QTRY_VERIFY_WITH_TIMEOUT(([&] {
        QTcpSocket socket; socket.connectToHost(QHostAddress::LocalHost, port); return socket.waitForConnected(10);
    })() || agent.state() == QProcess::NotRunning, 30000);
    QVERIFY2(agent.state() == QProcess::Running, agent.readAllStandardError().constData());
    Pipeline p; p.processor->setOutboundListener({});
    p.processor->addCatalog(Catalog(CatalogApi::fromJson(json(R"({"protocolVersion":"1.0","catalogId":"https://a2ui.org/samples/decision_playground/rpc/v1","components":{},"functions":{"is_specific_bug_report":{"type":"object","returnType":"boolean","allowedCallers":"rendererOrAgent","properties":{"@call":{"const":"is_specific_bug_report"},"args":{"type":"object","properties":{"value":{"anyOf":[{"type":"string"},{"type":"object"}]}},"required":["value"],"unevaluatedProperties":false}},"required":["@call","args"]}}})"))));
    QObject::disconnect(&p.processor->model(), &SurfaceGroupModel::surfaceAdded, &p.engine, nullptr);
    connect(&p.processor->model(), &SurfaceGroupModel::surfaceAdded, &p.engine, [&](SurfaceModel *surface) {
        p.listeners.push_back(surface->errors().subscribe([&](const A2uiErrorInfo &error) { p.errors.append(serializeError(error)); }));
        p.listeners.push_back(surface->actions().subscribe([&](const QJsonObject &action) { p.actions.append(action); }));
    });
    RecordingProxy proxy; Options options;
    options.cardUrl = QUrl(QStringLiteral("http://localhost:%1/.well-known/agent-card.json").arg(port));
    options.allowLoopbackHttp = true; options.offerUnadvertisedA2ui = true;
    options.httpProxy = HttpProxy{QStringLiteral("127.0.0.1"), proxy.serverPort()};
    A2aSession session(*p.processor, options); QSignalSpy done(&session, &A2aSession::turnFinished), failures(&session, &A2aSession::failure);
    session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("/form bug"));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 15000); QCOMPARE(session.state(), A2aSession::InputRequired);
    const auto task = session.taskId(); QVERIFY(!task.isEmpty());
    auto *main = p.processor->model().surface(u"main"); QVERIFY(main);
    p.mount(main);
    QVERIFY(failures.isEmpty());
    QTRY_VERIFY(p.item(QStringLiteral("submit_btn")) && p.item(QStringLiteral("submit_btn"))->isEnabled());
    auto *button = p.node(QStringLiteral("submit_btn")); QVERIFY(button);
    for (int submit = 0; submit < 2; ++submit) {
        QVERIFY(p.click(QStringLiteral("submit_btn"))); QVERIFY(failures.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), submit + 2, 15000);
        QCOMPARE(session.state(), A2aSession::InputRequired); QCOMPARE(session.taskId(), task);
        QCOMPARE(p.processor->model().surface(u"main"), main); QCOMPARE(p.surface->surface(), main);
        QCOMPARE(p.node(QStringLiteral("submit_btn")), button);
    }
    QCOMPARE(p.actions.size(), 2); QVERIFY(p.processor->model().surfaceIds().size() > 1);
    int actions = 0; QJsonArray posts;
    for (const auto &post : std::as_const(proxy.posts)) {
        posts.append(post.body);
        const auto msg = post.body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
        for (const auto &part : msg.value(QStringLiteral("parts")).toArray()) {
            const auto action = part.toObject().value(QStringLiteral("data")).toObject().value(QStringLiteral("action")).toObject();
            if (action.isEmpty()) continue;
            ++actions; QCOMPARE(action.value(QStringLiteral("name")), QJsonValue(QStringLiteral("submit_bug")));
            QCOMPARE(action.value(QStringLiteral("surfaceId")), QJsonValue(QStringLiteral("main"))); QCOMPARE(msg.value(QStringLiteral("taskId")), QJsonValue(task));
        }
    }
    QCOMPARE(actions, 2); QVERIFY(failures.isEmpty()); QVERIFY2(p.errors.isEmpty(), QJsonDocument(p.errors).toJson().constData());
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join(QLatin1Char('\n'))));
    for (const auto &turn : done) QCOMPARE(turn[1].value<A2aSession::Outcome>(), A2aSession::NeedsInput);
    QDir().mkpath(QStringLiteral(A2UI_A2A_LIVE_RESULTS));
    QFile result(QStringLiteral(A2UI_A2A_LIVE_RESULTS "/decision-form.json")); QVERIFY(result.open(QIODevice::WriteOnly));
    result.write(QJsonDocument(QJsonObject{{QStringLiteral("posts"), posts}, {QStringLiteral("submits"), actions}}).toJson());
    session.close();
}
#endif
QTEST_MAIN(LiveTest)
#include "tst_live.moc"
