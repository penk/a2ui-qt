// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "../quick/pipeline.h"
#include "jsonlines.h"
#include "liveproxy.h"
#include "../a2a/recordingproxy.h"
#include "viewerintegration.h"
#include <quick/registry/mcpappnotice.h>
#include "viewersession.h"
#include <QCryptographicHash>
#include <QFontInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QTemporaryDir>
#include <mcp/stdiotransport.h>
using namespace a2ui;
using namespace a2ui::mcp;
using namespace quicktest;

namespace {
const QString peers = QStringLiteral(A2UI_MCP_PEERS);
const QString node = QStringLiteral(A2UI_MCP_NODE);
const QString results = QStringLiteral(A2UI_MCP_UPSTREAM_RESULTS);
QByteArray read(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Cannot read upstream evaluation fixture");
    return file.readAll();
}
void write(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.flush())
        qFatal("Cannot write upstream evaluation result");
}
QJsonObject object(const QString &path) { return QJsonDocument::fromJson(read(path)).object(); }
QString hash(const QString &path)
{
    return QString::fromLatin1(QCryptographicHash::hash(read(path), QCryptographicHash::Sha256).toHex());
}
QJsonArray tree(QQuickItem *root)
{
    QJsonArray rows;
    for (auto item : views(root)) {
        QJsonObject props;
        for (const auto &key : { QStringLiteral("text"), QStringLiteral("label"), QStringLiteral("value") })
            if (item->facade()->props().contains(key))
                props.insert(key, QJsonValue::fromVariant(item->facade()->props().value(key)));
        rows.append(QJsonObject { { QStringLiteral("id"), item->coreNode()->componentId() },
            { QStringLiteral("type"), item->coreNode()->type() },
            { QStringLiteral("scope"), item->coreNode()->dataPath() }, { QStringLiteral("props"), props },
            { QStringLiteral("width"), item->width() }, { QStringLiteral("height"), item->height() } });
    }
    return rows;
}
QJsonArray errors(ViewerSession &session)
{
    QJsonArray values;
    for (int i = 0; i < session.errors()->rowCount(); ++i)
        values.append(
            session.errors()->data(session.errors()->index(i, 0), ViewerRecords::Detail).toString());
    return values;
}
class TraceTransport final : public McpTransport {
    std::unique_ptr<McpTransport> inner;

public:
    QList<OutboundMessage> calls, reads;
    explicit TraceTransport(std::unique_ptr<McpTransport> transport)
        : inner(std::move(transport))
    {
        connect(inner.get(), &McpTransport::opened, this, &McpTransport::opened);
        connect(inner.get(), &McpTransport::received, this, &McpTransport::received);
        connect(inner.get(), &McpTransport::requestFailed, this, &McpTransport::requestFailed);
        connect(inner.get(), &McpTransport::failed, this, &McpTransport::failed);
        connect(inner.get(), &McpTransport::closed, this, &McpTransport::closed);
    }
    Kind kind() const override { return inner->kind(); }
    void open() override { inner->open(); }
    void send(const OutboundMessage &message) override
    {
        auto forwarded = message;
        forwarded.beforeDispatch = [this, message] {
            if (message.beforeDispatch && !message.beforeDispatch())
                return false;
            if (message.method == QLatin1String("tools/call"))
                calls.append(message);
            if (message.method == QLatin1String("resources/read"))
                reads.append(message);
            return true;
        };
        inner->send(forwarded);
    }
    void finish(const QString &id) override { inner->finish(id); }
    void cancel(const QString &id) override { inner->cancel(id); }
    void close() override { inner->close(); }
};
QJsonObject component(const QJsonArray &messages, QString id)
{
    for (const auto &message : messages)
        for (const auto &entry : message.toObject()
                 .value(QStringLiteral("updateComponents"))
                 .toObject()
                 .value(QStringLiteral("components"))
                 .toArray())
            if (entry.toObject().value(QStringLiteral("id")).toString() == id)
                return entry.toObject();
    qFatal("Missing frozen filesystem component");
}
QJsonValue actionUpdates(QJsonObject entry)
{
    return entry.value(QStringLiteral("action"))
        .toObject()
        .value(QStringLiteral("functionCall"))
        .toObject()
        .value(QStringLiteral("args"))
        .toObject()
        .value(QStringLiteral("updates"));
}
void installNotice(QQmlEngine &engine, const Catalog &catalog)
{
    a2ui::quick::ImplementationRegistry::forEngine(&engine).registerComponent(catalog.api().id(),
        { catalog.api().components().value(QStringLiteral("McpApp")),
            a2ui::quick::mcpAppNoticeUrl(), {} });
}
QPair<quint16, quint16> ports()
{
    QTcpServer first, second;
    if (!first.listen(QHostAddress::LocalHost) || !second.listen(QHostAddress::LocalHost))
        qFatal("Cannot reserve evaluation ports");
    return { first.serverPort(), second.serverPort() };
}
struct Process {
    QProcess process;
    QByteArray out, err;
    QString path;
    explicit Process(QString log)
        : path(std::move(log))
    {
        QObject::connect(&process, &QProcess::readyReadStandardOutput, &process,
            [this] { out += process.readAllStandardOutput(); });
        QObject::connect(&process, &QProcess::readyReadStandardError, &process,
            [this] { err += process.readAllStandardError(); });
    }
    ~Process()
    {
        if (process.state() != QProcess::NotRunning) {
            process.terminate();
            if (!process.waitForFinished(3000)) {
                process.kill();
                if (!process.waitForFinished(3000))
                    qFatal("Evaluation process did not stop");
            }
        }
        out += process.readAllStandardOutput();
        err += process.readAllStandardError();
        write(path + QStringLiteral(".stdout"), out);
        write(path + QStringLiteral(".stderr"), err);
    }
    void start(QString program, QStringList arguments, QString cwd, QProcessEnvironment env)
    {
        process.setProgram(program);
        process.setArguments(arguments);
        process.setWorkingDirectory(cwd);
        process.setProcessEnvironment(env);
        process.start();
    }
};
QJsonArray rpcRequests(const QString &directory)
{
    QJsonArray result;
    for (const auto &name :
        QDir(directory).entryList({ QStringLiteral("*-request.http") }, QDir::Files, QDir::Name)) {
        auto bytes = read(QDir(directory).filePath(name));
        while (!bytes.isEmpty()) {
            const auto headerEnd = bytes.indexOf("\r\n\r\n");
            if (headerEnd < 0)
                break;
            qsizetype size = 0;
            for (const auto &line : bytes.first(headerEnd).split('\n'))
                if (line.toLower().startsWith("content-length:"))
                    size = line.sliced(15).trimmed().toLongLong();
            if (size < 0 || size > 4 * 1024 * 1024 || bytes.size() < headerEnd + 4 + size)
                break;
            const auto value = QJsonDocument::fromJson(bytes.sliced(headerEnd + 4, size)).object();
            if (!value.isEmpty())
                result.append(value);
            bytes.remove(0, headerEnd + 4 + size);
        }
    }
    return result;
}
int count(const QJsonArray &requests, const QString &method, const QString &name = {})
{
    int total = 0;
    for (const auto &value : requests) {
        const auto request = value.toObject();
        if (request.value(QStringLiteral("method")).toString() == method
            && (name.isEmpty()
                || request.value(QStringLiteral("params")).toObject().value(QStringLiteral("name")).toString()
                    == name))
            ++total;
    }
    return total;
}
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
            for (const auto &value : list)
                warnings.append(value.toString());
        });
        auto context = engine.rootContext();
        context->setContextProperty(QStringLiteral("viewerSession"), &session);
        context->setContextProperty(QStringLiteral("initialWidth"), 1280);
        context->setContextProperty(QStringLiteral("initialHeight"), 900);
        context->setContextProperty(QStringLiteral("initialAppearance"), 1);
        context->setContextProperty(QStringLiteral("integratedSurface"), true);
        engine.load(QUrl::fromLocalFile(QStringLiteral(A2UI_VIEWER_DIR "/Main.qml")));
        if (!engine.rootObjects().isEmpty())
            window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    }
};
}

class UpstreamTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QFontInfo(QFont(QStringLiteral("Sans Serif"))).family();
        qmlRegisterType<JsonLines>("A2uiViewer.Models", 1, 0, "JsonLines");
        QVERIFY(QDir().mkpath(results));
        const auto manifest = object(peers + QStringLiteral("/build-manifest.json"));
        QCOMPARE(
            manifest.value(QStringLiteral("source")).toObject().value(QStringLiteral("revision")).toString(),
            QStringLiteral("53a931343970b374ee4a213ef036282afd5f27b4"));
        const auto files = manifest.value(QStringLiteral("preparedFiles")).toObject();
        for (auto it = files.begin(); it != files.end(); ++it)
            QCOMPARE(hash(peers + QLatin1Char('/') + it.key()), it.value().toString());
    }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void filesystem()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto directory = QFileInfo(root.path()).canonicalFilePath();
        QVERIFY(QDir(directory).mkdir(QStringLiteral("docs")));
        write(directory + QStringLiteral("/notes.md"), "# Notes\nA native file view.\n");
        write(directory + QStringLiteral("/docs/guide.md"), "# Guide\nA confined directory.\n");
        const auto package
            = peers + QStringLiteral("/filesystem/node_modules/@modelcontextprotocol/server-filesystem");
        QCOMPARE(
            object(package + QStringLiteral("/package.json")).value(QStringLiteral("version")).toString(),
            QStringLiteral("2026.8.31"));
        StdioOptions options;
        options.program = node;
        options.arguments = { package + QStringLiteral("/dist/index.js"), directory };
        options.workingDirectory = directory;
        auto process = std::make_unique<StdioTransport>(options);
        auto child = process.get();
        auto transport = std::make_unique<TraceTransport>(std::move(process));
        auto wire = transport.get();
        McpClient client(std::move(transport));
        client.open();
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), McpClient::Ready, 15000);
        QCOMPARE(client.serverInfo().version, Version::V20251125);
        Pipeline p;
        McpUiBinding binding(*p.processor);
        const auto published = binding.createPublishedCatalog();
        p.processor->addCatalog(published);
        installNotice(p.engine, published);
        binding.addClient(QStringLiteral("filesystem"), client);
        const auto file = peers
            + QStringLiteral("/source/samples/community/mcp/a2ui-over-mcp-filesystem/a2ui_filesystem.json");
        const auto digest = hash(file);
        QCOMPARE(digest,
            object(peers + QStringLiteral("/build-manifest.json"))
                .value(QStringLiteral("fixtures"))
                .toObject()
                .value(QStringLiteral("samples/community/mcp/a2ui-over-mcp-filesystem/a2ui_filesystem.json"))
                .toString());
        const auto payload = QJsonDocument::fromJson(read(file)).array();
        QVERIFY(!payload.isEmpty());
        p.process(payload);
        QVERIFY2(p.model(), qPrintable(QString::fromUtf8(QJsonDocument(p.errors).toJson())));
        p.window.resize(1280, 900);
        p.surface->setSize({ 1280, 900 });
        settle();
        DataContext data(p.model()->dataModel(), {}, *p.model());
        data.set(u"/dir", directory); // Runtime host input; the frozen payload is unchanged.
        auto grant = [&](QString tool, ToolGrant::Mode mode) {
            ToolGrant value;
            value.clientId = QStringLiteral("filesystem");
            value.toolName = tool;
            value.surface = p.model();
            value.mode = mode;
            value.allowTargetWrite = true;
            value.arguments = [directory](const QJsonObject &args) {
                const auto canonical
                    = QFileInfo(args.value(QStringLiteral("path")).toString()).canonicalFilePath();
                return !canonical.isEmpty()
                    && (canonical == directory || canonical.startsWith(directory + QLatin1Char('/')));
            };
            return value;
        };
        binding.setGrants(
            { grant(QStringLiteral("list_directory_with_sizes"), ToolGrant::ReadOnlyBackground) });
        auto bootstrap
            = data.subscribeDynamicValue(actionUpdates(component(payload, QStringLiteral("open_button"))),
                { EvaluationUse::Binding }, [](const Evaluation &) { });
        QTRY_VERIFY_WITH_TIMEOUT(!bootstrap.value().pending, 15000);
        QVERIFY2(!bootstrap.value().failure,
            bootstrap.value().failure ? qPrintable(bootstrap.value().failure->message) : "");
        const auto updates = bootstrap.value().value.toObject();
        bootstrap.handle.reset(); // Release before applying the host's data updates.
        for (auto it = updates.begin(); it != updates.end(); ++it)
            data.set(it.key(), it.value());
        settle();
        QCOMPARE(data.get(u"/entries").toArray().size(), 2);
        QCOMPARE(wire->calls.size(), 1);
        binding.setGrants({ grant(QStringLiteral("list_directory_with_sizes"), ToolGrant::ActivatedAction),
            grant(QStringLiteral("read_text_file"), ToolGrant::ActivatedAction),
            grant(QStringLiteral("search_files"), ToolGrant::ActivatedAction) });
        QJsonArray steps;
        auto record = [&](QString action) {
            steps.append(QJsonObject { { QStringLiteral("action"), action },
                { QStringLiteral("calls"), wire->calls.size() }, { QStringLiteral("dir"), data.get(u"/dir") },
                { QStringLiteral("title"), data.get(u"/viewer_title") },
                { QStringLiteral("entries"), data.get(u"/entries") },
                { QStringLiteral("body"), data.get(u"/currentFile/text") } });
        };
        auto entry = [&](QString name) -> a2ui::quick::NodeView * {
            const auto entries = data.get(u"/entries").toArray();
            for (qsizetype i = 0; i < entries.size(); ++i)
                if (entries[i].toObject().value(QStringLiteral("name")) == name)
                    for (auto item : views(p.window.contentItem()))
                        if (item->coreNode()->componentId() == QLatin1String("entry_button")
                            && item->coreNode()->dataPath() == QStringLiteral("/entries/%1").arg(i))
                            return item;
            return nullptr;
        };
        auto press = [&](a2ui::quick::NodeView *item) {
            if (!item || !item->accessibilityTarget())
                return false;
            auto target = item->accessibilityTarget();
            QTest::mouseClick(&p.window, Qt::LeftButton, {},
                target->mapToScene({ target->width() / 2, target->height() / 2 }).toPoint());
            settle();
            return true;
        };
        record(QStringLiteral("host-bootstrap"));
        QVERIFY(p.click(QStringLiteral("open_button")));
        QTRY_COMPARE_WITH_TIMEOUT(wire->calls.size(), 2, 15000);
        QTRY_COMPARE(binding.pendingOperations(), 0);
        record(QStringLiteral("open"));
        QTRY_VERIFY(entry(QStringLiteral("notes.md")));
        QVERIFY(press(entry(QStringLiteral("notes.md"))));
        QTRY_COMPARE_WITH_TIMEOUT(data.get(u"/currentFile/text"),
            QJsonValue(QStringLiteral("# Notes\nA native file view.\n")), 15000);
        record(QStringLiteral("read-file"));
        QVERIFY(press(entry(QStringLiteral("docs"))));
        QTRY_COMPARE_WITH_TIMEOUT(data.get(u"/dir"), QJsonValue(directory + QStringLiteral("/docs")), 15000);
        record(QStringLiteral("open-directory"));
        QVERIFY(p.click(QStringLiteral("parent_button")));
        QTRY_COMPARE_WITH_TIMEOUT(data.get(u"/dir"), QJsonValue(directory), 15000);
        record(QStringLiteral("parent"));
        QVERIFY(p.click(QStringLiteral("search_button")));
        QTRY_COMPARE_WITH_TIMEOUT(wire->calls.size(), 6, 15000);
        QTRY_COMPARE(binding.pendingOperations(), 0);
        QCOMPARE(data.get(u"/entries").toArray().size(), 2);
        record(QStringLiteral("search"));
        QTRY_VERIFY(entry(directory + QStringLiteral("/docs/guide.md")));
        QVERIFY(press(entry(directory + QStringLiteral("/docs/guide.md"))));
        QTRY_COMPARE_WITH_TIMEOUT(data.get(u"/currentFile/text"),
            QJsonValue(QStringLiteral("# Guide\nA confined directory.\n")), 15000);
        record(QStringLiteral("read-search-result"));
        QCOMPARE(wire->calls.size(), 7);
        QVERIFY(p.errors.isEmpty());
        const auto before = data.get(u"/entries");
        QVERIFY(p.click(QStringLiteral("parent_button")));
        QTRY_COMPARE(p.errors.size(), 1);
        QVERIFY(p.errors.last()
                .toObject()
                .value(QStringLiteral("message"))
                .toString()
                .contains(QStringLiteral("MCP tool arguments are not granted")));
        QVERIFY(p.click(QStringLiteral("home_button")));
        QTRY_COMPARE(p.errors.size(), 2);
        QVERIFY(p.errors.last()
                .toObject()
                .value(QStringLiteral("message"))
                .toString()
                .contains(QStringLiteral("MCP tool arguments are not granted")));
        QCOMPARE(wire->calls.size(), 7);
        QCOMPARE(data.get(u"/entries"), before);
        record(QStringLiteral("outside-parent-and-home-denied"));
        const auto rendered = tree(p.window.contentItem());
        p.surface->setSurface(nullptr);
        settle();
        QCOMPARE(p.model()->subscriptionStats().total(), 0);
        QCOMPARE(binding.pendingOperations(), 0);
        QCOMPARE(client.pendingRequests(), 0);
        client.close();
        QTRY_COMPARE_WITH_TIMEOUT(child->processId(), 0, 10000);
        QCOMPARE(hash(file), digest);
        QCOMPARE(wire->reads.size(), 0);
        QVERIFY(p.warnings.isEmpty());
        const QJsonObject result { { QStringLiteral("sample"), QStringLiteral("filesystem") },
            { QStringLiteral("sourceSha256"), digest }, { QStringLiteral("unchanged"), true },
            { QStringLiteral("server"), QStringLiteral("2026.8.31") },
            { QStringLiteral("wire"), QStringLiteral("2025-11-25") },
            { QStringLiteral("bootstrap"), QStringLiteral("host-read-only") },
            { QStringLiteral("toolCalls"), wire->calls.size() },
            { QStringLiteral("resourcesRead"), wire->reads.size() },
            { QStringLiteral("pending"), client.pendingRequests() },
            { QStringLiteral("subscriptions"), p.model()->subscriptionStats().total() },
            { QStringLiteral("steps"), steps }, { QStringLiteral("tree"), rendered } };
        write(results + QStringLiteral("/filesystem.json"),
            QJsonDocument(result).toJson(QJsonDocument::Indented));
        qInfo().noquote() << "MCP_UPSTREAM_RESULT"
                          << QJsonDocument(
                                 QJsonObject { { QStringLiteral("sample"), QStringLiteral("filesystem") },
                                     { QStringLiteral("unchanged"), true },
                                     { QStringLiteral("server"), QStringLiteral("2026.8.31") },
                                     { QStringLiteral("wire"), QStringLiteral("2025-11-25") },
                                     { QStringLiteral("toolCalls"), wire->calls.size() },
                                     { QStringLiteral("resourcesRead"), wire->reads.size() },
                                     { QStringLiteral("renderedNodes"), rendered.size() },
                                     { QStringLiteral("pending"), 0 },
                                     { QStringLiteral("subscriptions"), 0 } })
                                 .toJson(QJsonDocument::Compact);
    }
    void kanban();
};

