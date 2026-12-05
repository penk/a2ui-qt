// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "tst_mcp.h"
#include "../quick/pipeline.h"
#include "jsonlines.h"
#include "viewerintegration.h"
#include "viewersession.h"
#include <core/datamodel/datacontext.h>
#include <QFontInfo>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QSignalSpy>
#include <QTemporaryDir>
using namespace a2ui;
using namespace quicktest;
namespace {
QList<QQuickItem *> visualItems(QQuickItem *root)
{
    QList<QQuickItem *> result { root };
    for (auto child : root->childItems())
        result.append(visualItems(child));
    return result;
}
QString save(const QDir &directory, QString name, QByteArray bytes)
{
    const auto path = directory.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.flush())
        qFatal("Cannot write MCP viewer test file");
    return path;
}
void parserOptions(QCommandLineParser &parser)
{
    parser.addOptions({ { { QStringLiteral("stdio") }, QStringLiteral("stdio") },
        { { QStringLiteral("ws") }, QStringLiteral("ws"), QStringLiteral("URL") },
        { { QStringLiteral("a2a") }, QStringLiteral("a2a"), QStringLiteral("URL") },
        { { QStringLiteral("replay") }, QStringLiteral("replay"), QStringLiteral("FILE") },
        { { QStringLiteral("step") }, QStringLiteral("step"), QStringLiteral("N") },
        { { QStringLiteral("screenshot") }, QStringLiteral("screenshot"), QStringLiteral("FILE") },
        { { QStringLiteral("list") }, QStringLiteral("list") },
        { { QStringLiteral("dump-catalog") }, QStringLiteral("dump") } });
    addViewerMcpOptions(parser);
}
ViewerMcpOptions options(QStringList args, QByteArray token = {})
{
    QCommandLineParser parser;
    parserOptions(parser);
    args.prepend(QStringLiteral("viewer"));
    if (!parser.parse(args))
        qFatal("Test command line is malformed");
    return parseViewerMcpOptions(parser, token);
}
QJsonArray requests(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QJsonArray rows;
    for (const auto &line : file.readAll().split('\n'))
        if (!line.isEmpty())
            rows.append(QJsonDocument::fromJson(line).object());
    return rows;
}
int count(const QString &path, QString method, QString name = {})
{
    int result = 0;
    for (const auto &value : requests(path)) {
        const auto object = value.toObject();
        if (object.value(QStringLiteral("method")).toString() == method
            && (name.isEmpty()
                || object.value(QStringLiteral("params")).toObject().value(QStringLiteral("name")).toString()
                    == name))
            ++result;
    }
    return result;
}
struct Fixture {
    QTemporaryDir directory;
    QString receipt = directory.filePath(QStringLiteral("requests.jsonl"));
    QString config, grants;
    Fixture()
    {
        if (!directory.isValid())
            qFatal("Cannot create viewer test directory");
        config = save(QDir(directory.path()), QStringLiteral("stdio.json"),
            QJsonDocument(QJsonObject { { QStringLiteral("program"), QStringLiteral(A2UI_VIEWER_MCP_PEER) },
                              { QStringLiteral("arguments"), QJsonArray { receipt } },
                              { QStringLiteral("workingDirectory"), QStringLiteral(".") } })
                .toJson());
        QFile file(QStringLiteral(A2UI_SOURCE_DIR "/samples/mcp/grants.json"));
        if (!file.open(QIODevice::ReadOnly))
            qFatal("Cannot read sample grants");
        grants = save(QDir(directory.path()), QStringLiteral("grants.json"), file.readAll());
    }
    ViewerMcpOptions settings(QString call = QStringLiteral("show_form"))
    {
        return options({ QStringLiteral("--mcp-stdio-config"), config, QStringLiteral("--mcp-tools"), grants,
            QStringLiteral("--mcp-call"), call });
    }
};
struct Window {
    QStringList warnings;
    QQmlApplicationEngine engine;
    QQuickWindow *window = nullptr;
    explicit Window(ViewerSession &session)
    {
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        const auto published = session.publishedMcpCatalog();
        prepareViewerIntegration(engine, published ? &*published : nullptr);
        QObject::connect(&engine, &QQmlEngine::warnings, &engine, [this](const QList<QQmlError> &list) {
            for (const auto &error : list)
                warnings.append(error.toString());
        });
        auto context = engine.rootContext();
        context->setContextProperty(QStringLiteral("viewerSession"), &session);
        context->setContextProperty(QStringLiteral("initialWidth"), 1280);
        context->setContextProperty(QStringLiteral("initialHeight"), 800);
        context->setContextProperty(QStringLiteral("initialAppearance"), 1);
        context->setContextProperty(QStringLiteral("integratedSurface"), true);
        engine.load(QUrl::fromLocalFile(QStringLiteral(A2UI_VIEWER_DIR "/Main.qml")));
        if (!engine.rootObjects().isEmpty())
            window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    }
    void click(QQuickItem *item)
    {
        QTest::mouseClick(window, Qt::LeftButton, {},
            item->mapToScene({ item->width() / 2, item->height() / 2 }).toPoint());
        settle();
    }
    void press()
    {
        auto button = view(window->contentItem(), QStringLiteral("submit"));
        if (!button || !button->accessibilityTarget())
            qFatal("No sample button");
        click(button->accessibilityTarget());
    }
};
QJsonArray tree(QQuickItem *root)
{
    QJsonArray result;
    for (auto node : views(root)) {
        QJsonObject props;
        for (const auto &key : { QStringLiteral("text"), QStringLiteral("label"), QStringLiteral("value") })
            if (node->facade()->props().contains(key))
                props.insert(key, QJsonValue::fromVariant(node->facade()->props().value(key)));
        QString parent;
        for (auto item = node->parentItem(); item; item = item->parentItem())
            if (auto ancestor = qobject_cast<a2ui::quick::NodeView *>(item)) {
                parent = ancestor->facade()->componentId();
                break;
            }
        result.append(QJsonObject { { QStringLiteral("id"), node->facade()->componentId() },
            { QStringLiteral("parent"), parent }, { QStringLiteral("type"), node->facade()->type() },
            { QStringLiteral("props"), props }, { QStringLiteral("width"), node->width() },
            { QStringLiteral("height"), node->height() } });
    }
    return result;
}
} // namespace

