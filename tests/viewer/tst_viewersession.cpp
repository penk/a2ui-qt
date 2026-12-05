// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "viewersession.h"
#include "jsonlines.h"
#include <QtTest/QTest>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QFile>
#include <QAbstractItemModelTester>
#include <QJsonDocument>
#include <QRegularExpression>
#include <utility>
#if A2UI_HAS_A2A
#include <a2a/codec.h>
#include <QTcpServer>
#include <QTcpSocket>
#endif

class ViewerTestTransport final : public a2ui::transport::Transport {
public:
    bool send(const QJsonObject &) override { return m_connected; }
    void close() override { if (std::exchange(m_connected, false)) emit disconnected(); }
    bool isConnected() const override { return m_connected; }
    qint64 pendingBytes() const override { return 0; }
    void deliver(QJsonObject value) { emit received(std::move(value)); }
private:
    bool m_connected = true;
};

class ViewerSessionTest : public QObject
{
    Q_OBJECT
private slots:
    void multipleSurfaces_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<bool>("checkActions");
        QTest::newRow("transport") << QStringLiteral("transport") << false;
        QTest::newRow("replay") << QStringLiteral("replay") << false;
#if A2UI_HAS_A2A
        QTest::newRow("a2a") << QStringLiteral("a2a") << false;
        QTest::newRow("a2a-actions") << QStringLiteral("a2a") << true;
#endif
    }
    void multipleSurfaces()
    {
        QFETCH(QString, mode);
        QFETCH(bool, checkActions);
        Q_UNUSED(checkActions);
        const bool live = mode != QLatin1String("replay");
#if A2UI_HAS_A2A
        QPointer<QTcpSocket> stream;
        QJsonValue requestId;
        QJsonValue contextId;
        QList<QJsonObject> outboundActions;
        QTcpServer server;
        if (mode == QLatin1String("a2a")) {
            QVERIFY(server.listen(QHostAddress::LocalHost));
            connect(&server, &QTcpServer::newConnection, &server, [&] {
                auto *socket = server.nextPendingConnection();
                auto bytes = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, &server, [&, socket, bytes] {
                    bytes->append(socket->readAll());
                    const auto end = bytes->indexOf("\r\n\r\n");
                    if (end < 0) return;
                    qsizetype length = 0;
                    for (const auto &line : bytes->first(end).split('\n'))
                        if (line.toLower().startsWith("content-length:")) length = line.sliced(15).trimmed().toLongLong();
                    if (bytes->size() < end + 4 + length) return;
                    disconnect(socket, &QTcpSocket::readyRead, &server, nullptr);
                    if (bytes->startsWith("GET ")) {
                        QJsonObject card{{"protocolVersion", "0.3.0"},
                            {"url", QStringLiteral("http://127.0.0.1:%1/rpc").arg(server.serverPort())},
                            {"capabilities", QJsonObject{{"streaming", true}, {"extensions", QJsonArray{QJsonObject{
                                {"uri", "https://a2ui.org/a2a-extension/a2ui/v1.0"}}}}}}};
                        const auto body = QJsonDocument(card).toJson(QJsonDocument::Compact);
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                                      + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                        socket->disconnectFromHost();
                    } else {
                        const auto request = QJsonDocument::fromJson(bytes->sliced(end + 4, length)).object();
                        const auto parts = request.value(QStringLiteral("params")).toObject()
                            .value(QStringLiteral("message")).toObject().value(QStringLiteral("parts")).toArray();
                        for (const auto &part : parts) {
                            const auto data = part.toObject().value(QStringLiteral("data")).toObject();
                            if (data.contains(QStringLiteral("action"))) outboundActions.append(data);
                        }
                        if (!outboundActions.isEmpty()) {
                            const QJsonObject reply{{"jsonrpc", "2.0"}, {"id", request.value(QStringLiteral("id"))},
                                {"result", QJsonObject{{"kind", "message"}, {"role", "agent"},
                                    {"messageId", QStringLiteral("reply-%1").arg(outboundActions.size())},
                                    {"parts", QJsonArray{a2ui::a2a::textPart(QStringLiteral("Received"))}}}}};
                            const auto body = QJsonDocument(reply).toJson(QJsonDocument::Compact);
                            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                                          + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                            socket->disconnectFromHost();
                            return;
                        }
                        requestId = request.value(QStringLiteral("id"));
                        contextId = request.value(QStringLiteral("params")).toObject()
                            .value(QStringLiteral("message")).toObject().value(QStringLiteral("contextId"));
                        stream = socket;
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
                    }
                });
            });
        }
