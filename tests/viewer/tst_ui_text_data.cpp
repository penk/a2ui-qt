// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "viewersession.h"
#include "jsonlines.h"
#include "viewerintegration.h"
#include "../quick/textaudit.h"
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlPropertyMap>
#include <QTemporaryDir>
#include <QFile>
#include <QAtomicInteger>
#include <QJsonDocument>
#include <memory>
#include <QtTest>

// Default construction of QQmlPropertyMap is deprecated from Qt 6.11.
struct PropertyMap : QQmlPropertyMap {
    PropertyMap() : QQmlPropertyMap(this, nullptr) {}
};

class UiTextDataTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"), 13));
        qmlRegisterType<JsonLines>("A2uiViewer.Models", 1, 0, "JsonLines");
    }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void uiText_data() {
        QTest::addColumn<bool>("viewer");
        QTest::newRow("viewer-labels-logs-surface-picker-tooltip") << true;
        QTest::newRow("cockpit-connection-and-traffic") << false;
    }
    void uiText() {
        // Guards the real application text items, not a parallel test-only UI.
        QFETCH(bool, viewer);
        const auto payload = QStringLiteral("HOSTILEMARKER <img src=\"file:///HOSTILEMARKER.png\"><img src=\"https://agent.invalid/HOSTILEMARKER.png\"> &raw <b>");
        QAtomicInteger<int> requests = 0;
        ViewerSession session;
        PropertyMap cockpit;
        cockpit.insert(QStringLiteral("surface"), QVariant::fromValue<a2ui::SurfaceModel *>(nullptr));
        cockpit.insert(QStringLiteral("displayedSurface"), QVariant::fromValue<a2ui::SurfaceModel *>(nullptr));
        cockpit.insert(QStringLiteral("driving"), false);
        cockpit.insert(QStringLiteral("traffic"), QStringList{payload});
        cockpit.insert(QStringLiteral("connection"), payload);
        QTemporaryDir directory;
        QJsonObject document{{"name", payload}, {"description", payload}, {"messages", QJsonArray{
            QJsonObject{{"version", "1.0"}, {"createSurface", QJsonObject{{"surfaceId", payload},
                {"catalogId", a2ui::Catalog::basic().api().id()},
                {"components", QJsonArray{QJsonObject{{"id", "root"}, {"component", "Text"}, {"text", payload}}}}}}}}}};
        QFile example(directory.filePath(QStringLiteral("HOSTILEMARKER.json")));
        QVERIFY(example.open(QIODevice::WriteOnly));
        example.write(QJsonDocument(document).toJson());
        example.close();
        session.discoverExamples(directory.path());
        QVERIFY(session.loadDocument(document));
        session.advance(session.total());
        QVERIFY(session.surface());
        session.reportViewerError(payload, payload);
        session.surface()->dispatchAction(QJsonObject{{"event", QJsonObject{{"name", "textData"}, {"context", QJsonObject{{"label", payload}}}}}}, QStringLiteral("root"));
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        prepareViewerIntegration(engine);
        auto *host = engine.findChild<a2ui::quick::A2uiHost *>();
        QVERIFY(host);
        host->setNetworkAllowlist([&](const QUrl &) { requests.fetchAndAddRelaxed(1); return false; });
        engine.rootContext()->setContextProperty(QStringLiteral("viewerSession"), &session);
        engine.rootContext()->setContextProperty(QStringLiteral("initialWidth"), 1280);
        engine.rootContext()->setContextProperty(QStringLiteral("initialHeight"), 800);
        engine.rootContext()->setContextProperty(QStringLiteral("initialAppearance"), 1);
        engine.rootContext()->setContextProperty(QStringLiteral("integratedSurface"), true);
        engine.rootContext()->setContextProperty(QStringLiteral("cockpit"), &cockpit);
        engine.rootContext()->setContextProperty(QStringLiteral("initialDark"), false);
        const auto path = QStringLiteral(A2UI_SOURCE_DIR) + (viewer ? QStringLiteral("/tools/a2ui-viewer/Main.qml") : QStringLiteral("/samples/cockpit/Main.qml"));
        QQmlComponent component(&engine, QUrl::fromLocalFile(path));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.create());
        auto *window = qobject_cast<QQuickWindow *>(object.get());
        QVERIFY2(window, qPrintable(component.errorString()));
        window->show();
        QTest::qWait(30);
        QVERIFY(!window->grabWindow().isNull());
        int matched = 0;
        auto failures = auditAgentText(payload, QStringLiteral("HOSTILEMARKER"), &matched);
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
        QVERIFY(matched > 0);
        if (viewer) {
            auto *picker = object->findChild<QQuickItem *>(QStringLiteral("surfacePicker"));
            QVERIFY(picker);
            auto *popup = picker->property("popup").value<QObject *>();
            QVERIFY(popup && QMetaObject::invokeMethod(popup, "open"));
            QTest::qWait(30);
            QVERIFY(!window->grabWindow().isNull());
            matched = 0;
            failures = auditAgentText(payload, QStringLiteral("HOSTILEMARKER"), &matched);
            QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
            QVERIFY(matched > 0);
            auto *popupContent = popup->property("contentItem").value<QQuickItem *>();
            QVERIFY(popupContent);
            const auto hasLiteralDelegate = [popupContent, payload] {
                QList<QQuickItem *> pending{popupContent};
                while (!pending.isEmpty()) {
                    auto *item = pending.takeLast();
                    if (item->property("text").toString() == payload && item->metaObject()->indexOfProperty("textFormat") >= 0
                        && item->property("textFormat").toInt() == 0) return true;
                    pending.append(item->childItems());
                }
                return false;
            };
            QTRY_VERIFY(hasLiteralDelegate());
            QVERIFY(QMetaObject::invokeMethod(popup, "close"));
            // ListView delegates are visual, not QObject, descendants.
            QObject *tip = nullptr;
            QList<QQuickItem *> delegates{object->findChild<QQuickItem *>(QStringLiteral("sampleList"))};
            QVERIFY(delegates.first());
            while (!tip && !delegates.isEmpty()) {
                auto *item = delegates.takeLast();
                tip = item->findChild<QObject *>(QStringLiteral("sampleTip"));
                delegates.append(item->childItems());
            }
            QVERIFY(tip && QMetaObject::invokeMethod(tip, "open"));
            QTest::qWait(30);
            auto *tipContent = tip->property("contentItem").value<QQuickItem *>();
            QVERIFY(tipContent);
            QCOMPARE(tipContent->property("text").toString(), payload);
            QCOMPARE(tipContent->property("textFormat").toInt(), 0);
            QVERIFY(QMetaObject::invokeMethod(tip, "close"));
            auto *tabs = object->findChild<QQuickItem *>(QStringLiteral("inspectorTabs"));
            QVERIFY(tabs && tabs->setProperty("currentIndex", 1));
            QTest::qWait(30);
            failures = auditAgentText(payload, QStringLiteral("HOSTILEMARKER"));
            QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
        }
        QCOMPARE(requests.loadRelaxed(), 0);
    }
};
QTEST_MAIN(UiTextDataTest)
#include "tst_ui_text_data.moc"
