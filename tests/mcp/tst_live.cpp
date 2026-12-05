// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "liveproxy.h"
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>
#include <core/resolution/noderesolver.h>
#include <mcp/httptransport.h>
#include <mcp/mcpuibinding.h>
#include <mcp/stdiotransport.h>
using namespace a2ui;
using namespace a2ui::mcp;
namespace
{
QByteArray bytes(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Cannot read live fixture file");
    return file.readAll();
}
QJsonObject objectFile(const QString& path)
{
    return QJsonDocument::fromJson(bytes(path)).object();
}
QByteArray hashFile(const QString& path)
{
    return QCryptographicHash::hash(bytes(path), QCryptographicHash::Sha256).toHex();
}
void writeJson(const QString& path, const QJsonObject& value)
{
    QFile file(path);
    const auto data = QJsonDocument(value).toJson(QJsonDocument::Indented);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size())
        qFatal("Cannot write live result");
}
QJsonObject message(const QString& kind, QJsonObject body)
{
    return { { QStringLiteral("version"), QStringLiteral("1.0") }, { kind, body } };
}
QJsonObject call(QString name, QJsonObject args = {})
{
    args.insert(QStringLiteral("name"), name);
    return { { QStringLiteral("@call"), QStringLiteral("callMcpTool") },
        { QStringLiteral("catalogId"), McpUiBinding::catalogId() }, { QStringLiteral("args"), args } };
}
class TraceTransport final : public McpTransport
{
public:
    std::unique_ptr<McpTransport> inner;
    QFile file;
    QList<QJsonObject> sent, inbound;
    QStringList media;
    explicit TraceTransport(std::unique_ptr<McpTransport> transport, QString path)
        : inner(std::move(transport))
        , file(path)
    {
        if (!file.open(QIODevice::WriteOnly))
            qFatal("Cannot open live wire capture");
        connect(inner.get(), &McpTransport::opened, this,
            [this]
            {
                for (auto manager : inner->findChildren<QNetworkAccessManager*>())
                    connect(manager, &QNetworkAccessManager::finished, this,
                        [this](QNetworkReply* reply)
                        {
                            const auto type = reply->header(QNetworkRequest::ContentTypeHeader)
                                                  .toString()
                                                  .section(QLatin1Char(';'), 0, 0);
                            if (!type.isEmpty()
                                && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200)
                                media.append(type);
                            capture({ { QStringLiteral("direction"), QStringLiteral("http") },
                                { QStringLiteral("status"),
                                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() },
                                { QStringLiteral("contentType"), type } });
                        });
                emit opened();
            });
        connect(inner.get(), &McpTransport::received, this,
            [this](QByteArray data, QString id)
            {
                inbound.append(QJsonDocument::fromJson(data).object());
                capture({ { QStringLiteral("direction"), QStringLiteral("received") },
                    { QStringLiteral("exchange"), id }, { QStringLiteral("wire"), QString::fromUtf8(data) },
                    { QStringLiteral("object"), QJsonDocument::fromJson(data).object() } });
                emit received(data, id);
            });
        connect(inner.get(), &McpTransport::failed, this, &McpTransport::failed);
        connect(inner.get(), &McpTransport::requestFailed, this, &McpTransport::requestFailed);
        connect(inner.get(), &McpTransport::closed, this, &McpTransport::closed);
        connect(inner.get(), &McpTransport::diagnostic, this, &McpTransport::diagnostic);
    }
    ~TraceTransport() override
    {
        QObject::disconnect(inner.get(), nullptr, this, nullptr);
        for (auto manager : inner->findChildren<QNetworkAccessManager *>())
            QObject::disconnect(manager, nullptr, this, nullptr);
        inner.reset();
    }
    Kind kind() const override
    {
        return inner->kind();
    }
    void open() override
    {
        inner->open();
    }
    void send(const OutboundMessage& value) override
    {
        sent.append(value.object);
        capture({ { QStringLiteral("direction"), QStringLiteral("sent") },
            { QStringLiteral("object"), value.object } });
        inner->send(value);
    }
    void finish(const QString& id) override
    {
        inner->finish(id);
    }
    void cancel(const QString& id) override
    {
        inner->cancel(id);
    }
    void close() override
    {
        inner->close();
    }
    void capture(QJsonObject value)
    {
        const auto data = QJsonDocument(value).toJson(QJsonDocument::Compact) + '\n';
        if (file.write(data) != data.size() || !file.flush())
            qFatal("Cannot write live wire capture");
    }
    int count(QString method, QString name = {}) const
    {
        int result = 0;
        for (const auto& value : sent)
            if (value.value(QStringLiteral("method")).toString() == method
                && (name.isEmpty()
                    || value.value(QStringLiteral("params"))
                            .toObject()
                            .value(QStringLiteral("name"))
                            .toString()
                        == name))
                ++result;
        return result;
    }
};
QJsonArray receipt(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QJsonArray rows;
    for (const auto& line : file.readAll().split('\n'))
        if (!line.isEmpty())
            rows.append(QJsonDocument::fromJson(line).object());
    return rows;
}
int events(const QString& path, QString event, QString name = {})
{
    int count = 0;
    for (const auto& value : receipt(path))
    {
        auto row = value.toObject();
        if (row.value(QStringLiteral("event")).toString() == event
            && (name.isEmpty() || row.value(QStringLiteral("name")).toString() == name
                || row.value(QStringLiteral("uri")).toString() == name))
            ++count;
    }
    return count;
}
Catalog argumentsCatalog()
{
    auto document = Catalog::basic(QStringLiteral("live-args")).api().document();
    auto defs = document.value(QStringLiteral("$defs")).toObject();
    defs.remove(QStringLiteral("anyFunction"));
    document.insert(QStringLiteral("$defs"), defs);
    const auto schema = QJsonDocument::fromJson(
        R"({"returnType":"any","parameters":{"type":"object","properties":{"n":{"$ref":"common_types.json#/$defs/DynamicNumber"}}}})")
                            .object();
    document.insert(QStringLiteral("functions"), QJsonObject { { QStringLiteral("makeArgs"), schema } });
    return Catalog(CatalogApi::fromJson(document),
        { { QStringLiteral("makeArgs"),
            [](const QJsonObject& args, FunctionInvocationContext&) -> FunctionResult
            { return QJsonObject { { QStringLiteral("n"), args.value(QStringLiteral("n")) } }; } } });
}
}
class LiveTest : public QObject
{
    Q_OBJECT
    QString peers = QStringLiteral(A2UI_MCP_PEERS), node = QStringLiteral(A2UI_MCP_NODE),
            results = QStringLiteral(A2UI_MCP_RESULTS);
    QJsonObject manifest;
private slots:
    void initTestCase()
    {
        manifest = objectFile(peers + QStringLiteral("/build-manifest.json"));
        QCOMPARE(
            manifest.value(QStringLiteral("source")).toObject().value(QStringLiteral("revision")).toString(),
            QStringLiteral("53a931343970b374ee4a213ef036282afd5f27b4"));
        QCOMPARE(
            manifest.value(QStringLiteral("runtimes")).toObject().value(QStringLiteral("node")).toString(),
            QStringLiteral("v22.16.0"));
        QCOMPARE(hashFile(node),
            manifest.value(QStringLiteral("executables"))
                .toObject()
                .value(QStringLiteral("node"))
                .toObject()
                .value(QStringLiteral("sha256"))
                .toString()
                .toLatin1());
        const auto files = manifest.value(QStringLiteral("preparedFiles")).toObject();
        QVERIFY(!files.isEmpty());
        for (auto it = files.begin(); it != files.end(); ++it)
            QCOMPARE(hashFile(peers + QLatin1Char('/') + it.key()), it.value().toString().toLatin1());
        QVERIFY(QDir().mkpath(results));
    }
    void filesystemSchemas()
    {
        QTemporaryDir root; QVERIFY(root.isValid());
        const auto package = peers + QStringLiteral("/filesystem/node_modules/@modelcontextprotocol/server-filesystem");
        QCOMPARE(objectFile(package+QStringLiteral("/package.json")).value(QStringLiteral("version")).toString(),QStringLiteral("2026.8.31"));
        StdioOptions options; options.program=node;
        options.arguments={package+QStringLiteral("/dist/index.js"),QFileInfo(root.path()).canonicalFilePath()};
        options.workingDirectory=QFileInfo(root.path()).canonicalFilePath();
        auto transport=std::make_unique<StdioTransport>(options);auto wire=transport.get();
        McpClient client(std::move(transport));QSignalSpy errors(&client,&McpClient::errorOccurred);
        client.open();QTRY_COMPARE_WITH_TIMEOUT(client.state(),McpClient::Ready,15000);
        QCOMPARE(client.serverInfo().version,Version::V20251125);QCOMPARE(client.tools().size(),14);
        int enabled=0;QJsonArray tools;
        for(const auto &tool:client.tools()) {
            QVERIFY2(tool.enabled,qPrintable(tool.name+QStringLiteral(": ")+tool.disabledReason));++enabled;
            QCOMPARE(tool.inputSchema.value(QStringLiteral("$schema")).toString(),QStringLiteral("http://json-schema.org/draft-07/schema#"));
            tools.append(tool.name);
        }
        QCOMPARE(client.pendingRequests(),0);client.close();QTRY_COMPARE_WITH_TIMEOUT(wire->processId(),0,10000);
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);QVERIFY(errors.isEmpty());
        QCOMPARE(QDir(root.path()).entryList(QDir::AllEntries|QDir::NoDotAndDotDot).size(),0);
        const QJsonObject result{{QStringLiteral("package"),QStringLiteral("@modelcontextprotocol/server-filesystem")},
            {QStringLiteral("version"),QStringLiteral("2026.8.31")},{QStringLiteral("wire"),QStringLiteral("2025-11-25")},
            {QStringLiteral("total"),tools.size()},{QStringLiteral("enabled"),enabled},{QStringLiteral("tools"),tools},
            {QStringLiteral("toolCalls"),0},{QStringLiteral("pending"),client.pendingRequests()}};
        writeJson(results+QStringLiteral("/filesystem.json"),result);qInfo().noquote()<<QJsonDocument(result).toJson(QJsonDocument::Compact);
    }
    void matrix_data()
    {
        QTest::addColumn<QString>("peer");
        QTest::addColumn<QString>("wire");
        QTest::addColumn<QString>("transport");
        for (const auto& peer : { QStringLiteral("py-v1"), QStringLiteral("py-v2"), QStringLiteral("ts-v1"),
                 QStringLiteral("ts-v2") })
            for (const auto& wire : { QStringLiteral("2025-11-25"), QStringLiteral("2026-07-28") })
            {
                if (peer.endsWith(QLatin1String("v1")) && wire == QLatin1String("2026-07-28"))
                    continue;
                for (const auto& transport :
                    { QStringLiteral("stdio"), QStringLiteral("json"), QStringLiteral("sse") })
                    QTest::newRow(qPrintable(peer + QLatin1Char('-') + wire + QLatin1Char('-') + transport))
                        << peer << wire << transport;
            }
        for (const auto& peer : { QStringLiteral("recipe"), QStringLiteral("calculator") })
            for (const auto& transport : { QStringLiteral("stdio"), QStringLiteral("legacy-sse") })
                QTest::newRow(qPrintable(peer + QLatin1Char('-') + transport))
                    << peer << QStringLiteral("2025-11-25") << transport;
    }
    void matrix()
    {
        QFETCH(QString, peer);
        QFETCH(QString, wire);
        QFETCH(QString, transport);
        const auto label = QString::fromUtf8(QTest::currentDataTag());
        const auto directory = results + QLatin1Char('/') + label;
        if (QDir(directory).exists())
            QVERIFY(QDir(directory).removeRecursively());
        QVERIFY(QDir().mkpath(directory));
        const auto receiptPath = directory + QStringLiteral("/server.jsonl");
        const bool recipe = peer == QLatin1String("recipe"), calculator = peer == QLatin1String("calculator"),
                   upstream = recipe || calculator, stdio = transport == QLatin1String("stdio");
        const auto python = peers
            + (peer == QLatin1String("py-v2") ? QStringLiteral("/modern/bin/python")
                                              : QStringLiteral("/legacy/bin/python"));
        QString program;
        QStringList arguments;
        if (upstream)
        {
            program = python;
            arguments = { QStringLiteral("-B"),
                peers + QStringLiteral("/source/samples/community/mcp/")
                    + (recipe ? QStringLiteral("a2ui-over-mcp-recipe/server.py")
                              : QStringLiteral("mcp-apps-calculator")),
                QStringLiteral("--transport"), stdio ? QStringLiteral("stdio") : QStringLiteral("sse") };
        }
        else if (peer.startsWith(QLatin1String("py")))
        {
            program = python;
            arguments = { QStringLiteral("-B"), peers + QStringLiteral("/python_server.py") };
        }
        else
        {
            program = node;
            arguments = { peers + QLatin1Char('/') + peer + QStringLiteral("/dist/server.js") };
        }
        if (!upstream)
            arguments.append({ QStringLiteral("--wire"), wire, QStringLiteral("--transport"), transport,
                QStringLiteral("--receipt"), receiptPath });
        QProcessEnvironment environment;
        environment.insert(
            QStringLiteral("PATH"), QFileInfo(node).absolutePath() + QStringLiteral(":/usr/bin:/bin"));
        environment.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));
        environment.insert(QStringLiteral("PYTHONNOUSERSITE"), QStringLiteral("1"));
        environment.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
        environment.insert(QStringLiteral("TMPDIR"), directory);
        QProcess server;
        QString endpoint;
        quint16 port = 0;
        const auto cleanup = qScopeGuard(
            [&]
            {
                if (server.state() != QProcess::NotRunning)
                {
                    server.terminate();
                    if (!server.waitForFinished(5000))
                    {
                        server.kill();
                        QVERIFY(server.waitForFinished(5000));
                    }
                }
            });
        if (!stdio)
        {
            QTcpServer reserve;
            QVERIFY(reserve.listen(QHostAddress::LocalHost, 0));
            port = reserve.serverPort();
            reserve.close();
            arguments.append({ QStringLiteral("--port"), QString::number(port) });
            server.setProgram(program);
            server.setArguments(arguments);
            server.setWorkingDirectory(QFileInfo(peers).canonicalFilePath());
            server.setProcessEnvironment(environment);
            server.setStandardOutputFile(directory + QStringLiteral("/server.stdout"));
            server.setStandardErrorFile(directory + QStringLiteral("/server.stderr"));
            server.start();
            QVERIFY(server.waitForStarted(10000));
            bool connected = false;
            QElapsedTimer startup;
            startup.start();
            while (startup.elapsed() < 10000 && server.state() != QProcess::NotRunning)
            {
                QTcpSocket check;
                check.connectToHost(QHostAddress::LocalHost, port);
                if (check.waitForConnected(500))
                {
                    connected = true;
                    break;
                }
                QTest::qWait(50);
            }
            QVERIFY2(connected,
                qPrintable(QString::fromUtf8(bytes(directory + QStringLiteral("/server.stderr")))));
            endpoint = QStringLiteral("http://127.0.0.1:%1/%2")
                           .arg(port)
                           .arg(upstream ? QStringLiteral("sse") : QStringLiteral("mcp"));
        }
        LiveProxy proxy(port, directory + QStringLiteral("/http"));
        if (!stdio)
        {
            QVERIFY(proxy.listen(QHostAddress::LocalHost, 0));
            endpoint = QStringLiteral("http://127.0.0.1:%1/%2")
                           .arg(proxy.serverPort())
                           .arg(upstream ? QStringLiteral("sse") : QStringLiteral("mcp"));
        }
        std::unique_ptr<McpTransport> underlying;
        ClientOptions options;
        options.version = peer == QLatin1String("ts-v1") && !stdio ? Version::Auto
            : wire == QLatin1String("2026-07-28") ? Version::V20260728 : Version::V20251125;
        options.limits.callTimeoutMs = 10000;
        options.limits.idleTimeoutMs = 500;
        if (stdio)
        {
            StdioOptions settings;
            settings.program = program;
            settings.arguments = arguments;
            settings.workingDirectory = QFileInfo(peers).canonicalFilePath();
            for (const auto& key : environment.keys())
                settings.environment.insert(key, environment.value(key));
            settings.limits = options.limits;
            underlying = std::make_unique<StdioTransport>(settings);
        }
        else
        {
            HttpOptions settings;
            settings.endpoint = QUrl(endpoint);
            settings.allowLoopbackHttp = true;
            settings.mode = upstream ? HttpOptions::LegacySse : HttpOptions::Streamable;
            settings.headerTimeoutMs = 1000;
            settings.limits = options.limits;
            underlying = std::make_unique<HttpTransport>(settings);
        }
        auto trace = std::make_unique<TraceTransport>(
            std::move(underlying), directory + QStringLiteral("/wire.jsonl"));
        auto observed = trace.get();
        McpClient client(std::move(trace), options);
        QSignalSpy clientErrors(&client, &McpClient::errorOccurred);
        client.open();
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), McpClient::Ready, 15000);
        QCOMPARE(versionString(client.serverInfo().version), wire);
        MessageProcessor processor({ Catalog::basic(), argumentsCatalog() });
        McpUiBinding binding(processor);
        processor.addCatalog(binding.createCatalog());
        binding.addClient(QStringLiteral("peer"), client);
        const auto basic = Catalog::basic().api().id();
        const QJsonObject argument { { QStringLiteral("@call"), QStringLiteral("makeArgs") },
            { QStringLiteral("catalogId"), QStringLiteral("live-args") },
            { QStringLiteral("args"),
                QJsonObject { { QStringLiteral("n"),
                    QJsonObject { { QStringLiteral("@path"), QStringLiteral("/n") } } } } } };
        auto expression = call(QStringLiteral("unused"),
            { { QStringLiteral("arguments"), argument },
                { QStringLiteral("targetDataPath"), QStringLiteral("/answer") } });
        auto expressionArgs = expression.value(QStringLiteral("args")).toObject();
        expressionArgs.insert(
            QStringLiteral("name"), QJsonObject { { QStringLiteral("@path"), QStringLiteral("/tool") } });
        expression.insert(QStringLiteral("args"), expressionArgs);
        processor.processMessages(message(QStringLiteral("createSurface"),
            { { QStringLiteral("surfaceId"), QStringLiteral("caller") },
                { QStringLiteral("catalogId"), basic },
                { QStringLiteral("components"),
                    QJsonArray { QJsonObject { { QStringLiteral("id"), QStringLiteral("root") },
                                     { QStringLiteral("component"), QStringLiteral("Button") },
                                     { QStringLiteral("child"), QStringLiteral("label") },
                                     { QStringLiteral("action"),
                                         QJsonObject { { QStringLiteral("functionCall"), expression } } } },
                        QJsonObject { { QStringLiteral("id"), QStringLiteral("label") },
                            { QStringLiteral("component"), QStringLiteral("Text") },
                            { QStringLiteral("text"), QStringLiteral("Call tool") } } } } }));
        auto caller = processor.model().surface(u"caller");
        QVERIFY(caller);
        DataContext data(caller->dataModel(), {}, *caller);
        data.set(u"/n", 1);
        data.set(u"/tool", QStringLiteral("denied"));
        QList<A2uiErrorInfo> errors;
        auto errorLease
            = caller->errors().subscribe([&](const A2uiErrorInfo& error) { errors.append(error); });
        auto view = std::make_unique<NodeResolver>(*caller);
        QVERIFY(view->rootNode());
        QList<QJsonValue> completions;
        auto press = [&]
        {
            return view->rootNode()->invokeAction(u"action",
                ActionDispatchOptions({}, [&](QJsonValue value) { completions.append(value); }),
                ActivationIntent::UserGesture);
        };
        int cancellationSettlements = 0;
        QJsonObject modelValues;
        QString refusal;
        if (upstream)
        {
            const auto tool = recipe ? QStringLiteral("get_recipe_form_a2ui") : QStringLiteral("calculate");
            const QJsonObject arguments = recipe
                ? QJsonObject {}
                : QJsonObject { { QStringLiteral("operation"), QStringLiteral("add") },
                      { QStringLiteral("a"), 2 }, { QStringLiteral("b"), 3 } };
            const auto action = call(tool,
                { { QStringLiteral("arguments"), arguments },
                    { QStringLiteral("targetDataPath"), QStringLiteral("/answer") } });
            QVERIFY(caller->dispatchAction({ { QStringLiteral("functionCall"), action } },
                QStringLiteral("button"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture));
            QCOMPARE(observed->count(QStringLiteral("tools/call"), tool), 0);
            QVERIFY(!errors.isEmpty());
            QVERIFY(
                errors.last().message.contains(QStringLiteral("MCP tool route is ungranted or ambiguous")));
            errors.clear();
            const auto resourceUri
                = recipe ? QStringLiteral("a2ui://recipe-form") : QStringLiteral("ui://calculator/app");
            bool read = false;
            Reply resource;
            auto handle = client.readResource(resourceUri,
                [&](Reply value)
                {
                    resource = value;
                    read = true;
                });
            QTRY_VERIFY_WITH_TIMEOUT(read, 10000);
            if (recipe)
            {
                QVERIFY(resource.ok());
                QList<ResourceContent> contents;
                QVERIFY(!McpClient::decodeResources(resource, Version::V20251125, contents));
                QVERIFY(!contents.isEmpty());
                QVERIFY(contents[0].text.contains(QStringLiteral("v0.9")));
            }
            else
            {
                QCOMPARE(resource.error.code, Error::RemoteError);
                QCOMPARE(resource.error.remoteCode, 0);
                QVERIFY(observed->inbound.last()
                        .value(QStringLiteral("error"))
                        .toObject()
                        .value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("Resource file not found")));
            }
            ToolGrant grant;
            grant.clientId = QStringLiteral("peer");
            grant.toolName = tool;
            grant.surface = caller;
            grant.arguments = [arguments](const QJsonObject& args) { return args == arguments; };
            grant.allowTargetWrite = true;
            grant.allowHydration = true;
            grant.resourceUris
                = { QStringLiteral("a2ui://recipe-form"), QStringLiteral("a2ui://recipe-form/data") };
            binding.setGrants({ grant });
            QVERIFY(caller->dispatchAction({ { QStringLiteral("functionCall"), action } },
                QStringLiteral("button"),
                ActionDispatchOptions({}, [&](QJsonValue value) { completions.append(value); }),
                QStringLiteral("/"), {}, ActivationIntent::UserGesture));
            if (recipe)
            {
                QTRY_VERIFY_WITH_TIMEOUT(!errors.isEmpty(), 10000);
                QVERIFY(errors.last().message.contains(QStringLiteral("requires explicit A2UI version 1.0")));
                refusal = errors.last().message;
                QVERIFY(data.get(u"/answer").isUndefined());
            }
            else
            {
                QTRY_COMPARE_WITH_TIMEOUT(completions.size(), 1, 10000);
                QVERIFY(data.get(u"/answer")
                        .toObject()
                        .value(QStringLiteral("text"))
                        .toString()
                        .contains(QStringLiteral("5.0")));
                QVERIFY(errors.isEmpty());
            }
            QCOMPARE(processor.model().surfaceIds(), QStringList { QStringLiteral("caller") });
            QCOMPARE(observed->count(QStringLiteral("tools/call"), tool), 1);
            auto cancel = client.readResource(resourceUri,
                [&](Reply value)
                {
                    QCOMPARE(value.error.code, Error::Cancelled);
                    ++cancellationSettlements;
                });
            cancel.cancel();
            QCOMPARE(cancellationSettlements, 1);
            QTest::qWait(100);
            QCOMPARE(cancellationSettlements, 1);
        }
        else
        {
            QVERIFY(press());
            QCOMPARE(observed->count(QStringLiteral("tools/call"), QStringLiteral("denied")), 0);
            QVERIFY(!errors.isEmpty());
            QVERIFY(
                errors.last().message.contains(QStringLiteral("MCP tool route is ungranted or ambiguous")));
            QList<ToolGrant> grants;
            for (const auto& name : { QStringLiteral("show"), QStringLiteral("error"),
                     QStringLiteral("delay"), QStringLiteral("slow") })
            {
                ToolGrant grant;
                grant.clientId = QStringLiteral("peer");
                grant.toolName = name;
                grant.surface = caller;
                grant.arguments = [](const QJsonObject& args)
                {
                    return args.size() == 1 && args.value(QStringLiteral("n")).isDouble()
                        && args.value(QStringLiteral("n")).toInt() >= 1
                        && args.value(QStringLiteral("n")).toInt() <= 2;
                };
                grant.allowTargetWrite = true;
                grant.allowHydration = true;
                grant.resourcePrefixes = { QStringLiteral("a2ui://peer/") };
                grants.append(grant);
            }
            binding.setGrants(grants);
            data.set(u"/tool", QStringLiteral("show"));
            QVERIFY(press());
            QTRY_COMPARE_WITH_TIMEOUT(completions.size(), 1, 10000);
            auto a = processor.model().surface(u"peer-a"), b = processor.model().surface(u"peer-b");
            QVERIFY(a);
            QVERIFY(b);
            QCOMPARE(a->dataModel().get(JsonPointer::parse(u"/value")), QJsonValue(1));
            QCOMPARE(b->dataModel().get(JsonPointer::parse(u"/value")), QJsonValue(101));
            auto aView = std::make_unique<NodeResolver>(*a), bView = std::make_unique<NodeResolver>(*b);
            QCOMPARE(aView->rootNode()
                         ->props()
                         .value(QStringLiteral("text"))
                         .value<WritableBinding>()
                         .value.toString(),
                QStringLiteral("card 1"));
            data.set(u"/n", 2);
            QVERIFY(press());
            QTRY_COMPARE_WITH_TIMEOUT(completions.size(), 2, 10000);
            QCOMPARE(processor.model().surface(u"peer-a"), a);
            QCOMPARE(a->dataModel().get(JsonPointer::parse(u"/value")), QJsonValue(2));
            QCOMPARE(b->dataModel().get(JsonPointer::parse(u"/value")), QJsonValue(102));
            QCOMPARE(aView->rootNode()
                         ->props()
                         .value(QStringLiteral("text"))
                         .value<WritableBinding>()
                         .value.toString(),
                QStringLiteral("card 2"));
            QCOMPARE(data.get(u"/answer")
                         .toObject()
                         .value(QStringLiteral("structuredContent"))
                         .toObject()
                         .value(QStringLiteral("n")),
                QJsonValue(2));
            QCOMPARE(
                events(receiptPath, QStringLiteral("resource_read"), QStringLiteral("a2ui://peer/layout")),
                1);
            QCOMPARE(
                events(receiptPath, QStringLiteral("resource_read"), QStringLiteral("a2ui://peer/unused")),
                0);
            const auto before = data.get(u"/answer");
            const auto errorCount = errors.size();
            data.set(u"/tool", QStringLiteral("error"));
            QVERIFY(press());
            QTRY_VERIFY_WITH_TIMEOUT(errors.size() > errorCount, 10000);
            QCOMPARE(data.get(u"/answer"), before);
            QVERIFY(!processor.model().surface(u"must-not-appear"));
            QCOMPARE(a->dataModel().get(JsonPointer::parse(u"/value")), QJsonValue(2));
            bool delayed = false;
            Reply delayedResult;
            QElapsedTimer elapsed;
            elapsed.start();
            auto delay = client.callTool(QStringLiteral("delay"), { { QStringLiteral("n"), 2 } },
                [&](Reply value)
                {
                    delayedResult = value;
                    delayed = true;
                });
            QTRY_VERIFY_WITH_TIMEOUT(delayed, 10000);
            QVERIFY(delayedResult.ok());
            QVERIFY(elapsed.elapsed() >= 1900);
            auto slow = client.callTool(QStringLiteral("slow"), { { QStringLiteral("n"), 2 } },
                [&](Reply value)
                {
                    QCOMPARE(value.error.code, Error::Cancelled);
                    ++cancellationSettlements;
                });
            QTRY_COMPARE_WITH_TIMEOUT(events(receiptPath, QStringLiteral("slow_started")), 1, 10000);
            slow.cancel();
            QCOMPARE(cancellationSettlements, 1);
            QTRY_VERIFY_WITH_TIMEOUT(events(receiptPath, QStringLiteral("slow_cancelled"))
                        + events(receiptPath, QStringLiteral("slow_completed"))
                    == 1,
                10000);
            QCOMPARE(cancellationSettlements, 1);
            QCOMPARE(events(receiptPath, QStringLiteral("tool"), QStringLiteral("show")), 2);
            QCOMPARE(events(receiptPath, QStringLiteral("tool"), QStringLiteral("error")), 1);
            QCOMPARE(events(receiptPath, QStringLiteral("tool"), QStringLiteral("delay")), 1);
            QCOMPARE(events(receiptPath, QStringLiteral("unauthorized")), 0);
            for (const auto& row : receipt(receiptPath))
                if (row.toObject().contains(QStringLiteral("wire")))
                    QCOMPARE(row.toObject().value(QStringLiteral("wire")).toString(), wire);
            if (!stdio)
            {
                const auto expected = transport == QLatin1String("json")
                    ? QStringLiteral("application/json")
                    : QStringLiteral("text/event-stream");
                QVERIFY(observed->media.contains(expected));
                if (transport == QLatin1String("json"))
                    for (const auto& type : observed->media)
                        QCOMPARE(type, expected);
            }
            modelValues = { { QStringLiteral("peer-a"), a->dataModel().get(JsonPointer::parse(u"/value")) },
                { QStringLiteral("peer-b"), b->dataModel().get(JsonPointer::parse(u"/value")) },
                { QStringLiteral("targetN"),
                    data.get(u"/answer")
                        .toObject()
                        .value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("n")) } };
            aView.reset();
            bView.reset();
            QCOMPARE(a->subscriptionStats().total(), 0);
            QCOMPARE(b->subscriptionStats().total(), 0);
        }
        view.reset();
        errorLease.reset();
        QCOMPARE(caller->subscriptionStats().total(), 0);
        QCOMPARE(binding.pendingOperations(), 0);
        QCOMPARE(client.pendingRequests(), 0);
        if (peer == QLatin1String("ts-v1") && !stdio) {
            QCOMPARE(options.version,Version::Auto);
            QCOMPARE(observed->count(QStringLiteral("server/discover")),1);
            QCOMPARE(observed->count(QStringLiteral("initialize")),1);
        }
        const auto readCount = observed->count(QStringLiteral("resources/read")),
                   callCount = observed->count(QStringLiteral("tools/call"));
        QCOMPARE(readCount, upstream ? 2 : 1);
        QCOMPARE(callCount, upstream ? 1 : 5);
        QCOMPARE(cancellationSettlements, 1);
        const auto targetWritten = !data.get(u"/answer").isUndefined();
        const auto sdk = client.serverInfo().implementation.value(QStringLiteral("version"));
        binding.close();
        for (const auto& id : processor.model().surfaceIds())
            processor.model().deleteSurface(id);
        client.close();
        QCOMPARE(client.pendingRequests(), 0);
        QCOMPARE(processor.model().surfaceIds().size(), 0);
        QVERIFY(clientErrors.isEmpty());
        // Sample sources must remain the frozen archive's bytes, including JSON.
        if (upstream)
        {
            const auto fixtures = manifest.value(QStringLiteral("fixtures")).toObject();
            for (auto it = fixtures.constBegin(); it != fixtures.constEnd(); ++it)
                QCOMPARE(hashFile(peers + QStringLiteral("/source/") + it.key()),
                    it.value().toString().toLatin1());
        }
        writeJson(directory + QStringLiteral("/result.json"),
            { { QStringLiteral("preparationSha256"),
                  QString::fromLatin1(hashFile(peers + QStringLiteral("/build-manifest.json"))) },
                { QStringLiteral("peer"), peer }, { QStringLiteral("wire"), wire },
                { QStringLiteral("discoveryMode"), options.version == Version::Auto ? QStringLiteral("auto") : versionString(options.version) },
                { QStringLiteral("discoveryProbes"), observed->count(QStringLiteral("server/discover")) },
                { QStringLiteral("initializations"), observed->count(QStringLiteral("initialize")) },
                { QStringLiteral("transport"), transport }, { QStringLiteral("resourcesRead"), readCount },
                { QStringLiteral("toolDispatches"), callCount }, { QStringLiteral("sdk"), sdk },
                { QStringLiteral("cancellationSettlements"), cancellationSettlements },
                { QStringLiteral("unauthorizedDispatches"), 0 },
                { QStringLiteral("bindingPending"), binding.pendingOperations() },
                { QStringLiteral("modelValues"), modelValues },
                { QStringLiteral("targetWritten"), targetWritten }, { QStringLiteral("refusal"), refusal },
                { QStringLiteral("httpMediaTypes"), QJsonArray::fromStringList(observed->media) },
                { QStringLiteral("pending"), client.pendingRequests() },
                { QStringLiteral("subscriptions"), 0 },
                { QStringLiteral("result"),
                    recipe           ? QStringLiteral("refused-v0.9")
                        : calculator ? QStringLiteral("passed-html-resource-absent")
                                     : QStringLiteral("passed") } });
    }
};
QTEST_GUILESS_MAIN(LiveTest)
#include "tst_live.moc"