#endif
        ViewerTestTransport transport;
        ViewerSession session;
        const auto create = [](const QString &id) {
            return QJsonObject{{"version", "1.0"}, {"createSurface", QJsonObject{
                {"surfaceId", id}, {"catalogId", a2ui::Catalog::basic().api().id()},
                {"dataModel", QJsonObject{{"title", id}}}}}};
        };
        const QJsonArray script{
            create(QStringLiteral("stub-notice")), create(QStringLiteral("default")),
            QJsonObject{{"version", "1.0"}, {"updateDataModel", QJsonObject{
                {"surfaceId", "default"}, {"path", "/title"}, {"value", "Restaurants"}}}},
            create(QStringLiteral("booking-form")), create(QStringLiteral("confirmation"))};
        if (mode == QLatin1String("transport")) {
            session.connectTransport(transport);
            transport.deliver(QJsonObject{{"binding", "a2ui-qt/1"}, {"type", "hello"}, {"metadata", QJsonObject{
                {"a2uiAgentCapabilities", QJsonObject{{"1.0", QJsonObject{{"acceptsInlineCatalogs", false}}}}}}}});
        }
#if A2UI_HAS_A2A
        else if (mode == QLatin1String("a2a")) {
            a2ui::a2a::Options options;
            options.cardUrl = QUrl(QStringLiteral("http://127.0.0.1:%1/.well-known/agent-card.json").arg(server.serverPort()));
            options.allowLoopbackHttp = true;
            session.connectA2a(options, QStringLiteral("Find restaurants"));
            QTRY_VERIFY(stream);
        }
#endif
        else {
            QVERIFY(session.loadDocument(script));
        }
        const auto deliver = [&](int index) {
            if (mode == QLatin1String("transport")) {
                transport.deliver(QJsonObject{{"binding", "a2ui-qt/1"}, {"type", "message"},
                    {"metadata", QJsonObject{}}, {"message", script.at(index)}});
            }
#if A2UI_HAS_A2A
            else if (mode == QLatin1String("a2a")) {
                const QJsonObject message{{"kind", "message"}, {"role", "agent"},
                    {"messageId", QString::number(index)}, {"parts", QJsonArray{a2ui::a2a::dataPart(script.at(index).toObject())}}};
                const QJsonObject result{{"kind", "status-update"}, {"contextId", contextId}, {"taskId", "t"},
                    {"final", false}, {"status", QJsonObject{{"state", "working"}, {"message", message}}}};
                QSignalSpy dataChanged(&session, &ViewerSession::dataChanged);
                stream->write("data: " + QJsonDocument(QJsonObject{{"jsonrpc", "2.0"},
                    {"id", requestId}, {"result", result}}).toJson(QJsonDocument::Compact) + "\n\n");
                QTRY_VERIFY(!dataChanged.isEmpty());
                QTRY_COMPARE(session.surfaceIds().size(), index < 2 ? index + 1 : index);
            }
#endif
            else {
                QVERIFY(session.step());
            }
        };
        deliver(0);
        QCOMPARE(session.activeSurfaceId(), QStringLiteral("stub-notice"));
        deliver(1);
        QCOMPARE(session.surfaceIds().size(), 2);
        QCOMPARE(session.activeSurfaceId(), live ? QStringLiteral("default") : QStringLiteral("stub-notice"));
        session.setActiveSurfaceId(QStringLiteral("stub-notice"));
        deliver(2);
        QCOMPARE(session.activeSurfaceId(), QStringLiteral("stub-notice"));
        QCOMPARE(QJsonDocument::fromJson(session.dataJson().toUtf8()).object().value(QStringLiteral("title")).toString(),
                 QStringLiteral("stub-notice"));
        deliver(3);
        QCOMPARE(session.activeSurfaceId(), live ? QStringLiteral("booking-form") : QStringLiteral("stub-notice"));
        session.setActiveSurfaceId(QStringLiteral("default"));
        deliver(4);
        QCOMPARE(session.activeSurfaceId(), live ? QStringLiteral("confirmation") : QStringLiteral("default"));
        QCOMPARE(session.surfaceIds().size(), 4);
        QCOMPARE(session.errorCount(), 0);