void ViewerMcpTest::initTestCase()
{
    QFontInfo(QFont(QStringLiteral("Sans Serif"))).family();
    qmlRegisterType<JsonLines>("A2uiViewer.Models", 1, 0, "JsonLines");
}
void ViewerMcpTest::init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
void ViewerMcpTest::flags_data()
{
    QTest::addColumn<QStringList>("args");
    for (const auto &flag : { QStringLiteral("--mcp-loopback"), QStringLiteral("--mcp-legacy-sse"),
             QStringLiteral("--mcp-tools"), QStringLiteral("--mcp-call"), QStringLiteral("--mcp-call-args") })
        QTest::newRow(qPrintable(flag)) << (flag.endsWith(QLatin1String("tools"))
                    || flag.endsWith(QLatin1String("call")) || flag.endsWith(QLatin1String("args"))
                ? QStringList { flag, QStringLiteral("x") }
                : QStringList { flag });
    for (const auto &flag : { QStringLiteral("--stdio"), QStringLiteral("--ws"), QStringLiteral("--replay"),
             QStringLiteral("--step"), QStringLiteral("--screenshot"), QStringLiteral("--list"),
             QStringLiteral("--dump-catalog") }) {
        QStringList args { QStringLiteral("--mcp"), QStringLiteral("https://example.test/mcp"), flag };
        if (flag == QLatin1String("--ws") || flag == QLatin1String("--replay")
            || flag == QLatin1String("--step") || flag == QLatin1String("--screenshot"))
            args.append(QStringLiteral("x"));
        QTest::newRow(qPrintable(flag)) << args;
    }
    QTest::newRow("both") << QStringList { QStringLiteral("--mcp"),
        QStringLiteral("https://example.test/mcp"), QStringLiteral("--mcp-stdio-config"),
        QStringLiteral("x") };
    QTest::newRow("args-without-call") << QStringList { QStringLiteral("--mcp"),
        QStringLiteral("https://example.test/mcp"), QStringLiteral("--mcp-call-args"), QStringLiteral("x") };
    QTest::newRow("duplicate-option")
        << QStringList { QStringLiteral("--mcp"), QStringLiteral("https://example.test/mcp"),
               QStringLiteral("--mcp"), QStringLiteral("https://other.test/mcp") };
    QTest::newRow("published-without-connection") << QStringList{QStringLiteral("--mcp-published-catalog")};
    QTest::newRow("version-without-connection") << QStringList{QStringLiteral("--mcp-version"), QStringLiteral("2025-11-25")};
    QTest::newRow("unsupported-version") << QStringList{QStringLiteral("--mcp"), QStringLiteral("https://example.test/mcp"),
        QStringLiteral("--mcp-version"), QStringLiteral("2025-06-18")};
    QTest::newRow("modern-legacy-sse") << QStringList{QStringLiteral("--mcp"), QStringLiteral("https://example.test/sse"),
        QStringLiteral("--mcp-legacy-sse"), QStringLiteral("--mcp-version"), QStringLiteral("2026-07-28")};
}
void ViewerMcpTest::flags()
{
    QFETCH(QStringList, args);
    QVERIFY_THROWS_EXCEPTION(A2uiStateError, options(args));
}
void ViewerMcpTest::endpoint_data()
{
    QTest::addColumn<QString>("url");
    QTest::addColumn<bool>("loopback");
    QTest::addColumn<QByteArray>("token");
    QTest::addColumn<bool>("allowed");
    QTest::newRow("https") << QStringLiteral("https://example.test/mcp") << false << QByteArray("secret")
                           << true;
    QTest::newRow("loopback") << QStringLiteral("http://127.0.0.1:8000/mcp") << true << QByteArray {} << true;
    QTest::newRow("http") << QStringLiteral("http://127.0.0.1:8000/mcp") << false << QByteArray {} << false;
    QTest::newRow("http-bearer") << QStringLiteral("http://127.0.0.1:8000/mcp") << true
                                 << QByteArray("secret") << false;
    QTest::newRow("remote-http") << QStringLiteral("http://example.test/mcp") << true << QByteArray {}
                                 << false;
    QTest::newRow("credentials") << QStringLiteral("https://user:pass@example.test/mcp") << false
                                 << QByteArray {} << false;
    QTest::newRow("query") << QStringLiteral("https://example.test/mcp?token=secret") << false
                           << QByteArray {} << false;
    QTest::newRow("fragment") << QStringLiteral("https://example.test/mcp#fragment") << false << QByteArray {}
                              << false;
    QTest::newRow("relative") << QStringLiteral("/mcp") << false << QByteArray {} << false;
}
void ViewerMcpTest::endpoint()
{
    QFETCH(QString, url);
    QFETCH(bool, loopback);
    QFETCH(QByteArray, token);
    QFETCH(bool, allowed);
    QStringList args { QStringLiteral("--mcp"), url };
    if (loopback)
        args.append(QStringLiteral("--mcp-loopback"));
    if (!allowed) {
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, options(args, token));
        return;
    }
    const auto value = options(args, token);
    QVERIFY(value.enabled);
    QCOMPARE(bool(value.http.bearerToken), !token.isEmpty());
    if (!token.isEmpty())
        QCOMPARE(value.http.bearerToken(QUrl(QStringLiteral("https://example.test"))), token);
}
void ViewerMcpTest::grants_data()
{
    QTest::addColumn<QByteArray>("json");
    QTest::newRow("malformed") << QByteArray("[");
    QTest::newRow("object") << QByteArray("{}");
    QTest::newRow("entry-type") << QByteArray("[true]");
    QTest::newRow("missing-mode") << QByteArray(R"([{"name":"echo"}])");
    QTest::newRow("unknown") << QByteArray(R"([{"name":"echo","mode":"activatedAction","allowed":true}])");
    QTest::newRow("bool-mode") << QByteArray(R"([{"name":"echo","mode":true}])");
    QTest::newRow("flag-type") << QByteArray(
        R"([{"name":"echo","mode":"activatedAction","allowTargetWrite":"true"}])");
    QTest::newRow("uri") << QByteArray(
        R"([{"name":"echo","mode":"activatedAction","allowHydration":true,"resourceUris":["https://example.test/data"]}])");
    for (const auto &uri :
        { QStringLiteral("a2ui://test/data?query=1"), QStringLiteral("a2ui://test/../data"),
            QStringLiteral("a2ui://test/%2e%2e/data"), QStringLiteral("a2ui://test/with space"),
            QStringLiteral("a2ui://test/") + QString(2048, QChar(0x754c)) }) {
        QTest::newRow(qPrintable(QStringLiteral("invalid-uri-") + QString::number(uri.size()) + uri.left(32)))
            << QJsonDocument(QJsonArray { QJsonObject { { QStringLiteral("name"), QStringLiteral("echo") },
                                 { QStringLiteral("mode"), QStringLiteral("activatedAction") },
                                 { QStringLiteral("allowHydration"), true },
                                 { QStringLiteral("resourceUris"), QJsonArray { uri } } } })
                   .toJson();
    }
    QTest::newRow("prefix") << QByteArray(
        R"([{"name":"echo","mode":"activatedAction","allowHydration":true,"resourcePrefixes":["a2ui://test"]}])");
    QTest::newRow("no-hydration") << QByteArray(
        R"([{"name":"echo","mode":"activatedAction","resourceUris":["a2ui://test/data"]}])");
    QTest::newRow("duplicate-tool") << QByteArray(
        R"([{"name":"echo","mode":"activatedAction"},{"name":"echo","mode":"readOnlyBackground"}])");
    QTest::newRow("duplicate-key") << QByteArray(
        R"([{"name":"echo","mode":"readOnlyBackground","mode":"activatedAction"}])");
    QTest::newRow("escaped-duplicate-key")
        << QByteArray(R"([{"name":"echo","mode":"activatedAction","\u006dode":"readOnlyBackground"}])");
    QTest::newRow("utf8") << QByteArray("[\xff]");
    QTest::newRow("oversize") << QByteArray(256 * 1024 + 1, ' ');
}
void ViewerMcpTest::grants()
{
    QFETCH(QByteArray, json);
    Fixture f;
    const auto path = save(QDir(f.directory.path()), QStringLiteral("bad.json"), json);
    QVERIFY_THROWS_EXCEPTION(A2uiStateError,
        options({ QStringLiteral("--mcp-stdio-config"), f.config, QStringLiteral("--mcp-tools"), path }));
    QProcess child;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    env.remove(QStringLiteral("A2UI_MCP_BEARER_TOKEN"));
    child.setProcessEnvironment(env);
    child.start(QStringLiteral(A2UI_VIEWER_EXE),
        { QStringLiteral("--mcp-stdio-config"), f.config, QStringLiteral("--mcp-tools"), path });
    QVERIFY(child.waitForStarted(10000));
    QVERIFY(child.waitForFinished(10000));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), 2);
    QVERIFY(!QFile::exists(f.receipt));
    QVERIFY(!child.readAllStandardError().contains("token=secret"));
}
void ViewerMcpTest::configuration()
{
    Fixture f;
    auto value = f.settings();
    QVERIFY(value.stdio);
    QCOMPARE(value.grants.size(), 2);
    QCOMPARE(value.call, QStringLiteral("show_form"));
    QCOMPARE(QFileInfo(value.stdio->workingDirectory).canonicalFilePath(),
        QFileInfo(f.directory.path()).canonicalFilePath());
    const auto absent = options({ QStringLiteral("--mcp-stdio-config"), f.config });
    QVERIFY(absent.grants.isEmpty());
    QVERIFY_THROWS_EXCEPTION(A2uiStateError,
        options({ QStringLiteral("--mcp-stdio-config"), f.config, QStringLiteral("--mcp-tools"), f.grants,
            QStringLiteral("--mcp-call"), QStringLiteral("greet") }));
    auto sidecar = options({ QStringLiteral("--a2a"), QStringLiteral("https://agent.test"),
        QStringLiteral("--mcp"), QStringLiteral("https://mcp.test") });
    QVERIFY(sidecar.enabled);
    auto legacy = options({ QStringLiteral("--mcp"), QStringLiteral("https://mcp.test/sse"),
        QStringLiteral("--mcp-legacy-sse") });
    QCOMPARE(legacy.http.mode, a2ui::mcp::HttpOptions::LegacySse);
    QVERIFY_THROWS_EXCEPTION(A2uiStateError,
        options({ QStringLiteral("--mcp-stdio-config"), f.config, QStringLiteral("--mcp-loopback") }));
}

void ViewerMcpTest::stdioConfiguration()
{
    Fixture f;
    for (const auto &json :
        { QByteArray("{}"), QByteArray("[]"), QByteArray(R"({"program":12})"),
            QByteArray(R"({"program":"missing"})"), QByteArray(R"({"program":"missing","unknown":true})") }) {
        auto path = save(QDir(f.directory.path()), QStringLiteral("invalid-stdio.json"), json);
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, options({ QStringLiteral("--mcp-stdio-config"), path }));
    }
    QFile original(f.config);
    QVERIFY(original.open(QIODevice::ReadOnly));
    auto config = QJsonDocument::fromJson(original.readAll()).object();
    for (const auto &field : { QStringLiteral("arguments"), QStringLiteral("workingDirectory"),
             QStringLiteral("inheritEnvironment"), QStringLiteral("environment") }) {
        auto invalid = config;
        invalid.insert(field, true);
        auto path = save(
            QDir(f.directory.path()), QStringLiteral("invalid-field.json"), QJsonDocument(invalid).toJson());
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, options({ QStringLiteral("--mcp-stdio-config"), path }));
    }
    config.insert(QStringLiteral("arguments"), QJsonArray { QStringLiteral("same"), QStringLiteral("same") });
    config.insert(QStringLiteral("inheritEnvironment"), QJsonArray { QStringLiteral("LANG") });
    config.insert(QStringLiteral("environment"),
        QJsonObject { { QStringLiteral("EXPLICIT"), QStringLiteral("literal $(value)") } });
    auto path
        = save(QDir(f.directory.path()), QStringLiteral("environment.json"), QJsonDocument(config).toJson());
    auto parsed = options({ QStringLiteral("--mcp-stdio-config"), path });
    QCOMPARE(parsed.stdio->arguments, QStringList({ QStringLiteral("same"), QStringLiteral("same") }));
    QCOMPARE(parsed.stdio->inheritEnvironment, QStringList { QStringLiteral("LANG") });
    QCOMPARE(parsed.stdio->environment.value(QStringLiteral("EXPLICIT")), QStringLiteral("literal $(value)"));
    config.insert(QStringLiteral("inheritEnvironment"), QJsonArray { QStringLiteral("BAD=NAME") });
    path = save(QDir(f.directory.path()), QStringLiteral("invalid-env.json"), QJsonDocument(config).toJson());
    QVERIFY_THROWS_EXCEPTION(A2uiStateError, options({ QStringLiteral("--mcp-stdio-config"), path }));
}
void ViewerMcpTest::bootstrapArguments()
{
    Fixture f;
    const QByteArray literal = R"({"nested":{"@call":"doesNotExist","args":{}},"value":{"@path":"/secret"}})";
    auto path = save(QDir(f.directory.path()), QStringLiteral("args.json"), literal);
    auto settings = f.settings();
    settings = options({ QStringLiteral("--mcp-stdio-config"), f.config, QStringLiteral("--mcp-tools"),
        f.grants, QStringLiteral("--mcp-call"), QStringLiteral("show_form"),
        QStringLiteral("--mcp-call-args"), path });
    ViewerSession session;
    session.connectMcp(settings);
    QTRY_VERIFY_WITH_TIMEOUT(session.surface(), 15000);
    QCOMPARE(session.errorCount(), 0);
    for (const auto &entry : requests(f.receipt)) {
        const auto request = entry.toObject();
        if (request.value(QStringLiteral("method")) == QJsonValue(QStringLiteral("tools/call")))
            QCOMPARE(request.value(QStringLiteral("params"))
                         .toObject()
                         .value(QStringLiteral("arguments"))
                         .toObject(),
                QJsonDocument::fromJson(literal).object());
    }
    session.closeMcp();
    QTRY_VERIFY_WITH_TIMEOUT(!session.mcpStopping(), 10000);
    settle();
    for (const auto &bad : { QByteArray("[]"), QByteArray("{\"a\":1,\"a\":2}"),
             QByteArray("{\"a\":") + QByteArray(40, '[') + QByteArray(40, ']') + '}' }) {
        path = save(QDir(f.directory.path()), QStringLiteral("invalid-args.json"), bad);
        QVERIFY_THROWS_EXCEPTION(A2uiStateError,
            options({ QStringLiteral("--mcp-stdio-config"), f.config, QStringLiteral("--mcp-tools"), f.grants,
                QStringLiteral("--mcp-call"), QStringLiteral("show_form"), QStringLiteral("--mcp-call-args"),
                path }));
    }
}
void ViewerMcpTest::noDefaultGrant()
{
    Fixture f;
    ViewerSession session;
    auto settings = options({ QStringLiteral("--mcp-stdio-config"), f.config });
    session.connectMcp(settings);
    QTRY_VERIFY_WITH_TIMEOUT(session.connectionStatus().contains(QStringLiteral("Ready")), 15000);
    QCOMPARE(count(f.receipt, QStringLiteral("tools/call")), 0);
    QCOMPARE(count(f.receipt, QStringLiteral("resources/read")), 0);
    QVERIFY(session.surfaceIds().isEmpty());
    QCOMPARE(session.mcpPending(), 0);
    session.closeMcp();
    QTRY_VERIFY_WITH_TIMEOUT(!session.mcpStopping(), 10000);
    settle();
}
void ViewerMcpTest::commandLineStartup()
{
    Fixture f;
    QProcess child;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    environment.insert(QStringLiteral("QT_QUICK_CONTROLS_STYLE"), QStringLiteral("Basic"));
    environment.remove(QStringLiteral("A2UI_MCP_BEARER_TOKEN"));
    child.setProcessEnvironment(environment);
    child.start(QStringLiteral(A2UI_VIEWER_EXE),
        { QStringLiteral("--mcp-stdio-config"), f.config, QStringLiteral("--mcp-tools"), f.grants,
            QStringLiteral("--mcp-call"), QStringLiteral("show_form") });
    QVERIFY(child.waitForStarted(10000));
    QTRY_COMPARE_WITH_TIMEOUT(count(f.receipt, QStringLiteral("resources/read")), 1, 15000);
    QCOMPARE(count(f.receipt, QStringLiteral("tools/call"), QStringLiteral("show_form")), 1);
    QCOMPARE(child.state(), QProcess::Running);
    const auto diagnostics = child.readAllStandardError();
    QVERIFY2(!diagnostics.contains("Error") && !diagnostics.contains("failed"), diagnostics.constData());
    child.terminate();
    QVERIFY(child.waitForFinished(10000));
}
void ViewerMcpTest::sample()
{
    Fixture f;
    ViewerSession session;
    Window ui(session);
    QVERIFY2(ui.window, qPrintable(ui.warnings.join('\n')));
    const auto live = qEnvironmentVariable("A2UI_VIEWER_MCP_LIVE_CONFIG");
    if (live.isEmpty())
        session.connectMcp(f.settings());
    else
        session.connectMcp(options({ QStringLiteral("--mcp-stdio-config"), live,
            QStringLiteral("--mcp-tools"), QStringLiteral(A2UI_SOURCE_DIR "/samples/mcp/grants.json"),
            QStringLiteral("--mcp-call"), QStringLiteral("show_form") }));
    QTRY_VERIFY_WITH_TIMEOUT(
        session.surface() && view(ui.window->contentItem(), QStringLiteral("submit")), 15000);
    QCOMPARE(session.surfaceIds(), QStringList { QStringLiteral("greeting") });
    QVERIFY(session.connectionStatus().contains(QStringLiteral("2026-07-28")));
    QVERIFY(session.connectionStatus().contains(QStringLiteral("Ready")));
    auto field = view(ui.window->contentItem(), QStringLiteral("name"));
    QVERIFY(field && field->implementation());
    auto input = field->implementation()->property("input").value<QQuickItem *>();
    QVERIFY(input);
    QTRY_VERIFY(input->width() > 0 && input->height() > 0);
    input->forceActiveFocus();
    QTest::keyClick(ui.window, Qt::Key_A, Qt::ControlModifier);
    for (const auto c : QStringLiteral("Harbor"))
        QTest::keyClick(ui.window, c.toLatin1());
    settle();
    auto button = view(ui.window->contentItem(), QStringLiteral("submit"));
    QTRY_VERIFY(button->accessibilityTarget() && button->accessibilityTarget()->width() > 0);
    ui.press();
    QTRY_COMPARE_WITH_TIMEOUT(
        session.surface()->dataModel().get(JsonPointer::parse(u"/answer/structuredContent/message")),
        QJsonValue(QStringLiteral("Hello, Harbor!")), 10000);
    QTRY_COMPARE(view(ui.window->contentItem(), QStringLiteral("result"))
                     ->facade()
                     ->props()
                     .value(QStringLiteral("text"))
                     .toString(),
        QStringLiteral("Hello, Harbor!"));
    QTRY_COMPARE(session.mcpPending(), 0);
    QCOMPARE(
        session.messages()
            ->data(session.messages()->index(session.messages()->rowCount() - 1, 0), ViewerRecords::Detail)
            .toString(),
        QStringLiteral("Hello, Harbor!"));
    QCOMPARE(session.errorCount(), 0);
    QVERIFY2(ui.warnings.isEmpty(), qPrintable(ui.warnings.join('\n')));
    if (live.isEmpty()) {
        QCOMPARE(count(f.receipt, QStringLiteral("resources/read")), 1);
        QCOMPARE(count(f.receipt, QStringLiteral("tools/call"), QStringLiteral("greet")), 1);
    }
    qInfo().noquote() << QJsonDocument(
        QJsonObject { { QStringLiteral("event"), QStringLiteral("viewer-mcp-sample") },
            { QStringLiteral("status"), session.connectionStatus() },
            { QStringLiteral("dataModel"), session.surface()->dataModel().jsonSnapshot() },
            { QStringLiteral("tree"), tree(ui.window->contentItem()) },
            { QStringLiteral("errors"), session.errorCount() },
            { QStringLiteral("pending"), session.mcpPending() } })
                             .toJson(QJsonDocument::Compact);
    session.closeMcp();
    QTRY_VERIFY_WITH_TIMEOUT(!session.mcpStopping(), 10000);
    settle();
    QTRY_VERIFY(!session.surface());
    QCOMPARE(session.surfaceIds().size(), 0);
    QCOMPARE(session.mcpPending(), 0);
}
void ViewerMcpTest::viewerStates()
{
    Fixture f;
    ViewerSession session;
    Window ui(session);
    QVERIFY(ui.window);
    session.connectMcp(f.settings());
    QTRY_VERIFY_WITH_TIMEOUT(
        session.surface() && view(ui.window->contentItem(), QStringLiteral("submit")), 15000);
    const auto item = [&](const char *name) {
        for (auto candidate : visualItems(ui.window->contentItem()))
            if (candidate->objectName() == QLatin1String(name))
                return candidate;
        return static_cast<QQuickItem *>(nullptr);
    };
    for (const auto name : { "resetButton", "stepButton", "playButton", "stepCounter", "streamProgress" }) {
        auto control = item(name);
        QVERIFY(control);
        QVERIFY(!control->isVisible());
    }
    auto stream = item("messageStream");
    QVERIFY(stream);
    const auto badge = [&](const QString &state) {
        QMetaObject::invokeMethod(stream, "positionViewAtEnd");
        settle();
        for (auto object : visualItems(stream))
            if (object->objectName() == QLatin1String("messageStateBadge") && object->isVisible()
                && object->property("resultState").toString() == state)
                return object;
        return static_cast<QQuickItem *>(nullptr);
    };
    auto messages = session.messages();
    auto actions = session.actions();
    QTRY_COMPARE(
        messages->data(messages->index(0, 0), ViewerRecords::State).toString(), QStringLiteral("completed"));
    QTRY_VERIFY(badge(QStringLiteral("completed")));
    QCOMPARE(badge(QStringLiteral("completed"))->property("text").toString(), QStringLiteral("✓ Completed"));
    QCOMPARE(session.actionCount(), 0); // A host bootstrap is not a button action.
    auto surface = session.surface();
    DataContext data(surface->dataModel(), {}, *surface);
    auto button = view(ui.window->contentItem(), QStringLiteral("submit"));
    QTRY_VERIFY(button->accessibilityTarget() && button->accessibilityTarget()->width() > 0);
    for (const auto &name :
        { QStringLiteral("private-first-value"), QStringLiteral("private-second-value") }) {
        data.set(u"/input/name", name);
        settle();
        ui.press();
        QTRY_COMPARE(
            messages->data(messages->index(messages->rowCount() - 1, 0), ViewerRecords::State).toString(),
            QStringLiteral("completed"));
    }
    QCOMPARE(session.actionCount(), 2);
    QCOMPARE(item("actionsTab")->property("text").toString(), QStringLiteral("Actions · 2"));
    for (int i = 0; i < actions->rowCount(); ++i) {
        const auto text = actions->data(actions->index(i, 0), ViewerRecords::Detail).toString();
        auto summary = QJsonDocument::fromJson(text.toUtf8()).object();
        QCOMPARE(summary.value(QStringLiteral("tool")).toString(), QStringLiteral("greet"));
        QCOMPARE(summary.value(QStringLiteral("argumentFields")).toInt(), 1);
        QCOMPARE(summary.value(QStringLiteral("argumentValues")).toString(), QStringLiteral("hidden"));
        QCOMPARE(summary.value(QStringLiteral("state")).toString(), QStringLiteral("completed"));
        QVERIFY(!text.contains(QStringLiteral("private-first-value")));
        QVERIFY(!text.contains(QStringLiteral("private-second-value")));
    }
    QTRY_VERIFY(item("actionRecord"));
    QVERIFY(!item("actionRecord")
            ->property("recordDetail")
            .toString()
            .contains(QStringLiteral("private-first-value")));
    data.set(u"/input/name", QStringLiteral("slow"));
    settle();
    ui.press();
    QTRY_COMPARE(
        messages->data(messages->index(messages->rowCount() - 1, 0), ViewerRecords::State).toString(),
        QStringLiteral("pending"));
    QTRY_VERIFY(badge(QStringLiteral("pending")));
    ui.click(item("cancelMcpButton"));
    QTRY_COMPARE(
        messages->data(messages->index(messages->rowCount() - 1, 0), ViewerRecords::State).toString(),
        QStringLiteral("cancelled"));
    QTRY_VERIFY(badge(QStringLiteral("cancelled")));
    QCOMPARE(
        actions->data(actions->index(2, 0), ViewerRecords::State).toString(), QStringLiteral("cancelled"));
    data.set(u"/input/name", QStringLiteral("failure"));
    settle();
    ui.press();
    QTRY_COMPARE(
        messages->data(messages->index(messages->rowCount() - 1, 0), ViewerRecords::State).toString(),
        QStringLiteral("failed"));
    QTRY_VERIFY(badge(QStringLiteral("failed")));
    QVERIFY(!messages->data(messages->index(messages->rowCount() - 1, 0), ViewerRecords::Detail)
            .toString()
            .isEmpty());
    QCOMPARE(actions->data(actions->index(3, 0), ViewerRecords::State).toString(), QStringLiteral("failed"));
    for (auto model : { messages, actions, session.errors() })
        for (int i = 0; i < model->rowCount(); ++i)
            QVERIFY(!model->data(model->index(i, 0), ViewerRecords::Detail)
                    .toString()
                    .contains(QStringLiteral("private-server-error-value")));
    data.set(u"/input/name", QStringLiteral("slow"));
    settle();
    ui.press();
    QTRY_COMPARE(session.mcpPending(), 1);
    ui.click(item("closeMcpButton"));
    QTRY_VERIFY_WITH_TIMEOUT(!session.mcpStopping(), 10000);
    settle();
    QCOMPARE(messages->data(messages->index(messages->rowCount() - 1, 0), ViewerRecords::State).toString(),
        QStringLiteral("cancelled"));
    QVERIFY(!item("previewBadge")->isVisible());
    QVERIFY(item("mcpClosedStatus")->isVisible());
    QCOMPARE(item("mcpClosedStatus")->property("text").toString(), QStringLiteral("MCP closed"));
    QCOMPARE(item("surfacePlaceholder")->property("text").toString(), QStringLiteral("MCP closed"));
    QVERIFY(!item("dataLiveIndicator")->isVisible());
    QVERIFY(!session.surface());
    QVERIFY(ui.warnings.isEmpty());
}
void ViewerMcpTest::cancellationAndClose()
{
    Fixture f;
    ViewerSession session;
    Window ui(session);
    QVERIFY(ui.window);
    session.connectMcp(f.settings());
    QTRY_VERIFY_WITH_TIMEOUT(
        session.surface() && view(ui.window->contentItem(), QStringLiteral("submit")), 15000);
    auto cancel = ui.window->findChild<QQuickItem *>(QStringLiteral("cancelMcpButton"));
    auto close = ui.window->findChild<QQuickItem *>(QStringLiteral("closeMcpButton"));
    QVERIFY(cancel && close);
    QTRY_COMPARE(session.mcpPending(), 0);
    QTRY_VERIFY(!cancel->isEnabled());
    QVERIFY(close->isEnabled());
    QVERIFY(cancel->opacity() < 0.5);
    QCOMPARE(close->opacity(), qreal(1));
    auto surface = session.surface();
    DataContext data(surface->dataModel(), {}, *surface);
    data.set(u"/input/name", QStringLiteral("slow"));
    settle();
    auto button = view(ui.window->contentItem(), QStringLiteral("submit"));
    QTRY_VERIFY(button->accessibilityTarget() && button->accessibilityTarget()->width() > 0);
    ui.press();
    QTRY_COMPARE(session.mcpPending(), 1);
    QTRY_VERIFY(cancel->isEnabled());
    QCOMPARE(cancel->opacity(), qreal(1));
    ui.click(cancel);
    QTRY_COMPARE(session.mcpPending(), 0);
    QTRY_VERIFY(!cancel->isEnabled());
    QVERIFY(close->isEnabled());
    QVERIFY(cancel->opacity() < 0.5);
    QTRY_COMPARE(count(f.receipt, QStringLiteral("notifications/cancelled")), 1);
    QTest::qWait(100);
    QVERIFY(data.get(u"/answer").isUndefined());
    data.set(u"/input/name", QStringLiteral("Again"));
    settle();
    ui.press();
    QTRY_COMPARE(data.get(u"/answer/structuredContent/message"), QJsonValue(QStringLiteral("Hello, Again!")));
    QTRY_VERIFY(!cancel->isEnabled());
    QCOMPARE(count(f.receipt, QStringLiteral("tools/call"), QStringLiteral("greet")), 2);
    data.set(u"/input/name", QStringLiteral("slow"));
    settle();
    ui.press();
    QTRY_COMPARE(session.mcpPending(), 1);
    QVERIFY(cancel->isEnabled());
    QVERIFY(close->isEnabled());
    ui.click(close);
    QTRY_VERIFY(!session.surface());
    QCOMPARE(session.surfaceIds().size(), 0);
    QCOMPARE(session.mcpPending(), 0);
    QVERIFY(!session.mcpOpen());
    QTRY_VERIFY(!cancel->isEnabled());
    QTRY_VERIFY(!close->isEnabled());
    QVERIFY(cancel->opacity() < 0.5);
    QVERIFY(close->opacity() < 0.5);
    QTRY_VERIFY_WITH_TIMEOUT(!session.mcpStopping(), 10000);
    settle();
    const auto sent = requests(f.receipt).size();
    ui.click(cancel);
    ui.click(close);
    QCOMPARE(requests(f.receipt).size(), sent);
    QCOMPARE(session.errorCount(), 0);
    QVERIFY(ui.warnings.isEmpty());
}
void ViewerMcpTest::resetWhilePending()
{
    Fixture f;
    ViewerSession session;
    Window ui(session);
    session.connectMcp(f.settings());
    QTRY_VERIFY_WITH_TIMEOUT(
        session.surface() && view(ui.window->contentItem(), QStringLiteral("submit")), 15000);
    auto surface = session.surface();
    DataContext(surface->dataModel(), {}, *surface).set(u"/input/name", QStringLiteral("slow"));
    settle();
    auto button = view(ui.window->contentItem(), QStringLiteral("submit"));
    QTRY_VERIFY(button->accessibilityTarget() && button->accessibilityTarget()->width() > 0);
    ui.press();
    QTRY_COMPARE(session.mcpPending(), 1);
    session.reset();
    QTRY_VERIFY_WITH_TIMEOUT(!session.mcpStopping(), 10000);
    settle();
    QVERIFY(session.surfaceIds().isEmpty());
    QCOMPARE(session.mcpPending(), 0);
    session.connectMcp(f.settings());
    QTRY_VERIFY_WITH_TIMEOUT(session.surface(), 15000);
    QCOMPARE(session.errorCount(), 0);
    session.closeMcp();
    QTRY_VERIFY_WITH_TIMEOUT(!session.mcpStopping(), 10000);
    settle();
    QVERIFY(ui.warnings.isEmpty());
}
void ViewerMcpTest::windowCloseWaitsForStdio()
{
    Fixture f;
    ViewerSession session;
    Window ui(session);
    session.connectMcp(f.settings());
    QTRY_VERIFY_WITH_TIMEOUT(
        session.surface() && view(ui.window->contentItem(), QStringLiteral("submit")), 15000);
    auto surface = session.surface();
    DataContext(surface->dataModel(), {}, *surface).set(u"/input/name", QStringLiteral("slow"));
    settle();
    auto button = view(ui.window->contentItem(), QStringLiteral("submit"));
    QTRY_VERIFY(button->accessibilityTarget() && button->accessibilityTarget()->width() > 0);
    ui.press();
    QTRY_COMPARE(session.mcpPending(), 1);
    auto app = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
    QVERIFY(app);
    const auto previous = app->quitOnLastWindowClosed();
    auto shutdown = coordinateViewerMcpShutdown(*app, session);
    bool expired = false;
    QTimer deadline;
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, app, [&] {
        expired = true;
        app->quit();
    });
    deadline.start(10000);
    QTimer::singleShot(0, ui.window, [&] { QVERIFY(ui.window->close()); });
    const auto exit = app->exec();
    deadline.stop();
    shutdown.reset();
    app->setQuitOnLastWindowClosed(previous);
    QCOMPARE(exit, 0);
    QVERIFY(!expired);
    QVERIFY(!session.mcpStopping());
    QVERIFY(!session.surface());
    QCOMPARE(session.mcpPending(), 0);
    QCOMPARE(session.errorCount(), 0);
    QVERIFY(ui.warnings.isEmpty());
}
void ViewerMcpTest::denialAndSafeLog()
{
    Fixture f;
    ViewerSession session;
    Window ui(session);
    session.connectMcp(f.settings());
    QTRY_VERIFY_WITH_TIMEOUT(session.surface(), 15000);
    auto surface = session.surface();
    const QJsonObject call { { QStringLiteral("@call"), QStringLiteral("callMcpTool") },
        { QStringLiteral("catalogId"), a2ui::mcp::McpUiBinding::catalogId() },
        { QStringLiteral("args"),
            QJsonObject { { QStringLiteral("name"), QStringLiteral("forbidden") },
                { QStringLiteral("arguments"),
                    QJsonObject {
                        { QStringLiteral("password"), QStringLiteral("private-argument-value") } } } } } };
    QVERIFY(surface->dispatchAction({ { QStringLiteral("functionCall"), call } }, QStringLiteral("button"),
        {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture));
    QTRY_VERIFY(session.errorCount() > 0);
    QCOMPARE(count(f.receipt, QStringLiteral("tools/call"), QStringLiteral("forbidden")), 0);
    for (auto model : { session.messages(), session.actions(), session.errors() })
        for (int i = 0; i < model->rowCount(); ++i)
            QVERIFY(!model->data(model->index(i, 0), ViewerRecords::Detail)
                    .toString()
                    .contains(QStringLiteral("private-argument-value")));
    session.closeMcp();
    QTRY_VERIFY_WITH_TIMEOUT(!session.mcpStopping(), 10000);
    settle();
}
void ViewerMcpTest::htmlNotice()
{
    Fixture f;
    f.grants = save(QDir(f.directory.path()), QStringLiteral("html.json"),
        R"([{"name":"html","mode":"readOnlyBackground","allowHydration":true}])");
    ViewerSession session;
    Window ui(session);
    session.connectMcp(f.settings(QStringLiteral("html")));
    QTRY_VERIFY_WITH_TIMEOUT(session.surface(), 15000);
    auto root = view(ui.window->contentItem(), QStringLiteral("root"));
    QTRY_VERIFY(root);
    QCOMPARE(root->facade()->props().value(QStringLiteral("text")).toString(),
        QStringLiteral("This tool provides a web app that this client cannot display"));
    for (int i = 0; i < session.messages()->rowCount(); ++i)
        QVERIFY(!session.messages()
                ->data(session.messages()->index(i, 0), ViewerRecords::Detail)
                .toString()
                .contains(QStringLiteral("<script>")));
    QCOMPARE(session.errorCount(), 0);
    QVERIFY(ui.warnings.isEmpty());
    session.closeMcp();
    QTRY_VERIFY_WITH_TIMEOUT(!session.mcpStopping(), 10000);
    settle();
}
void ViewerMcpTest::sidecarKeepsOuterProcessor()
{
    Fixture f;
    ViewerSession outer, mcp;
    const auto create = QJsonDocument::fromJson(
        R"({"version":"1.0","createSurface":{"surfaceId":"greeting","catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json","components":[{"id":"root","component":"Text","text":"Outer agent"}]}})")
                            .object();
    QVERIFY(outer.loadDocument(create));
    QVERIFY(outer.step());
    auto original = outer.surface();
    outer.setSidecar(&mcp);
    Window ui(outer);
    QVERIFY(ui.window);
    mcp.connectMcp(f.settings());
    QTRY_VERIFY_WITH_TIMEOUT(mcp.surface(), 15000);
    QCOMPARE(outer.surface(), original);
    QVERIFY(mcp.surface() != original);
    QCOMPARE(outer.surfaceIds(), mcp.surfaceIds());
    auto picker = ui.window->findChild<QObject *>(QStringLiteral("sessionPicker"));
    QVERIFY(picker);
    QVERIFY(picker->setProperty("currentIndex", 1));
    settle();
    QTRY_VERIFY(view(ui.window->contentItem(), QStringLiteral("submit")));
    QCOMPARE(outer.surface(), original);
    QVERIFY(original->dispatchAction(
        QJsonObject { { QStringLiteral("event"),
            QJsonObject { { QStringLiteral("name"), QStringLiteral("outerAction") } } } },
        QStringLiteral("root")));
    QCOMPARE(outer.actionCount(), 1);
    QCOMPARE(mcp.actionCount(), 0);
    mcp.closeMcp();
    QTRY_VERIFY_WITH_TIMEOUT(!mcp.mcpStopping(), 10000);
    settle();
    QCOMPARE(outer.surface(), original);
    QVERIFY(!original->isDisposed());
    QVERIFY(ui.warnings.isEmpty());
}

void ViewerMcpTest::publishedOptions()
{
    QVERIFY(
        !options({ QStringLiteral("--mcp"), QStringLiteral("https://example.test/mcp") }).publishedCatalog);
    const auto direct = options({ QStringLiteral("--mcp"), QStringLiteral("https://example.test/mcp"),
        QStringLiteral("--mcp-published-catalog") });
    QVERIFY(direct.enabled);
    QVERIFY(direct.publishedCatalog);
    QCOMPARE(direct.version, a2ui::mcp::Version::Auto);
    const auto legacy = options({ QStringLiteral("--mcp"), QStringLiteral("https://example.test/mcp"),
        QStringLiteral("--mcp-version"), QStringLiteral("2025-11-25") });
    QCOMPARE(legacy.version, a2ui::mcp::Version::V20251125);
    const auto modern = options({ QStringLiteral("--mcp"), QStringLiteral("https://example.test/mcp"),
        QStringLiteral("--mcp-version"), QStringLiteral("2026-07-28") });
    QCOMPARE(modern.version, a2ui::mcp::Version::V20260728);
    const auto outer = options({ QStringLiteral("--a2a"), QStringLiteral("https://example.test/agent"),
        QStringLiteral("--mcp-published-catalog") });
    QVERIFY(!outer.enabled);
    QVERIFY(outer.publishedCatalog);
}
void ViewerMcpTest::directoryTextLimits()
{
    const auto settings = viewerMcpBindingOptions();
    QCOMPARE(settings.maxTextItems,4096); QCOMPARE(settings.maxTextSubjectPoints,262144);
    QCOMPARE(settings.textTimeoutMs,500); QCOMPARE(settings.maxTransformSteps,4000000);
    ViewerSession session;
    session.enablePublishedMcpCatalog();
    auto document = json(R"({"version":"1.0","createSurface":{
      "surfaceId":"directory","catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json",
      "components":[{"id":"root","component":"Text","text":"Ready"}]}})");
    QVERIFY(session.loadDocument(document)); QVERIFY(session.step());
    a2ui::DataContext data(session.surface()->dataModel(),{},*session.surface());
    const auto expression = json(R"({"@call":"split","catalogId":"https://a2ui.org/specification/v1_0/catalogs/mcp/catalog.json",
      "args":{"value":{"@path":"/listing"},"separator":"\n"}})");
    data.set(u"/listing",QStringList(2000,QStringLiteral("typical-file-name.md")).join(QLatin1Char('\n')));
    const auto result = data.resolveDynamicValue(expression);
    QVERIFY2(!result.failure,result.failure ? qPrintable(result.failure->message) : "");
    QCOMPARE(result.value.toArray().size(),2000);
    session.reset();
    QVERIFY(session.step());
    a2ui::DataContext resetData(session.surface()->dataModel(),{},*session.surface());
    resetData.set(u"/listing",QStringList(2000,QStringLiteral("another-name.md")).join(QLatin1Char('\n')));
    const auto again = resetData.resolveDynamicValue(expression);
    QVERIFY(!again.failure); QCOMPARE(again.value.toArray().size(),2000);
}
void ViewerMcpTest::publishedNotice_data()
{
    QTest::addColumn<bool>("bareCatalogId");
    QTest::newRow("explicit-catalog") << false;
    QTest::newRow("upstream-bare-catalog") << true;
}
void ViewerMcpTest::publishedNotice()
{
    QFETCH(bool, bareCatalogId);
    ViewerSession session;
    QVERIFY(!session.publishedMcpCatalog());
    session.enablePublishedMcpCatalog();
    Window ui(session);
    QVERIFY(ui.window);
    auto document = json(R"JSON({"version":"1.0","createSurface":{
      "surfaceId":"notice","catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json",
      "dataModel":{"title":"<b>Plain title</b>","rows":[1,2]},
      "components":[
        {"id":"root","component":"Column","children":["count","app"]},
        {"id":"count","component":"Text","text":{"@call":"transformData","catalogId":"https://a2ui.org/specification/v1_0/catalogs/mcp/catalog.json","args":{"jmespath":"to_string(length(@))","data":{"@path":"/rows"}}}},
        {"id":"app","component":"McpApp","@catalogId":"https://a2ui.org/specification/v1_0/catalogs/mcp/catalog.json",
         "title":{"@path":"/title"},"htmlContent":"<script>PRIVATE_HTML_SENTINEL; fetch('https://example.test/unused')</script>",
         "allowedTools":["anything"],"allowedFunctions":{"openUrl":{}},"data":{"paths":{"board":"/rows"}}}
      ]}})JSON");
    if (bareCatalogId) {
        auto create = document.value(QStringLiteral("createSurface")).toObject();
        auto components = create.value(QStringLiteral("components")).toArray();
        auto app = components[2].toObject();
        app.insert(QStringLiteral("catalogId"), app.take(QStringLiteral("@catalogId")));
        components[2] = app;
        create.insert(QStringLiteral("components"), components);
        document.insert(QStringLiteral("createSurface"), create);
    }
    QVERIFY(session.loadDocument(document));
    QVERIFY(session.step());
    QStringList diagnostics = ui.warnings;
    for (int i = 0; i < session.errors()->rowCount(); ++i)
        diagnostics.append(
            session.errors()->data(session.errors()->index(i, 0), ViewerRecords::Detail).toString());
    QVERIFY2(session.surface(), qPrintable(diagnostics.join(QLatin1Char('\n'))));
    QCOMPARE(session.errorCount(), 0);
    QVERIFY(QFile::exists(QStringLiteral(":/qt/qml/A2UI/Mcp/McpAppNotice.qml")));
    QTRY_VERIFY2(view(ui.window->contentItem(), QStringLiteral("app")),
        qPrintable(diagnostics.join(QLatin1Char('\n'))));
    const auto app = view(ui.window->contentItem(), QStringLiteral("app"))->implementation();
    QVERIFY(app);
    const auto title = app->findChild<QObject *>(QStringLiteral("mcpAppTitle"));
    const auto notice = app->findChild<QObject *>(QStringLiteral("mcpAppUnsupportedNotice"));
    QVERIFY(title);
    QVERIFY(notice);
    QCOMPARE(title->property("text").toString(), QStringLiteral("<b>Plain title</b>"));
    QCOMPARE(title->property("textFormat").toInt(), int(Qt::PlainText));
    QCOMPARE(notice->property("text").toString(),
        QStringLiteral("This tool provides a web app that this client cannot display"));
    QCOMPARE(notice->property("textFormat").toInt(), int(Qt::PlainText));
    QCOMPARE(view(ui.window->contentItem(), QStringLiteral("count"))
                 ->facade()
                 ->props()
                 .value(QStringLiteral("text"))
                 .toString(),
        QStringLiteral("2"));
    QVERIFY(app->width() > 0);
    QVERIFY(app->height() > 0);
    DataContext(session.surface()->dataModel(), {}, *session.surface())
        .set(u"/title", QStringLiteral("Changed title"));
    QTRY_COMPARE(title->property("text").toString(), QStringLiteral("Changed title"));
    for (auto item : visualItems(ui.window->contentItem()))
        QVERIFY(!item->property("text").toString().contains(QStringLiteral("PRIVATE_HTML_SENTINEL")));
    for (int i = 0; i < session.messages()->rowCount(); ++i) {
        const auto text
            = session.messages()->data(session.messages()->index(i, 0), ViewerRecords::Detail).toString();
        QVERIFY(text.contains(QStringLiteral("[HTML omitted]")));
        QVERIFY(!text.contains(QStringLiteral("PRIVATE_HTML_SENTINEL")));
    }
    QCOMPARE(session.actionCount(), 0);
    QCOMPARE(session.errorCount(), 0);
    QVERIFY(ui.warnings.isEmpty());
    session.reset();
    QVERIFY(session.step());
    QTRY_VERIFY(view(ui.window->contentItem(), QStringLiteral("app")));
    QCOMPARE(session.errorCount(), 0);
    QVERIFY(ui.warnings.isEmpty());
}
void ViewerMcpTest::publishedOuterHasNoSidecarGrants()
{
    Fixture f;
    ViewerSession outer, mcp;
    outer.enablePublishedMcpCatalog();
    QVERIFY(outer.loadDocument(json(
        R"({"version":"1.0","createSurface":{"surfaceId":"outer","catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json","components":[
      {"id":"root","component":"Button","child":"label","action":{"functionCall":{"@call":"callMcpTool","catalogId":"https://a2ui.org/specification/v1_0/catalogs/mcp/catalog.json","args":{"name":"greet","arguments":{"name":"Hidden"}}}}},
      {"id":"label","component":"Text","text":"Outer call"}]}})")));
    QVERIFY(outer.step());
    outer.setSidecar(&mcp);
    auto settings = f.settings();
    settings.publishedCatalog = true;
    mcp.connectMcp(settings);
    Window ui(outer);
    QVERIFY(ui.window);
    QTRY_VERIFY_WITH_TIMEOUT(mcp.surface(), 15000);
    const auto button = view(ui.window->contentItem(), QStringLiteral("root"));
    QVERIFY(button);
    QTRY_VERIFY(button->accessibilityTarget() && button->accessibilityTarget()->width() > 0);
    ui.click(button->accessibilityTarget());
    QTRY_VERIFY(outer.errorCount() > 0);
    QCOMPARE(count(f.receipt, QStringLiteral("tools/call"), QStringLiteral("greet")), 0);
    QCOMPARE(mcp.mcpPending(), 0);
    QCOMPARE(mcp.errorCount(), 0);
    mcp.closeMcp();
    QTRY_VERIFY_WITH_TIMEOUT(!mcp.mcpStopping(), 10000);
    QVERIFY(ui.warnings.isEmpty());
}

QTEST_MAIN(ViewerMcpTest)
