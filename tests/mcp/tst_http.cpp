// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "tlshelpers.h"
#include "bindinghelpers.h"
#include <mcp/httptransport.h>
#include <mcp/codec.h>
#include <QTcpServer>
#include <QTcpSocket>
#include <QPointer>
#include <QProcess>
#include <QScopeGuard>
#include <QSslSocket>
#include <QSslKey>
#include <QSslConfiguration>
#include <QTemporaryDir>
#include <QNetworkProxy>
#include <QTimer>
#include <QElapsedTimer>
using namespace a2ui::mcp;
namespace {
class Server : public QTcpServer {
public:
    struct Request {
        QByteArray verb, path;
        QMap<QByteArray,QByteArray> headers;
        QJsonObject body;
        QPointer<QTcpSocket> socket;
        QString method() const { return body.value(QStringLiteral("method")).toString(); }
        QJsonValue id() const { return body.value(QStringLiteral("id")); }
    };
    QList<Request> requests;
    std::function<void(const Request &)> handler;
    QSslCertificate certificate;
    QSslKey key;
    explicit Server(bool anyAddress = false) { if (!listen(anyAddress ? QHostAddress::AnyIPv4 : QHostAddress::LocalHost)) qFatal("Cannot listen"); }
    void incomingConnection(qintptr descriptor) override
    {
        QTcpSocket *socket;
        if (certificate.isNull()) {
            socket = new QTcpSocket(this); socket->setSocketDescriptor(descriptor);
        } else {
            auto ssl = new QSslSocket(this); socket = ssl;
            ssl->setLocalCertificate(certificate); ssl->setPrivateKey(key);
            ssl->setSocketDescriptor(descriptor); ssl->startServerEncryption();
        }
        auto bytes = std::make_shared<QByteArray>();
        connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
        connect(socket,&QIODevice::readyRead,socket,[this,socket,bytes] {
            bytes->append(socket->readAll());
            if (bytes->size() > 2 * 1024 * 1024) { socket->abort(); return; }
            const auto end = bytes->indexOf("\r\n\r\n");
            if (end < 0) return;
            const auto lines = bytes->first(end).split('\n');
            const auto start = lines[0].trimmed().split(' ');
            Request request; request.verb = start.value(0); request.path = start.value(1); request.socket = socket;
            for (const auto &line : lines.mid(1)) {
                const auto colon = line.indexOf(':');
                if (colon < 0) continue;
                const auto name = line.first(colon).trimmed().toLower();
                request.headers.insert(name,line.sliced(colon+1).trimmed());
            }
            const auto length = request.headers.value("content-length").toLongLong();
            if (length < 0 || length > 1024 * 1024) { socket->abort(); return; }
            if (bytes->size() < end + 4 + length) return;
            request.body = QJsonDocument::fromJson(bytes->sliced(end+4,length)).object();
            bytes->remove(0,end+4+length);
            requests.append(request);
            if (handler) handler(request);
        });
    }
    QUrl url() const { return QUrl(QStringLiteral("%1://127.0.0.1:%2/mcp").arg(certificate.isNull() ? QStringLiteral("http") : QStringLiteral("https")).arg(serverPort())); }
    HttpOptions options() const { HttpOptions options; options.endpoint = url(); options.allowLoopbackHttp = true; return options; }
    static void respond(const Request &request, QByteArray body, int status = 200, QByteArray type = "application/json", QByteArray extra = {})
    {
        if (!request.socket) return;
        QByteArray headers = "HTTP/1.1 " + QByteArray::number(status) + " Fixture\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n";
        if (!type.isEmpty()) headers += "Content-Type: " + type + "\r\n";
        request.socket->write(headers + extra + "\r\n" + body);
        request.socket->disconnectFromHost();
    }
    static void result(const Request &request, QJsonObject value, bool sse, QByteArray extra = {})
    {
        const auto body = json(resultEnvelope(request.id(),value));
        respond(request,sse ? QByteArray("data:\n\n: priming\n\nevent: message\ndata: ") + body + "\n\n" : body,200,
                sse ? QByteArray("text/event-stream; charset=utf-8") : QByteArray("application/json"),extra);
    }
    void ordinary(const Request &request, bool legacy, bool sse)
    {
        if (request.verb == "DELETE") { respond(request,{},405,{}); return; }
        const auto method = request.method();
        if (method == QLatin1String("server/discover")) {
            if (legacy) respond(request,json(errorEnvelope(request.id(),-32600)),400);
            else result(request,fixture("modern-discover"),sse,"Set-Cookie: secret=value\r\n");
        } else if (method == QLatin1String("initialize")) result(request,fixture("legacy-initialize"),sse,"Mcp-Session-Id: fixture-session\r\n");
        else if (method == QLatin1String("tools/list")) result(request,fixture(legacy ? "legacy-tools" : "modern-tools"),sse);
        else if (method == QLatin1String("tools/call")) result(request,fixture(legacy ? "legacy-call" : "modern-call"),sse);
        else if (method == QLatin1String("resources/read")) result(request,fixture(legacy ? "legacy-resource" : "modern-resource"),sse);
        else respond(request,{},202,{});
    }
    qsizetype count(QString method) const
    { qsizetype count = 0; for (const auto &request : requests) count += request.method() == method; return count; }
};
}
class HttpTest : public QObject {
    Q_OBJECT
    QTemporaryDir tls;
    static Error observed(const QSignalSpy &spy)
    {
        return spy.isEmpty() ? Error{} : qvariant_cast<Error>(spy.last()[0]);
    }
    QByteArray read(QString file) { QFile f(tls.filePath(file)); if (!f.open(QIODevice::ReadOnly)) return {}; return f.readAll(); }
    void secure(Server &server) { server.certificate = QSslCertificate(read(QStringLiteral("server.pem"))); server.key = QSslKey(read(QStringLiteral("server.key")),QSsl::Rsa); }
    void trust() {
        auto configuration = QSslConfiguration::defaultConfiguration(); auto authorities = configuration.caCertificates();
        authorities.append(QSslCertificate(read(QStringLiteral("ca.pem")))); configuration.setCaCertificates(authorities);
        QSslConfiguration::setDefaultConfiguration(configuration);
    }
private slots:
    void initTestCase()
    {
        QVERIFY(tls.isValid());
        QVERIFY(createMcpTlsFixture(tls.path()));
    }
    void lifecycle_data()
    {
        QTest::addColumn<bool>("legacy"); QTest::addColumn<bool>("sse"); QTest::addColumn<bool>("automatic");
        QTest::newRow("modern-json") << false << false << false; QTest::newRow("modern-sse") << false << true << false;
        QTest::newRow("legacy-json") << true << false << false; QTest::newRow("legacy-sse") << true << true << false;
        QTest::newRow("legacy-auto-fallback") << true << false << true;
    }
    void lifecycle()
    {
        QFETCH(bool,legacy); QFETCH(bool,sse); QFETCH(bool,automatic);
        Server server; server.handler = [&](const Server::Request &request) { server.ordinary(request,legacy,sse); };
        ClientOptions options; options.version = automatic ? Version::Auto : (legacy ? Version::V20251125 : Version::V20260728);
        McpClient client(std::make_unique<HttpTransport>(server.options()),options); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        QCOMPARE(client.serverInfo().version,legacy ? Version::V20251125 : Version::V20260728);
        int count = 0; Reply result;
        auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply value) { result = value; ++count; });
        QTRY_COMPARE(count,1); QVERIFY2(result.ok(),qPrintable(result.error.message));
        auto resource = client.readResource(QStringLiteral("a2ui://fixture/layout"),[&](Reply value) { result = value; ++count; });
        QTRY_COMPARE(count,2); QVERIFY(result.ok());
        for (const auto &request : server.requests) {
            QCOMPARE(request.verb,QByteArray("POST")); QVERIFY(!request.headers.contains("cookie")); QVERIFY(!request.headers.contains("origin")); QVERIFY(!request.headers.contains("last-event-id"));
            if (request.method() == QLatin1String("server/discover") && legacy) continue;
            if (!legacy) {
                QCOMPARE(request.headers.value("mcp-protocol-version"),QByteArray("2026-07-28"));
                QCOMPARE(request.headers.value("mcp-method"),request.method().toUtf8()); QVERIFY(!request.headers.contains("mcp-session-id"));
                QCOMPARE(request.body.value(QStringLiteral("params")).toObject().value(QStringLiteral("_meta")).toObject().value(QStringLiteral("io.modelcontextprotocol/protocolVersion")).toString(),QStringLiteral("2026-07-28"));
            } else if (request.method() != QLatin1String("initialize")) {
                QCOMPARE(request.headers.value("mcp-protocol-version"),QByteArray("2025-11-25")); QCOMPARE(request.headers.value("mcp-session-id"),QByteArray("fixture-session"));
                QVERIFY(!request.headers.contains("mcp-method"));
            }
        }
        client.close();
        if (legacy) {
            QTRY_COMPARE(server.requests.last().verb,QByteArray("DELETE"));
            QCOMPARE(server.requests.last().headers.value("mcp-session-id"),QByteArray("fixture-session"));
            QCOMPARE(server.requests.last().headers.value("mcp-protocol-version"),QByteArray("2025-11-25"));
        } else { QTest::qWait(50); QCOMPARE(server.requests.last().verb,QByteArray("POST")); }
        QCOMPARE(client.pendingRequests(),0);
    }
    void idleTransportHasNoDeadlineTimer()
    {
        Server server; server.handler = [&](const Server::Request &request) { server.ordinary(request,false,false); };
        auto transport = std::make_unique<HttpTransport>(server.options()); auto wire = transport.get();
        McpClient client(std::move(transport)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        for (auto timer : wire->findChildren<QTimer *>(QString(),Qt::FindDirectChildrenOnly)) QVERIFY(!timer->isActive());
        for (auto timer : client.findChildren<QTimer *>(QString(),Qt::FindDirectChildrenOnly)) QVERIFY(!timer->isActive());
        client.close();
    }
    void callDeadlines_data()
    {
        QTest::addColumn<QString>("behavior");
        QTest::addColumn<bool>("legacy"); QTest::addColumn<bool>("sse");
        for (const auto name : {"quiet", "never", "partial", "progress", "foreign-progress", "absolute-progress"}) {
            for (bool legacy : {false,true}) for (bool sse : {false,true}) {
                if (!sse && QByteArrayView(name).contains("progress")) continue;
                QTest::newRow(qPrintable(QString::fromUtf8(name)+(legacy ? QStringLiteral("-2025") : QStringLiteral("-2026"))+(sse ? QStringLiteral("-sse") : QStringLiteral("-json")))) << QString::fromUtf8(name) << legacy << sse;
            }
        }
    }
    void callDeadlines()
    {
        QFETCH(QString,behavior); QFETCH(bool,legacy); QFETCH(bool,sse); Server server;
        server.handler = [&](const Server::Request &request) {
            if (request.method() != QLatin1String("tools/call")) { server.ordinary(request,legacy,sse); return; }
            QVERIFY(progressToken(request.body).isString());
            const auto type = sse ? QByteArray("text/event-stream") : QByteArray("application/json");
            QVERIFY(request.socket); QVERIFY(request.socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: "+type+"\r\n\r\n") > 0);
            if (behavior == QLatin1String("never")) return;
            if (behavior == QLatin1String("partial")) { QVERIFY(request.socket->write(sse ? QByteArray("event: message\ndata: {") : QByteArray("{\"jsonrpc\":")) > 0); return; }
            auto reply = fixture(legacy ? "legacy-call" : "modern-call");
            auto final = [request,reply,sse] {
                if (!request.socket || request.socket->state() != QAbstractSocket::ConnectedState) return;
                const auto body = json(resultEnvelope(request.id(),reply));
                if (request.socket->write(sse ? QByteArray("event: message\ndata: ")+body+"\n\n" : body) < 0) request.socket->abort();
                else request.socket->disconnectFromHost();
            };
            if (behavior == QLatin1String("quiet")) { QTimer::singleShot(1000,&server,final); return; }
            // Progress cases use SSE; JSON-only replies have no notification
            // channel before their terminal body.
            const auto notify = [request](QJsonValue token, int value) {
                if (request.socket && request.socket->state() == QAbstractSocket::ConnectedState && request.socket->write("data: "+json(progressEnvelope(token,value))+"\n\n") < 0) request.socket->abort();
            };
            notify(progressToken(request.body),0);
            auto timer = new QTimer(&server); auto value = std::make_shared<int>(0);
            connect(timer,&QTimer::timeout,&server,[request,notify,value,behavior] {
                notify(behavior == QLatin1String("foreign-progress") ? QJsonValue(QStringLiteral("other-request")) : progressToken(request.body),++*value);
            });
            timer->start(120); QTimer::singleShot(behavior == QLatin1String("absolute-progress") ? 4000 : 1000,&server,final);
        };
        auto options = server.options(); options.limits.idleTimeoutMs = 300; options.limits.callTimeoutMs = 3000;
        ClientOptions config; config.limits = options.limits; config.version = legacy ? Version::V20251125 : Version::V20260728;
        McpClient client(std::make_unique<HttpTransport>(options),config); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        Reply result; int count = 0; QElapsedTimer elapsed; elapsed.start();
        auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { result = reply; ++count; });
        QTRY_COMPARE_WITH_TIMEOUT(count,1,6000);
        const bool foreign = sse && behavior == QLatin1String("foreign-progress");
        const bool success = behavior == QLatin1String("quiet") || behavior == QLatin1String("progress");
        QCOMPARE(result.error.code,success ? Error::None : Error::Timeout);
        if (success) QVERIFY(elapsed.elapsed() >= 900);
        else if (behavior == QLatin1String("partial") || foreign) QVERIFY(elapsed.elapsed() < 2500);
        else QVERIFY(elapsed.elapsed() >= 2800 && elapsed.elapsed() < 5000);
        QCOMPARE(client.state(),McpClient::Ready); client.close(); QCOMPARE(client.pendingRequests(),0); QCOMPARE(count,1);
    }
    void delayedDataHeaders_data()
    {
        QTest::addColumn<bool>("legacy"); QTest::addColumn<bool>("resource");
        for (bool legacy : {false,true}) for (bool resource : {false,true})
            QTest::newRow(qPrintable(QString(legacy ? QStringLiteral("2025-") : QStringLiteral("2026-"))+(resource ? QStringLiteral("resource") : QStringLiteral("tool")))) << legacy << resource;
    }
    void delayedDataHeaders()
    {
        QFETCH(bool,legacy); QFETCH(bool,resource); Server server;
        server.handler = [&](const Server::Request &request) {
            QTimer::singleShot(1000,&server,[&,request] { server.ordinary(request,legacy,false); });
        };
        auto options = server.options(); options.headerTimeoutMs = 300; options.limits.idleTimeoutMs = 300; options.limits.callTimeoutMs = 3000;
        // Test the short header budget without putting successful discovery or
        // connection setup on a 300 ms deadline.
        HttpTransport wire(options); QSignalSpy opened(&wire,&McpTransport::opened),received(&wire,&McpTransport::received),failed(&wire,&McpTransport::failed),rejected(&wire,&McpTransport::requestFailed);
        wire.open(); QCOMPARE(opened.size(),1);
        OutboundMessage request; request.id = QStringLiteral("deferred-headers"); request.version = legacy ? Version::V20251125 : Version::V20260728;
        request.method = resource ? QStringLiteral("resources/read") : QStringLiteral("tools/call");
        request.name = resource ? QStringLiteral("a2ui://fixture/layout") : QStringLiteral("echo");
        if (!resource) request.parameterHeaders.insert("Mcp-Param-Value","hello");
        const QJsonObject parameters = resource ? QJsonObject{{QStringLiteral("uri"),QStringLiteral("a2ui://fixture/layout")}}
            : QJsonObject{{QStringLiteral("name"),QStringLiteral("echo")},{QStringLiteral("arguments"),QJsonObject{{QStringLiteral("value"),QStringLiteral("hello")}}}};
        request.object = a2ui::mcp::detail::request(request.id,request.method,a2ui::mcp::detail::params(request.version,parameters,ClientOptions{}.clientInfo));
        QElapsedTimer elapsed; elapsed.start(); wire.send(request);
        QTRY_COMPARE_WITH_TIMEOUT(received.size(),1,5000); QVERIFY(elapsed.elapsed() >= 900);
        QCOMPARE(failed.size(),0); QCOMPARE(rejected.size(),0); QCOMPARE(server.requests.size(),1);
        const auto response = QJsonDocument::fromJson(received.first()[0].toByteArray()).object();
        QCOMPARE(response.value(QStringLiteral("id")).toString(),request.id); QVERIFY(response.value(QStringLiteral("result")).isObject());
        wire.finish(request.id); wire.close();
    }
    void delayedControlHeaders_data()
    {
        QTest::addColumn<bool>("legacy"); QTest::addColumn<QString>("method");
        QTest::newRow("discover") << false << QStringLiteral("server/discover");
        QTest::newRow("initialize") << true << QStringLiteral("initialize");
        QTest::newRow("opening-tools-2026") << false << QStringLiteral("tools/list");
        QTest::newRow("opening-tools-2025") << true << QStringLiteral("tools/list");
        QTest::newRow("initialized-notification") << true << QStringLiteral("notifications/initialized");
    }
    void delayedControlHeaders()
    {
        QFETCH(bool,legacy); QFETCH(QString,method); Server server;
        server.handler = [&](const Server::Request &request) {
            if (request.method() == method) QTimer::singleShot(1000,&server,[&,request] { server.ordinary(request,legacy,false); });
            else server.ordinary(request,legacy,false);
        };
        auto options = server.options(); options.headerTimeoutMs = 300; options.limits.callTimeoutMs = 3000;
        ClientOptions config; config.version = legacy ? Version::V20251125 : Version::V20260728; config.limits.callTimeoutMs = 3000;
        McpClient client(std::make_unique<HttpTransport>(options),config); QSignalSpy errors(&client,&McpClient::errorOccurred);
        client.open(); QTRY_COMPARE(client.state(),McpClient::Failed); QCOMPARE(errors.size(),1);
        QCOMPARE(observed(errors).code,Error::Timeout); QCOMPARE(observed(errors).message,QStringLiteral("MCP HTTP request timed out"));
        QCOMPARE(server.count(method),1); QCOMPARE(client.pendingRequests(),0);
    }
    void mandatoryHeaders()
    {
        Server server;
        server.handler = [&](const Server::Request &request) {
            if (request.method() == QLatin1String("tools/list")) {
                auto result = fixture("modern-tools"); auto tools = result.value(QStringLiteral("tools")).toArray(); auto tool = tools[0].toObject();
                auto schema = tool.value(QStringLiteral("inputSchema")).toObject(); auto properties = schema.value(QStringLiteral("properties")).toObject();
                const QJsonObject nested{
                    {QStringLiteral("enabled"),QJsonObject{{QStringLiteral("type"),QStringLiteral("boolean")},{QStringLiteral("x-mcp-header"),QStringLiteral("Enabled")}}},
                    {QStringLiteral("count"),QJsonObject{{QStringLiteral("type"),QStringLiteral("integer")},{QStringLiteral("x-mcp-header"),QStringLiteral("Count")}}}};
                properties.insert(QStringLiteral("config"),QJsonObject{{QStringLiteral("type"),QStringLiteral("object")},{QStringLiteral("properties"),nested}});
                schema.insert(QStringLiteral("properties"),properties); tool.insert(QStringLiteral("inputSchema"),schema); tools[0] = tool; result.insert(QStringLiteral("tools"),tools);
                Server::result(request,result,false); return;
            }
            server.ordinary(request,false,false);
        };
        McpClient client(std::make_unique<HttpTransport>(server.options())); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        for (const auto &value : {QStringLiteral(" ✓ "),QStringLiteral("=?base64?eA==?="),QStringLiteral("a\r\nb")}) {
            bool done = false;
            auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),value},{QStringLiteral("config"),QJsonObject{{QStringLiteral("enabled"),true},{QStringLiteral("count"),42}}}},[&](Reply result) { QVERIFY(result.ok()); done = true; });
            QTRY_VERIFY(done);
            QCOMPARE(server.requests.last().headers.value("mcp-name"),QByteArray("echo"));
            QCOMPARE(server.requests.last().headers.value("mcp-param-value"),a2ui::mcp::detail::headerValue(value));
            QCOMPARE(server.requests.last().headers.value("mcp-param-enabled"),QByteArray("true")); QCOMPARE(server.requests.last().headers.value("mcp-param-count"),QByteArray("42"));
        }
        bool done = false; const auto uri = QStringLiteral("test://✓ name");
        auto resource = client.readResource(uri,[&](Reply result) { QVERIFY(result.ok()); done = true; }); QTRY_VERIFY(done);
        QCOMPARE(server.requests.last().headers.value("mcp-name"),a2ui::mcp::detail::headerValue(uri)); client.close();
    }
    void fallback_data()
    {
        QTest::addColumn<int>("status"); QTest::addColumn<int>("code"); QTest::addColumn<bool>("allowed"); QTest::addColumn<int>("idMode");
        QTest::newRow("legacy-400") << 400 << -32600 << true << 0;
        QTest::newRow("modern-version") << 400 << -32022 << false << 0;
        QTest::newRow("modern-capability") << 400 << -32021 << false << 0;
        QTest::newRow("modern-header") << 400 << -32020 << false << 0;
        QTest::newRow("method-400") << 400 << -32601 << true << 0;
        QTest::newRow("params-400") << 400 << -32602 << true << 0;
        QTest::newRow("unknown-error-400") << 400 << -32099 << true << 0;
        QTest::newRow("empty-400") << 400 << 0 << false << 0;
        QTest::newRow("text-400") << 400 << 1 << false << 0;
        QTest::newRow("method-404") << 404 << -32601 << false << 0;
        QTest::newRow("empty-405") << 405 << 0 << false << 0;
        QTest::newRow("auth-401") << 401 << -32600 << false << 0;
        QTest::newRow("auth-403") << 403 << -32600 << false << 0;
        QTest::newRow("redirect") << 307 << 0 << false << 0;
        QTest::newRow("timeout") << 0 << 0 << false << 0;
        QTest::newRow("typescript-v1-null-id") << 400 << -32000 << true << 1;
        QTest::newRow("typescript-v1-probe-id") << 400 << -32000 << true << 0;
        QTest::newRow("different-id") << 400 << -32000 << false << 2;
        QTest::newRow("numeric-id") << 400 << -32000 << false << 3;
        QTest::newRow("modern-version-null-id") << 400 << -32022 << false << 1;
        QTest::newRow("modern-capability-null-id") << 400 << -32021 << false << 1;
        QTest::newRow("proxy-auth-407") << 407 << -32000 << false << 0;
    }
    void fallback()
    {
        QFETCH(int,status); QFETCH(int,code); QFETCH(bool,allowed); QFETCH(int,idMode); Server server;
        server.handler = [&](const Server::Request &request) {
            if (request.method() == QLatin1String("server/discover")) {
                if (status == 0) return;
                const QJsonValue id = idMode == 1 ? QJsonValue(QJsonValue::Null)
                    : idMode == 2 ? QJsonValue(QStringLiteral("another-id"))
                    : idMode == 3 ? QJsonValue(7) : QJsonValue(request.id());
                auto body = code == 0 ? QByteArray{} : code == 1 ? QByteArray("legacy text") : json(errorEnvelope(id,code));
                const auto extra = status == 307 ? QByteArray("Location: /elsewhere\r\n")
                    : allowed ? QByteArray("Mcp-Session-Id: uninitialized-probe-session\r\n") : QByteArray{};
                Server::respond(request,body,status,"application/json",extra); return;
            }
            if (request.method() == QLatin1String("initialize")) QVERIFY(!request.headers.contains("mcp-session-id"));
            server.ordinary(request,true,false);
        };
        auto options = server.options(); if (status == 0) options.headerTimeoutMs = 100;
        McpClient client(std::make_unique<HttpTransport>(options)); QSignalSpy errors(&client,&McpClient::errorOccurred); client.open();
        QTRY_COMPARE(client.state(),allowed ? McpClient::Ready : McpClient::Failed);
        if (allowed) QVERIFY(errors.isEmpty());
        else {
            const auto expected = status == 0 ? Error::Timeout
                : (status == 401 || status == 403) ? Error::AuthenticationError
                : code == -32020 ? Error::HeaderMismatch
                : (idMode != 0) ? Error::InvalidMessage
                : (code != 0 && code != 1 && status != 307) ? Error::RemoteError : Error::HttpError;
            QCOMPARE(errors.size(),1); QCOMPARE(observed(errors).code,expected);
            QVERIFY(observed(errors).code != Error::LegacyDiscovery);
        }
        QCOMPARE(server.count(QStringLiteral("initialize")),allowed ? 1 : 0); QCOMPARE(server.count(QStringLiteral("server/discover")),1);
        for (const auto &request : server.requests) QVERIFY(request.verb != "GET");
        client.close();
    }
    void forcedModernDoesNotFallback()
    {
        Server server;
        server.handler = [&](const Server::Request &request) {
            Server::respond(request,json(errorEnvelope(QJsonValue(QJsonValue::Null),-32000)),400);
        };
        ClientOptions options; options.version = Version::V20260728;
        McpClient client(std::make_unique<HttpTransport>(server.options()),options);
        QSignalSpy errors(&client,&McpClient::errorOccurred);
        client.open(); QTRY_COMPARE(client.state(),McpClient::Failed);
        QCOMPARE(errors.size(),1); QCOMPARE(observed(errors).code,Error::HttpError);
        QCOMPARE(observed(errors).remoteCode,-32000); QCOMPARE(observed(errors).httpStatus,400);
        QCOMPARE(server.count(QStringLiteral("server/discover")),1);
        QCOMPARE(server.count(QStringLiteral("initialize")),0);
        client.close();
    }
    void noReplay_data()
    {
        QTest::addColumn<int>("mode");
        const char *names[]{"disconnect","http-500","redirect","auth-401","auth-403","header-mismatch","interaction","unknown-result","session-404","legacy-error-after-call"};
        for (int i = 0; i < 10; ++i) QTest::newRow(names[i]) << i;
    }
    void noReplay()
    {
        QFETCH(int,mode); const bool legacy = mode == 8; Server server;
        server.handler = [&](const Server::Request &request) {
            if (request.method() != QLatin1String("tools/call")) { server.ordinary(request,legacy,false); return; }
            if (mode == 0) { request.socket->abort(); return; }
            if (mode == 1) { Server::respond(request,json(errorEnvelope(request.id(),-32603)),500); return; }
            if (mode == 2) { Server::respond(request,{},307,{},"Location: /elsewhere\r\n"); return; }
            if (mode == 3 || mode == 4) { Server::respond(request,{},mode == 3 ? 401 : 403); return; }
            if (mode == 5) { Server::respond(request,json(errorEnvelope(request.id(),-32020)),400); return; }
            if (mode == 8) { Server::respond(request,{},404); return; }
            if (mode == 9) { Server::respond(request,json(errorEnvelope(QJsonValue(QJsonValue::Null),-32000)),400); return; }
            auto result = fixture("modern-call"); result.insert(QStringLiteral("resultType"),mode == 6 ? QStringLiteral("input_required") : QStringLiteral("unknown")); Server::result(request,result,false);
        };
        ClientOptions options; if (legacy) options.version = Version::V20251125;
        McpClient client(std::make_unique<HttpTransport>(server.options()),options); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int count = 0; Reply result;
        auto handle = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply value) { result = value; ++count; });
        QTRY_COMPARE(count,1);
        const Error::Code expected[]{Error::NetworkError,Error::RemoteError,Error::HttpError,
            Error::AuthenticationError,Error::AuthenticationError,Error::HeaderMismatch,
            Error::UnsupportedInteraction,Error::InvalidMessage,Error::HttpError,Error::HttpError};
        QCOMPARE(result.error.code,expected[mode]); QTest::qWait(75); QCOMPARE(count,1); QCOMPARE(server.count(QStringLiteral("tools/call")),1);
        QCOMPARE(server.count(QStringLiteral("initialize")),legacy ? 1 : 0); QCOMPARE(client.pendingRequests(),0);
        if (mode == 6) QCOMPARE(result.error.code,Error::UnsupportedInteraction);
        if (mode == 5) { QCOMPARE(result.error.code,Error::HeaderMismatch); QVERIFY(client.tools().isEmpty()); }
        if (mode == 8) { QCOMPARE(client.state(),McpClient::Failed); QVERIFY(client.tools().isEmpty()); }
        client.close();
    }
    void cancellation_data()
    {
        QTest::addColumn<bool>("legacy"); QTest::addColumn<bool>("sse");
        QTest::newRow("modern-json") << false << false; QTest::newRow("modern-sse") << false << true;
        QTest::newRow("legacy-json") << true << false; QTest::newRow("legacy-sse") << true << true;
    }
    void cancellation()
    {
        QFETCH(bool,legacy); QFETCH(bool,sse); Server server; QPointer<QTcpSocket> pending;
        server.handler = [&](const Server::Request &request) {
            if (request.method() == QLatin1String("tools/call")) {
                pending = request.socket;
                if (sse) request.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n: keepalive\n\n");
                return;
            }
            server.ordinary(request,legacy,false);
        };
        ClientOptions options; options.version = legacy ? Version::V20251125 : Version::V20260728;
        McpClient client(std::make_unique<HttpTransport>(server.options()),options); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int count = 0; auto handle = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("slow")}},[&](Reply reply) { ++count; QCOMPARE(reply.error.code,Error::Cancelled); });
        QTRY_VERIFY(pending); handle.cancel(); QCOMPARE(count,1); QTRY_VERIFY(!pending || pending->state() == QAbstractSocket::UnconnectedState);
        if (legacy) QTRY_COMPARE(server.count(QStringLiteral("notifications/cancelled")),1);
        else { QTest::qWait(50); QCOMPARE(server.count(QStringLiteral("notifications/cancelled")),0); }
        QCOMPARE(client.pendingRequests(),0); QCOMPARE(client.state(),McpClient::Ready); client.close();
    }
    void partialSseAndBounds_data()
    {
        QTest::addColumn<int>("mode"); QTest::newRow("partial-event") << 0; QTest::newRow("large-line") << 1; QTest::newRow("large-json") << 2; QTest::newRow("invalid-utf8") << 3;
    }
    void partialSseAndBounds()
    {
        QFETCH(int,mode); Server server;
        server.handler = [&](const Server::Request &request) {
            if (request.method() != QLatin1String("tools/call")) { server.ordinary(request,false,false); return; }
            if (mode == 0) Server::respond(request,"data: {}\n",200,"text/event-stream");
            if (mode == 1) Server::respond(request,"data: " + QByteArray(2048,'x') + "\n\n",200,"text/event-stream");
            if (mode == 2) Server::respond(request,QByteArray(2048,'x'));
            if (mode == 3) Server::respond(request,QByteArray("data: \xff\n\n"),200,"text/event-stream");
        };
        auto options = server.options(); options.limits.frameBytes = 1024;
        McpClient client(std::make_unique<HttpTransport>(options)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int count = 0; auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) {
            ++count;
            const Error::Code expected[]{Error::Interrupted,Error::LimitExceeded,Error::LimitExceeded,Error::InvalidMessage};
            QCOMPARE(reply.error.code,expected[mode]);
        });
        QTRY_COMPARE(count,1); QCOMPARE(server.count(QStringLiteral("tools/call")),1); client.close();
    }
    void endpointPolicy_data()
    {
        QTest::addColumn<QString>("url"); QTest::addColumn<bool>("loopback"); QTest::addColumn<bool>("bearer");
        QTest::newRow("http-default") << QStringLiteral("http://127.0.0.1:1/mcp") << false << false;
        QTest::newRow("remote-http") << QStringLiteral("http://example.test/mcp") << true << false;
        QTest::newRow("userinfo") << QStringLiteral("https://user:pass@example.test/mcp") << false << false;
        QTest::newRow("empty-userinfo") << QStringLiteral("https://@example.test/mcp") << false << false;
        QTest::newRow("query") << QStringLiteral("https://example.test/mcp?token=x") << false << false;
        QTest::newRow("fragment") << QStringLiteral("https://example.test/mcp#x") << false << false;
        QTest::newRow("relative") << QStringLiteral("/mcp") << false << false;
        QTest::newRow("ftp") << QStringLiteral("ftp://example.test/mcp") << false << false;
        QTest::newRow("loopback-bearer") << QStringLiteral("http://127.0.0.1:1/mcp") << true << true;
    }
    void endpointPolicy()
    {
        QFETCH(QString,url); QFETCH(bool,loopback); QFETCH(bool,bearer); HttpOptions options; options.endpoint = QUrl(url); options.allowLoopbackHttp = loopback;
        int credentials = 0; if (bearer) options.bearerToken = [&](const QUrl &) { ++credentials; return QByteArray("secret"); };
        McpClient client(std::make_unique<HttpTransport>(options)); QSignalSpy failure(&client,&McpClient::errorOccurred); client.open();
        QCOMPARE(client.state(),McpClient::Failed); QCOMPARE(failure.size(),1); QCOMPARE(credentials,0);
        QCOMPARE(qvariant_cast<Error>(failure[0][0]).code,Error::InvalidOptions);
    }
    void localhostPinned()
    {
        Server server; server.handler = [&](const Server::Request &request) { QVERIFY(request.headers.value("host").startsWith("localhost:")); server.ordinary(request,false,false); };
        auto options = server.options(); options.endpoint.setHost(QStringLiteral("localhost"));
        McpClient client(std::make_unique<HttpTransport>(options)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready); client.close();
    }
    void expiredSessionReopensWithoutStateReuse()
    {
        Server server; int initialized=0; QSet<QString> ids;
        Server::Request pending;
        server.handler=[&](const Server::Request &request) {
            QVERIFY(!request.headers.contains("cookie"));
            if(request.id().isString()) { QVERIFY(!ids.contains(request.id().toString())); ids.insert(request.id().toString()); }
            const auto method=request.method();
            if(method==QLatin1String("initialize")) {
                QVERIFY(!request.headers.contains("mcp-session-id")); ++initialized;
                Server::result(request,fixture("legacy-initialize"),false,
                    "Mcp-Session-Id: session-"+QByteArray::number(initialized)+"\r\nSet-Cookie: stale=secret\r\n");
            } else if(method==QLatin1String("notifications/initialized")) Server::respond(request,{},202);
            else if(method==QLatin1String("tools/list")) {
                QCOMPARE(request.headers.value("mcp-session-id"),"session-"+QByteArray::number(initialized));
                Server::result(request,fixture("legacy-tools"),false);
            } else if(method==QLatin1String("tools/call")) {
                QCOMPARE(request.headers.value("mcp-session-id"),"session-"+QByteArray::number(initialized));
                if(initialized==1) Server::respond(request,{},404);
                else pending=request;
            } else Server::respond(request,{},405);
        };
        auto options=server.options(); options.terminateSessionOnClose=false;
        ClientOptions settings; settings.version=Version::V20251125;
        McpClient client(std::make_unique<HttpTransport>(options),settings);
        QSignalSpy failures(&client,&McpClient::errorOccurred);
        client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int first=0; auto old=client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("one")}},[&](Reply value) {
            ++first; QCOMPARE(value.error.code,Error::HttpError); QCOMPARE(value.error.httpStatus,404);
        });
        QTRY_COMPARE(first,1); QCOMPARE(client.state(),McpClient::Failed); QCOMPARE(failures.size(),1);
        QCOMPARE(observed(failures).code,Error::HttpError); QCOMPARE(client.pendingRequests(),0);
        QTest::qWait(100); QCOMPARE(server.count(QStringLiteral("tools/call")),1);
        client.open(); QTRY_COMPARE(client.state(),McpClient::Ready); QCOMPARE(initialized,2);
        int second=0; auto current=client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("two")}},[&](Reply value) {
            ++second; QVERIFY(value.ok());
        });
        QTRY_VERIFY(pending.socket); old.cancel(); QCOMPARE(client.pendingRequests(),1); QCOMPARE(second,0);
        Server::result(pending,fixture("legacy-call"),false); QTRY_COMPARE(second,1);
        QCOMPARE(first,1); QCOMPARE(server.count(QStringLiteral("tools/call")),2);
        QCOMPARE(client.pendingRequests(),0); QCOMPARE(failures.size(),1); client.close();
    }
    void sessions_data()
    {
        QTest::addColumn<int>("mode"); const char *names[]{"empty","spaces","unicode","duplicate","changed","modern-session"};
        for (int i = 0; i < 6; ++i) QTest::newRow(names[i]) << i;
    }
    void sessions()
    {
        QFETCH(int,mode); Server server;
        server.handler = [&](const Server::Request &request) {
            if (request.method() == QLatin1String("initialize")) {
                QByteArray header = mode == 0 ? QByteArray("Mcp-Session-Id: \r\n") : mode == 1 ? QByteArray("Mcp-Session-Id: bad value\r\n") : mode == 2 ? QByteArray("Mcp-Session-Id: \xc3\xa9\r\n") : mode == 3 ? QByteArray("Mcp-Session-Id: first\r\nMcp-Session-Id: second\r\n") : QByteArray("Mcp-Session-Id: fixture-session\r\n");
                Server::result(request,fixture("legacy-initialize"),false,header); return;
            }
            if (mode == 4 && request.method() == QLatin1String("tools/list")) { Server::result(request,fixture("legacy-tools"),false,"Mcp-Session-Id: changed\r\n"); return; }
            if (mode == 5 && request.method() == QLatin1String("server/discover")) { Server::result(request,fixture("modern-discover"),false,"Mcp-Session-Id: forbidden\r\n"); return; }
            server.ordinary(request,true,false);
        };
        ClientOptions options; options.version = mode == 5 ? Version::V20260728 : Version::V20251125;
        McpClient client(std::make_unique<HttpTransport>(server.options()),options); QSignalSpy errors(&client,&McpClient::errorOccurred);
        client.open(); QTRY_COMPARE(client.state(),McpClient::Failed); QVERIFY(client.tools().isEmpty()); QCOMPARE(client.pendingRequests(),0);
        QCOMPARE(observed(errors).code,Error::InvalidMessage);
    }
    void tlsAndCredentials_data()
    {
        QTest::addColumn<int>("mode"); const char *names[]{"trusted","untrusted","hostname","invalid-token","padding-token","provider-close","provider-delete","provider-throws","identity-change","anonymous-empty"};
        for (int i = 0; i < 10; ++i) QTest::newRow(names[i]) << i;
    }
    void tlsAndCredentials()
    {
        QFETCH(int,mode); const auto original = QSslConfiguration::defaultConfiguration(); const auto restore = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(original); });
        if (mode != 1) trust();
        Server server; secure(server);
        if (mode == 2) server.certificate = QSslCertificate(read(QStringLiteral("mismatch.pem")));
        server.handler = [&](const Server::Request &request) {
            QCOMPARE(request.headers.value("authorization"),mode == 9 ? QByteArray{} : QByteArray("Bearer abc.xyz"));
            QVERIFY(!request.headers.contains("cookie")); server.ordinary(request,false,false);
        };
        auto options = server.options();
        int credentials = 0; bool changed = false; std::unique_ptr<McpClient> client;
        options.bearerToken = [&](const QUrl &requestedOrigin) -> QByteArray {
            ++credentials; if (!requestedOrigin.path().isEmpty() || requestedOrigin.hasQuery()) qFatal("Credential origin contains a path/query");
            if (mode == 3) return "bad\r\nvalue";
            if (mode == 4) return "=";
            if (mode == 5) client->close();
            if (mode == 6) client.reset();
            if (mode == 7) throw 1;
            if (mode == 9) return {};
            return changed ? QByteArray("different") : QByteArray("abc.xyz");
        };
        client = std::make_unique<McpClient>(std::make_unique<HttpTransport>(options));
        QSignalSpy errors(client.get(),&McpClient::errorOccurred); client->open();
        if (mode == 5) { QCOMPARE(client->state(),McpClient::Closed); QCOMPARE(server.requests.size(),0); return; }
        if (mode == 6) { QVERIFY(!client); QCOMPARE(server.requests.size(),0); return; }
        if ((mode >= 1 && mode <= 4) || mode == 7) {
            QTRY_COMPARE(client->state(),McpClient::Failed); QCOMPARE(server.requests.size(),0);
            QCOMPARE(errors.size(),1);
            QCOMPARE(observed(errors).code,(mode == 1 || mode == 2) ? Error::NetworkError : Error::AuthenticationError);
            if (mode == 1 || mode == 2) QCOMPARE(observed(errors).message,QStringLiteral("MCP TLS verification failed"));
            return;
        }
        QTRY_COMPARE(client->state(),McpClient::Ready);
        if (mode == 8) {
            changed = true; const auto before = server.requests.size(); int count = 0;
            auto handle = client->callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { ++count; QCOMPARE(reply.error.code,Error::AuthenticationError); });
            QTRY_COMPARE(count,1); QCOMPARE(client->state(),McpClient::Failed); QCOMPARE(server.requests.size(),before);
            QCOMPARE(observed(errors).code,Error::AuthenticationError);
        }
        client->close();
    }
    void admissionRecheckedAfterCredentials_data()
    {
        QTest::addColumn<bool>("resource"); QTest::newRow("tool") << false; QTest::newRow("resource") << true;
    }
    void admissionRecheckedAfterCredentials()
    {
        QFETCH(bool,resource);
        const auto original = QSslConfiguration::defaultConfiguration();
        const auto restore = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(original); }); trust();
        Server server; secure(server); BindingFixture f; f.binding->removeClient(u"peer");
        bool withdraw = !resource;
        server.handler = [&](const Server::Request &request) {
            if (request.method() == QLatin1String("tools/call")) {
                withdraw = true; Server::result(request,withReference(toolReply()),false); return;
            }
            server.ordinary(request,false,false);
        };
        auto options = server.options(); bool ready = false;
        options.bearerToken = [&](const QUrl &) {
            if (ready && withdraw) f.binding->setGrants({});
            return QByteArray("fixed-token");
        };
        McpClient client(std::make_unique<HttpTransport>(options)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        f.binding->addClient(QStringLiteral("http"),client); auto grant = f.grant(); grant.clientId = QStringLiteral("http"); f.binding->setGrants({grant}); ready = true;
        f.action({{QStringLiteral("arguments"),QJsonObject{{QStringLiteral("value"),QStringLiteral("hello")}}}});
        QTRY_COMPARE(f.binding->pendingOperations(),0);
        QTest::qWait(50); QCOMPARE(server.count(QStringLiteral("tools/call")),resource ? 1 : 0);
        QCOMPARE(server.count(QStringLiteral("resources/read")),0); QCOMPARE(client.pendingRequests(),0);
        QCOMPARE(client.state(),McpClient::Ready); client.close();
    }
    void proxies_data() { QTest::addColumn<bool>("application"); QTest::newRow("explicit") << false; QTest::newRow("application") << true; }
    void proxies()
    {
        QFETCH(bool,application); Server proxy;
        proxy.handler = [&](const Server::Request &request) { QVERIFY(request.path.startsWith("http://127.0.0.2:1/mcp")); proxy.ordinary(request,false,false); };
        const auto previous = QNetworkProxy::applicationProxy(); const auto restore = qScopeGuard([&] { QNetworkProxy::setApplicationProxy(previous); });
        HttpOptions options; options.endpoint = QUrl(QStringLiteral("http://127.0.0.2:1/mcp")); options.allowLoopbackHttp = true;
        if (application) QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy,QStringLiteral("127.0.0.1"),proxy.serverPort()));
        else options.httpProxy = HttpProxy{QStringLiteral("127.0.0.1"),proxy.serverPort()};
        McpClient client(std::make_unique<HttpTransport>(options)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready); QCOMPARE(proxy.requests.size(),2); client.close();
    }
    void proxyAuthenticationRefused()
    {
        Server proxy; proxy.handler = [&](const Server::Request &request) { Server::respond(request,{},407,{},"Proxy-Authenticate: Basic realm=fixture\r\n"); };
        HttpOptions options; options.endpoint = QUrl(QStringLiteral("https://example.test/mcp")); options.httpProxy = HttpProxy{QStringLiteral("127.0.0.1"),proxy.serverPort()};
        McpClient client(std::make_unique<HttpTransport>(options)); QSignalSpy errors(&client,&McpClient::errorOccurred);
        client.open(); QTRY_COMPARE(client.state(),McpClient::Failed); QCOMPARE(proxy.requests.size(),1);
        QCOMPARE(observed(errors).code,Error::AuthenticationError);
    }
    void headersCountTowardOutgoingLimit()
    {
        Server server; server.handler = [&](const Server::Request &request) { server.ordinary(request,false,false); };
        auto options = server.options(); options.limits.outgoingBytes = 1500;
        McpClient client(std::make_unique<HttpTransport>(options)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int count = 0;
        auto resource = client.readResource(QString(700,QLatin1Char('x')),[&](Reply reply) { ++count; QCOMPARE(reply.error.code,Error::LimitExceeded); });
        QTRY_COMPARE(count,1); QCOMPARE(server.count(QStringLiteral("resources/read")),0); client.close();
    }
    void legacyCancellationWithChangedCredentialSettlesOnce()
    {
        const auto original = QSslConfiguration::defaultConfiguration();
        const auto restore = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(original); });
        trust(); Server server; secure(server); QPointer<QTcpSocket> pending;
        server.handler = [&](const Server::Request &request) {
            if (request.method() == QLatin1String("tools/call")) { pending = request.socket; return; }
            server.ordinary(request,true,false);
        };
        bool changed = false; auto wire = server.options();
        wire.bearerToken = [&](const QUrl &) { return changed ? QByteArray("new") : QByteArray("old"); };
        ClientOptions options; options.version = Version::V20251125;
        McpClient client(std::make_unique<HttpTransport>(wire),options); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int count = 0;
        auto handle = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("slow")}},[&](Reply reply) { ++count; QCOMPARE(reply.error.code,Error::Cancelled); });
        QTRY_VERIFY(pending); changed = true; handle.cancel();
        QCOMPARE(count,1); QCOMPARE(client.state(),McpClient::Failed); QCOMPARE(client.pendingRequests(),0);
        QCOMPARE(server.count(QStringLiteral("notifications/cancelled")),0);
    }
    void completionCanDeleteClient()
    {
        Server server; server.handler = [&](const Server::Request &request) { server.ordinary(request,false,true); };
        auto client = std::make_unique<McpClient>(std::make_unique<HttpTransport>(server.options())); client->open(); QTRY_COMPARE(client->state(),McpClient::Ready);
        bool done = false; auto handle = client->callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { QVERIFY(reply.ok()); done = true; client.reset(); });
        QTRY_VERIFY(done); QVERIFY(!client); handle.cancel();
    }
    void fatalCallbackCanOpenReplacement()
    {
        Server server; bool first = true;
        server.handler = [&](const Server::Request &request) {
            if (first) { first = false; Server::respond(request,{},403); }
            else server.ordinary(request,false,false);
        };
        McpClient client(std::make_unique<HttpTransport>(server.options())); int failures = 0;
        connect(&client,&McpClient::errorOccurred,&client,[&](Error error) {
            QCOMPARE(error.code,Error::AuthenticationError); if (++failures == 1) client.open();
        });
        client.open(); QTRY_COMPARE(client.state(),McpClient::Ready); QCOMPARE(failures,1); client.close();
    }
};
QTEST_GUILESS_MAIN(HttpTest)
#include "tst_http.moc"
