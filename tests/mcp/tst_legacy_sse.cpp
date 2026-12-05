// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "tlshelpers.h"
#include "testhelpers.h"
#include <mcp/httptransport.h>
#include <QFile>
#include <QHostAddress>
#include <QPointer>
#include <QNetworkProxy>
#include <QProcess>
#include <QScopeGuard>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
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
    QPointer<QTcpSocket> stream;
    QSslCertificate certificate;
    QSslKey key;
    std::function<void(const Request &)> handler;
    QString getPath = QStringLiteral("/api/sse");
    Server() { if (!listen(QHostAddress::LocalHost)) qFatal("Cannot listen for legacy SSE test"); }
    void incomingConnection(qintptr descriptor) override {
        QTcpSocket *socket;
        if (certificate.isNull()) socket = new QTcpSocket(this);
        else {
            auto ssl = new QSslSocket(this); ssl->setLocalCertificate(certificate); ssl->setPrivateKey(key); socket = ssl;
        }
        if (!socket->setSocketDescriptor(descriptor)) { delete socket; qFatal("Invalid test socket descriptor"); }
        if (auto ssl = qobject_cast<QSslSocket *>(socket)) ssl->startServerEncryption();
        auto bytes = std::make_shared<QByteArray>();
        connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
        connect(socket,&QIODevice::readyRead,socket,[this,socket,bytes] {
            bytes->append(socket->readAll());
            if (bytes->size() > 2*1024*1024) { socket->abort(); return; }
            const auto end = bytes->indexOf("\r\n\r\n"); if (end < 0) return;
            const auto lines = bytes->first(end).split('\n'); const auto start = lines[0].trimmed().split(' ');
            Request request; request.verb = start.value(0); request.path = start.value(1); request.socket = socket;
            for (const auto &line : lines.mid(1)) {
                const auto colon = line.indexOf(':'); if (colon >= 0) request.headers.insert(line.first(colon).trimmed().toLower(),line.sliced(colon+1).trimmed());
            }
            const auto length = request.headers.value("content-length").toLongLong();
            if (length < 0 || length > 1024*1024) { socket->abort(); return; }
            if (bytes->size() < end+4+length) return;
            request.body = QJsonDocument::fromJson(bytes->sliced(end+4,length)).object(); bytes->remove(0,end+4+length);
            requests.append(request); if (handler) handler(request); else ordinary(request);
        });
    }
    QUrl url() const { return QUrl(QStringLiteral("%1://127.0.0.1:%2%3").arg(certificate.isNull() ? QStringLiteral("http") : QStringLiteral("https")).arg(serverPort()).arg(getPath)); }
    HttpOptions options() const { HttpOptions value; value.endpoint = url(); value.allowLoopbackHttp = true; value.mode = HttpOptions::LegacySse; return value; }
    static void write(QTcpSocket *socket, const QByteArray &bytes) {
        if (socket && socket->state() == QAbstractSocket::ConnectedState && socket->write(bytes) < 0) socket->abort();
    }
    static void respond(const Request &request, int status = 202, QByteArray body = "Accepted", QByteArray extra = {}) {
        if (!request.socket) return;
        write(request.socket,"HTTP/1.1 "+QByteArray::number(status)+" Fixture\r\nConnection: close\r\nContent-Type: text/plain\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n"+extra+"\r\n"+body);
        request.socket->disconnectFromHost();
    }
    void start(const Request &request) {
        stream = request.socket;
        write(stream,"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nSet-Cookie: private=value\r\nConnection: keep-alive\r\n\r\n: priming\n\n");
    }
    void endpoint(QByteArray value = "/api/messages/?session_id=private-session") { write(stream,"event: endpoint\ndata: "+value+"\n\n"); }
    void result(const Request &request, QJsonObject value) { write(stream,"event: message\ndata: "+json(resultEnvelope(request.id(),value))+"\n\n"); }
    void ordinary(const Request &request) {
        if (request.verb == "GET") { start(request); endpoint(); return; }
        respond(request);
        const auto method = request.method();
        if (method == QLatin1String("initialize")) result(request,fixture("legacy-initialize"));
        else if (method == QLatin1String("tools/list")) result(request,fixture("legacy-tools"));
        else if (method == QLatin1String("tools/call")) result(request,fixture("legacy-call"));
        else if (method == QLatin1String("resources/read")) result(request,fixture("legacy-resource"));
    }
    qsizetype count(const QString &method) const { qsizetype count = 0; for (const auto &request : requests) if (request.method() == method) ++count; return count; }
};
Error observed(const QSignalSpy &spy) { return spy.isEmpty() ? Error{} : qvariant_cast<Error>(spy.last()[0]); }
bool activeTimers(QObject &owner) {
    for (auto timer : owner.findChildren<QTimer *>(QString(),Qt::FindDirectChildrenOnly)) if (timer->isActive()) return true;
    return false;
}
}
class LegacySseTest : public QObject {
    Q_OBJECT
    QTemporaryDir tls;
    QByteArray read(QString file) { QFile f(tls.filePath(file)); if (!f.open(QIODevice::ReadOnly)) return {}; return f.readAll(); }
    void secure(Server &server, bool mismatch = false) { server.certificate = QSslCertificate(read(mismatch ? QStringLiteral("mismatch.pem") : QStringLiteral("server.pem"))); server.key = QSslKey(read(QStringLiteral("server.key")),QSsl::Rsa); }
    void trust() { auto ssl = QSslConfiguration::defaultConfiguration(); ssl.addCaCertificates(QSslCertificate::fromData(read(QStringLiteral("ca.pem")))); QSslConfiguration::setDefaultConfiguration(ssl); }
private slots:
    void initTestCase()
    {
        QVERIFY(tls.isValid());
        QVERIFY(createMcpTlsFixture(tls.path()));
    }
    void lifecycle_data() {
        QTest::addColumn<int>("mode"); QTest::newRow("relative") << 0; QTest::newRow("absolute") << 1; QTest::newRow("delayed-endpoint") << 2; QTest::newRow("reply-before-post-ack") << 3;
    }
    void lifecycle() {
        QFETCH(int,mode); Server server;
        server.handler = [&](const Server::Request &request) {
            if (request.verb == "GET") {
                server.start(request);
                if (mode == 1) { auto url = server.url(); url.setPath(QStringLiteral("/api/messages/")); url.setQuery(QStringLiteral("session_id=private-session")); server.endpoint(url.toEncoded()); }
                else if (mode == 2) QTimer::singleShot(500,&server,[&] { server.endpoint(); });
                else server.endpoint("messages/?session_id=private-session");
            } else if (mode == 3 && request.method() == QLatin1String("tools/call")) {
                server.result(request,fixture("legacy-call")); QTimer::singleShot(500,&server,[request] { Server::respond(request); });
            } else server.ordinary(request);
        };
        McpClient client(std::make_unique<HttpTransport>(server.options())); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        QCOMPARE(client.serverInfo().version,Version::V20251125); QCOMPARE(server.count(QStringLiteral("server/discover")),0);
        Reply reply; int count = 0;
        auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply value) { reply = value; ++count; });
        QTRY_COMPARE(count,1); QVERIFY2(reply.ok(),qPrintable(reply.error.message));
        auto resource = client.readResource(QStringLiteral("a2ui://fixture/layout"),[&](Reply value) { reply = value; ++count; });
        QTRY_COMPARE(count,2); QVERIFY(reply.ok()); QList<ResourceContent> contents; QVERIFY(!McpClient::decodeResources(reply,Version::V20251125,contents)); QVERIFY(!contents.isEmpty());
        QCOMPARE(server.count(QStringLiteral("initialize")),1); QCOMPARE(server.count(QStringLiteral("notifications/initialized")),1);
        for (const auto &request : server.requests) {
            QVERIFY(!request.headers.contains("cookie")); QVERIFY(!request.headers.contains("origin")); QVERIFY(!request.headers.contains("last-event-id")); QVERIFY(!request.headers.contains("mcp-session-id"));
            if (request.verb == "POST") { QVERIFY(request.path.startsWith("/api/messages/?")); QVERIFY(!request.headers.contains("mcp-method")); }
        }
        client.close(); QCOMPARE(client.pendingRequests(),0);
    }
    void endpointRejected_data() {
        QTest::addColumn<QByteArray>("endpoint");
        QTest::newRow("cross-port") << QByteArray("https://127.0.0.1:1/api/messages/?session_id=private-session");
        QTest::newRow("cross-host") << QByteArray("https://other.test/api/messages/?session_id=private-session");
        QTest::newRow("cross-scheme") << QByteArray("http://127.0.0.1/api/messages/?session_id=private-session");
        QTest::newRow("credentials") << QByteArray("https://user:pass@127.0.0.1/api/messages/?session_id=private-session");
        QTest::newRow("fragment") << QByteArray("messages/?session_id=private-session#part");
        QTest::newRow("empty-fragment") << QByteArray("messages/?session_id=private-session#");
        QTest::newRow("oversized-query") << QByteArray("messages/?session_id=")+QByteArray(4096,'x');
        QTest::newRow("outside-prefix") << QByteArray("/other/messages/?session_id=private-session");
        QTest::newRow("encoded-traversal") << QByteArray("/api/%2e%2e/messages/?session_id=private-session");
        QTest::newRow("encoded-backslash") << QByteArray("messages%5cother?session_id=private-session");
        QTest::newRow("query-control") << QByteArray("messages/?session_id=private%0d%0asession");
        QTest::newRow("bad-percent") << QByteArray("messages/?session_id=%zz");
        QTest::newRow("empty") << QByteArray{};
    }
    void endpointRejected() {
        QFETCH(QByteArray,endpoint); const auto original = QSslConfiguration::defaultConfiguration(); const auto restore = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(original); }); trust(); Server server; secure(server);
        server.handler = [&](const Server::Request &request) { if (request.verb == "GET") { QCOMPARE(request.headers.value("authorization"),QByteArray("Bearer abc.xyz")); server.start(request); server.endpoint(endpoint); } else QFAIL("Invalid endpoint received a POST"); };
        auto options = server.options(); int credentials = 0; options.bearerToken = [&](const QUrl &) { ++credentials; return QByteArray("abc.xyz"); };
        McpClient client(std::make_unique<HttpTransport>(options)); QSignalSpy errors(&client,&McpClient::errorOccurred); client.open(); QTRY_COMPARE_WITH_TIMEOUT(client.state(),McpClient::Failed,1000);
        QCOMPARE(errors.size(),1); QCOMPARE(observed(errors).code,Error::InvalidMessage); QVERIFY(!observed(errors).message.contains(QStringLiteral("private"))); QCOMPARE(credentials,1); QCOMPARE(server.requests.size(),1);
    }
    void authenticatedEndpoints_data() {
        QTest::addColumn<bool>("foreign"); QTest::newRow("bearer-get-and-post") << false; QTest::newRow("foreign-endpoint") << true;
    }
    void authenticatedEndpoints() {
        QFETCH(bool,foreign); const auto original = QSslConfiguration::defaultConfiguration(); const auto restore = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(original); }); trust();
        Server server,other; secure(server); secure(other);
        server.handler = [&](const Server::Request &request) {
            if (request.headers.value("authorization") != "Bearer abc.xyz") { Server::respond(request,401); return; }
            if (foreign && request.verb == "GET") { server.start(request); auto endpoint = other.url(); endpoint.setPath(QStringLiteral("/api/messages/")); server.endpoint(endpoint.toEncoded()); }
            else server.ordinary(request);
        };
        auto options = server.options(); int credentials = 0;
        options.bearerToken = [&](const QUrl &requestedOrigin) { ++credentials; if (requestedOrigin.host() != QLatin1String("127.0.0.1") || requestedOrigin.port() != server.serverPort() || !requestedOrigin.path().isEmpty() || requestedOrigin.hasQuery()) qFatal("Wrong credential origin"); return QByteArray("abc.xyz"); };
        McpClient client(std::make_unique<HttpTransport>(options)); QSignalSpy errors(&client,&McpClient::errorOccurred); client.open();
        if (foreign) {
            QTRY_COMPARE(client.state(),McpClient::Failed); QCOMPARE(observed(errors).code,Error::InvalidMessage);
            QTest::qWait(500); QCOMPARE(server.requests.size(),1); QCOMPARE(credentials,1); QCOMPARE(other.requests.size(),0);
        } else {
            QTRY_COMPARE(client.state(),McpClient::Ready); bool done = false;
            auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { QVERIFY(reply.ok()); done = true; });
            QTRY_VERIFY(done); QVERIFY(credentials >= 4); QCOMPARE(server.count(QStringLiteral("tools/call")),1); client.close();
        }
    }
    void openingDeadline_data() {
        QTest::addColumn<int>("mode"); QTest::newRow("no-headers") << 0; QTest::newRow("missing-endpoint") << 1; QTest::newRow("late-endpoint") << 2; QTest::newRow("message-first") << 3;
    }
    void openingDeadline() {
        QFETCH(int,mode); Server server;
        server.handler = [&](const Server::Request &request) {
            if (mode == 0) return;
            server.start(request);
            if (mode == 2) QTimer::singleShot(750,&server,[&] { server.endpoint(); });
            if (mode == 3) Server::write(server.stream,"event: message\ndata: {}\n\n");
        };
        auto options = server.options(); options.headerTimeoutMs = mode == 0 ? 500 : 5000; options.limits.openTimeoutMs = 500;
        McpClient client(std::make_unique<HttpTransport>(options)); QSignalSpy errors(&client,&McpClient::errorOccurred); client.open(); QTRY_COMPARE(client.state(),McpClient::Failed);
        QCOMPARE(observed(errors).code,mode == 3 ? Error::InvalidMessage : Error::Timeout); QCOMPARE(server.requests.size(),1);
    }
    void postAcceptanceIsNotCompletion_data() {
        QTest::addColumn<int>("deadline"); QTest::newRow("client-total") << 0; QTest::newRow("transport-total") << 1;
    }
    void postAcceptanceIsNotCompletion() {
        QFETCH(int,deadline);
        Server server; Server::Request pending;
        server.handler = [&](const Server::Request &request) { if (request.method() == QLatin1String("tools/call")) { pending = request; Server::respond(request); } else server.ordinary(request); };
        ClientOptions options; options.limits.callTimeoutMs = deadline == 0 ? 500 : 5000;
        auto http = server.options();
        if (deadline == 1) http.limits.callTimeoutMs = 1000;
        if (deadline == 2) http.limits.idleTimeoutMs = 500;
        McpClient client(std::make_unique<HttpTransport>(http),options); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int callbacks = 0; Reply result; auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { result = reply; ++callbacks; });
        QTRY_COMPARE(server.count(QStringLiteral("tools/call")),1); QCOMPARE(callbacks,0);
        QTRY_COMPARE(callbacks,1); QCOMPARE(result.error.code,Error::Timeout); QCOMPARE(client.state(),McpClient::Ready);
        QCOMPARE(result.error.message,deadline == 0 ? QStringLiteral("MCP request timed out") : QStringLiteral("MCP HTTP request timed out"));
        QTRY_COMPARE(server.count(QStringLiteral("notifications/cancelled")),1);
        server.result(pending,fixture("legacy-call"));
        bool done = false; auto resource = client.readResource(QStringLiteral("a2ui://fixture/layout"),[&](Reply reply) { QVERIFY(reply.ok()); done = true; }); QTRY_VERIFY(done);
        QCOMPARE(client.state(),McpClient::Ready); QCOMPARE(callbacks,1); client.close();
    }
    void callDeadlines_data()
    {
        QTest::addColumn<QString>("behavior");
        for (const auto name : {"quiet", "never", "partial", "progress", "foreign-progress", "absolute-progress"}) {
            QTest::newRow(name) << QString::fromUtf8(name);
        }
    }
    void callDeadlines()
    {
        QFETCH(QString,behavior); Server server;
        server.handler = [&](const Server::Request &request) {
            if (request.method() != QLatin1String("tools/call")) { server.ordinary(request); return; }
            QVERIFY(progressToken(request.body).isString()); Server::respond(request);
            if (behavior == QLatin1String("never")) return;
            if (behavior == QLatin1String("partial")) { Server::write(server.stream,"event: message\ndata: {"); return; }
            auto final = [&,request] { server.result(request,fixture("legacy-call")); };
            if (behavior == QLatin1String("quiet")) { QTimer::singleShot(1000,&server,final); return; }
            const auto notify = [&](QJsonValue token, int value) { Server::write(server.stream,"data: "+json(progressEnvelope(token,value))+"\n\n"); };
            notify(progressToken(request.body),0);
            auto timer = new QTimer(&server); auto value = std::make_shared<int>(0);
            connect(timer,&QTimer::timeout,&server,[request,notify,value,behavior] { notify(behavior == QLatin1String("foreign-progress") ? QJsonValue(QStringLiteral("other-request")) : progressToken(request.body),++*value); });
            timer->start(120); QTimer::singleShot(behavior == QLatin1String("absolute-progress") ? 4000 : 1000,&server,final);
        };
        auto options = server.options(); options.limits.idleTimeoutMs = 300; options.limits.callTimeoutMs = 3000;
        ClientOptions config; config.limits = options.limits;
        McpClient client(std::make_unique<HttpTransport>(options),config); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        Reply result; int count = 0; QElapsedTimer elapsed; elapsed.start();
        auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { result = reply; ++count; });
        QTRY_COMPARE_WITH_TIMEOUT(count,1,6000);
        const bool success = behavior == QLatin1String("quiet") || behavior == QLatin1String("progress");
        QCOMPARE(result.error.code,success ? Error::None : Error::Timeout);
        if (success) QVERIFY(elapsed.elapsed() >= 900);
        else if (behavior == QLatin1String("partial") || behavior == QLatin1String("foreign-progress")) QVERIFY(elapsed.elapsed() < 2500);
        else QVERIFY(elapsed.elapsed() >= 2800 && elapsed.elapsed() < 5000);
        if (behavior == QLatin1String("partial")) QCOMPARE(result.error.message,QStringLiteral("MCP HTTP stream stalled"));
        client.close(); QCOMPARE(client.pendingRequests(),0); QCOMPARE(count,1);
    }
    void quietStreamHasNoIdleDeadline() {
        Server server; auto options = server.options(); options.limits.idleTimeoutMs = 500;
        auto transport = std::make_unique<HttpTransport>(options); auto wire = transport.get();
        McpClient client(std::move(transport)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        QTRY_VERIFY(!activeTimers(*wire)); QVERIFY(!activeTimers(client)); QTest::qWait(650);
        QCOMPARE(client.state(),McpClient::Ready); QVERIFY(!activeTimers(*wire)); QVERIFY(!activeTimers(client)); client.close();
    }
    void cancellationDropsLateReply() {
        Server server; Server::Request pending;
        server.handler = [&](const Server::Request &request) { if (request.method() == QLatin1String("tools/call")) { pending = request; Server::respond(request); } else server.ordinary(request); };
        McpClient client(std::make_unique<HttpTransport>(server.options())); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int callbacks = 0; auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { QCOMPARE(reply.error.code,Error::Cancelled); ++callbacks; });
        QTRY_COMPARE(server.count(QStringLiteral("tools/call")),1); call.cancel(); QTRY_COMPARE(server.count(QStringLiteral("notifications/cancelled")),1);
        server.result(pending,fixture("legacy-call")); bool done = false;
        auto resource = client.readResource(QStringLiteral("a2ui://fixture/layout"),[&](Reply reply) { QVERIFY(reply.ok()); done = true; }); QTRY_VERIFY(done);
        QCOMPARE(callbacks,1); QCOMPARE(client.pendingRequests(),0); QCOMPARE(client.state(),McpClient::Ready); client.close();
    }
    void streamDrop_data() { QTest::addColumn<bool>("partial"); QTest::newRow("clean") << false; QTest::newRow("partial") << true; }
    void streamDrop() {
        QFETCH(bool,partial); Server server;
        server.handler = [&](const Server::Request &request) { if (request.method() == QLatin1String("tools/call")) { Server::respond(request); if (partial) Server::write(server.stream,"event: message\ndata: {\"jsonrpc\":"); server.stream->disconnectFromHost(); } else server.ordinary(request); };
        McpClient client(std::make_unique<HttpTransport>(server.options())); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready); QSignalSpy errors(&client,&McpClient::errorOccurred);
        int callbacks = 0; auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { QCOMPARE(reply.error.code,Error::Interrupted); ++callbacks; });
        QTRY_COMPARE(client.state(),McpClient::Failed); QCOMPARE(observed(errors).code,Error::Interrupted); QCOMPARE(callbacks,1); QCOMPARE(client.pendingRequests(),0);
        qsizetype gets = 0; for (const auto &request : server.requests) if (request.verb == "GET") ++gets; QCOMPARE(gets,1);
    }
    void versionsAndConfiguredUrls_data() {
        QTest::addColumn<int>("mode"); QTest::newRow("modern-version") << 0; QTest::newRow("configured-query") << 1; QTest::newRow("configured-fragment") << 2; QTest::newRow("loopback-opt-in") << 3; QTest::newRow("loopback-bearer") << 4;
    }
    void versionsAndConfiguredUrls() {
        QFETCH(int,mode); Server server; auto options = server.options(); ClientOptions clientOptions;
        if (mode == 0) clientOptions.version = Version::V20260728;
        if (mode == 1) options.endpoint.setQuery(QStringLiteral("private=session"));
        if (mode == 2) options.endpoint.setFragment(QStringLiteral("fragment"));
        if (mode == 3) options.allowLoopbackHttp = false;
        int credentials = 0; if (mode == 4) options.bearerToken = [&](const QUrl &) { ++credentials; return QByteArray("abc.xyz"); };
        McpClient client(std::make_unique<HttpTransport>(options),clientOptions); QSignalSpy errors(&client,&McpClient::errorOccurred); client.open(); QTRY_COMPARE(client.state(),McpClient::Failed);
        QCOMPARE(observed(errors).code,mode == 0 ? Error::UnsupportedVersion : Error::InvalidOptions); QCOMPARE(server.requests.size(),0); QCOMPARE(credentials,0);
    }
    void tlsAndCredentials_data() {
        QTest::addColumn<int>("mode"); const char *names[]{"trusted","untrusted","hostname","get-401","post-401","get-redirect","post-redirect","invalid-token","provider-close","provider-delete","provider-throws","identity-change","anonymous-empty"};
        for (int i=0;i<13;++i) QTest::newRow(names[i]) << i;
    }
    void tlsAndCredentials() {
        QFETCH(int,mode); const auto original = QSslConfiguration::defaultConfiguration(); const auto restore = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(original); }); if (mode != 1) trust();
        Server server; secure(server,mode == 2); bool validated = false,changed = false;
        server.handler = [&](const Server::Request &request) {
            if (request.verb == "GET") {
                QCOMPARE(request.headers.value("authorization"),mode == 12 ? QByteArray{} : QByteArray("Bearer abc.xyz"));
                if (mode == 3) { Server::respond(request,401); return; }
                if (mode == 5) { Server::respond(request,302,{},"Location: /api/elsewhere\r\n"); return; }
                server.start(request); validated = true; server.endpoint(); return;
            }
            QCOMPARE(request.headers.value("authorization"),mode == 12 ? QByteArray{} : QByteArray("Bearer abc.xyz"));
            if (mode == 4) Server::respond(request,401);
            else if (mode == 6) Server::respond(request,302,{},"Location: /api/elsewhere\r\n");
            else server.ordinary(request);
        };
        auto options = server.options(); int credentials = 0; std::unique_ptr<McpClient> client;
        options.bearerToken = [&](const QUrl &requestedOrigin) -> QByteArray {
            ++credentials; if (!requestedOrigin.path().isEmpty() || requestedOrigin.hasQuery()) qFatal("Credential provider received a non-origin URL");
            if (credentials > 1 && !validated) qFatal("POST credential lookup preceded endpoint validation");
            if (mode == 7) return "bad\r\nvalue";
            if (mode == 8) client->close();
            if (mode == 9) client.reset();
            if (mode == 10) throw 1;
            if (mode == 12) return {};
            return changed ? QByteArray("changed") : QByteArray("abc.xyz");
        };
        client = std::make_unique<McpClient>(std::make_unique<HttpTransport>(options)); QSignalSpy errors(client.get(),&McpClient::errorOccurred); client->open();
        if (mode == 8) { QTRY_COMPARE(client->state(),McpClient::Closed); QCOMPARE(credentials,1); QCOMPARE(server.requests.size(),0); return; }
        if (mode == 9) { QTRY_VERIFY(!client); QCOMPARE(credentials,1); QCOMPARE(server.requests.size(),0); return; }
        if ((mode >= 1 && mode <= 7) || mode == 10) {
            QTRY_COMPARE(client->state(),McpClient::Failed); QCOMPARE(errors.size(),1);
            const auto expected = mode == 1 || mode == 2 ? Error::NetworkError : mode == 5 || mode == 6 ? Error::HttpError : Error::AuthenticationError;
            QCOMPARE(observed(errors).code,expected);
            if (mode == 1 || mode == 2) QCOMPARE(observed(errors).message,QStringLiteral("MCP TLS verification failed"));
            if (mode == 1 || mode == 2 || mode == 3 || mode == 5) QCOMPARE(credentials,1);
            return;
        }
        QTRY_COMPARE(client->state(),McpClient::Ready);
        if (mode == 11) {
            changed = true; int callbacks = 0; auto call = client->callTool(QStringLiteral("echo"),{{QStringLiteral("value"),QStringLiteral("hello")}},[&](Reply reply) { QCOMPARE(reply.error.code,Error::AuthenticationError); ++callbacks; });
            QTRY_COMPARE(callbacks,1); QCOMPARE(client->state(),McpClient::Failed); QCOMPARE(observed(errors).code,Error::AuthenticationError);
        }
        client->close();
    }
    void repeatedEndpointIsFatal() {
        Server server; McpClient client(std::make_unique<HttpTransport>(server.options())); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready); QSignalSpy errors(&client,&McpClient::errorOccurred);
        server.endpoint("messages/?session_id=changed-private"); QTRY_COMPARE(client.state(),McpClient::Failed);
        QCOMPARE(observed(errors).code,Error::InvalidMessage); QVERIFY(!observed(errors).message.contains(QStringLiteral("private"))); QCOMPARE(server.count(QStringLiteral("initialize")),1);
    }
    void badPostAcceptance_data() { QTest::addColumn<int>("status"); QTest::newRow("json-200") << 200; QTest::newRow("expired-404") << 404; }
    void badPostAcceptance() {
        QFETCH(int,status); Server server;
        server.handler = [&](const Server::Request &request) { if (request.verb == "GET") server.ordinary(request); else Server::respond(request,status,"{}"); };
        McpClient client(std::make_unique<HttpTransport>(server.options())); QSignalSpy errors(&client,&McpClient::errorOccurred); client.open(); QTRY_COMPARE(client.state(),McpClient::Failed);
        QCOMPARE(observed(errors).code,status == 200 ? Error::InvalidMessage : Error::HttpError);
    }
    void explicitProxy_data() { QTest::addColumn<bool>("authenticate"); QTest::newRow("forward") << false; QTest::newRow("auth-refused") << true; }
    void explicitProxy() {
        QFETCH(bool,authenticate); Server proxy;
        proxy.handler = [&](const Server::Request &request) {
            if (authenticate) Server::respond(request,407,{},"Proxy-Authenticate: Basic realm=fixture\r\n");
            else proxy.ordinary(request);
        };
        auto options = proxy.options(); options.endpoint = QUrl(QStringLiteral("http://127.0.0.1:1/api/sse"));
        options.httpProxy = HttpProxy{QStringLiteral("127.0.0.1"),proxy.serverPort()};
        McpClient client(std::make_unique<HttpTransport>(options)); QSignalSpy errors(&client,&McpClient::errorOccurred); client.open();
        if (authenticate) { QTRY_COMPARE(client.state(),McpClient::Failed); QCOMPARE(observed(errors).code,Error::AuthenticationError); QCOMPARE(proxy.requests.size(),1); }
        else { QTRY_COMPARE(client.state(),McpClient::Ready); QVERIFY(proxy.requests.first().path.startsWith("http://127.0.0.1:1/")); client.close(); }
    }
    void streamFraming_data() {
        QTest::addColumn<int>("mode"); QTest::newRow("utf8") << 0; QTest::newRow("line-limit") << 1; QTest::newRow("json") << 2;
    }
    void streamFraming() {
        QFETCH(int,mode); Server server;
        server.handler = [&](const Server::Request &request) {
            server.start(request);
            if (mode == 0) Server::write(server.stream,QByteArray("event: endpoint\ndata: ")+QByteArray(1,char(0xff))+"\n\n");
            if (mode == 1) Server::write(server.stream,QByteArray(512,'x')+"\n");
            if (mode == 2) { server.endpoint(); Server::write(server.stream,"event: message\ndata: invalid-json\n\n"); }
        };
        auto options = server.options(); if (mode == 1) options.limits.frameBytes = 256;
        McpClient client(std::make_unique<HttpTransport>(options)); QSignalSpy errors(&client,&McpClient::errorOccurred); client.open(); QTRY_COMPARE(client.state(),McpClient::Failed);
        QCOMPARE(observed(errors).code,mode == 1 ? Error::LimitExceeded : Error::InvalidMessage);
    }

};
QTEST_GUILESS_MAIN(LegacySseTest)
#include "tst_legacy_sse.moc"
