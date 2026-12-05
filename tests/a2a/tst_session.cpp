// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <a2a/a2asession.h>
#include <a2a/codec.h>
#include <core/processing/messageprocessor.h>
#include <core/resolution/noderesolver.h>
#include <QTcpServer>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QTimer>
#include <QEventLoop>
#include <QProcess>
#include <QTemporaryDir>
#include <QFile>
#include <QSslSocket>
#include <QSslKey>
#include <QSslConfiguration>
#include "../unit/rpc_clock.h"
#include <QtTest>

using namespace a2ui;
using namespace a2ui::a2a;
namespace {
bool modernWire = false;
QString wireState(QString state)
{
    if (!modernWire) return state;
    state.replace(QLatin1Char('-'), QLatin1Char('_'));
    return QStringLiteral("TASK_STATE_") + state.toUpper();
}
QByteArray json(QJsonObject value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
QJsonObject object(const char *bytes) { return QJsonDocument::fromJson(bytes).object(); }
QJsonObject message(QJsonArray parts, QString id = QStringLiteral("m"))
{
    return {{QStringLiteral("kind"), QStringLiteral("message")}, {QStringLiteral("role"), QStringLiteral("agent")},
        {QStringLiteral("messageId"), id}, {QStringLiteral("parts"), parts}};
}
QJsonArray promptParts(QString surface)
{
    auto create = object(R"({"version":"1.0","createSurface":{"catalogId":"basic"}})");
    auto body = create.value(QStringLiteral("createSurface")).toObject(); body.insert(QStringLiteral("surfaceId"), surface);
    create.insert(QStringLiteral("createSurface"), body);
    auto update = object(R"({"version":"1.0","updateComponents":{"components":[{"id":"root","component":"Button","child":"label","action":{"event":{"name":"submit"}}},{"id":"label","component":"Text","text":"Submit"}]}})");
    body = update.value(QStringLiteral("updateComponents")).toObject(); body.insert(QStringLiteral("surfaceId"), surface);
    update.insert(QStringLiteral("updateComponents"), body);
    return {dataPart(create), dataPart(update)};
}
class Server : public QTcpServer {
public:
    struct Request { QByteArray method, path, headers, body; QPointer<QTcpSocket> socket; QByteArray wireBody; };
    QSslCertificate certificate;
    QSslKey key;
    void incomingConnection(qintptr descriptor) override {
        if (certificate.isNull()) { QTcpServer::incomingConnection(descriptor); return; }
        auto *socket = new QSslSocket(this);
        socket->setLocalCertificate(certificate); socket->setPrivateKey(key);
        socket->setSocketDescriptor(descriptor); addPendingConnection(socket); socket->startServerEncryption();
    }
    int connections = 0, requestsWithBytes = 0;
    std::function<bool(QTcpSocket *, QByteArrayView)> early;
    QList<Request> requests;
    std::function<void(const Request &)> handler;
    Server()
    {
        if (!listen(QHostAddress::LocalHost)) qFatal("Cannot listen");
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto *socket = nextPendingConnection(); ++connections;
                auto bytes = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, bytes] {
                    const auto chunk = socket->readAll();
                    if (bytes->isEmpty() && !chunk.isEmpty()) ++requestsWithBytes;
                    bytes->append(chunk);
                    if (early && early(socket, *bytes)) { disconnect(socket, &QTcpSocket::readyRead, this, nullptr); return; }
                    const auto end = bytes->indexOf("\r\n\r\n");
                    if (end < 0) return;
                    const auto headers = bytes->first(end);
                    qsizetype length = 0;
                    for (auto line : headers.split('\n'))
                        if (line.toLower().startsWith("content-length:")) length = line.sliced(15).trimmed().toLongLong();
                    if (bytes->size() < end + 4 + length) return;
                    const auto first = headers.first(headers.indexOf('\r')).split(' ');
                    Request request{first.value(0), first.value(1), headers, bytes->sliced(end + 4, length), socket, {}};
                    disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
                    request.wireBody = request.body;
                    if (modernWire && request.method == "POST") {
                        auto body = QJsonDocument::fromJson(request.body).object();
                        const auto method = body.value(QStringLiteral("method")).toString();
                        const QMap<QString, QString> methods{{QStringLiteral("SendStreamingMessage"), QStringLiteral("message/stream")},
                            {QStringLiteral("GetTask"), QStringLiteral("tasks/get")}, {QStringLiteral("CancelTask"), QStringLiteral("tasks/cancel")}};
                        QVERIFY(methods.contains(method));
                        QVERIFY(request.headers.toLower().contains("a2a-version: 1.0"));
                        body.insert(QStringLiteral("method"), methods.value(method));
                        auto params = body.value(QStringLiteral("params")).toObject();
                        if (params.contains(QStringLiteral("message"))) {
                            auto msg = params.value(QStringLiteral("message")).toObject();
                            QCOMPARE(msg.value(QStringLiteral("role")), QJsonValue(QStringLiteral("ROLE_USER")));
                            QVERIFY(!msg.contains(QStringLiteral("kind")));
                            msg.insert(QStringLiteral("kind"), QStringLiteral("message")); msg.insert(QStringLiteral("role"), QStringLiteral("user"));
                            QJsonArray parts;
                            for (const auto &entry : msg.value(QStringLiteral("parts")).toArray()) {
                                auto part = entry.toObject(); QVERIFY(!part.contains(QStringLiteral("kind")));
                                part.insert(QStringLiteral("kind"), part.contains(QStringLiteral("data")) ? QStringLiteral("data") : QStringLiteral("text"));
                                if (part.contains(QStringLiteral("data"))) QCOMPARE(part.value(QStringLiteral("mediaType")), QJsonValue(QStringLiteral("application/a2ui+json")));
                                part.remove(QStringLiteral("mediaType")); parts.append(part);
                            }
                            msg.insert(QStringLiteral("parts"), parts); params.insert(QStringLiteral("message"), msg);
                        }
                        params.remove(QStringLiteral("tenant")); body.insert(QStringLiteral("params"), params); request.body = json(body);
                    }
                    requests.append(request);
                    if (request.method == "GET" && request.path == "/.well-known/agent-card.json") {
                        auto card = object("{\"protocolVersion\":\"0.3.0\",\"preferredTransport\":\"JSONRPC\",\"capabilities\":{\"streaming\":true,\"extensions\":[{\"uri\":\"https://a2ui.org/a2a-extension/a2ui/v1.0\"}]}}");
                        card.insert(QStringLiteral("url"), url(QStringLiteral("/rpc")).toString());
                        if (handler) handler(request); else respond(request, json(card));
                    } else if (handler) handler(request);
                });
            }
        });
    }
    QUrl url(QString path = QStringLiteral("/.well-known/agent-card.json")) const
    { return QUrl(QStringLiteral("%1://127.0.0.1:%2%3").arg(certificate.isNull() ? QStringLiteral("http") : QStringLiteral("https")).arg(serverPort()).arg(path)); }
    Options options() const { Options o; o.cardUrl = url(); o.allowLoopbackHttp = true; return o; }
    void card(const Request &r, bool ui = true, QString endpoint = {})
    {
        auto value = object(R"({"protocolVersion":"0.3.0","capabilities":{"streaming":true}})");
        value.insert(QStringLiteral("url"), endpoint.isEmpty() ? url(QStringLiteral("/rpc")).toString() : endpoint);
        if (ui) value.insert(QStringLiteral("capabilities"), object("{\"streaming\":true,\"extensions\":[{\"uri\":\"https://a2ui.org/a2a-extension/a2ui/v1.0\"}]}"));
        respond(r, json(value));
    }
    static void respond(const Request &r, QByteArray body, QByteArray mime = "application/json", int code = 200)
    {
        if (!r.socket) return;
        if (modernWire && r.method == "GET" && mime == "application/json") {
            auto card = QJsonDocument::fromJson(body).object();
            if (card.contains(QStringLiteral("protocolVersion"))) {
                card.insert(QStringLiteral("supportedInterfaces"), QJsonArray{QJsonObject{
                    {QStringLiteral("protocolVersion"), QStringLiteral("1.0")}, {QStringLiteral("protocolBinding"), QStringLiteral("JSONRPC")},
                    {QStringLiteral("url"), card.take(QStringLiteral("url"))}}});
                card.remove(QStringLiteral("protocolVersion")); card.remove(QStringLiteral("preferredTransport")); body = json(card);
            }
        }
        r.socket->write("HTTP/1.1 " + QByteArray::number(code) + " Response\r\nContent-Type: " + mime
            + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        r.socket->disconnectFromHost();
    }
    static QJsonObject nativeMessage(QJsonObject msg, QJsonValue context)
    {
        msg.remove(QStringLiteral("kind"));
        msg.insert(QStringLiteral("role"), msg.value(QStringLiteral("role")) == QLatin1String("user") ? QStringLiteral("ROLE_USER") : QStringLiteral("ROLE_AGENT"));
        if (!msg.contains(QStringLiteral("contextId"))) msg.insert(QStringLiteral("contextId"), context);
        QJsonArray parts;
        for (const auto &entry : msg.value(QStringLiteral("parts")).toArray()) {
            auto part = entry.toObject(); part.remove(QStringLiteral("kind"));
            if (part.contains(QStringLiteral("data"))) part.insert(QStringLiteral("mediaType"), part.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("mimeType")));
            parts.append(part);
        }
        msg.insert(QStringLiteral("parts"), parts); return msg;
    }
    static QByteArray rpc(const Request &r, QJsonObject result)
    {
        const auto request = QJsonDocument::fromJson(r.body).object();
        if (modernWire) {
            const auto context = request.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("contextId"));
            auto kind = result.take(QStringLiteral("kind")).toString(); result.remove(QStringLiteral("final"));
            if (kind == QLatin1String("message")) result = nativeMessage(result, context);
            else {
                auto status = result.value(QStringLiteral("status")).toObject();
                if (!status.isEmpty()) {
                    status.insert(QStringLiteral("state"), wireState(status.value(QStringLiteral("state")).toString()));
                    if (status.contains(QStringLiteral("message"))) status.insert(QStringLiteral("message"), nativeMessage(status.value(QStringLiteral("message")).toObject(), result.value(QStringLiteral("contextId"))));
                    result.insert(QStringLiteral("status"), status);
                }
            }
            const auto method = request.value(QStringLiteral("method"));
            if (method == QLatin1String("message/stream")) {
                const bool first = r.socket && !r.socket->property("eventStarted").toBool();
                if (r.socket) r.socket->setProperty("eventStarted", true);
                // A native task stream begins with a snapshot. Preserve the same
                // status/message as the old fixture's first status event.
                if (first && kind == QLatin1String("status-update")) {
                    result.insert(QStringLiteral("id"), result.take(QStringLiteral("taskId"))); kind = QStringLiteral("task");
                }
                const auto key = kind == QLatin1String("status-update") ? QStringLiteral("statusUpdate")
                    : kind == QLatin1String("artifact-update") ? QStringLiteral("artifactUpdate") : kind;
                result = {{key, result}};
            }
        }
        return json({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), request.value(QStringLiteral("id"))}, {QStringLiteral("result"), result}});
    }
    static QByteArray event(const Request &r, QJsonObject result) { return "data: " + rpc(r, result) + "\n\n"; }
    static QJsonObject status(const Request &r, QString state, bool final = false, QJsonObject msg = {})
    {
        const auto context = QJsonDocument::fromJson(r.body).object().value(QStringLiteral("params")).toObject()
            .value(QStringLiteral("message")).toObject().value(QStringLiteral("contextId"));
        QJsonObject status{{QStringLiteral("state"), state}};
        if (!msg.isEmpty()) status.insert(QStringLiteral("message"), msg);
        return {{QStringLiteral("kind"), QStringLiteral("status-update")}, {QStringLiteral("contextId"), context},
            {QStringLiteral("taskId"), QStringLiteral("t")}, {QStringLiteral("final"), final}, {QStringLiteral("status"), status}};
    }
};
}
class SessionTest : public QObject {
    Q_OBJECT
    QTemporaryDir tlsDirectory;
private slots:
    void initTestCase_data()
    {
        QTest::addColumn<bool>("modern");
        QTest::newRow("a2a-0.3") << false;
        QTest::newRow("a2a-1.0") << true;
    }
    void init() { QFETCH_GLOBAL(bool, modern); modernWire = modern; }
    void initTestCase()
    {
        QVERIFY(tlsDirectory.isValid());
        const auto run = [&](QStringList args) {
            QProcess process; process.setWorkingDirectory(tlsDirectory.path()); process.start(QStringLiteral("openssl"), args);
            return process.waitForFinished(60000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
        };
        QVERIFY2(run({QStringLiteral("req"), QStringLiteral("-x509"), QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
            QStringLiteral("-nodes"), QStringLiteral("-keyout"), QStringLiteral("ca.key"), QStringLiteral("-out"), QStringLiteral("ca.pem"),
            QStringLiteral("-days"), QStringLiteral("1"), QStringLiteral("-subj"), QStringLiteral("/CN=Local Test CA")}), "openssl req: generate CA certificate");
        QVERIFY2(run({QStringLiteral("req"), QStringLiteral("-newkey"), QStringLiteral("rsa:2048"), QStringLiteral("-nodes"),
            QStringLiteral("-keyout"), QStringLiteral("server.key"), QStringLiteral("-out"), QStringLiteral("server.csr"),
            QStringLiteral("-subj"), QStringLiteral("/CN=localhost")}), "openssl req: generate server certificate request");
        QFile extensions(tlsDirectory.filePath(QStringLiteral("extensions"))); QVERIFY(extensions.open(QIODevice::WriteOnly));
        extensions.write("subjectAltName=DNS:localhost,IP:127.0.0.1\nextendedKeyUsage=serverAuth\n"); extensions.close();
        QVERIFY2(run({QStringLiteral("x509"), QStringLiteral("-req"), QStringLiteral("-in"), QStringLiteral("server.csr"),
            QStringLiteral("-CA"), QStringLiteral("ca.pem"), QStringLiteral("-CAkey"), QStringLiteral("ca.key"), QStringLiteral("-CAcreateserial"),
            QStringLiteral("-out"), QStringLiteral("server.pem"), QStringLiteral("-days"), QStringLiteral("1"),
            QStringLiteral("-extfile"), QStringLiteral("extensions")}), "openssl x509: sign server certificate");
    }
    void nullErrorId()
    {
        const auto reply = decodeReply(R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"secret"}})", u"request", false);
        QCOMPARE(reply.errorCode, std::optional<qint32>(-32700));
        QVERIFY_THROWS_EXCEPTION(CodecError, decodeReply(R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"secret"}})", u"request", true));
    }
    void progressive()
    {
        Server server;
        QPointer<QTcpSocket> stream;
        Server::Request active;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            active = r; stream = r.socket;
            stream->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
            stream->write(Server::event(r, Server::status(r, QStringLiteral("working"), false,
                message({textPart(QStringLiteral("hello")), dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic","sendDataModel":true}})"))}))));
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}); A2aSession session(p, server.options());
        QSignalSpy text(&session, &A2aSession::textReceived), done(&session, &A2aSession::turnFinished);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready);
        QVERIFY(!session.sendText(QStringLiteral("hi")).isEmpty());
        QTRY_COMPARE(text.size(), 1); QTRY_VERIFY(p.model().surface(u"s")); QCOMPARE(done.size(), 0);
        QVERIFY(stream); stream->write(Server::event(active, Server::status(active, QStringLiteral("completed"), true)));
        stream->disconnectFromHost(); QTRY_COMPARE(done.size(), 1);
        QCOMPARE(done[0][1].value<A2aSession::Outcome>(), A2aSession::Completed);
        QCOMPARE(text[0][1].toString(), QStringLiteral("hello"));
    }
    void plainAndFifo()
    {
        Server server;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r, false); return; }
            QVERIFY(!r.body.contains("a2uiRenderer"));
            Server::respond(r, Server::rpc(r, message({textPart(QStringLiteral("plain"))})));
        };
        MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished);
        QList<A2aSession::State> completionStates;
        connect(&session, &A2aSession::turnFinished, &server, [&](const QString &, A2aSession::Outcome) { completionStates.append(session.state()); });
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready);
        const auto first = session.sendText(QStringLiteral("first")); const auto second = session.sendText(QStringLiteral("second"));
        QVERIFY(!first.isEmpty()); QVERIFY(!second.isEmpty()); QTRY_COMPARE(done.size(), 2);
        QCOMPARE(done[0][0].toString(), first); QCOMPARE(done[1][0].toString(), second); QCOMPARE(server.requests.size(), 3);
        QCOMPARE(completionStates, (QList<A2aSession::State>{A2aSession::Streaming, A2aSession::Ready}));
    }
    void failures_data()
    {
        QTest::addColumn<int>("mode"); QTest::addColumn<A2aSession::Layer>("layer");
        QTest::newRow("http") << 0 << A2aSession::Http;
        QTest::newRow("rpc-null") << 1 << A2aSession::JsonRpc;
        QTest::newRow("malformed") << 2 << A2aSession::Binding;
        QTest::newRow("redirect") << 3 << A2aSession::Http;
        QTest::newRow("off-origin") << 4 << A2aSession::Binding;
        QTest::newRow("timeout") << 5 << A2aSession::Network;
        QTest::newRow("rpc-null-http400") << 6 << A2aSession::JsonRpc;
        QTest::newRow("result-http500") << 7 << A2aSession::Http;
    }
    void failures()
    {
        QFETCH(int, mode); QFETCH(A2aSession::Layer, layer);
        Server server; server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r, true, mode == 4 ? QStringLiteral("https://example.test/rpc") : QString{}); return; }
            if (mode == 0) Server::respond(r, "secret", "text/plain", 500);
            if (mode == 1) Server::respond(r, R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"secret"}})");
            if (mode == 2) Server::respond(r, "secret");
            if (mode == 6) Server::respond(r, R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"secret"}})", "application/json", 400);
            if (mode == 7) Server::respond(r, Server::rpc(r, message({textPart(QStringLiteral("secret"))})), "application/json", 500);
            if (mode == 3) { r.socket->write("HTTP/1.1 307 Temporary Redirect\r\nLocation: /target\r\nContent-Length: 0\r\n\r\n"); r.socket->disconnectFromHost(); }
        };
        MessageProcessor p; auto options = server.options(); options.headerTimeoutMs = 100;
        A2aSession session(p, options); QSignalSpy failures(&session, &A2aSession::failure), text(&session, &A2aSession::textReceived);
        session.open(); if (mode != 4) { QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("test")); }
        QTRY_COMPARE(failures.size(), 1); QCOMPARE(failures[0][1].value<A2aSession::Layer>(), layer);
        if (mode == 1 || mode == 6) QCOMPARE(failures[0][2].toInt(), -32700);
        QVERIFY(text.isEmpty());
        QVERIFY(!failures[0][3].toString().contains(QStringLiteral("secret"))); QCOMPARE(server.requests.size(), mode == 4 ? 1 : 2);
    }
    void tlsAndCredentials_data()
    {
        QTest::addColumn<bool>("trusted"); QTest::addColumn<int>("callbackMode");
        QTest::newRow("trusted") << true << 0; QTest::newRow("untrusted") << false << 0;
        QTest::newRow("credential-close") << true << 1;
        QTest::newRow("credential-reopen") << true << 2;
        QTest::newRow("credential-destroy") << true << 3;
        QTest::newRow("credential-change") << true << 4;
        QTest::newRow("credential-injection") << true << 5;
        QTest::newRow("credential-padding") << true << 6;
    }
    void tlsAndCredentials()
    {
        QFETCH(bool, trusted); QFETCH(int, callbackMode);
        const auto read = [&](QString name) { QFile f(tlsDirectory.filePath(name)); if (!f.open(QIODevice::ReadOnly)) return QByteArray{}; return f.readAll(); };
        const auto original = QSslConfiguration::defaultConfiguration();
        const auto restore = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(original); });
        if (trusted) {
            auto config = original; auto authorities = config.caCertificates(); authorities.append(QSslCertificate(read(QStringLiteral("ca.pem"))));
            config.setCaCertificates(authorities); QSslConfiguration::setDefaultConfiguration(config);
        }
        Server server; server.certificate = QSslCertificate(read(QStringLiteral("server.pem")));
        server.key = QSslKey(read(QStringLiteral("server.key")), QSsl::Rsa);
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { QVERIFY(!r.headers.contains("Authorization")); server.card(r); return; }
            QVERIFY(r.headers.toLower().contains("authorization: bearer abc.xyz"));
            QVERIFY(!r.headers.contains("Cookie:"));
            Server::respond(r, Server::rpc(r, message({textPart(QStringLiteral("secure"))})));
        };
        auto options = server.options(); int credentials = 0;
        MessageProcessor p; std::unique_ptr<A2aSession> session;
        options.bearerToken = [&](const QUrl &requestedOrigin) {
            ++credentials;
            if (!requestedOrigin.path().isEmpty()) qFatal("Credential origin includes a path");
            if (credentials == 1) {
                if (callbackMode == 1) session->close();
                if (callbackMode == 2) session->open();
                if (callbackMode == 3) session.reset();
            }
            if (callbackMode == 5) return QByteArray("abc\r\nsecret");
            if (callbackMode == 6) return QByteArray("=");
            return callbackMode == 4 && credentials > 1 ? QByteArray("different") : QByteArray("abc.xyz");
        };
        session = std::make_unique<A2aSession>(p, options);
        QSignalSpy failure(session.get(), &A2aSession::failure), done(session.get(), &A2aSession::turnFinished);
        session->open();
        if (!trusted) { QTRY_COMPARE(session->state(), A2aSession::Failed); QCOMPARE(credentials, 0); QCOMPARE(server.requests.size(), 0); return; }
        QTRY_COMPARE(session->state(), A2aSession::Ready); QCOMPARE(credentials, 0);
        session->sendText(QStringLiteral("hello"));
        if (callbackMode == 4) {
            QTRY_COMPARE(done.size(), 1); session->sendText(QStringLiteral("changed identity"));
            QTRY_COMPARE(failure.size(), 1); QCOMPARE(server.requests.size(), 2);
        } else if (callbackMode >= 5) {
            QTRY_COMPARE(failure.size(), 1); QCOMPARE(server.requests.size(), 1);
        } else if (callbackMode) {
            QTRY_COMPARE(credentials, 1);
            if (callbackMode == 3) QVERIFY(!session);
            else if (callbackMode == 1) QCOMPARE(session->state(), A2aSession::Closed);
            else QTRY_COMPARE(session->state(), A2aSession::Ready);
            QCOMPARE(server.requests.size(), callbackMode == 2 ? 2 : 1);
        } else { QTRY_COMPARE(done.size(), 1); QCOMPARE(credentials, 1); QVERIFY(failure.isEmpty()); }

    }
    void boundedAndSplit_data()
    {
        QTest::addColumn<int>("mode");
        QTest::newRow("byte-split") << 0; QTest::newRow("card-limit") << 1;
        QTest::newRow("json-limit") << 2; QTest::newRow("stream-limit") << 3;
        QTest::newRow("absolute-timeout") << 4; QTest::newRow("outgoing-limit") << 5;
    }
    void boundedAndSplit()
    {
        QFETCH(int, mode); Server server;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            if (mode == 2) { Server::respond(r, QByteArray(2048, ' ')); return; }
            if (mode == 3) { Server::respond(r, "data: " + QByteArray(2048, 'x') + "\n\n", "text/event-stream"); return; }
            if (mode == 4) {
                r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
                auto *timer = new QTimer(r.socket); timer->setInterval(10);
                connect(timer, &QTimer::timeout, r.socket, [r] { if (r.socket) r.socket->write(":ping\n\n"); }); timer->start(); return;
            }
            const auto body = QByteArray::fromHex("efbbbf") + Server::event(r, message({textPart(QString::fromUtf8("h\xc3\xa9"))}));
            r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
            auto bytes = std::make_shared<QByteArray>(body); auto *timer = new QTimer(r.socket); timer->setInterval(1);
            connect(timer, &QTimer::timeout, r.socket, [r, bytes, timer] {
                if (bytes->isEmpty()) { timer->stop(); r.socket->disconnectFromHost(); return; }
                r.socket->write(bytes->first(1)); bytes->remove(0, 1);
            }); timer->start();
        };
        auto options = server.options();
        if (mode == 1) options.limits.cardBytes = 32;
        if (mode == 2) options.limits.jsonBytes = 1024;
        if (mode == 3) options.limits.lineBytes = 1024;
        if (mode == 4) options.totalTimeoutMs = 100;
        if (mode == 5) options.limits.outgoingBytes = 32;
        MessageProcessor p; A2aSession session(p, options); QSignalSpy failure(&session, &A2aSession::failure), done(&session, &A2aSession::turnFinished), text(&session, &A2aSession::textReceived);
        session.open(); if (mode != 1) { QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("hello")); }
        if (mode == 0) { QTRY_COMPARE(done.size(), 1); QCOMPARE(text.size(), 1); QCOMPARE(text[0][1].toString(), QString::fromUtf8("h\xc3\xa9")); QVERIFY(failure.isEmpty()); }
        else if (mode == 5) { QCOMPARE(server.requests.size(), 1); QVERIFY(done.isEmpty()); }
        else { QTRY_COMPARE(failure.size(), 1); QVERIFY(done.size() <= 1); QVERIFY(text.isEmpty()); }
    }
    void bidirectionalAndTickets()
    {
        Server server; Server::Request primary, forward;
        int posts = 0;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            ++posts;
            const auto body = QJsonDocument::fromJson(r.body).object();
            const auto msg = body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
            const auto part = msg.value(QStringLiteral("parts")).toArray().first().toObject();
            const auto data = part.value(QStringLiteral("data")).toObject();
            if (posts == 1) {
                primary = r;
                r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
                r.socket->write(Server::event(r, Server::status(r, QStringLiteral("working"), false,
                    message({dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic","sendDataModel":true}})")),
                        dataPart(object(R"({"version":"1.0","callRendererFunction":{"functionCallId":"reverse","surfaceId":"s","callFunction":{"@call":"notify","catalogId":"basic","args":{}}}})"))}))));
            } else if (data.contains(QStringLiteral("callAgentFunction"))) {
                if (forward.socket) { QFAIL("More than one forward request in flight"); }
                forward = r;
            } else if (data.contains(QStringLiteral("rendererFunctionResponse"))) {
                QCOMPARE(data.value(QStringLiteral("rendererFunctionResponse")).toObject().value(QStringLiteral("value")), QJsonValue(QStringLiteral("saved")));
                Server::respond(r, Server::rpc(r, message({textPart(QStringLiteral("accepted"))}, QStringLiteral("reverse-ack"))));
            } else Server::respond(r, Server::rpc(r, message({textPart(QStringLiteral("next"))}, QStringLiteral("next"))));
        };
        auto base = Catalog::basic(QStringLiteral("basic")); auto doc = base.api().document();
        auto defs = doc.value(QStringLiteral("$defs")).toObject(); defs.remove(QStringLiteral("anyFunction")); doc.insert(QStringLiteral("$defs"), defs);
        auto functions = doc.value(QStringLiteral("functions")).toObject();
        functions.insert(QStringLiteral("notify"), object(R"({"returnType":"string","allowedCallers":"agentOnly","parameters":{"type":"object"}})"));
        doc.insert(QStringLiteral("functions"), functions);
        int effects = 0;
        Catalog catalog(CatalogApi::fromJson(doc), {{QStringLiteral("notify"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            ++effects; return QJsonValue(QStringLiteral("saved"));
        }}});
        MessageProcessor p({catalog}); A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("start"));
        QTRY_COMPARE(effects, 1); QTRY_VERIFY(p.model().surface(u"s"));
        int callbacks = 0;
        const auto call = object(R"({"@call":"lookup","catalogId":"basic"})");
        auto first = p.callAgentFunction(QStringLiteral("s"), call, [&](RpcResult result) { QVERIFY(!result.error); ++callbacks; }, {{}, QStringLiteral("reuse")});
        auto second = p.callAgentFunction(QStringLiteral("s"), call, [&](RpcResult result) { QVERIFY(!result.error); ++callbacks; }, {{}, QStringLiteral("second")});
        auto expired = p.callAgentFunction(QStringLiteral("s"), call, [&](RpcResult) {}, {{}, QStringLiteral("expired")});
        expired.reset();
        QTRY_VERIFY(forward.socket); QCOMPARE(done.size(), 0);
        const auto respondForward = [&] {
            const auto msg = QJsonDocument::fromJson(forward.body).object().value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
            const auto callId = msg.value(QStringLiteral("parts")).toArray()[0].toObject().value(QStringLiteral("data")).toObject()
                .value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("functionCallId"));
            const auto request = forward; forward = {};
            Server::respond(request, Server::rpc(request, message({dataPart({{QStringLiteral("version"), QStringLiteral("1.0")},
                {QStringLiteral("agentFunctionResponse"), QJsonObject{{QStringLiteral("functionCallId"), callId}, {QStringLiteral("value"), 42}}}})}, callId.toString())));
        };
        respondForward(); QTRY_COMPARE(callbacks, 1); QTRY_VERIFY(forward.socket); respondForward(); QTRY_COMPARE(callbacks, 2);
        QTRY_COMPARE(posts, 4); QCOMPARE(done.size(), 0);
        primary.socket->write(Server::event(primary, Server::status(primary, QStringLiteral("working"), false,
            message({dataPart(object(R"({"version":"1.0","callRendererFunction":{"functionCallId":"reverse","surfaceId":"s","callFunction":{"@call":"notify","catalogId":"basic","args":{}}}})"))}, QStringLiteral("duplicate")))));
        primary.socket->write(Server::event(primary, Server::status(primary, QStringLiteral("completed"), true)));
        primary.socket->disconnectFromHost(); QTRY_COMPARE(done.size(), 1); QCOMPARE(effects, 1);
    }
    void retainedPrompt_data()
    {
        QTest::addColumn<bool>("statusSurface");
        QTest::newRow("status-only") << false; QTest::newRow("separate-status-surface") << true;
    }
    void retainedPrompt()
    {
        QFETCH(bool, statusSurface); Server server; int posts = 0;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            ++posts;
            const auto msg = QJsonDocument::fromJson(r.body).object().value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
            if (posts > 1) {
                QCOMPARE(msg.value(QStringLiteral("taskId")), QJsonValue(QStringLiteral("t")));
                QCOMPARE(msg.value(QStringLiteral("parts")).toArray()[0].toObject().value(QStringLiteral("data")).toObject().value(QStringLiteral("action")).toObject().value(QStringLiteral("surfaceId")), QJsonValue(posts > 3 ? QStringLiteral("status") : QStringLiteral("main")));
            }
            auto parts = posts == 1 ? promptParts(QStringLiteral("main")) : QJsonArray{textPart(QStringLiteral("waiting"))};
            if (posts == 2 && statusSurface)
                for (const auto &part : promptParts(QStringLiteral("status"))) parts.append(part);
            Server::respond(r, Server::event(r, Server::status(r, QStringLiteral("input-required"), true, message(parts, QString::number(posts)))), "text/event-stream");
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}); A2aSession session(p, server.options());
        QSignalSpy done(&session, &A2aSession::turnFinished), failures(&session, &A2aSession::failure);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("form"));
        QTRY_COMPARE(done.size(), 1); QCOMPARE(session.state(), A2aSession::InputRequired);
        auto *surface = p.model().surface(u"main"); QVERIFY(surface); NodeResolver resolver(*surface);
        auto *button = resolver.rootNode(); QVERIFY(button);
        for (int submit = 0; submit < 2; ++submit) {
            QVERIFY(button->invokeAction(u"action")); QVERIFY(failures.isEmpty());
            QTRY_COMPARE(done.size(), submit + 2); QCOMPARE(session.state(), A2aSession::InputRequired);
            QCOMPARE(p.model().surface(u"main"), surface); QCOMPARE(resolver.rootNode(), button);
        }
        if (statusSurface) {
            NodeResolver status(*p.model().surface(u"status")); QVERIFY(status.rootNode()->invokeAction(u"action"));
            QTRY_COMPARE(done.size(), 4); QVERIFY(failures.isEmpty());
        }
        QCOMPARE(posts, statusSurface ? 4 : 3); QCOMPARE(bool(p.model().surface(u"status")), statusSurface);
        for (const auto &turn : done) QCOMPARE(turn[1].value<A2aSession::Outcome>(), A2aSession::NeedsInput);
    }
    void promptActionRefusal_data()
    {
        QTest::addColumn<int>("mode"); QTest::addColumn<int>("operation"); QTest::addColumn<QString>("terminal");
        const QStringList modes{QStringLiteral("foreign"), QStringLiteral("task-change"), QStringLiteral("delete-recreate"), QStringLiteral("cancel")};
        for (int mode = 0; mode < modes.size(); ++mode) for (int operation = 0; operation < 4; ++operation) {
            const auto endings = mode == 1 ? QStringList{QStringLiteral("completed"), QStringLiteral("failed"), QStringLiteral("canceled"), QStringLiteral("rejected")} : QStringList{QStringLiteral("completed")};
            for (const auto &terminal : endings)
                QTest::newRow(qPrintable(modes[mode] + QLatin1Char('-') + terminal + QString::number(operation))) << mode << operation << terminal;
        }
    }
    void promptActionRefusal()
    {
        QFETCH(int, mode); QFETCH(int, operation); QFETCH(QString, terminal); Server server; int posts = 0; QString context;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            ++posts;
            const auto body = QJsonDocument::fromJson(r.body).object();
            if (body.value(QStringLiteral("method")) == QLatin1String("tasks/cancel")) {
                auto result = object(R"({"kind":"task","id":"t","status":{"state":"canceled"}})"); result.insert(QStringLiteral("contextId"), context);
                Server::respond(r, Server::rpc(r, result)); return;
            }
            if (posts == 1) context = body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("contextId")).toString();
            auto status = Server::status(r, mode == 1 && posts == 2 ? terminal : QStringLiteral("input-required"), true,
                message(posts == 1 ? promptParts(QStringLiteral("main")) : QJsonArray{textPart(QStringLiteral("next task"))}, QString::number(posts)));
            if (posts > 2) status.insert(QStringLiteral("taskId"), QStringLiteral("next"));
            Server::respond(r, Server::event(r, status), "text/event-stream");
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}); auto session = std::make_unique<A2aSession>(p, server.options());
        QSignalSpy done(session.get(), &A2aSession::turnFinished), failures(session.get(), &A2aSession::failure);
        session->open(); QTRY_COMPARE(session->state(), A2aSession::Ready); session->sendText(QStringLiteral("form")); QTRY_COMPARE(done.size(), 1);
        if (mode == 1) {
            session->replyToInput(QStringLiteral("t"), QStringLiteral("finish")); QTRY_COMPARE(done.size(), 2);
            const auto expected = terminal == QLatin1String("completed") ? A2aSession::Completed : terminal == QLatin1String("failed") ? A2aSession::TaskFailed : terminal == QLatin1String("canceled") ? A2aSession::Cancelled : A2aSession::Rejected;
            QCOMPARE(done[1][1].value<A2aSession::Outcome>(), expected);
            QCOMPARE(failures.size(), terminal == QLatin1String("failed") || terminal == QLatin1String("rejected") ? 1 : 0);
            if (!failures.isEmpty()) QCOMPARE(failures[0][1].value<A2aSession::Layer>(), A2aSession::Task);
            failures.clear();
            session->sendText(QStringLiteral("next")); QTRY_COMPARE(done.size(), 3); QCOMPARE(session->taskId(), QStringLiteral("next"));
        }
        if (mode == 3) {
            QVERIFY(session->cancelTask()); QTRY_COMPARE(session->state(), A2aSession::Ready);
            QCOMPARE(done.size(), 1); session->sendText(QStringLiteral("next")); QTRY_COMPARE(done.size(), 2);
            QCOMPARE(session->taskId(), QStringLiteral("next"));
        }
        const auto id = mode == 0 ? QStringLiteral("foreign") : QStringLiteral("main");
        if (mode == 2) p.model().deleteSurface(id);
        if (mode == 0 || mode == 2) for (const auto &part : promptParts(id)) p.processMessages(part.toObject().value(QStringLiteral("data")));
        auto *surface = p.model().surface(id); QVERIFY(surface); NodeResolver resolver(*surface); auto *button = resolver.rootNode(); QVERIFY(button);
        connect(session.get(), &A2aSession::failure, &server, [&](const QString &, A2aSession::Layer, int, const QString &) {
            if (operation == 1) session->close();
            if (operation == 2) session->open();
            if (operation == 3) session.reset();
            QEventLoop loop; QTimer::singleShot(5, &loop, &QEventLoop::quit); loop.exec();
        });
        QVERIFY(!button->invokeAction(u"action")); QCOMPARE(failures.size(), 1);
        QCOMPARE(failures[0][1].value<A2aSession::Layer>(), A2aSession::Binding);
        QCOMPARE(failures[0][3].toString(), QStringLiteral("Input reply requires explicit task selection"));
        if (operation == 2) QTRY_COMPARE(session->state(), A2aSession::Ready);
        QCOMPARE(posts, mode == 1 || mode == 3 ? 3 : 1);
    }
    void inputAndCancel()
    {
        Server server; int posts = 0; QString context;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            ++posts;
            const auto body = QJsonDocument::fromJson(r.body).object();
            const auto method = body.value(QStringLiteral("method")).toString();
            const auto msg = body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
            if (posts == 1) {
                context = msg.value(QStringLiteral("contextId")).toString();
                Server::respond(r, Server::event(r, Server::status(r, QStringLiteral("input-required"), true)), "text/event-stream");
            } else if (method == QLatin1String("tasks/cancel")) {
                auto task = object(R"({"kind":"task","id":"t","status":{"state":"canceled"}})"); task.insert(QStringLiteral("contextId"), context);
                Server::respond(r, Server::rpc(r, task));
            } else {
                QCOMPARE(msg.value(QStringLiteral("taskId")), QJsonValue(QStringLiteral("t")));
                QCOMPARE(msg.value(QStringLiteral("contextId")), QJsonValue(context));
                r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
                r.socket->write(Server::event(r, Server::status(r, QStringLiteral("working"))));
            }
        };
        MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("first"));
        QTRY_COMPARE(session.state(), A2aSession::InputRequired); QCOMPARE(done.size(), 1);
        QVERIFY(session.replyToInput(QStringLiteral("wrong"), QStringLiteral("no")).isEmpty());
        QVERIFY(session.sendText(QStringLiteral("ambiguous")).isEmpty());
        QVERIFY(!session.replyToInput(QStringLiteral("t"), QStringLiteral("answer")).isEmpty());
        QTRY_COMPARE(session.state(), A2aSession::Streaming); QVERIFY(session.cancelTask()); QVERIFY(!session.cancelTask());
        QTRY_COMPARE(done.size(), 2); QCOMPARE(done[1][1].value<A2aSession::Outcome>(), A2aSession::Cancelled);
        QCOMPARE(session.state(), A2aSession::Ready); QCOMPARE(posts, 3);
    }
    void cancelBeforeStream_data()
    {
        QTest::addColumn<bool>("headers"); QTest::addColumn<int>("cancelDelay");
        QTest::newRow("before-headers") << false << 0;
        QTest::newRow("before-event") << true << 0;
        QTest::newRow("delayed-cancel") << true << 20;
    }
    void cancelBeforeStream()
    {
        QFETCH(bool, headers); QFETCH(int, cancelDelay);
        Server server; int posts = 0; QString context; Server::Request stream;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            ++posts;
            const auto body = QJsonDocument::fromJson(r.body).object();
            if (body.value(QStringLiteral("method")) == QLatin1String("tasks/cancel")) {
                QCOMPARE(body.value(QStringLiteral("params")).toObject().value(QStringLiteral("id")), QJsonValue(QStringLiteral("t")));
                QTimer::singleShot(cancelDelay, &server, [&, r] {
                    auto task = object(R"({"kind":"task","id":"t","status":{"state":"canceled"}})");
                    task.insert(QStringLiteral("contextId"), context); Server::respond(r, Server::rpc(r, task));
                });
            } else if (posts == 1) {
                const auto msg = body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
                context = msg.value(QStringLiteral("contextId")).toString();
                Server::respond(r, Server::event(r, Server::status(r, QStringLiteral("input-required"), true)), "text/event-stream");
            } else {
                stream = r;
                const auto msg = body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
                QCOMPARE(msg.value(QStringLiteral("taskId")), QJsonValue(QStringLiteral("t")));
                if (headers) r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
            }
        };
        MessageProcessor p; A2aSession session(p, server.options());
        QSignalSpy done(&session, &A2aSession::turnFinished), status(&session, &A2aSession::taskStatus), failures(&session, &A2aSession::failure);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("first"));
        QTRY_COMPARE(session.state(), A2aSession::InputRequired); QCOMPARE(done.size(), 1);
        const auto turn = session.replyToInput(QStringLiteral("t"), QStringLiteral("answer")); QVERIFY(!turn.isEmpty());
        QTRY_VERIFY(stream.socket); QCOMPARE(posts, 2);
        QVERIFY(session.cancelTask()); QVERIFY(!session.cancelTask());
        QTRY_COMPARE(status.size(), 2); QCOMPARE(status[1][1].toString(), wireState(QStringLiteral("canceled")));
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        QCOMPARE(done.size(), 2); QCOMPARE(done[1][0].toString(), turn);
        QCOMPARE(done[1][1].value<A2aSession::Outcome>(), A2aSession::Cancelled);
        QVERIFY(session.taskId().isEmpty()); QVERIFY(failures.isEmpty()); QCOMPARE(posts, 3);
        QTRY_VERIFY(!stream.socket || stream.socket->state() == QAbstractSocket::UnconnectedState);
    }
    void interruptionObservation()
    {
        Server server; QString context; int posts = 0;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            const auto body = QJsonDocument::fromJson(r.body).object();
            if (++posts == 1) {
                context = body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("contextId")).toString();
                Server::respond(r, Server::event(r, Server::status(r, QStringLiteral("working"), false,
                    message({dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic"}})"))}))), "text/event-stream");
            } else {
                QCOMPARE(body.value(QStringLiteral("method")), QJsonValue(QStringLiteral("tasks/get")));
                QCOMPARE(body.value(QStringLiteral("params")).toObject().value(QStringLiteral("historyLength")), QJsonValue(0));
                auto result = object(R"({"kind":"task","id":"t","status":{"state":"completed","message":{"kind":"message","messageId":"bad","role":"agent","parts":[{"kind":"data","metadata":{"mimeType":"application/a2ui+json"},"data":{"version":"1.0","createSurface":{"surfaceId":"bad","catalogId":"basic"}}}]}}})");
                result.insert(QStringLiteral("contextId"), context); Server::respond(r, Server::rpc(r, result));
            }
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}); A2aSession session(p, server.options());
        QSignalSpy done(&session, &A2aSession::turnFinished), status(&session, &A2aSession::taskStatus);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("drop"));
        QTRY_COMPARE(session.state(), A2aSession::Interrupted); QCOMPARE(done.size(), 1); QVERIFY(p.model().surfaceIds().isEmpty());
        QVERIFY(session.sendText(QStringLiteral("no replay")).isEmpty()); QVERIFY(session.observeInterruptedTask());
        QTRY_COMPARE(status.size(), 2); QVERIFY(p.model().surfaceIds().isEmpty()); QCOMPARE(posts, 2);
    }
    void reentrant_data()
    {
        QTest::addColumn<int>("signal"); QTest::addColumn<int>("operation");
        for (int signal = 0; signal < 9; ++signal) for (int op = 0; op < 3; ++op)
            QTest::newRow(qPrintable(QStringLiteral("%1-%2").arg(signal).arg(op))) << signal << op;
    }
    void reentrant()
    {
        QFETCH(int, signal); QFETCH(int, operation);
        Server server; bool fired = false;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            if (signal == 6 && !fired) { Server::respond(r, "bad"); return; }
            Server::respond(r, Server::event(r, Server::status(r, QStringLiteral("completed"), true,
                message({textPart(QStringLiteral("hello")), dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic"}})"))}))), "text/event-stream");
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))});
        auto session = std::make_unique<A2aSession>(p, server.options());
        auto *raw = session.get();
        const auto callback = [&] {
            if (std::exchange(fired, true)) return;
            if (operation == 0) session->close();
            if (operation == 1) session->open();
            if (operation == 2) session.reset();
            QEventLoop loop; QTimer::singleShot(5, &loop, &QEventLoop::quit); loop.exec();
        };
        switch (signal) {
        case 0: connect(raw, &A2aSession::stateChanged, &server, callback); break;
        case 1: connect(raw, &A2aSession::contextChanged, &server, callback); break;
        case 2: connect(raw, &A2aSession::taskChanged, &server, [&] { if (session && !session->taskId().isEmpty()) callback(); }); break;
        case 3: connect(raw, &A2aSession::taskStatus, &server, callback); break;
        case 4: connect(raw, &A2aSession::textReceived, &server, callback); break;
        case 5: connect(raw, &A2aSession::turnFinished, &server, callback); break;
        case 6: connect(raw, &A2aSession::failure, &server, callback); break;
        case 7: connect(&p.model(), &SurfaceGroupModel::surfaceAdded, &server, callback); break;
        case 8:
            connect(&p.model(), &SurfaceGroupModel::surfaceRemoved, &server, callback); break;
        }
        session->open();
        if (signal > 1) {
            QTRY_VERIFY(session && session->state() == A2aSession::Ready);
            session->sendText(QStringLiteral("first"));
            if (signal == 8) { QTRY_VERIFY(p.model().surface(u"s")); session->close(); }
        }
        QTRY_VERIFY(fired);
        if (operation == 2) QVERIFY(!session);
        else if (operation == 0) QCOMPARE(session->state(), A2aSession::Closed);
        else { QTRY_COMPARE(session->state(), A2aSession::Ready); QVERIFY(p.model().surfaceIds().isEmpty()); }
    }
    void metadataAtDispatch()
    {
        Server server; Server::Request primary; int posts = 0;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            const auto msg = QJsonDocument::fromJson(r.body).object().value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
            if (++posts == 1) {
                primary = r; r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
                r.socket->write(Server::event(r, Server::status(r, QStringLiteral("working"), false,
                    message({dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic","sendDataModel":true}})"))}))));
            } else {
                const auto meta = msg.value(QStringLiteral("metadata")).toObject();
                QVERIFY(!meta.contains(QStringLiteral("a2uiRendererCapabilities")));
                QCOMPARE(meta.value(QStringLiteral("a2uiRendererDataModel")).toObject().value(QStringLiteral("surfaces")).toObject()
                    .value(QStringLiteral("s")).toObject().value(QStringLiteral("value")), QJsonValue(2));
                Server::respond(r, Server::rpc(r, message({textPart(QStringLiteral("ok"))}, QStringLiteral("new"))));
            }
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}); A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("first")); QTRY_VERIFY(p.model().surface(u"s"));
        session.sendText(QStringLiteral("withdraw offer"), false);
        p.processMessages(object(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","value":{"value":2}}})"));
        primary.socket->write(Server::event(primary, Server::status(primary, QStringLiteral("completed"), true))); primary.socket->disconnectFromHost();
        QTRY_COMPARE(done.size(), 2); QCOMPARE(posts, 2);
    }
    void staleReplyAndEqualIds()
    {
        Server server; QList<Server::Request> calls;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            calls.append(r);
        };
        rpc_test::Clock clock; ProcessorOptions processorOptions; processorOptions.rpcScheduler = clock.scheduler();
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}, processorOptions), other({Catalog::basic(QStringLiteral("basic"))});
        A2aSession session(p, server.options()), second(other, server.options()); session.open(); second.open();
        QTRY_COMPARE(session.state(), A2aSession::Ready); QTRY_COMPARE(second.state(), A2aSession::Ready);
        const auto surface = object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic"}})"); p.processMessages(surface); other.processMessages(surface);
        const auto call = object(R"({"@call":"lookup","catalogId":"basic"})");
        QList<RpcResult> results, otherResults;
        auto first = p.callAgentFunction(QStringLiteral("s"), call, [&](RpcResult result) { results.append(result); }, {std::chrono::milliseconds(10), QStringLiteral("same")});
        auto separate = other.callAgentFunction(QStringLiteral("s"), call, [&](RpcResult result) { otherResults.append(result); }, {{}, QStringLiteral("same")});
        QTRY_COMPARE(calls.size(), 2); clock.advance(10); QCOMPARE(results.size(), 1); QVERIFY(results[0].error);
        QCOMPARE(results[0].error->code, QStringLiteral("TIMEOUT"));
        auto replacement = p.callAgentFunction(QStringLiteral("s"), call, [&](RpcResult result) { results.append(result); }, {{}, QStringLiteral("same")});
        const auto reply = [&](const Server::Request &request) {
            const auto messageId = QJsonDocument::fromJson(request.body).object().value(QStringLiteral("id")).toString();
            Server::respond(request, Server::rpc(request, message({dataPart(object(R"({"version":"1.0","agentFunctionResponse":{"functionCallId":"same","value":23}})"))}, messageId)));
        };
        reply(calls[0]); reply(calls[1]); QTRY_COMPARE(otherResults.size(), 1); QTRY_COMPARE(calls.size(), 3);
        QCOMPARE(results.size(), 1); reply(calls[2]); QTRY_COMPARE(results.size(), 2); QVERIFY(!results[1].error); QCOMPARE(results[1].value, QJsonValue(23));
    }
    void queuedCompletionOnReopen()
    {
        Server server; server.handler = [&](const Server::Request &r) { if (r.method == "GET") server.card(r); };
        MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready);
        const auto first = session.sendText(QStringLiteral("first")), second = session.sendText(QStringLiteral("second"));
        connect(&session, &A2aSession::stateChanged, &session, [&] { if (session.state() == A2aSession::Closed) session.open(); });
        session.close(); QTRY_COMPARE(done.size(), 2); QTRY_COMPARE(session.state(), A2aSession::Ready);
        QCOMPARE(done[0][0].toString(), first); QCOMPARE(done[1][0].toString(), second);
    }
    void authRequiredAndDropBeforeId()
    {
        for (bool auth : {false, true}) {
            Server server; server.handler = [&](const Server::Request &r) {
                if (r.method == "GET") { server.card(r); return; }
                Server::respond(r, auth ? Server::event(r, Server::status(r, QStringLiteral("auth-required"), true)) : QByteArray(":comment\n\n"), "text/event-stream");
            };
            MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished);
            session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("test")); QTRY_COMPARE(done.size(), 1);
            QCOMPARE(session.state(), auth ? A2aSession::AuthRequired : A2aSession::Interrupted);
            QVERIFY(session.sendText(QStringLiteral("no resend")).isEmpty()); QVERIFY(!session.observeInterruptedTask());
            QCOMPARE(server.requests.size(), 2);
        }
    }
    void resetAndChallengeNeverResend_data()
    {
        QTest::addColumn<int>("mode");
        QTest::newRow("reset-before-body") << 0;
        QTest::newRow("reset-after-body") << 1;
        QTest::newRow("authentication") << 2;
        QTest::newRow("proxy-authentication") << 3;
    }
    void resetAndChallengeNeverResend()
    {
        QFETCH(int, mode); Server server; int attempts = 0;
        server.early = [&](QTcpSocket *socket, QByteArrayView bytes) {
            if (mode != 0 || !bytes.startsWith("POST") || bytes.size() < 32) return false;
            ++attempts; socket->abort(); return true;
        };
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            ++attempts;
            if (mode == 1) r.socket->abort();
            else {
                r.socket->write(mode == 2 ? "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"\r\nContent-Length: 0\r\n\r\n"
                    : "HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"test\"\r\nContent-Length: 0\r\n\r\n");
                r.socket->disconnectFromHost();
            }
        };
        MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy failure(&session, &A2aSession::failure), done(&session, &A2aSession::turnFinished);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready);
        session.sendText(QString(256 * 1024, QLatin1Char('x')));
        QTRY_COMPARE(done.size(), 1); QTRY_COMPARE(failure.size(), 1);
        QTest::qWait(100); QCOMPARE(attempts, 1);
        // Qt may dial an empty replacement socket; it must not resend HTTP bytes.
        QCOMPARE(server.requestsWithBytes, 2);
    }
    void conflictingMessages()
    {
        Server server;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            Server::respond(r, Server::event(r, message({textPart(QStringLiteral("first"))}))
                + Server::event(r, message({textPart(QStringLiteral("changed"))})), "text/event-stream");
        };
        MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy text(&session, &A2aSession::textReceived), failure(&session, &A2aSession::failure);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("test"));
        QTRY_COMPARE(failure.size(), 1); QCOMPARE(text.size(), 1); QCOMPARE(failure[0][1].value<A2aSession::Layer>(), A2aSession::Binding);
    }
    void elapsedDeadlineRefusesInput()
    {
        Server server; server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
            r.socket->write(Server::event(r, Server::status(r, QStringLiteral("working"))));
        };
        MessageProcessor p; auto options = server.options(); options.totalTimeoutMs = 200;
        A2aSession session(p, options); session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready);
        session.sendText(QStringLiteral("first")); QTRY_COMPARE(session.taskId(), QStringLiteral("t"));
        QTest::qSleep(250);
        QVERIFY(session.sendText(QStringLiteral("expired")).isEmpty());
        QCOMPARE(session.state(), A2aSession::Interrupted); QCOMPARE(server.requests.size(), 2);
    }
    void cardSecurityRequirements()
    {
        auto card = object("{\"protocolVersion\":\"0.3.0\",\"url\":\"https://example.test/rpc\",\"capabilities\":{\"streaming\":true},\"securitySchemes\":{\"token\":{\"type\":\"http\",\"scheme\":\"bearer\"}},\"security\":[{\"token\":[]}]}");
        QVERIFY(decodeCard(json(card)).requiresBearer);
        card.insert(QStringLiteral("security"), QJsonArray{QJsonObject{}}); QVERIFY(!decodeCard(json(card)).requiresBearer);
        card.insert(QStringLiteral("security"), QJsonArray{object(R"({"unknown":[]})")});
        QVERIFY_THROWS_EXCEPTION(CodecError, decodeCard(json(card)));
    }
    void coreCallbackReentrancy_data()
    {
        QTest::addColumn<int>("operation"); QTest::addColumn<bool>("cancellation");
        for (int op = 0; op < 3; ++op) for (bool cancel : {false, true})
            QTest::newRow(qPrintable(QStringLiteral("%1-%2").arg(op).arg(cancel))) << op << cancel;
    }
    void coreCallbackReentrancy()
    {
        QFETCH(int, operation); QFETCH(bool, cancellation);
        Server server; server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
            QJsonArray parts{dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic"}})"))};
            if (!cancellation) {
                parts.append(dataPart(object(R"({"version":"1.0","callRendererFunction":{"functionCallId":"effect","surfaceId":"s","callFunction":{"@call":"notify","catalogId":"basic"}}})")));
                parts.append(dataPart(object(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","value":{"old":true}}})")));
            }
            r.socket->write(Server::event(r, Server::status(r, QStringLiteral("working"), false, message(parts))));
        };
        int callbacks = 0; std::unique_ptr<A2aSession> session;
        const auto callback = [&] {
            if (++callbacks != 1) return;
            if (operation == 0) session->close();
            if (operation == 1) session->open();
            if (operation == 2) session.reset();
            QEventLoop loop; QTimer::singleShot(5, &loop, &QEventLoop::quit); loop.exec();
        };
        auto base = Catalog::basic(QStringLiteral("basic")); auto document = base.api().document();
        auto defs = document.value(QStringLiteral("$defs")).toObject(); defs.remove(QStringLiteral("anyFunction")); document.insert(QStringLiteral("$defs"), defs);
        auto functions = document.value(QStringLiteral("functions")).toObject();
        functions.insert(QStringLiteral("notify"), object(R"({"returnType":"string","allowedCallers":"agentOnly","parameters":{"type":"object"}})"));
        document.insert(QStringLiteral("functions"), functions);
        Catalog catalog(CatalogApi::fromJson(document), {{QStringLiteral("notify"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            callback(); return QJsonValue(QStringLiteral("saved"));
        }}});
        MessageProcessor p({catalog}); session = std::make_unique<A2aSession>(p, server.options());
        QSignalSpy done(session.get(), &A2aSession::turnFinished);
        session->open(); QTRY_COMPARE(session->state(), A2aSession::Ready); session->sendText(QStringLiteral("first"));
        RpcHandle handle;
        if (cancellation) {
            QTRY_VERIFY(p.model().surface(u"s"));
            handle = p.callAgentFunction(QStringLiteral("s"), object(R"({"@call":"lookup","catalogId":"basic"})"), [&](RpcResult result) {
                QVERIFY(result.error); QCOMPARE(result.error->code, QStringLiteral("CANCELLED")); callback();
            });
            session->close(); QCOMPARE(callbacks, 1);
        }
        QTRY_COMPARE(callbacks, 1);
        if (operation == 2) QVERIFY(!session);
        else if (operation == 1) QTRY_COMPARE(session->state(), A2aSession::Ready);
        else QCOMPARE(session->state(), A2aSession::Closed);
        QTRY_VERIFY(p.model().surfaceIds().isEmpty()); QCOMPARE(p.rpc().pendingCallCount(), 0);
        if (operation != 2) QCOMPARE(done.size(), 1);
        QCOMPARE(server.requests.size(), operation == 1 ? 3 : 2);
    }
    void ambiguousPromptAction()
    {
        Server server; int posts = 0;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            ++posts;
            const auto payload = posts == 1 ? message({dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic"}})"))})
                : message({textPart(QStringLiteral("Which choice?"))}, QStringLiteral("prompt"));
            Server::respond(r, Server::event(r, Server::status(r, posts == 1 ? QStringLiteral("completed") : QStringLiteral("input-required"), true, payload)), "text/event-stream");
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}); A2aSession session(p, server.options()); QSignalSpy failure(&session, &A2aSession::failure), done(&session, &A2aSession::turnFinished);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("first")); QTRY_COMPARE(done.size(), 1);
        session.sendText(QStringLiteral("question")); QTRY_COMPARE(session.state(), A2aSession::InputRequired);
        p.model().surface(u"s")->dispatchAction(object(R"({"event":{"name":"old-action"}})"), QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
        QTRY_COMPARE(failure.size(), 1); QCOMPARE(posts, 2); QCOMPARE(session.state(), A2aSession::InputRequired);
    }
    void identityLimitRevokesDuringRpc()
    {
        Server server; server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            const auto part = QJsonDocument::fromJson(r.body).object().value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject()
                .value(QStringLiteral("parts")).toArray().first().toObject();
            if (part.value(QStringLiteral("kind")) == QLatin1String("text")) {
                r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
                r.socket->write(Server::event(r, Server::status(r, QStringLiteral("working"), false,
                    message({dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic"}})"))}))));
            } else {
                const auto id = part.value(QStringLiteral("data")).toObject().value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("functionCallId"));
                Server::respond(r, Server::rpc(r, message({dataPart({{QStringLiteral("version"), QStringLiteral("1.0")},
                    {QStringLiteral("agentFunctionResponse"), QJsonObject{{QStringLiteral("functionCallId"), id}, {QStringLiteral("value"), 23}}}})}, QStringLiteral("response"))));
            }
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}); auto options = server.options(); options.limits.identityEntries = 1;
        A2aSession session(p, options); session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("first"));
        QTRY_VERIFY(p.model().surface(u"s"));
        std::optional<RpcResult> result;
        auto handle = p.callAgentFunction(QStringLiteral("s"), object(R"({"@call":"lookup","catalogId":"basic"})"), [&](RpcResult value) { result = std::move(value); });
        QTRY_COMPARE(session.state(), A2aSession::Interrupted); QVERIFY(p.model().surfaceIds().isEmpty());
        QVERIFY(result && result->error); QCOMPARE(result->error->code, QStringLiteral("CANCELLED"));
    }
    void lateCancelDoesNotAffectNextTask()
    {
        Server server; Server::Request primary, cancel; QString context; int turns = 0;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            const auto body = QJsonDocument::fromJson(r.body).object();
            if (body.value(QStringLiteral("method")) == QLatin1String("tasks/cancel")) { cancel = r; return; }
            ++turns; primary = r;
            context = body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("contextId")).toString();
            auto status = Server::status(r, QStringLiteral("working")); status.insert(QStringLiteral("taskId"), turns == 1 ? QStringLiteral("t") : QStringLiteral("next"));
            r.socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"); r.socket->write(Server::event(r, status));
        };
        MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished), failures(&session, &A2aSession::failure), status(&session, &A2aSession::taskStatus);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("first")); QTRY_COMPARE(session.taskId(), QStringLiteral("t"));
        QVERIFY(session.cancelTask()); QTRY_VERIFY(cancel.socket);
        primary.socket->write(Server::event(primary, Server::status(primary, QStringLiteral("completed"), true))); primary.socket->disconnectFromHost();
        QTRY_COMPARE(done.size(), 1); session.sendText(QStringLiteral("second")); QTRY_COMPARE(session.taskId(), QStringLiteral("next"));
        auto canceled = object(R"({"kind":"task","id":"t","status":{"state":"canceled"}})"); canceled.insert(QStringLiteral("contextId"), context);
        Server::respond(cancel, Server::rpc(cancel, canceled));
        QTRY_COMPARE(status.size(), 4); QCOMPARE(done.size(), 1); QCOMPARE(session.state(), A2aSession::Streaming); QCOMPARE(session.taskId(), QStringLiteral("next")); QVERIFY(failures.isEmpty());
        auto final = Server::status(primary, QStringLiteral("completed"), true); final.insert(QStringLiteral("taskId"), QStringLiteral("next"));
        primary.socket->write(Server::event(primary, final)); primary.socket->disconnectFromHost(); QTRY_COMPARE(done.size(), 2);
        for (const auto &outcome : done) QCOMPARE(outcome[1].value<A2aSession::Outcome>(), A2aSession::Completed);
    }
    void dataModelReentrancy_data()
    {
        QTest::addColumn<int>("operation");
        QTest::newRow("close") << 0; QTest::newRow("open") << 1; QTest::newRow("destroy") << 2;
    }
    void dataModelReentrancy()
    {
        QFETCH(int, operation); Server server;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            Server::respond(r, Server::event(r, Server::status(r, QStringLiteral("completed"), true, message({
                dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic"}})")),
                dataPart(object(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","value":{"n":1}}})")),
                dataPart(object(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","value":{"n":2}}})"))}))), "text/event-stream");
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))});
        std::optional<StateSubscription<QJsonValue>> subscription; std::unique_ptr<A2aSession> session;
        int callbacks = 0; bool tail = false;
        connect(&p.model(), &SurfaceGroupModel::surfaceAdded, &server, [&](SurfaceModel *surface) {
            subscription = surface->dataModel().subscribe(JsonPointer{}, [&](QJsonValue value) {
                const auto n = value.toObject().value(QStringLiteral("n")).toInt();
                if (n == 2) tail = true;
                if (n != 1 || ++callbacks != 1) return;
                if (operation == 0) session->close();
                if (operation == 1) session->open();
                if (operation == 2) session.reset();
                QEventLoop loop; QTimer::singleShot(5, &loop, &QEventLoop::quit); loop.exec();
            });
        });
        session = std::make_unique<A2aSession>(p, server.options()); session->open(); QTRY_COMPARE(session->state(), A2aSession::Ready);
        session->sendText(QStringLiteral("first")); QTRY_COMPARE(callbacks, 1);
        if (operation == 2) QVERIFY(!session);
        else if (operation == 1) QTRY_COMPARE(session->state(), A2aSession::Ready);
        else QCOMPARE(session->state(), A2aSession::Closed);
        QTRY_VERIFY(p.model().surfaceIds().isEmpty()); QVERIFY(!tail);
    }
    void ignoredUi_data()
    {
        QTest::addColumn<bool>("offered"); QTest::addColumn<QString>("version");
        QTest::newRow("unoffered-v09") << false << QStringLiteral("0.9");
        QTest::newRow("unoffered-v10") << false << QStringLiteral("1.0");
        QTest::newRow("offered-v09") << true << QStringLiteral("0.9");
        QTest::newRow("offered-unknown-version") << true << QStringLiteral("remote-version-secret");
    }
    void ignoredUi()
    {
        QFETCH(bool, offered); QFETCH(QString, version);
        Server server;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r, offered); return; }
            const auto body = QJsonDocument::fromJson(r.body).object();
            const auto id = body.value(QStringLiteral("id")).toString();
            const auto sent = body.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
            QCOMPARE(sent.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("a2uiRendererCapabilities")).toObject().contains(QStringLiteral("1.0")), offered);
            auto invalid = object(R"({"version":"1.0","createSurface":{"surfaceId":"remote-surface-secret","catalogId":"basic"}})");
            invalid.insert(QStringLiteral("version"), version);
            const auto part = dataPart(invalid);
            auto unrelated = part; unrelated.insert(QStringLiteral("metadata"), object(R"({"mimeType":"application/json"})"));
            auto echo = message({part}, id + QStringLiteral("-echo")); echo.insert(QStringLiteral("role"), QStringLiteral("user"));
            auto first = Server::status(r, QStringLiteral("working"), false,
                message({textPart(QStringLiteral("first")), unrelated, part, part}, id + QStringLiteral("-first")));
            auto last = Server::status(r, QStringLiteral("completed"), true,
                message({part, dataPart(object(R"({"version":"1.0","createSurface":{"surfaceId":"accepted","catalogId":"basic"}})")), textPart(QStringLiteral("last"))}, id + QStringLiteral("-last")));
            first.insert(QStringLiteral("taskId"), id); last.insert(QStringLiteral("taskId"), id);
            // rpc() marks the first encoded status as the task snapshot. Encode
            // in wire order; '+' operands need not be evaluated in that order.
            QByteArray events;
            if (modernWire) {
                auto snapshot = Server::status(r, QStringLiteral("working"), false, echo);
                snapshot.insert(QStringLiteral("taskId"), id);
                events = Server::event(r, snapshot);
            } else events = Server::event(r, echo);
            events += Server::event(r, first);
            events += Server::event(r, last);
            Server::respond(r, std::move(events), "text/event-stream");
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}); A2aSession session(p, server.options());
        QSignalSpy failures(&session, &A2aSession::failure), done(&session, &A2aSession::turnFinished), text(&session, &A2aSession::textReceived);
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready);
        const auto first = session.sendText(QStringLiteral("first turn")); QTRY_COMPARE(done.size(), 1);
        QCOMPARE(failures.size(), offered ? 3 : 1);
        QCOMPARE(text.size(), 2); QCOMPARE(text[0][1].toString(), QStringLiteral("first")); QCOMPARE(text[1][1].toString(), QStringLiteral("last"));
        QVERIFY(!p.model().surface(u"remote-surface-secret"));
        if (offered) QVERIFY(p.model().surface(u"accepted"));
        else QVERIFY(p.model().surfaceIds().isEmpty());
        for (const auto &failure : failures) {
            QCOMPARE(failure[0].toString(), first); QCOMPARE(failure[1].value<A2aSession::Layer>(), A2aSession::Binding);
            QCOMPARE(failure[3].toString(), offered ? QStringLiteral("Invalid A2UI item") : QStringLiteral("Ignored A2UI data because UI was not offered"));
        }
        QCOMPARE(done[0][1].value<A2aSession::Outcome>(), A2aSession::Completed);
        QCOMPARE(session.state(), A2aSession::Ready);
        if (!offered) {
            const auto second = session.sendText(QStringLiteral("second turn")); QTRY_COMPARE(done.size(), 2);
            QCOMPARE(failures.size(), 2); QCOMPARE(failures[1][0].toString(), second);
            QCOMPARE(text.size(), 4); QVERIFY(p.model().surfaceIds().isEmpty());
            QCOMPARE(done[1][1].value<A2aSession::Outcome>(), A2aSession::Completed);
        }
    }
