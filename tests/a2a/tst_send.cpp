// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QNetworkReply>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QtTest>
#include <a2a/a2asession.h>
#include <a2a/codec.h>
#include <core/datamodel/datacontext.h>
#include <core/processing/messageprocessor.h>
using namespace a2ui;
using namespace a2ui::a2a;
namespace {
QByteArray json(QJsonObject value)
{
    return QJsonDocument(value).toJson(QJsonDocument::Compact);
}
QJsonObject object(const char *text)
{
    return QJsonDocument::fromJson(text).object();
}
struct Server : QTcpServer {
    struct Request {
        QJsonObject body;
        QPointer<QTcpSocket> socket;
        QByteArray headers;
    };
    bool modern, streaming = false, omitStreaming = false;
    QList<Request> requests;
    QString context;
    std::function<void(const Request &)> handler;
    explicit Server(bool nativeWire)
        : modern(nativeWire)
    {
        if (!listen(QHostAddress::LocalHost))
            qFatal("Cannot listen");
        connect(this, &QTcpServer::newConnection, this, [this] {
            auto *socket = nextPendingConnection();
            auto bytes = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, this, [this, socket, bytes] {
                *bytes += socket->readAll();
                const auto end = bytes->indexOf("\r\n\r\n");
                if (end < 0)
                    return;
                const auto headers = bytes->first(end);
                qsizetype length = 0;
                for (const auto &line : headers.split('\n'))
                    if (line.toLower().startsWith("content-length:"))
                        length = line.mid(15).trimmed().toLongLong();
                if (bytes->size() < end + 4 + length)
                    return;
                disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
                Request request {
                    QJsonDocument::fromJson(bytes->mid(end + 4, length)).object(),
                    socket, headers
                };
                if (headers.startsWith("GET ")) {
                    QJsonObject caps { { QStringLiteral("extensions"),
                        QJsonArray { QJsonObject {
                            { QStringLiteral("uri"), extensionUri() } } } } };
                    if (!omitStreaming)
                        caps.insert(QStringLiteral("streaming"), streaming);
                    QJsonObject card { { QStringLiteral("capabilities"), caps } };
                    if (modern)
                        card.insert(QStringLiteral("supportedInterfaces"),
                            QJsonArray { QJsonObject {
                                { QStringLiteral("url"), url().toString() },
                                { QStringLiteral("protocolBinding"),
                                    QStringLiteral("JSONRPC") },
                                { QStringLiteral("protocolVersion"),
                                    QStringLiteral("1.0") } } });
                    else {
                        card.insert(QStringLiteral("url"), url().toString());
                        card.insert(QStringLiteral("protocolVersion"),
                            QStringLiteral("0.3.0"));
                    }
                    respond(request, json(card));
                    return;
                }
                requests.append(request);
                const auto message = request.body.value(QStringLiteral("params"))
                                         .toObject()
                                         .value(QStringLiteral("message"))
                                         .toObject();
                if (!message.isEmpty())
                    context = message.value(QStringLiteral("contextId")).toString();
                handler(request);
            });
        });
    }
    QUrl url() const
    {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/rpc").arg(serverPort()));
    }
    Options options() const
    {
        Options o;
        o.cardUrl = url();
        o.allowLoopbackHttp = true;
        return o;
    }
    QString send() const
    {
        return modern ? QStringLiteral("SendMessage")
                      : QStringLiteral("message/send");
    }
    QString get() const
    {
        return modern ? QStringLiteral("GetTask") : QStringLiteral("tasks/get");
    }
    QString cancel() const
    {
        return modern ? QStringLiteral("CancelTask")
                      : QStringLiteral("tasks/cancel");
    }
    QString stream() const
    {
        return modern ? QStringLiteral("SendStreamingMessage")
                      : QStringLiteral("message/stream");
    }
    int count(QString method) const
    {
        int n = 0;
        for (const auto &r : requests)
            n += r.body.value(QStringLiteral("method")) == method;
        return n;
    }
    static void respond(const Request &r, QByteArray bytes, int status = 200,
        QByteArray mime = "application/json",
        QByteArray extra = {})
    {
        if (!r.socket)
            return;
        r.socket->write("HTTP/1.1 " + QByteArray::number(status) + " Response\r\nContent-Type: " + mime + "\r\n" + extra + "Content-Length: " + QByteArray::number(bytes.size()) + "\r\nConnection: close\r\n\r\n" + bytes);
        r.socket->disconnectFromHost();
    }
    QJsonObject message(QJsonArray parts,
        QString id = QStringLiteral("m")) const
    {
        QJsonObject m { { QStringLiteral("messageId"), id },
            { QStringLiteral("contextId"), context },
            { QStringLiteral("role"), modern ? QStringLiteral("ROLE_AGENT") : QStringLiteral("agent") },
            { QStringLiteral("parts"), parts } };
        if (!modern)
            m.insert(QStringLiteral("kind"), QStringLiteral("message"));
        return m;
    }
    QJsonObject task(QString state, QJsonObject message = {}) const
    {
        QJsonObject status { { QStringLiteral("state"),
            modern ? QStringLiteral("TASK_STATE_") + state.toUpper().replace(QLatin1Char('-'), QLatin1Char('_'))
                   : state } };
        if (!message.isEmpty())
            status.insert(QStringLiteral("message"), message);
        QJsonObject task { { QStringLiteral("id"), QStringLiteral("t") },
            { QStringLiteral("contextId"), context },
            { QStringLiteral("status"), status } };
        if (!modern)
            task.insert(QStringLiteral("kind"), QStringLiteral("task"));
        return task;
    }
    void reply(const Request &r, QJsonObject value, bool isTask = false,
        bool sse = false) const
    {
        const auto method = r.body.value(QStringLiteral("method"));
        if (modern && (method == send() || method == stream()))
            value = {
                { isTask ? QStringLiteral("task") : QStringLiteral("message"), value }
            };
        auto bytes = json({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
            { QStringLiteral("id"), r.body.value(QStringLiteral("id")) },
            { QStringLiteral("result"), value } });
        respond(r, sse ? "data: " + bytes + "\n\n" : bytes, 200,
            sse ? "text/event-stream" : "application/json");
    }
    QJsonObject text(QString text) const
    {
        return textPart(text, modern ? WireVersion::V10 : WireVersion::V03);
    }
    QJsonObject data(QJsonObject data) const
    {
        return dataPart(data, modern ? WireVersion::V10 : WireVersion::V03);
    }
};
} // namespace
class SendTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase_data()
    {
        QTest::addColumn<bool>("modern");
        QTest::newRow("0.3") << false;
        QTest::newRow("1.0") << true;
    }
    void replies_data()
    {
        QTest::addColumn<int>("mode");
        QTest::newRow("message") << 0;
        QTest::newRow("terminal-task") << 1;
        QTest::newRow("missing-streaming") << 2;
        QTest::newRow("quiet-send") << 3;
    }
    void replies()
    {
        QFETCH_GLOBAL(bool, modern);
        QFETCH(int, mode);
        Server server(modern);
        server.omitStreaming = mode == 2;
        server.handler = [&](const Server::Request &r) {
            QCOMPARE(r.body.value(QStringLiteral("method")),
                QJsonValue(server.send()));
            auto send = [&, r] {
                auto m = server.message({ server.text(QStringLiteral("done")) });
                server.reply(
                    r, mode == 1 ? server.task(QStringLiteral("completed"), m) : m,
                    mode == 1);
            };
            if (mode == 3)
                QTimer::singleShot(1000, &server, send);
            else
                send();
        };
        auto options = server.options();
        if (mode == 3) {
            options.headerTimeoutMs = 500;
            options.idleTimeoutMs = 500;
            options.totalTimeoutMs = 3000;
        }
        MessageProcessor p;
        A2aSession session(p, options);
        QSignalSpy done(&session, &A2aSession::turnFinished),
            text(&session, &A2aSession::textReceived),
            failures(&session, &A2aSession::failure);
        session.open();
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        QVERIFY(!session.sendText(QStringLiteral("hi")).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000);
        QCOMPARE(done[0][1].value<A2aSession::Outcome>(), A2aSession::Completed);
        QCOMPARE(text.size(), 1);
        QCOMPARE(text[0][1].toString(), QStringLiteral("done"));
        QCOMPARE(failures.size(), 0);
        QCOMPARE(server.count(server.send()), 1);
        for (auto *timer : session.findChildren<QTimer *>())
            QVERIFY(!timer->isActive());
    }
    void polling()
    {
        QFETCH_GLOBAL(bool, modern);
        Server server(modern);
        int polls = 0;
        server.handler = [&](const Server::Request &r) {
            const bool get = r.body.value(QStringLiteral("method")) == server.get();
            if (get)
                ++polls;
            auto h = server.message(
                { server.text(QStringLiteral("history")),
                    server.data(object(
                        R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic"}})")) },
                QStringLiteral("same"));
            QJsonArray parts {
                server.text(QStringLiteral("artifact")),
                server.data(object(
                    R"({"version":"1.0","updateDataModel":{"surfaceId":"s","value":{"n":1}}})"))
            };
            if (polls > 0)
                parts.append(server.text(QStringLiteral("new-artifact")));
            auto s = server.message({ server.text(QStringLiteral("status")) },
                QStringLiteral("status"));
            if (polls == 2) {
                auto ps = s.value(QStringLiteral("parts")).toArray();
                ps.append(server.text(QStringLiteral("complete")));
                s.insert(QStringLiteral("parts"), ps);
            }
            auto task = server.task(polls == 2 ? QStringLiteral("completed")
                : polls == 0 ? QStringLiteral("submitted") : QStringLiteral("working"), s);
            task.insert(QStringLiteral("history"), QJsonArray { h });
            task.insert(QStringLiteral("artifacts"),
                QJsonArray { QJsonObject {
                    { QStringLiteral("artifactId"), QStringLiteral("same") },
                    { QStringLiteral("parts"), parts } } });
            server.reply(r, task, true);
        };
        MessageProcessor p({ Catalog::basic(QStringLiteral("basic")) });
        A2aSession session(p, server.options());
        QSignalSpy text(&session, &A2aSession::textReceived),
            done(&session, &A2aSession::turnFinished),
            failures(&session, &A2aSession::failure);
        session.open();
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        session.sendText(QStringLiteral("hi"));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000);
        QCOMPARE(polls, 2);
        QCOMPARE(server.count(server.send()), 1);
        QSet<QString> requestIds;
        for (const auto &request : server.requests) {
            const auto id = request.body.value(QStringLiteral("id")).toString();
            QVERIFY(!id.isEmpty());
            QVERIFY(!requestIds.contains(id));
            requestIds.insert(id);
        }
        QStringList received;
        for (const auto &row : text)
            received.append(row[1].toString());
        QCOMPARE(
            received,
            QStringList({ QStringLiteral("history"), QStringLiteral("artifact"),
                QStringLiteral("status"), QStringLiteral("new-artifact"),
                QStringLiteral("complete") }));
        QVERIFY(p.model().surface(u"s"));
        DataContext data(p.model().surface(u"s")->dataModel(), {},
            *p.model().surface(u"s"));
        QCOMPARE(data.get(u"/n"), QJsonValue(1));
        QCOMPARE(failures.size(), 0);
        session.close();
        QVERIFY(p.model().surfaceIds().isEmpty());
    }
    void deadlineAndCancellation_data()
    {
        QTest::addColumn<bool>("cancel");
        QTest::newRow("deadline") << false;
        QTest::newRow("cancel") << true;
    }
    void deadlineAndCancellation()
    {
        QFETCH_GLOBAL(bool, modern);
        QFETCH(bool, cancel);
        Server server(modern);
        server.handler = [&](const Server::Request &r) {
            server.reply(
                r,
                server.task(r.body.value(QStringLiteral("method")) == server.cancel()
                        ? QStringLiteral("canceled")
                        : QStringLiteral("working")),
                true);
        };
        auto options = server.options();
        options.totalTimeoutMs = 1000;
        MessageProcessor p;
        A2aSession session(p, options);
        QSignalSpy done(&session, &A2aSession::turnFinished),
            failures(&session, &A2aSession::failure);
        session.open();
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        session.sendText(QStringLiteral("hi"));
        QTRY_VERIFY(!session.taskId().isEmpty());
        if (cancel) {
            QVERIFY(session.cancelTask());
            QTRY_COMPARE(done.size(), 1);
            QCOMPARE(done[0][1].value<A2aSession::Outcome>(), A2aSession::Cancelled);
            QCOMPARE(session.state(), A2aSession::Ready);
        } else {
            QTRY_COMPARE_WITH_TIMEOUT(session.state(), A2aSession::Interrupted, 5000);
            QCOMPARE(done.size(), 1);
            QCOMPARE(done[0][1].value<A2aSession::Outcome>(), A2aSession::Incomplete);
            QCOMPARE(failures.size(), 1);
            QCOMPARE(failures[0][2].toInt(), int(QNetworkReply::TimeoutError));
        }
        QCOMPARE(server.count(server.send()), 1);
        QVERIFY(server.count(server.get()) <= 3);
        QTest::qWait(300);
        QCOMPARE(done.size(), 1);
    }
    void inputAndAction_data()
    {
        QTest::addColumn<bool>("action");
        QTest::newRow("action") << true;
        QTest::newRow("text-reply") << false;
    }
    void inputAndAction()
    {
        QFETCH_GLOBAL(bool, modern);
        QFETCH(bool, action);
        Server server(modern);
        int sends = 0;
        server.handler = [&](const Server::Request &r) {
            QCOMPARE(r.body.value(QStringLiteral("method")),
                QJsonValue(server.send()));
            ++sends;
            if (sends == 1)
                server.reply(
                    r,
                    server.task(
                        QStringLiteral("input-required"),
                        server.message({ server.data(object(
                            R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"basic","sendDataModel":true}})")) })),
                    true);
            else {
                const auto msg = r.body.value(QStringLiteral("params"))
                                     .toObject()
                                     .value(QStringLiteral("message"))
                                     .toObject();
                QCOMPARE(msg.value(QStringLiteral("taskId")),
                    QJsonValue(QStringLiteral("t")));
                server.reply(r, server.task(QStringLiteral("completed")), true);
            }
        };
        MessageProcessor p({ Catalog::basic(QStringLiteral("basic")) });
        A2aSession session(p, server.options());
        QSignalSpy done(&session, &A2aSession::turnFinished);
        session.open();
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        session.sendText(QStringLiteral("hi"));
        QTRY_COMPARE(session.state(), A2aSession::InputRequired);
        QCOMPARE(done.size(), 1);
        auto *surface = p.model().surface(u"s");
        QVERIFY(surface);
        if (action)
            QVERIFY(surface->dispatchAction(
                object(R"({"event":{"name":"ok"}})"), QStringLiteral("source"), {},
                QStringLiteral("/"), {}, ActivationIntent::UserGesture));
        else
            QVERIFY(!session.replyToInput(session.taskId(), QStringLiteral("answer"))
                    .isEmpty());
        QTRY_COMPARE(done.size(), 2);
        QCOMPARE(session.state(), A2aSession::Ready);
        QCOMPARE(sends, 2);
    }
    void selection_data()
    {
        QTest::addColumn<bool>("advertised");
        QTest::addColumn<int>("overrideMode");
        QTest::addColumn<bool>("stream");
        QTest::newRow("automatic-stream")
            << true << int(Options::Automatic) << true;
        QTest::newRow("force-stream") << false << int(Options::Streaming) << true;
        QTest::newRow("force-send") << true << int(Options::NonStreaming) << false;
    }
    void selection()
    {
        QFETCH_GLOBAL(bool, modern);
        QFETCH(bool, advertised);
        QFETCH(int, overrideMode);
        QFETCH(bool, stream);
        Server server(modern);
        server.streaming = advertised;
        server.handler = [&](const Server::Request &r) {
            QCOMPARE(r.body.value(QStringLiteral("method")),
                QJsonValue(stream ? server.stream() : server.send()));
            server.reply(r, server.message({ server.text(QStringLiteral("ok")) }),
                false, stream);
        };
        auto options = server.options();
        options.messageMode = Options::MessageMode(overrideMode);
        MessageProcessor p;
        A2aSession session(p, options);
        QSignalSpy done(&session, &A2aSession::turnFinished);
        session.open();
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        session.sendText(QStringLiteral("hi"));
        QTRY_COMPARE(done.size(), 1);
        QCOMPARE(session.state(), A2aSession::Ready);
    }
    void pollFailures_data()
    {
        QTest::addColumn<int>("mode");
        QTest::newRow("redirect") << 0;
        QTest::newRow("auth") << 1;
        QTest::newRow("wrong-task") << 2;
        QTest::newRow("changed-message") << 3;
        QTest::newRow("network") << 4;
    }
    void pollFailures()
    {
        QFETCH_GLOBAL(bool, modern);
        QFETCH(int, mode);
        Server server(modern), other(modern);
        server.handler = [&](const Server::Request &r) {
            if (r.body.value(QStringLiteral("method")) == server.send()) {
                server.reply(r,
                    server.task(QStringLiteral("working"),
                        server.message({ server.text(
                            QStringLiteral("original")) })),
                    true);
                return;
            }
            QCOMPARE(r.body.value(QStringLiteral("method")),
                QJsonValue(server.get()));
            if (mode == 0) {
                Server::respond(r, {}, 307, "application/json",
                    "Location: " + other.url().toEncoded() + "\r\n");
                return;
            }
            if (mode == 1) {
                Server::respond(r, {}, 401);
                return;
            }
            if (mode == 4) {
                r.socket->abort();
                return;
            }
            auto task = server.task(QStringLiteral("completed"),
                server.message({ server.text(
                    mode == 3 ? QStringLiteral("changed")
                              : QStringLiteral("original")) }));
            if (mode == 2)
                task.insert(QStringLiteral("id"), QStringLiteral("different"));
            server.reply(r, task, true);
        };
        MessageProcessor p;
        A2aSession session(p, server.options());
        QSignalSpy done(&session, &A2aSession::turnFinished),
            failures(&session, &A2aSession::failure);
        session.open();
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        session.sendText(QStringLiteral("effect"));
        QTRY_COMPARE(session.state(), A2aSession::Interrupted);
        QCOMPARE(done.size(), 1);
        QCOMPARE(failures.size(), 1);
        QCOMPARE(server.count(server.send()), 1);
        QCOMPARE(server.count(server.get()), 1);
        QCOMPARE(other.requests.size(), 0);
        if (mode < 2) {
            QCOMPARE(failures[0][1].value<A2aSession::Layer>(), A2aSession::Http);
            QCOMPARE(failures[0][2].toInt(), mode == 0 ? 307 : 401);
        } else if (mode < 4) {
            QCOMPARE(failures[0][1].value<A2aSession::Layer>(), A2aSession::Binding);
            QCOMPARE(failures[0][2].toInt(), int(Error::IdentityConflict));
        } else
            QCOMPARE(failures[0][1].value<A2aSession::Layer>(), A2aSession::Network);
    }
    void deletionDuringPoll()
    {
        QFETCH_GLOBAL(bool, modern);
        Server server(modern);
        server.handler = [&](const Server::Request &r) {
            if (r.body.value(QStringLiteral("method")) == server.send())
                server.reply(r, server.task(QStringLiteral("working")), true);
            else
                server.reply(
                    r,
                    server.task(
                        QStringLiteral("completed"),
                        server.message(
                            { server.text(QStringLiteral("delete")),
                                server.data(object(
                                    R"({"version":"1.0","createSurface":{"surfaceId":"late","catalogId":"basic"}})")) })),
                    true);
        };
        auto processor = std::make_unique<MessageProcessor>();
        auto session = std::make_unique<A2aSession>(*processor, server.options());
        bool deleted = false;
        connect(session.get(), &A2aSession::textReceived, &server, [&] {
            session.reset();
            processor.reset();
            deleted = true;
        });
        session->open();
        QTRY_COMPARE(session->state(), A2aSession::Ready);
        session->sendText(QStringLiteral("hi"));
        QTRY_VERIFY(deleted);
        QTest::qWait(300);
        QCOMPARE(server.count(server.send()), 1);
        QCOMPARE(server.count(server.get()), 1);
    }
    void invalidMode()
    {
        MessageProcessor p;
        Options o;
        o.messageMode = Options::MessageMode(99);
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, A2aSession(p, o));
    }
    void userEchoIsNotCompletion()
    {
        QFETCH_GLOBAL(bool, modern);
        Server server(modern);
        server.handler = [&](const Server::Request &r) {
            auto value = server.message({ server.text(QStringLiteral("echo")) });
            value.insert(QStringLiteral("role"), modern ? QStringLiteral("ROLE_USER") : QStringLiteral("user"));
            server.reply(r, value);
        };
        MessageProcessor p;
        A2aSession session(p, server.options());
        QSignalSpy done(&session, &A2aSession::turnFinished),
            failures(&session, &A2aSession::failure);
        session.open();
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        session.sendText(QStringLiteral("hi"));
        QTRY_COMPARE(session.state(), A2aSession::Interrupted);
        QCOMPARE(done.size(), 1);
        QCOMPARE(done[0][1].value<A2aSession::Outcome>(), A2aSession::Incomplete);
        QCOMPARE(failures.size(), 1);
        QCOMPARE(failures[0][2].toInt(), int(Error::Malformed));
        QCOMPARE(server.count(server.send()), 1);
        QCOMPARE(server.count(server.get()), 0);
    }
    void noReplay()
    {
        QFETCH_GLOBAL(bool, modern);
        Server server(modern);
        server.handler = [](const Server::Request &r) { r.socket->abort(); };
        MessageProcessor p;
        A2aSession session(p, server.options());
        QSignalSpy done(&session, &A2aSession::turnFinished);
        session.open();
        QTRY_COMPARE(session.state(), A2aSession::Ready);
        session.sendText(QStringLiteral("effect"));
        QTRY_COMPARE(session.state(), A2aSession::Interrupted);
        QCOMPARE(done.size(), 1);
        QCOMPARE(server.requests.size(), 1);
    }
};
QTEST_GUILESS_MAIN(SendTest)
#include "tst_send.moc"
