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
#include <utility>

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