#if A2UI_HAS_A2A
        if (checkActions) {
            const QJsonObject completed{{"kind", "status-update"}, {"contextId", contextId},
                {"taskId", "t"}, {"final", true}, {"status", QJsonObject{{"state", "completed"}}}};
            stream->write("data: " + QJsonDocument(QJsonObject{{"jsonrpc", "2.0"},
                {"id", requestId}, {"result", completed}}).toJson(QJsonDocument::Compact) + "\n\n");
            stream->disconnectFromHost();
            QTRY_COMPARE(session.connectionStatus(), QStringLiteral("Ready"));
            QCOMPARE(session.actionCount(), 0);
            QSignalSpy actionsChanged(&session, &ViewerSession::actionsChanged);
            const QStringList names{QStringLiteral("bookNow"), QStringLiteral("submitReservation")};
            const QStringList surfaces{QStringLiteral("default"), QStringLiteral("booking-form")};
            const QStringList restaurants{QStringLiteral("Pier"), QStringLiteral("Harbor")};
            for (int i = 0; i < names.size(); ++i) {
                session.setActiveSurfaceId(surfaces.at(i));
                QVERIFY(session.surface());
                session.surface()->dataModel().set(a2ui::JsonPointer::parse(u"/restaurant"), restaurants.at(i));
                QVERIFY(session.surface()->dispatchAction(QJsonObject{{"event", QJsonObject{
                    {"name", names.at(i)}, {"context", QJsonObject{
                        {"restaurant", QJsonObject{{"@path", "/restaurant"}}}}}}}}, QStringLiteral("root")));
                QTRY_COMPARE(outboundActions.size(), i + 1);
                QTRY_COMPARE(session.connectionStatus(), QStringLiteral("Ready"));
            }
            QCOMPARE(session.actionCount(), 2);
            QCOMPARE(actionsChanged.size(), 2);
            const QRegularExpression title(QStringLiteral("^\\d{2}:\\d{2}:\\d{2}\\.\\d{3}  ·  Resolved action$"));
            for (int i = 0; i < names.size(); ++i) {
                const auto row = session.actions()->index(i, 0);
                QVERIFY(title.match(session.actions()->data(row, ViewerRecords::Title).toString()).hasMatch());
                const auto logged = QJsonDocument::fromJson(session.actions()->data(row, ViewerRecords::Detail).toString().toUtf8()).object();
                a2ui::validateOutbound(logged);
                QCOMPARE(logged, outboundActions.at(i));
                const auto action = logged.value(QStringLiteral("action")).toObject();
                QCOMPARE(action.value(QStringLiteral("name")).toString(), names.at(i));
                QCOMPARE(action.value(QStringLiteral("surfaceId")).toString(), surfaces.at(i));
                QCOMPARE(action.value(QStringLiteral("context")).toObject(),
                         QJsonObject({{"restaurant", restaurants.at(i)}}));
            }
            QCOMPARE(session.errorCount(), 0);
        }