#if defined(A2UI_VIEWER_EXECUTABLE)
    void viewerOfferUiHelp()
    {
        QProcess viewer; auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen")); viewer.setProcessEnvironment(environment);
        viewer.start(QStringLiteral(A2UI_VIEWER_EXECUTABLE), {QStringLiteral("--help")});
        QVERIFY(viewer.waitForFinished(10000)); QCOMPARE(viewer.exitCode(), 0);
        QVERIFY(viewer.readAllStandardOutput().contains("--a2a-offer-ui"));
    }
    void viewerOfferUi_data()
    {
        QTest::addColumn<bool>("offer"); QTest::newRow("default") << false; QTest::newRow("explicit-offer") << true;
    }
    void viewerOfferUi()
    {
        QFETCH(bool, offer); Server server;
        server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r, false); return; }
            Server::respond(r, Server::rpc(r, message({textPart(QStringLiteral("reply"))})));
        };
        struct Viewer : QProcess {
            ~Viewer() override { if (state() != NotRunning) { terminate(); if (!waitForFinished(3000)) { kill(); waitForFinished(3000); } } }
        } viewer;
        auto environment = QProcessEnvironment::systemEnvironment(); environment.remove(QStringLiteral("A2UI_A2A_BEARER_TOKEN"));
        environment.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        environment.insert(QStringLiteral("QT_QUICK_CONTROLS_STYLE"), QStringLiteral("Basic"));
        environment.insert(QStringLiteral("QT_QUICK_BACKEND"), QStringLiteral("software")); viewer.setProcessEnvironment(environment);
        QStringList args{QStringLiteral("--a2a"), server.url().toString(), QStringLiteral("--a2a-loopback")};
        if (offer) args.append(QStringLiteral("--a2a-offer-ui"));
        viewer.start(QStringLiteral(A2UI_VIEWER_EXECUTABLE), args); QVERIFY(viewer.waitForStarted());
        QTRY_VERIFY(server.requests.size() >= 2 || viewer.state() == QProcess::NotRunning);
        QVERIFY2(viewer.state() == QProcess::Running, viewer.readAllStandardError().constData()); QCOMPARE(server.requests.size(), 2);
        const auto msg = QJsonDocument::fromJson(server.requests[1].body).object().value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
        const auto caps = msg.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("a2uiRendererCapabilities")).toObject();
        if (offer) { QCOMPARE(caps.keys(), QStringList{QStringLiteral("1.0")}); QVERIFY(!caps.value(QStringLiteral("1.0")).toObject().contains(QStringLiteral("inlineCatalogs"))); }
        else QVERIFY(caps.isEmpty());
    }