void UpstreamTest::kanban()
{
    if (!QFile::exists(peers + QStringLiteral("/kanban-manifest.json")))
        QSKIP("Prepare the unchanged scripted Kanban sample with prepare.py --with-kanban");
    const auto source = peers + QStringLiteral("/kanban-source");
    const auto manifest = object(peers + QStringLiteral("/kanban-manifest.json"));
    const auto original = manifest.value(QStringLiteral("sourceFiles")).toObject();
    for (auto it = original.begin(); it != original.end(); ++it)
        QCOMPARE(hash(source + QLatin1Char('/') + it.key()), it.value().toString());
    const auto runDirectory = results + QStringLiteral("/kanban");
    if (QDir(runDirectory).exists())
        QVERIFY(QDir(runDirectory).removeRecursively());
    QVERIFY(QDir().mkpath(runDirectory));
    const auto [serverPort, agentPort] = ports();
    Process server(runDirectory + QStringLiteral("/server")), agent(runDirectory + QStringLiteral("/agent"));
    QProcessEnvironment environment;
    environment.insert(
        QStringLiteral("PATH"), QFileInfo(node).absolutePath() + QStringLiteral(":/usr/bin:/bin"));
    environment.insert(QStringLiteral("LANG"), QStringLiteral("C.UTF-8"));
    environment.insert(QStringLiteral("PYTHONNOUSERSITE"), QStringLiteral("1"));
    environment.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));
    environment.insert(QStringLiteral("PYTHONHASHSEED"), QStringLiteral("0"));
    auto serverEnvironment = environment;
    serverEnvironment.insert(QStringLiteral("PORT"), QString::number(serverPort));
    QElapsedTimer startup;
    startup.start();
    server.start(node, { source + QStringLiteral("/mcp-server/dist/main.js") },
        source + QStringLiteral("/mcp-server"), serverEnvironment);
    QTRY_VERIFY_WITH_TIMEOUT(server.out.contains("Streamable HTTP on"), 15000);
    const auto serverStartupMs = startup.elapsed();
    LiveProxy viewerProxy(serverPort, runDirectory + QStringLiteral("/viewer-mcp"));
    LiveProxy agentProxy(serverPort, runDirectory + QStringLiteral("/agent-mcp"));
    QVERIFY(viewerProxy.listen(QHostAddress::LocalHost));
    QVERIFY(agentProxy.listen(QHostAddress::LocalHost));
    auto agentEnvironment = environment;
    agentEnvironment.insert(QStringLiteral("KANBAN_AGENT"), QStringLiteral("scripted"));
    agentEnvironment.insert(QStringLiteral("KANBAN_MCP_URL"),
        QStringLiteral("http://127.0.0.1:%1/mcp").arg(agentProxy.serverPort()));
    startup.restart();
    agent.start(peers + QStringLiteral("/kanban-env/bin/python"),
        { QStringLiteral("."), QStringLiteral("--host"), QStringLiteral("127.0.0.1"),
            QStringLiteral("--port"), QString::number(agentPort) },
        source + QStringLiteral("/agent"), agentEnvironment);
    QTRY_VERIFY_WITH_TIMEOUT(agent.err.contains("Uvicorn running on"), 15000);
    const auto agentStartupMs = startup.elapsed();
    QNetworkAccessManager manager;
    const QUrl cardUrl(QStringLiteral("http://127.0.0.1:%1/.well-known/agent-card.json").arg(agentPort));
    const auto cardReply = manager.get(QNetworkRequest(cardUrl));
    QTRY_VERIFY_WITH_TIMEOUT(cardReply->isFinished(), 15000);
    QCOMPARE(cardReply->error(), QNetworkReply::NoError);
    const auto cardBytes = cardReply->readAll();
    write(runDirectory + QStringLiteral("/agent-card.json"), cardBytes);
    const auto card = QJsonDocument::fromJson(cardBytes).object();
    QCOMPARE(card.value(QStringLiteral("preferredTransport")).toString(), QStringLiteral("JSONRPC"));
    QCOMPARE(card.value(QStringLiteral("protocolVersion")).toString(), QStringLiteral("0.3.0"));
    QCOMPARE(card.value(QStringLiteral("capabilities")).toObject().value(QStringLiteral("streaming")),
        QJsonValue(false));
    cardReply->deleteLater();
    ViewerSession outer, sidecar;
    outer.enablePublishedMcpCatalog();
    outer.setSidecar(&sidecar);
    ViewerMcpOptions options;
    options.enabled = true;
    options.publishedCatalog = true;
    options.http.endpoint = QUrl(QStringLiteral("http://127.0.0.1:%1/mcp").arg(viewerProxy.serverPort()));
    options.http.allowLoopbackHttp = true;
    options.call = QStringLiteral("open_board");
    ViewerMcpGrant show;
    show.name = options.call;
    show.mode = ToolGrant::ReadOnlyBackground;
    show.allowHydration = true;
    options.grants = { show };
    sidecar.connectMcp(options);
    RecordingProxy a2aProxy;
    a2ui::a2a::Options a2a;
    a2a.httpProxy = a2ui::a2a::HttpProxy{QStringLiteral("127.0.0.1"),a2aProxy.serverPort()};
    // The full task repeats a 560 KiB encoded app in history and status.
    a2a.limits.jsonBytes = 4*1024*1024;
    a2a.cardUrl = cardUrl;
    a2a.allowLoopbackHttp = true;
    outer.connectA2a(a2a, QStringLiteral("Show me the sprint board"));
    Window ui(outer);
    QVERIFY(ui.window);
    QTRY_VERIFY_WITH_TIMEOUT(outer.surface(),15000);
    QTRY_COMPARE_WITH_TIMEOUT(outer.connectionStatus(),QStringLiteral("Ready"),15000);
    QCOMPARE(errors(outer),QJsonArray{});
    QTRY_VERIFY(view(ui.window->contentItem(),QStringLiteral("quick_add_button")));
    const auto textOf = [&](const QString &id) {
        const auto item=view(ui.window->contentItem(),id);
        return item ? item->facade()->props().value(QStringLiteral("text")).toString() : QString{};
    };
    QTRY_COMPARE(textOf(QStringLiteral("todo_count")),QStringLiteral("Todo: 2"));
    QCOMPARE(textOf(QStringLiteral("wip_badge")),QStringLiteral("Review 3/3"));
    QCOMPARE(textOf(QStringLiteral("done_count")),QStringLiteral("Done: 1"));
    const auto initialTree=tree(ui.window->contentItem());
    QVERIFY(view(ui.window->contentItem(),QStringLiteral("board"))->implementation()->findChild<QObject*>(QStringLiteral("mcpAppUnsupportedNotice")));
    QJsonArray actionResults;
    const auto input=[&](QString id,QString value) {
        const auto item=view(ui.window->contentItem(),id);
        auto *target=item && item->implementation() ? item->implementation()->property("input").value<QQuickItem*>() : nullptr;
        if(!target) return false;
        target->forceActiveFocus();QTest::keyClick(ui.window,Qt::Key_A,Qt::ControlModifier);
        for(const auto c:value) QTest::keyClick(ui.window,c.toLatin1());
        settle();return true;
    };
    QVERIFY(input(QStringLiteral("quick_add_title"),QStringLiteral("Qt quick add")));
    QVERIFY(input(QStringLiteral("quick_add_assignee"),QStringLiteral("Ana")));
    const auto add=view(ui.window->contentItem(),QStringLiteral("quick_add_button"))->accessibilityTarget();
    QVERIFY(add);QTest::mouseClick(ui.window,Qt::LeftButton,{},add->mapToScene({add->width()/2,add->height()/2}).toPoint());
    QTRY_VERIFY(outer.errorCount()>0);
    const auto denied=errors(outer);
    actionResults.append(QJsonObject{{QStringLiteral("action"),QStringLiteral("quick-add")},{QStringLiteral("result"),QStringLiteral("denied by separate outer grants")},{QStringLiteral("errors"),denied}});
    const auto host=outer.findChild<a2ui::a2a::A2aSession*>();QVERIFY(host);
    QTRY_COMPARE_WITH_TIMEOUT(host->state(),a2ui::a2a::A2aSession::Ready,15000);
    QSignalSpy turns(host,&a2ui::a2a::A2aSession::turnFinished);
    QVERIFY(!host->sendText(QStringLiteral("Move Write docs back to Todo")).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(turns.size()>=1,15000);
    QTRY_COMPARE_WITH_TIMEOUT(host->state(),a2ui::a2a::A2aSession::Ready,15000);
    QTRY_COMPARE(textOf(QStringLiteral("todo_count")),QStringLiteral("Todo: 3"));
    QCOMPARE(textOf(QStringLiteral("wip_badge")),QStringLiteral("Review 2/3"));
    actionResults.append(QJsonObject{{QStringLiteral("action"),QStringLiteral("agent-move")},{QStringLiteral("result"),QStringLiteral("Todo: 3; Review 2/3")}});
    const auto beforeLayout=turns.size();
    QVERIFY(!host->sendText(QStringLiteral("Switch to cards layout")).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(turns.size()>beforeLayout,15000);
    QTRY_COMPARE_WITH_TIMEOUT(host->state(),a2ui::a2a::A2aSession::Ready,15000);
    QTRY_VERIFY(view(ui.window->contentItem(),QStringLiteral("board_card")));
    actionResults.append(QJsonObject{{QStringLiteral("action"),QStringLiteral("agent-layout")},{QStringLiteral("result"),QStringLiteral("cards")}});
    const auto outerTree=tree(ui.window->contentItem());
    const auto outerModel=QJsonDocument::fromJson(outer.dataJson().toUtf8()).object();
    const auto outerSurfaces=outer.surfaceIds();
    QTRY_VERIFY_WITH_TIMEOUT(sidecar.surface(), 15000);
    QTRY_COMPARE_WITH_TIMEOUT(sidecar.mcpPending(), 0, 15000);
    QVERIFY(sidecar.connectionStatus().contains(QStringLiteral("2025-11-25")));
    QVERIFY(sidecar.connectionStatus().contains(QStringLiteral("Ready")));
    QCOMPARE(errors(sidecar), QJsonArray {});
    const auto picker = ui.window->findChild<QObject *>(QStringLiteral("sessionPicker"));
    QVERIFY(picker);
    QVERIFY(picker->setProperty("currentIndex", 1));
    settle();
    QTRY_VERIFY(view(ui.window->contentItem(), QStringLiteral("root")));
    const auto rootView = view(ui.window->contentItem(), QStringLiteral("root"));
    const auto noticeText = rootView->facade()->props().value(QStringLiteral("text")).toString();
    QCOMPARE(noticeText, QStringLiteral("This tool provides a web app that this client cannot display"));
    QVERIFY(rootView->implementation());
    QVERIFY(rootView->width() > 0);
    QVERIFY(rootView->height() > 0);
    QVERIFY(!view(ui.window->contentItem(), QStringLiteral("quick_add_button")));
    QVERIFY2(ui.warnings.isEmpty(), qPrintable(ui.warnings.join(QLatin1Char('\n'))));
    const auto viewerRequests = rpcRequests(runDirectory + QStringLiteral("/viewer-mcp"));
    const auto agentRequests = rpcRequests(runDirectory + QStringLiteral("/agent-mcp"));
    QCOMPARE(count(viewerRequests, QStringLiteral("server/discover")), 1);
    QCOMPARE(count(viewerRequests, QStringLiteral("initialize")), 1);
    for (const auto &value : viewerRequests) {
        const auto request = value.toObject();
        if (request.value(QStringLiteral("method")) == QLatin1String("initialize"))
            QCOMPARE(
                request.value(QStringLiteral("params")).toObject().value(QStringLiteral("protocolVersion")),
                QJsonValue(QStringLiteral("2025-11-25")));
    }
    QCOMPARE(count(viewerRequests, QStringLiteral("tools/call"), QStringLiteral("open_board")), 1);
    QCOMPARE(count(viewerRequests, QStringLiteral("resources/read")), 0);
    QCOMPARE(count(agentRequests, QStringLiteral("tools/call"),QStringLiteral("create_task")),0);
    QVERIFY(count(agentRequests,QStringLiteral("tools/call"))>=2);
    QCOMPARE(count(agentRequests, QStringLiteral("resources/read")), 1);
    QJsonArray a2aRequests,traffic;
    for(const auto &post:std::as_const(a2aProxy.posts)) a2aRequests.append(post.body);
    for(const auto &exchange:std::as_const(a2aProxy.exchanges)) traffic.append(QJsonObject{{QStringLiteral("request"),QString::fromUtf8(exchange.request)},{QStringLiteral("response"),QString::fromUtf8(exchange.response)}});
    write(runDirectory+QStringLiteral("/a2a-traffic.json"),QJsonDocument(traffic).toJson(QJsonDocument::Indented));
    QVERIFY(count(a2aRequests,QStringLiteral("message/send"))>=3);
    QCOMPARE(count(a2aRequests,QStringLiteral("message/stream")),0);
    const auto rendered = tree(ui.window->contentItem());
    const auto sidecarStatus = sidecar.connectionStatus();
    sidecar.closeMcp();
    QTRY_VERIFY_WITH_TIMEOUT(!sidecar.mcpStopping(), 10000);
    outer.reset();
    settle();
    QVERIFY(outer.surfaceIds().isEmpty());
    QVERIFY(sidecar.surfaceIds().isEmpty());
    QCOMPARE(sidecar.mcpPending(), 0);
    for (auto it = original.begin(); it != original.end(); ++it)
        QCOMPARE(hash(source + QLatin1Char('/') + it.key()), it.value().toString());
    const QJsonObject summary { { QStringLiteral("sample"), QStringLiteral("kanban") },
        { QStringLiteral("agent"), QStringLiteral("scripted") },
        { QStringLiteral("discoveryMode"), QStringLiteral("auto") },
        { QStringLiteral("discoveryProbes"), count(viewerRequests, QStringLiteral("server/discover")) },
        { QStringLiteral("initializations"), count(viewerRequests, QStringLiteral("initialize")) },
        { QStringLiteral("unchangedSourceFiles"), original.size() },
        { QStringLiteral("cardStreaming"), false },
        { QStringLiteral("outerState"), QStringLiteral("Ready") }, { QStringLiteral("errors"), denied },
        { QStringLiteral("outerSurfaces"),QJsonArray::fromStringList(outerSurfaces) },
        { QStringLiteral("a2aSendRequests"),count(a2aRequests,QStringLiteral("message/send")) },
        { QStringLiteral("a2aGetRequests"),count(a2aRequests,QStringLiteral("tasks/get")) },
        { QStringLiteral("jsonLimitBytes"),int(a2a.limits.jsonBytes) },
        { QStringLiteral("notice"), noticeText },
        { QStringLiteral("viewerToolCalls"), count(viewerRequests, QStringLiteral("tools/call")) },
        { QStringLiteral("viewerResourceReads"), count(viewerRequests, QStringLiteral("resources/read")) },
        { QStringLiteral("agentToolCalls"), count(agentRequests,QStringLiteral("tools/call")) }, { QStringLiteral("agentResourceReads"), count(agentRequests,QStringLiteral("resources/read")) },
        { QStringLiteral("quickAdd"), QStringLiteral("editable; call denied without outer grant") },
        { QStringLiteral("actions"),actionResults },
        { QStringLiteral("pending"), sidecar.mcpPending() }, { QStringLiteral("surfacesAfterClose"), 0 } };
    auto result = summary;
    result.insert(QStringLiteral("htmlBytes"), manifest.value(QStringLiteral("htmlBytes")));
    result.insert(QStringLiteral("serverStartupMs"), serverStartupMs);
    result.insert(QStringLiteral("agentStartupMs"), agentStartupMs);
    result.insert(QStringLiteral("sidecarStatus"), sidecarStatus);
    result.insert(QStringLiteral("tree"), rendered);
    result.insert(QStringLiteral("initialOuterTree"),initialTree);
    result.insert(QStringLiteral("outerTree"),outerTree);
    result.insert(QStringLiteral("outerModel"),outerModel);
    write(results + QStringLiteral("/kanban.json"), QJsonDocument(result).toJson(QJsonDocument::Indented));
    qInfo().noquote() << "MCP_UPSTREAM_RESULT" << QJsonDocument(summary).toJson(QJsonDocument::Compact);
}

QTEST_MAIN(UpstreamTest)
#include "tst_upstream.moc"