#endif
        session.reset();
        QVERIFY(!session.surface());
        QCOMPARE(session.actionCount(), 0);
        if (live) {
            QVERIFY(session.loadDocument(script));
            session.advance(session.total());
            QCOMPARE(session.activeSurfaceId(), QStringLiteral("stub-notice"));
        }
    }
    void boundedLiveLogs()
    {
        // Guards ViewerRecords::append(maximumRows), monotonic live message
        // numbering, and m_errorSerial (rowCount stops changing at the cap).
        ViewerTestTransport transport;
        ViewerSession session;
        session.connectTransport(transport);
        QAbstractItemModelTester messages(session.messages(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        QAbstractItemModelTester actions(session.actions(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        QAbstractItemModelTester errors(session.errors(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy messageRemovals(session.messages(), &QAbstractItemModel::rowsRemoved);
        QSignalSpy actionRemovals(session.actions(), &QAbstractItemModel::rowsRemoved);
        QSignalSpy errorRemovals(session.errors(), &QAbstractItemModel::rowsRemoved);
        transport.deliver(QJsonObject{{"binding", "a2ui-qt/1"}, {"type", "hello"}, {"metadata", QJsonObject{
            {"a2uiAgentCapabilities", QJsonObject{{"1.0", QJsonObject{{"acceptsInlineCatalogs", false}}}}}}}});
        const auto deliver = [&](QJsonObject message) {
            transport.deliver(QJsonObject{{"binding", "a2ui-qt/1"}, {"type", "message"}, {"metadata", QJsonObject{}}, {"message", message}});
        };
        deliver(QJsonObject{{"version", "1.0"}, {"createSurface", QJsonObject{
            {"surfaceId", "live"}, {"catalogId", a2ui::Catalog::basic().api().id()}}}});
        QVERIFY(session.surface());
        for (int i = 0; i < 1200; ++i) {
            deliver(QJsonObject{{"version", "1.0"}, {"updateDataModel", QJsonObject{
                {"surfaceId", "live"}, {"path", "/sequence"}, {"value", i}}}});
            session.surface()->dispatchAction(QJsonObject{{"event", QJsonObject{{"name", "entry"},
                {"context", QJsonObject{{"sequence", i}}}}}}, QStringLiteral("root"));
            session.reportViewerError(QStringLiteral("entry"), QString::number(i));
        }
        QCOMPARE(session.messages()->rowCount(), 1000);
        QCOMPARE(session.actionCount(), 1000);
        QCOMPARE(session.errorCount(), 1000);
        QVERIFY(!messageRemovals.isEmpty());
        QVERIFY(!actionRemovals.isEmpty());
        QVERIFY(!errorRemovals.isEmpty());
        QCOMPARE(session.processed(), 1201);
        QCOMPARE(session.total(), 1201);
        QCOMPARE(session.messages()->data(session.messages()->index(0, 0), ViewerRecords::Number).toInt(), 202);
        QCOMPARE(session.messages()->data(session.messages()->index(999, 0), ViewerRecords::Number).toInt(), 1201);
        QCOMPARE(session.errors()->data(session.errors()->index(0, 0), ViewerRecords::Detail).toString(), QStringLiteral("200"));
        QCOMPARE(session.errors()->data(session.errors()->index(999, 0), ViewerRecords::Detail).toString(), QStringLiteral("1199"));
        const auto actionSequence = [&](int row) {
            const auto detail = session.actions()->data(session.actions()->index(row, 0), ViewerRecords::Detail).toString();
            return QJsonDocument::fromJson(detail.toUtf8()).object().value(QStringLiteral("message")).toObject()
                .value(QStringLiteral("action")).toObject().value(QStringLiteral("context")).toObject()
                .value(QStringLiteral("sequence")).toInt(-1);
        };
        QCOMPARE(actionSequence(0), 200);
        QCOMPARE(actionSequence(999), 1199);
        QVERIFY(!session.step());
        session.reset();
        QCOMPARE(session.messages()->rowCount(), 0);
        QCOMPARE(session.actionCount(), 0);
        QCOMPARE(session.errorCount(), 0);
        QJsonArray invalid;
        for (int i = 0; i < 1005; ++i) invalid.append(QJsonObject{{"version", "1.0"}, {"updateDataModel", QJsonObject{
            {"surfaceId", "missing"}, {"value", QJsonObject{}}}}});
        QVERIFY(session.loadDocument(invalid));
        session.advance(session.total());
        QCOMPARE(session.errorCount(), 1000);
        QCOMPARE(session.messages()->data(session.messages()->index(1004, 0), ViewerRecords::State).toString(), QStringLiteral("error"));
    }
    void stepResetAndReplay()
    {
        ViewerSession session;
        QVERIFY(session.loadFile(QStringLiteral(A2UI_EXAMPLES "/scaffold-simple-login-form.json")));
        QCOMPARE(session.total(), 2);
        QCOMPARE(session.processed(), 0);
        QVERIFY(!session.surface());
        QVERIFY(session.step());
        QCOMPARE(session.processed(), 1);
        QVERIFY(session.surface());
        QCOMPARE(session.messages()->data(session.messages()->index(0, 0), ViewerRecords::State).toString(), QStringLiteral("processed"));
        QVERIFY(session.step());
        QVERIFY(!session.step());
        QCOMPARE(session.errorCount(), 0);
        QSignalSpy dataSpy(&session, &ViewerSession::dataChanged);
        session.surface()->dataModel().set(a2ui::JsonPointer::parse(u"/username"), QStringLiteral("gallery-user"));
        QVERIFY(dataSpy.count() > 0);
        QVERIFY(session.dataJson().contains(QStringLiteral("gallery-user")));
        session.reset();
        QVERIFY(!session.surface());
        QCOMPARE(session.processed(), 0);
        QCOMPARE(session.dataJson(), QStringLiteral("{}"));
        QCOMPARE(session.messages()->data(session.messages()->index(0, 0), ViewerRecords::State).toString(), QStringLiteral("pending"));
        session.advance(10);
        QCOMPARE(session.processed(), 2);
        QCOMPARE(session.errorCount(), 0);
        QVERIFY(!session.dataJson().contains(QStringLiteral("gallery-user")));
    }
    void errorsAndRecovery()
    {
        ViewerSession session;
        QVERIFY(session.loadDocument(QJsonArray{QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")},
            {QStringLiteral("updateDataModel"), QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("missing")},
            {QStringLiteral("value"), QJsonObject{}}}}}}));
        QVERIFY(session.step());
        QVERIFY(session.errorCount() > 0);
        QCOMPARE(session.messages()->data(session.messages()->index(0, 0), ViewerRecords::State).toString(), QStringLiteral("error"));
        session.reset();
        QCOMPARE(session.errorCount(), 0);
        QVERIFY(!session.loadDocument(QJsonObject{{QStringLiteral("messages"), 42}}));
        QVERIFY(session.errorCount() > 0);
        QVERIFY(!session.loadFile(QStringLiteral("/nonexistent/gallery.json")));
    }
    void scaffold_data()
    {
        QTest::addColumn<QString>("file");
        for (const auto &name : {"scaffold-simple-text", "scaffold-row-layout", "scaffold-complex-layout", "scaffold-interactive-button", "scaffold-simple-login-form"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }
    void scaffold()
    {
        QFETCH(QString, file);
        ViewerSession session;
        QVERIFY(session.loadFile(QStringLiteral(A2UI_EXAMPLES "/") + file + QStringLiteral(".json")));
        session.advance(session.total());
        QCOMPARE(session.processed(), session.total());
        QCOMPARE(session.errorCount(), 0);
        QVERIFY(session.surface());
    }
    void playFinishes()
    {
        ViewerSession session;
        QVERIFY(session.loadFile(QStringLiteral(A2UI_EXAMPLES "/scaffold-simple-text.json")));
        session.play();
        QVERIFY(session.playing());
        QTRY_COMPARE(session.processed(), session.total());
        QTRY_VERIFY(!session.playing());
        session.reset();
        session.play(); session.pause();
        QVERIFY(!session.playing());
    }
    void liveActionsAndSurfaceRemoval()
    {
        ViewerSession session;
        QVERIFY(session.loadFile(QStringLiteral(A2UI_EXAMPLES "/scaffold-interactive-button.json")));
        session.advance(session.total());
        auto *surface = session.surface();
        QVERIFY(surface);
        surface->dispatchAction(QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("example_action")},
            {QStringLiteral("context"), QJsonObject{{QStringLiteral("value"), 42}}}}}}, QStringLiteral("root"));
        QCOMPARE(session.actionCount(), 1);
        const auto action = session.actions()->data(session.actions()->index(0, 0), ViewerRecords::Detail).toString();
        QVERIFY(action.contains(QStringLiteral("example_action")));
        QVERIFY(action.contains(QStringLiteral("42")));
        session.reset();
        QCOMPARE(session.actionCount(), 0);
        QVERIFY(session.loadDocument(QJsonArray{
            QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("createSurface"), QJsonObject{
                {QStringLiteral("surfaceId"), QStringLiteral("transient")}, {QStringLiteral("catalogId"), QStringLiteral("https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json")}}}},
            QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("deleteSurface"), QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("transient")}}}}
        }));
        QVERIFY(session.step()); QVERIFY(session.surface());
        QVERIFY(session.step()); QVERIFY(!session.surface());
        QCOMPARE(session.surfaceIds().size(), 0);
        QCOMPARE(session.errorCount(), 0);
    }
    void jsonInspectorUpdates()
    {
        JsonLines lines;
        lines.setSource(QStringLiteral("{\n  \"value\": 123\n}\n"));
        QPersistentModelIndex first(lines.index(0)), removed(lines.index(2));
        QSignalSpy resets(&lines, &QAbstractItemModel::modelReset);
        QSignalSpy removals(&lines, &QAbstractItemModel::rowsRemoved);
        QSignalSpy insertions(&lines, &QAbstractItemModel::rowsInserted);
        lines.setSource(QStringLiteral("{}"));
        QVERIFY(first.isValid()); QVERIFY(!removed.isValid());
        QCOMPARE(first.data(Qt::UserRole + 3).toString(), QStringLiteral("{}"));
        QCOMPARE(lines.rowCount(), 1); QCOMPARE(lines.columns(), 2);
        QCOMPARE(removals.size(), 1); QCOMPARE(removals[0][1].toInt(), 1); QCOMPARE(removals[0][2].toInt(), 2);
        lines.setSource(QStringLiteral("{\n  \"value\": 456\n}\n"));
        QCOMPARE(lines.rowCount(), 3); QVERIFY(first.isValid());
        QCOMPARE(first.data(Qt::UserRole + 3).toString(), QStringLiteral("{"));
        QCOMPARE(lines.data(lines.index(1), Qt::UserRole + 3).toString(), QStringLiteral("  \"value\": 456"));
        QCOMPARE(lines.data(lines.index(2), Qt::UserRole + 2).toInt(), 3);
        QCOMPARE(insertions.size(), 1); QCOMPARE(insertions[0][1].toInt(), 1); QCOMPARE(insertions[0][2].toInt(), 2);
        lines.setSource({}); QCOMPARE(lines.rowCount(), 0); QVERIFY(!first.isValid());
        QCOMPARE(resets.size(), 0);
    }
    void discoveryAndEscaping()
    {
        ViewerSession session;
        session.discoverExamples(QStringLiteral(A2UI_EXAMPLES));
        QCOMPARE(session.samples()->rowCount(), 43);
        QCOMPARE(session.samples()->data(session.samples()->index(0, 0), ViewerRecords::Group).toString(), QStringLiteral("01  FOUNDATIONS"));
        session.search(QStringLiteral("scaffold-"));
        QCOMPARE(session.samples()->rowCount(), 7);
        session.search(QStringLiteral("No matching example"));
        QCOMPARE(session.samples()->rowCount(), 0);
        const auto escaped = JsonLines::highlight(QStringLiteral("{\"<img>\": \"&remote\"}"), false);
        QVERIFY(!escaped.contains(QStringLiteral("<img>")));
        QVERIFY(escaped.contains(QStringLiteral("&lt;img&gt;")));
        JsonLines lines;
        lines.setSource(QStringLiteral("{\n  \"value\": 123\n}\n"));
        QCOMPARE(lines.rowCount(), 3);
        QVERIFY(lines.columns() > 0);
        const auto hostile = QStringLiteral("{\"HOSTILE_MARKER\": \"<b> &raw <img src='file:///x'>\"}");
        lines.setSource(hostile);
        QCOMPARE(lines.data(lines.index(0, 0), Qt::UserRole + 3).toString(), hostile);
        QString concatenated;
        for (const auto &span : lines.data(lines.index(0, 0), Qt::UserRole + 4).toList())
            concatenated += span.toMap().value(QStringLiteral("text")).toString();
        QCOMPARE(concatenated, hostile); // Syntax colours require no rich-text parsing or string rewriting.
    }
};
QTEST_GUILESS_MAIN(ViewerSessionTest)
#include "tst_viewersession.moc"