#endif
    void discoveryVersionFallback_data();
    void discoveryVersionFallback();
    void versionErrorNeverResends_data();
    void versionErrorNeverResends();
    void requiredExtensionOnTextAndControl();
    void authRequiredOpenStream();
    void nonStreamingCardReason()
    {
        Server server;
        server.handler = [&](const Server::Request &r) {
            auto card = object(R"({"protocolVersion":"0.3.0","preferredTransport":"JSONRPC","capabilities":{"streaming":false}})");
            card.insert(QStringLiteral("url"), server.url(QStringLiteral("/rpc")).toString());
            Server::respond(r, json(card));
        };
        MessageProcessor processor;
        A2aSession session(processor, server.options());
        QSignalSpy failure(&session, &A2aSession::failure);
        session.open();
        QTRY_COMPARE(session.state(), A2aSession::Failed);
        QCOMPARE(failure.size(), 1);
        QCOMPARE(failure.at(0).at(1).value<A2aSession::Layer>(), A2aSession::Binding);
        QCOMPARE(failure.at(0).at(2).toInt(), int(Error::UnsupportedStreaming));
        QCOMPARE(failure.at(0).at(3).toString(), QStringLiteral("Agent does not support streaming"));
        QCOMPARE(server.requests.size(), 1);
        session.close();
    }
    void closeRevokesAndReopen()
    {
        Server server; server.handler = [&](const Server::Request &r) {
            if (r.method == "GET") { server.card(r); return; }
            QVERIFY(!r.body.contains("old-secret"));
            Server::respond(r, Server::rpc(r, message({textPart(QStringLiteral("new"))})));
        };
        MessageProcessor p({Catalog::basic(QStringLiteral("basic"))}); A2aSession session(p, server.options());
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready);
        p.processMessages(object(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic","sendDataModel":true}})"));
        p.processMessages(object(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","value":{"secret":"old-secret"}}})"));
        const auto oldContext = session.contextId(); session.close(); QVERIFY(p.model().surfaceIds().isEmpty());
        session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); QVERIFY(session.contextId() != oldContext);
        QSignalSpy done(&session, &A2aSession::turnFinished); session.sendText(QStringLiteral("fresh")); QTRY_COMPARE(done.size(), 1);
    }
};
#ifndef Q_MOC_RUN
void SessionTest::discoveryVersionFallback_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("explicit-http400") << 0; QTest::newRow("explicit-http200") << 1;
    QTest::newRow("malformed") << 2; QTest::newRow("unauthorized") << 3;
    QTest::newRow("other-rpc-error") << 4; QTest::newRow("second-version-error") << 5;
    QTest::newRow("unsupported-card-version") << 6;
}
void SessionTest::discoveryVersionFallback()
{
    QFETCH(int, mode); Server server; int reads = 0;
    server.handler = [&](const Server::Request &r) {
        QVERIFY(r.method == "GET"); ++reads;
        QVERIFY(!r.headers.toLower().contains("authorization:"));
        QVERIFY(r.headers.toLower().contains(reads == 1 ? "a2a-version: 1.0" : "a2a-version: 0.3"));
        if (reads == 2 && mode != 5) { server.card(r); return; }
        if (mode == 2) { Server::respond(r, "{", "application/json", 400); return; }
        if (mode == 6) {
            Server::respond(r, R"({"capabilities":{"streaming":true},"supportedInterfaces":[{"protocolBinding":"JSONRPC","protocolVersion":"9.0","url":"https://example.test/rpc"}]})"); return;
        }
        const int error = mode == 4 ? -32008 : -32009;
        Server::respond(r, json({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), QJsonValue::Null},
            {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), error}, {QStringLiteral("message"), QStringLiteral("remote secret")}}}}),
            "application/json", mode == 3 ? 401 : mode == 1 ? 200 : 400);
    };
    MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy failure(&session, &A2aSession::failure);
    session.open(); QTRY_COMPARE(session.state(), mode < 2 ? A2aSession::Ready : A2aSession::Failed);
    QCOMPARE(reads, mode < 2 || mode == 5 ? 2 : 1);
    QCOMPARE(failure.size(), mode < 2 ? 0 : 1);
    if (!failure.isEmpty()) QVERIFY(!failure[0][3].toString().contains(QStringLiteral("secret")));
}
void SessionTest::versionErrorNeverResends_data()
{
    QTest::addColumn<int>("code"); QTest::newRow("unsupported-version") << -32009; QTest::newRow("unknown-method") << -32601;
}
void SessionTest::versionErrorNeverResends()
{
    QFETCH(int, code); Server server; int posts = 0;
    server.handler = [&](const Server::Request &r) {
        if (r.method == "GET") { server.card(r); return; }
        ++posts;
        const auto body = QJsonDocument::fromJson(r.body).object();
        Server::respond(r, json({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), body.value(QStringLiteral("id"))},
            {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), QStringLiteral("remote secret")},
                {QStringLiteral("data"), QJsonArray{object(R"({"@type":"type.googleapis.com/lf.a2a.v1.VersionNotSupportedError","supportedVersions":["0.3"]})")}}}}}));
    };
    MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished), failure(&session, &A2aSession::failure);
    session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); QVERIFY(!session.sendText(QStringLiteral("send once")).isEmpty());
    QTRY_COMPARE(session.state(), A2aSession::Interrupted); QCOMPARE(posts, 1); QCOMPARE(server.requests.size(), 2);
    QCOMPARE(done.size(), 1); QCOMPARE(failure.size(), 1); QCOMPARE(failure[0][2].toInt(), code);
    QVERIFY(!failure[0][3].toString().contains(QStringLiteral("secret"))); QVERIFY(session.sendText(QStringLiteral("no retry")).isEmpty());
}
void SessionTest::requiredExtensionOnTextAndControl()
{
    if (!modernWire) return;
    Server server; QString context; int posts = 0;
    server.handler = [&](const Server::Request &r) {
        if (r.method == "GET") {
            auto card = object(R"({"supportedInterfaces":[],"capabilities":{"streaming":true,"extensions":[{"uri":"https://a2ui.org/a2a-extension/a2ui/v1.0","required":true}]}})");
            card.insert(QStringLiteral("supportedInterfaces"), QJsonArray{QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
                {QStringLiteral("protocolBinding"), QStringLiteral("JSONRPC")}, {QStringLiteral("url"), server.url(QStringLiteral("/rpc")).toString()},
                {QStringLiteral("tenant"), QStringLiteral("tenant")}}});
            Server::respond(r, json(card)); return;
        }
        ++posts;
        QVERIFY(r.headers.toLower().contains("a2a-extensions: https://a2ui.org/a2a-extension/a2ui/v1.0"));
        QVERIFY(!r.headers.toLower().contains("x-a2a-extensions:"));
        const auto raw = QJsonDocument::fromJson(r.wireBody).object();
        QCOMPARE(raw.value(QStringLiteral("params")).toObject().value(QStringLiteral("tenant")), QJsonValue(QStringLiteral("tenant")));
        if (posts == 1) {
            const auto msg = raw.value(QStringLiteral("params")).toObject().value(QStringLiteral("message")).toObject();
            QVERIFY(!msg.value(QStringLiteral("metadata")).toObject().contains(QStringLiteral("a2uiRendererCapabilities")));
            context = msg.value(QStringLiteral("contextId")).toString();
            Server::respond(r, Server::event(r, Server::status(r, QStringLiteral("input-required"))), "text/event-stream");
        } else {
            QCOMPARE(raw.value(QStringLiteral("method")), QJsonValue(QStringLiteral("CancelTask")));
            auto task = object(R"({"kind":"task","id":"t","status":{"state":"canceled"}})"); task.insert(QStringLiteral("contextId"), context);
            Server::respond(r, Server::rpc(r, task));
        }
    };
    MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished), failure(&session, &A2aSession::failure);
    session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); QVERIFY(!session.sendText(QStringLiteral("text only"), false).isEmpty());
    QTRY_COMPARE(done.size(), 1); QCOMPARE(session.state(), A2aSession::InputRequired); QVERIFY(session.cancelTask());
    QTRY_COMPARE(session.state(), A2aSession::Ready); QCOMPARE(posts, 2); QVERIFY(failure.isEmpty());
}
void SessionTest::authRequiredOpenStream()
{
    Server server; QPointer<QTcpSocket> stream;
    server.handler = [&](const Server::Request &r) {
        if (r.method == "GET") { server.card(r); return; }
        stream = r.socket;
        stream->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
        stream->write(Server::event(r, Server::status(r, QStringLiteral("auth-required"), true)));
    };
    MessageProcessor p; A2aSession session(p, server.options()); QSignalSpy done(&session, &A2aSession::turnFinished);
    session.open(); QTRY_COMPARE(session.state(), A2aSession::Ready); session.sendText(QStringLiteral("auth"));
    QTRY_COMPARE(done.size(), 1); QCOMPARE(done[0][1].value<A2aSession::Outcome>(), A2aSession::NeedsAuth);
    QCOMPARE(session.state(), A2aSession::AuthRequired); QVERIFY(session.sendText(QStringLiteral("blocked")).isEmpty());
    QTRY_VERIFY(!stream || stream->state() == QAbstractSocket::UnconnectedState); QCOMPARE(server.requests.size(), 2);
}
#endif
QTEST_GUILESS_MAIN(SessionTest)
#include "tst_session.moc"
