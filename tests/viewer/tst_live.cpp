// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "viewersession.h"
#include "viewerintegration.h"
#include "jsonlines.h"
#include "../quick/pipeline.h"
#include <transport/websockettransport.h>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QProcess>
#include <QTemporaryDir>
#include <QDir>
using namespace quicktest;

class LiveViewerTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        qmlRegisterType<JsonLines>("A2uiViewer.Models", 1, 0, "JsonLines");
    }
    void journey_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void journey() {
#if !A2UI_HAS_WEBSOCKETS
        QSKIP("Qt WebSockets unavailable");
#else
        QFETCH(bool, dark);
        QTemporaryDir temp;
        struct Agent : QProcess {
            ~Agent() override {
                if (state() != NotRunning) {
                    terminate();
                    if (!waitForFinished(3000)) { kill(); waitForFinished(3000); }
                }
            }
        } agent;
        const auto ready = temp.filePath(QStringLiteral("ready"));
        agent.start(QStringLiteral(A2UI_AGENT_RUNNER), {QStringLiteral("--scripted"),
            QStringLiteral("--port"), QStringLiteral("0"), QStringLiteral("--ready-file"), ready});
        QVERIFY(agent.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready) || agent.state() == QProcess::NotRunning, 30000);
        QVERIFY2(QFile::exists(ready), agent.readAllStandardError().constData());
        QFile port(ready); QVERIFY(port.open(QIODevice::ReadOnly));
        struct Socket : transport::WebSocketTransport {
            QList<QJsonObject> sent;
            bool send(const QJsonObject &frame) override {
                const bool accepted = WebSocketTransport::send(frame);
                if (accepted) sent << frame;
                return accepted;
            }
        } socket;
        ViewerSession session;
        session.addCatalog(Catalog(CatalogApi::fromJson(catalogsample::document())));
        QStringList warnings;
        QQmlApplicationEngine engine;
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        prepareViewerIntegration(engine);
        connect(&engine, &QQmlEngine::warnings, &engine, [&](const QList<QQmlError> &list) {
            for (const auto &warning : list) warnings << warning.toString();
        });
        auto *context = engine.rootContext();
        context->setContextProperty(QStringLiteral("viewerSession"), &session);
        context->setContextProperty(QStringLiteral("initialWidth"), 1280);
        context->setContextProperty(QStringLiteral("initialHeight"), 800);
        context->setContextProperty(QStringLiteral("initialAppearance"), dark ? 2 : 1);
        context->setContextProperty(QStringLiteral("integratedSurface"), true);
        engine.load(QUrl::fromLocalFile(QStringLiteral(A2UI_VIEWER_DIR "/Main.qml")));
        QVERIFY2(!engine.rootObjects().isEmpty(), qPrintable(warnings.join('\n')));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(window);
        std::unique_ptr<QObject> root(window);
        session.connectTransport(socket);
        QVERIFY(socket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(QString::fromUtf8(port.readAll())))));
        QTRY_VERIFY_WITH_TIMEOUT(session.surface() && view(window->contentItem(), QStringLiteral("submit")), 15000);
        auto *surface = session.surface();
        auto *field = view(window->contentItem(), QStringLiteral("destination"));
        auto *custom = view(window->contentItem(), QStringLiteral("climate"));
        QVERIFY(field && field->implementation());
        // Discover the negotiated custom component without assuming its ID.
        if (!custom) for (auto *candidate : views(window->contentItem()))
            if (candidate->facade()->type() == QLatin1String("Climate")) custom = candidate;
        QVERIFY(custom && custom->implementation());
        // Views can exist before the first layout pass completes.
        QTRY_VERIFY(custom->width() > 0 && custom->height() > 0);
        auto reveal = [&](QQuickItem *item) {
            auto *scroll = window->findChild<QQuickItem *>(QStringLiteral("surfacePreviewScroll"));
            QVERIFY(scroll);
            const auto rect = item->mapRectToItem(scroll, item->boundingRect());
            auto offset = scroll->property("contentY").toDouble();
            if (rect.bottom() > scroll->height()) offset += rect.bottom() - scroll->height() + 8;
            else if (rect.top() < 0) offset += rect.top() - 8;
            scroll->setProperty("contentY", std::clamp(offset, 0.,
                std::max(0., scroll->property("contentHeight").toDouble() - scroll->height())));
            settle();
        };
        auto *input = field->implementation()->property("input").value<QQuickItem *>(); QVERIFY(input);
        reveal(input); input->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        for (const auto c : QStringLiteral("Harbor")) QTest::keyClick(window, c.toLatin1());
        settle();
        auto *submit = view(window->contentItem(), QStringLiteral("submit"));
        QVERIFY(submit && submit->accessibilityTarget());
        auto *button = submit->accessibilityTarget(); reveal(button);
        QTest::mouseClick(window, Qt::LeftButton, {}, button->mapToScene({button->width()/2, button->height()/2}).toPoint());
        QTRY_VERIFY(surface->dataModel().get(JsonPointer::parse(u"/status")).toString().contains(QStringLiteral("Harbor")));
        int actions = 0;
        for (const auto &frame : socket.sent) {
            const auto message = frame.value(QStringLiteral("message")).toObject();
            if (!message.contains(QStringLiteral("action"))) continue;
            ++actions; validateOutbound(message);
            const auto action = message.value(QStringLiteral("action")).toObject();
            QCOMPARE(action.value(QStringLiteral("name")).toString(), QStringLiteral("planTrip"));
            QCOMPARE(action.value(QStringLiteral("context")).toObject().value(QStringLiteral("destination")).toString(), QStringLiteral("Harbor"));
            const auto models = frame.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("a2uiRendererDataModel")).toObject().value(QStringLiteral("surfaces")).toObject();
            QCOMPARE(models.value(surface->id()).toObject().value(QStringLiteral("trip")).toObject().value(QStringLiteral("destination")).toString(), QStringLiteral("Harbor"));
        }
        QCOMPARE(actions, 1);
        QCOMPARE(session.errorCount(), 0);
        const auto shots = qEnvironmentVariable("A2UI_DESKTOP_SHOTS");
        if (!shots.isEmpty()) {
            QVERIFY(QDir().mkpath(shots));
            auto *scroll = window->findChild<QQuickItem *>(QStringLiteral("surfacePreviewScroll"));
            scroll->setProperty("contentY", 0); QTest::qWait(100);
            const auto image = window->grabWindow(); QVERIFY(!image.isNull());
            QVERIFY(image.save(QDir(shots).filePath(dark ? QStringLiteral("viewer-dark.png") : QStringLiteral("viewer-light.png"))));
        }
        root.reset(); socket.close();
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        qInfo("live viewer: mixed catalog, native edit, action context, action-time model and agent acknowledgement verified");
#endif
    }
};
QTEST_MAIN(LiveViewerTest)
#include "tst_live.moc"
