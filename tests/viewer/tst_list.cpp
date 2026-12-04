// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "viewersession.h"
#include "viewerintegration.h"
#include "jsonlines.h"
#include "../quick/pipeline.h"
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlIncubationController>
#include <QTimer>
#include <QFile>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QWheelEvent>

using namespace quicktest;

class ViewerListTest : public QObject
{
    Q_OBJECT
    static void waitForTimer(int interval)
    {
        QEventLoop turn;
        QTimer::singleShot(interval, &turn, &QEventLoop::quit);
        turn.exec();
    }
private slots:
    void initTestCase()
    {
        QFontInfo(QFont(QStringLiteral("Sans Serif"))).family();
        qmlRegisterType<JsonLines>("A2uiViewer.Models", 1, 0, "JsonLines");
    }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void narrowLayout()
    {
        ViewerSession session;
        QVERIFY(session.loadFile(QStringLiteral(A2UI_SOURCE_DIR "/third_party/a2ui/catalogs/basic/v1/examples/scaffold-simple-login-form.json")));
        QQmlApplicationEngine engine;
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        prepareViewerIntegration(engine);
        auto *context = engine.rootContext();
        context->setContextProperty(QStringLiteral("viewerSession"), &session);
        context->setContextProperty(QStringLiteral("initialWidth"), 760);
        context->setContextProperty(QStringLiteral("initialHeight"), 800);
        context->setContextProperty(QStringLiteral("initialAppearance"), 1);
        context->setContextProperty(QStringLiteral("integratedSurface"), true);
        engine.load(QUrl::fromLocalFile(QStringLiteral(A2UI_SOURCE_DIR "/tools/a2ui-viewer/Main.qml")));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        auto *surface = window->findChild<A2uiSurface *>(QStringLiteral("surfacePreview"));
        QVERIFY(surface);
        ulong wheelTimestamp = 1000;
        for (int width : {760, 1280, 640, 760}) {
            window->setWidth(width);
            QTest::qWait(100);
            QCOMPARE(window->findChild<A2uiSurface *>(QStringLiteral("surfacePreview")), surface);
            bool foundHeading = false;
            for (auto *label : window->findChildren<QQuickItem *>()) {
                if (label->property("text").toString() != QLatin1String("MESSAGE STREAM")) continue;
                foundHeading = true;
                const auto font = label->property("font").value<QFont>();
                QVERIFY(QFontMetricsF(font).horizontalAdvance(label->property("text").toString()) <= label->width() + .1);
            }
            QVERIFY(foundHeading);
            QList<QRectF> panels;
            for (const auto *name : {"examplesPanel", "previewPanel", "streamPanel", "dataPanel", "eventsPanel"}) {
                auto *item = window->findChild<QQuickItem *>(QString::fromLatin1(name));
                QVERIFY(item);
                const auto box = item->mapRectToScene(item->boundingRect());
                QVERIFY(box.width() > 0);
                QVERIFY(box.height() >= 140);
                QVERIFY(box.left() >= 0 && box.right() <= width);
                for (const auto &other : panels) QVERIFY(!box.intersects(other));
                panels << box;
            }
            auto *heading = window->findChild<QQuickItem *>(QStringLiteral("streamHeading"));
            auto *buttons = window->findChild<QQuickItem *>(QStringLiteral("streamButtons"));
            QVERIFY(heading && buttons);
            QVERIFY(!heading->mapRectToScene(heading->boundingRect()).intersects(
                buttons->mapRectToScene(buttons->boundingRect())));
            for (const auto *name : {"resetButton", "stepButton", "playButton"}) {
                auto *button = window->findChild<QQuickItem *>(QString::fromLatin1(name));
                QVERIFY(button);
                QVERIFY(buttons->boundingRect().contains(button->mapRectToItem(buttons, button->boundingRect())));
            }
            auto *workspace = window->findChild<QQuickItem *>(QStringLiteral("workspaceScroll"));
            QVERIFY(workspace);
            auto *widthLabel = window->findChild<QQuickItem *>(QStringLiteral("viewportWidth"));
            QVERIFY(widthLabel);
            auto *viewportRow = widthLabel->parentItem();
            QVERIFY(viewportRow);
            const auto labelBox = widthLabel->mapRectToItem(viewportRow, widthLabel->boundingRect());
            QVERIFY(qAbs(labelBox.right() - viewportRow->width()) < 1);
            QVERIFY(viewportRow->boundingRect().contains(labelBox));
            auto *viewportButtons = window->findChild<QQuickItem *>(QStringLiteral("viewportButtons"));
            QVERIFY(viewportButtons);
            QVERIFY(!labelBox.intersects(viewportButtons->mapRectToItem(viewportRow, viewportButtons->boundingRect())));
            for (auto *button : viewportButtons->childItems()) {
                if (!button->isVisible() || button->width() <= 0 || button->height() <= 0) continue;
                QVERIFY(viewportButtons->boundingRect().contains(button->mapRectToItem(viewportButtons, button->boundingRect())));
            }
            if (width < 1100) {
                QVERIFY(workspace->property("contentHeight").toReal() > workspace->height());
                workspace->setProperty("contentY", 0);
                const auto position = workspace->mapToScene(QPointF(2, 2));
                QWheelEvent wheel(position, window->mapToGlobal(position.toPoint()), {}, QPoint(0, -120),
                                  Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
                wheel.setTimestamp(wheelTimestamp += 1000);
                QCoreApplication::sendEvent(window, &wheel);
                QTRY_VERIFY(workspace->property("contentY").toReal() > 0);
            }
        }
    }
    void wideStreamHeader_data()
    {
        QTest::addColumn<int>("width");
        QTest::newRow("1280") << 1280;
        QTest::newRow("1600") << 1600;
    }
    void wideStreamHeader()
    {
        QFETCH(int, width);
        ViewerSession session;
        QVERIFY(session.loadFile(QStringLiteral(A2UI_SOURCE_DIR "/third_party/a2ui/catalogs/basic/v1/examples/scaffold-simple-login-form.json")));
        QQmlApplicationEngine engine;
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        prepareViewerIntegration(engine);
        auto *context = engine.rootContext();
        context->setContextProperty(QStringLiteral("viewerSession"), &session);
        context->setContextProperty(QStringLiteral("initialWidth"), width);
        context->setContextProperty(QStringLiteral("initialHeight"), 800);
        context->setContextProperty(QStringLiteral("initialAppearance"), 1);
        context->setContextProperty(QStringLiteral("integratedSurface"), true);
        engine.load(QUrl::fromLocalFile(QStringLiteral(A2UI_SOURCE_DIR "/tools/a2ui-viewer/Main.qml")));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QTest::qWait(100);
        auto *panel = window->findChild<QQuickItem *>(QStringLiteral("streamPanel"));
        auto *heading = window->findChild<QQuickItem *>(QStringLiteral("streamHeading"));
        auto *buttons = window->findChild<QQuickItem *>(QStringLiteral("streamButtons"));
        auto *lastButton = window->findChild<QQuickItem *>(QStringLiteral("playButton"));
        QVERIFY(panel && heading && buttons && lastButton);
        QCOMPARE(buttons->parentItem()->property("columns").toInt(), 2);
        QVERIFY(!heading->mapRectToScene(heading->boundingRect()).intersects(
            buttons->mapRectToScene(buttons->boundingRect())));
        const auto buttonBox = lastButton->mapRectToItem(panel, lastButton->boundingRect());
        QVERIFY2(qAbs(buttonBox.right() - (panel->width() - 14)) < 1,
                 qPrintable(QStringLiteral("Button right %1, expected %2")
                                .arg(buttonBox.right()).arg(panel->width() - 14)));
    }
    void chrome_data()
    {
        QTest::addColumn<int>("appearance");
        QTest::addColumn<QString>("check");
        for (const auto *check : {"surface-count", "errors", "indicators"}) {
            QTest::newRow(qPrintable(QStringLiteral("light-%1").arg(QLatin1String(check)))) << 1 << QString::fromLatin1(check);
            QTest::newRow(qPrintable(QStringLiteral("dark-%1").arg(QLatin1String(check)))) << 2 << QString::fromLatin1(check);
        }
    }
    void chrome()
    {
        QFETCH(int, appearance);
        QFETCH(QString, check);
        ViewerSession session;
        const auto surface = [](const QString &id) {
            return create(components(R"([{"id":"root","component":"Text","text":"Surface"}])"), {}, id);
        };
        QVERIFY(session.loadDocument(QJsonArray{surface(QStringLiteral("stub-notice")), surface(QStringLiteral("default"))}));
        QQmlApplicationEngine engine;
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        prepareViewerIntegration(engine);
        auto *context = engine.rootContext();
        context->setContextProperty(QStringLiteral("viewerSession"), &session);
        context->setContextProperty(QStringLiteral("initialWidth"), 1280);
        context->setContextProperty(QStringLiteral("initialHeight"), 800);
        context->setContextProperty(QStringLiteral("initialAppearance"), appearance);
        context->setContextProperty(QStringLiteral("integratedSurface"), true);
        engine.load(QUrl::fromLocalFile(QStringLiteral(A2UI_SOURCE_DIR "/tools/a2ui-viewer/Main.qml")));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        auto *picker = window->findChild<QQuickItem *>(QStringLiteral("surfacePicker"));
        auto *status = window->findChild<QQuickItem *>(QStringLiteral("previewStatus"));
        QVERIFY(picker);
        QVERIFY(session.step());
        QTRY_COMPARE(picker->property("displayText").toString(), QStringLiteral("stub-notice"));
        QVERIFY(session.step());
        if (check == QLatin1String("surface-count"))
            QTRY_COMPARE(picker->property("displayText").toString(), QStringLiteral("stub-notice (2 surfaces)"));
        session.setActiveSurfaceId(QStringLiteral("default"));
        if (check == QLatin1String("surface-count"))
            QTRY_COMPARE(picker->property("displayText").toString(), QStringLiteral("default (2 surfaces)"));
        QCOMPARE(picker->property("currentText").toString(), QStringLiteral("default"));
        if (check == QLatin1String("surface-count")) {
            picker->forceActiveFocus();
            QTest::keyClick(window, Qt::Key_Space);
            auto *popup = picker->property("popup").value<QObject *>();
            QVERIFY(popup);
            QTRY_VERIFY(popup->property("visible").toBool());
            QTest::keyClick(window, Qt::Key_End);
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_COMPARE(session.activeSurfaceId(), QStringLiteral("stub-notice"));
            QTRY_COMPARE(picker->property("displayText").toString(), QStringLiteral("stub-notice (2 surfaces)"));
        }
        if (check == QLatin1String("errors")) {
            QVERIFY(status);
            QCOMPARE(status->property("text").toString(), QStringLiteral("● Live preview"));
        }
        session.reportViewerError(QStringLiteral("Test"), QStringLiteral("First error"));
        if (check == QLatin1String("errors"))
            QTRY_COMPARE(status->property("text").toString(), QStringLiteral("1 error"));
        session.reportViewerError(QStringLiteral("Test"), QStringLiteral("Second error"));
        if (check == QLatin1String("errors"))
            QTRY_COMPARE(status->property("text").toString(), QStringLiteral("2 errors"));
        if (check != QLatin1String("indicators")) return;
        QTest::qWait(100);
        const auto image = window->grabWindow();
        QVERIFY(!image.isNull());
        const auto luminance = [](QColor color) {
            const auto linear = [](double value) { return value <= 0.04045 ? value / 12.92 : qPow((value + 0.055) / 1.055, 2.4); };
            return .2126 * linear(color.redF()) + .7152 * linear(color.greenF()) + .0722 * linear(color.blueF());
        };
        for (const auto *name : {"appearancePicker", "surfacePicker"}) {
            auto *combo = window->findChild<QQuickItem *>(QString::fromLatin1(name));
            QVERIFY(combo);
            auto *indicator = combo->property("indicator").value<QQuickItem *>();
            QVERIFY(indicator && indicator->isVisible());
            const auto box = indicator->mapRectToScene(indicator->boundingRect());
            QVERIFY(combo->boundingRect().contains(indicator->mapRectToItem(combo, indicator->boundingRect())));
            const auto pixels = QRectF(box.topLeft() * image.devicePixelRatio(), box.size() * image.devicePixelRatio()).toAlignedRect();
            QVERIFY(image.rect().contains(pixels));
            double low = 1, high = 0;
            int contrastingPixels = 0;
            const auto background = luminance(image.pixelColor(pixels.topLeft()));
            for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
                for (int x = pixels.left(); x <= pixels.right(); ++x) {
                    const auto value = luminance(image.pixelColor(x, y));
                    low = qMin(low, value); high = qMax(high, value);
                    if ((qMax(value, background) + .05) / (qMin(value, background) + .05) >= 3)
                        ++contrastingPixels;
                }
            }
            QVERIFY2((high + .05) / (low + .05) >= 3 && contrastingPixels >= 10, name);
        }
        QCOMPARE(session.errorCount(), 2);
        // The screenshot wait does not guarantee that asynchronous delegates
        // have finished, especially on slower devices or under build load.
        QElapsedTimer cleanup;
        cleanup.start();
        auto *controller = engine.incubationController();
        while (controller && controller->incubatingObjectCount() && cleanup.elapsed() < 5000) {
            controller->incubateFor(5);
            QCoreApplication::processEvents();
        }
        QVERIFY(!controller || controller->incubatingObjectCount() == 0);
    }
    void replay_data()
    {
        QTest::addColumn<QString>("fileName");
        for (const auto *name : {"rf-default", "rf-textonly", "rf-k-detail", "rf-k-rating",
                                 "rf-k-link", "rf-k-button"})
            QTest::newRow(name) << QString::fromLatin1(name) + QStringLiteral(".json");
    }
    void replay()
    {
        QFETCH(QString, fileName);
        const auto path = QStringLiteral(A2UI_SOURCE_DIR "/tests/quick/data/restaurant-finder/") + fileName;
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto messages = QJsonDocument::fromJson(file.readAll()).array();
        int componentUpdates = 0;
        for (const auto &message : messages)
            componentUpdates += message.toObject().contains(QStringLiteral("updateComponents"));
        QJsonArray delivery;
        QString templateId;
        QString firstName;
        for (const auto &message : messages) {
            const auto items = message.toObject().value(QStringLiteral("updateDataModel")).toObject()
                                   .value(QStringLiteral("value")).toObject()
                                   .value(QStringLiteral("items")).toArray();
            if (!items.isEmpty())
                firstName = items.first().toObject().value(QStringLiteral("name")).toString();
            const auto update = message.toObject().value(QStringLiteral("updateComponents")).toObject();
            if (componentUpdates == 1 && !update.isEmpty()) {
                const auto components = update.value(QStringLiteral("components")).toArray();
                for (const int count : {1, 7, 11, int(components.size())}) {
                    auto partial = update;
                    QJsonArray prefix;
                    for (int i = 0; i < qMin(count, int(components.size())); ++i)
                        prefix.append(components[i]);
                    partial.insert(QStringLiteral("components"), prefix);
                    auto envelope = message.toObject();
                    envelope.insert(QStringLiteral("updateComponents"), partial);
                    delivery.append(envelope);
                }
            } else {
                delivery.append(message);
            }
            for (const auto &value : message.toObject().value(QStringLiteral("updateComponents"))
                                         .toObject().value(QStringLiteral("components")).toArray()) {
                const auto component = value.toObject();
                if (component.value(QStringLiteral("id")) == QLatin1String("item_list"))
                    templateId = component.value(QStringLiteral("children")).toObject()
                                     .value(QStringLiteral("componentId")).toString();
            }
        }
        QVERIFY(!templateId.isEmpty());
        QVERIFY(!firstName.isEmpty());
        bool ok = false;
        const int requested = qEnvironmentVariableIntValue("A2UI_LIST_TRIALS", &ok);
        const int trials = ok ? requested : 1;
        QVERIFY(trials > 0);
        int failures = 0;
        int late = 0;
        int clippedSurfaces = 0;
        for (int trial = 0; trial < trials; ++trial) {
            ViewerSession session;
            session.discoverExamples(QStringLiteral(A2UI_SOURCE_DIR "/third_party/a2ui/catalogs/basic/v1/examples"));
            QVERIFY(session.loadDocument(QJsonObject{{QStringLiteral("name"), fileName},
                                                    {QStringLiteral("messages"), delivery}}));
            QStringList warnings;
            int frames = 0;
            int swaps = 0;
            bool clippedSurface = false;
            int measurements = 0;
            QQmlApplicationEngine engine;
            engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
            prepareViewerIntegration(engine);
            connect(&engine, &QQmlEngine::warnings, &engine, [&warnings](const QList<QQmlError> &list) {
                for (const auto &warning : list) warnings << warning.toString();
            });
            auto *context = engine.rootContext();
            context->setContextProperty(QStringLiteral("viewerSession"), &session);
            context->setContextProperty(QStringLiteral("initialWidth"), 1280);
            context->setContextProperty(QStringLiteral("initialHeight"), 800);
            context->setContextProperty(QStringLiteral("initialAppearance"), 1);
            context->setContextProperty(QStringLiteral("integratedSurface"), true);
            engine.load(QUrl::fromLocalFile(QStringLiteral(A2UI_SOURCE_DIR "/tools/a2ui-viewer/Main.qml")));
            QVERIFY2(!engine.rootObjects().isEmpty(), qPrintable(warnings.join('\n')));
            auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            QVERIFY(window);
            auto *surface = window->findChild<A2uiSurface *>(QStringLiteral("surfacePreview"));
            QVERIFY(surface);
            connect(surface, &QQuickItem::implicitHeightChanged, &engine, [surface, &measurements, &clippedSurface] {
                if (surface->implicitHeight() > 0) {
                    ++measurements;
                    clippedSurface |= surface->height() < surface->implicitHeight();
                }
            });
            connect(window, &QQuickWindow::afterAnimating, &engine, [&frames] { ++frames; });
            connect(window, &QQuickWindow::frameSwapped, &engine, [&swaps] { ++swaps; });
            const int delay = QList<int>{-1, 0, 1, 5, 16}[trial % 5];
            if (delay < 0) {
                session.advance(session.total());
            } else {
                for (int i = 0; i < session.total(); ++i) {
                    QEventLoop turn;
                    QTimer::singleShot(delay, &turn, [&session, &turn] { session.step(); turn.quit(); });
                    turn.exec();
                }
            }
            const auto ready = [&] {
                auto *list = view(window->contentItem(), QStringLiteral("item_list"));
                auto *child = view(window->contentItem(), templateId);
                auto *name = view(window->contentItem(), QStringLiteral("template_name"));
                if (!(list && list->implementation() && list->implementation()->height() > 0
                    && list->implementation()->implicitHeight() > 0 && child && child->implementation()
                    && child->implementation()->width() > 0 && child->implementation()->height() > 0
                    && name && name->implementation() && name->implementation()->width() > 0
                    && name->implementation()->height() > 0))
                    return false;
                auto *text = name->implementation();
                if (text->property("text").toString() != firstName)
                    return false;
                const auto center = text->boundingRect().center();
                auto *native = list->implementation()->property("view").value<QQuickItem *>();
                return native && native->contains(text->mapToItem(native, center))
                    && surface->contains(text->mapToItem(surface, center));
            };
            const auto snapshot = [&](const char *stage) {
                auto *node = view(window->contentItem(), QStringLiteral("item_list"));
                auto *list = node ? node->implementation() : nullptr;
                auto *native = list ? list->property("view").value<QQuickItem *>() : nullptr;
                auto *surface = window->findChild<A2uiSurface *>(QStringLiteral("surfacePreview"));
                auto *controller = engine.incubationController();
                qInfo() << stage << "trial" << trial << "delay" << delay << "frames" << frames
                        << "swaps" << swaps
                        << "incubating" << (controller ? controller->incubatingObjectCount() : -1)
                        << "surface" << (surface ? surface->size() : QSizeF{})
                        << "list" << (list ? list->size() : QSizeF{})
                        << "implicitHeight" << (list ? list->implicitHeight() : -1)
                        << "measuredHeight" << (list ? list->property("measuredHeight") : QVariant{})
                        << "count" << (native ? native->property("count") : QVariant{})
                        << "currentIndex" << (native ? native->property("currentIndex") : QVariant{})
                        << "contentHeight" << (native ? native->property("contentHeight") : QVariant{})
                        << "contentY" << (native ? native->property("contentY") : QVariant{});
            };
            waitForTimer(500);
            if (trial == 0 && ready())
                snapshot("ready at first observation");
            if (!ready()) {
                snapshot("first observation");
                waitForTimer(2000);
                if (ready()) {
                    ++late;
                    snapshot("recovered");
                } else {
                    ++failures;
                    snapshot("persistent");
                    auto *node = view(window->contentItem(), QStringLiteral("item_list"));
                    auto *list = node ? node->implementation() : nullptr;
                    auto *native = list ? list->property("view").value<QQuickItem *>() : nullptr;
                    qInfo() << "trial" << trial << "delay" << delay << "frames" << frames
                            << "incubating" << engine.incubationController()->incubatingObjectCount()
                            << "height" << (list ? list->height() : -1)
                            << "implicitHeight" << (list ? list->implicitHeight() : -1)
                            << "count" << (native ? native->property("count") : QVariant{})
                            << "currentIndex" << (native ? native->property("currentIndex") : QVariant{})
                            << "contentHeight" << (native ? native->property("contentHeight") : QVariant{})
                            << "contentY" << (native ? native->property("contentY") : QVariant{});
                    if (native) {
                        QVERIFY(QMetaObject::invokeMethod(native, "forceLayout"));
                        waitForTimer(100);
                        qInfo() << "after forceLayout" << ready();
                    }
                    if (list) {
                        list->setHeight(360);
                        waitForTimer(100);
                        qInfo() << "after viewport height" << ready();
                    }
                }
            }
            QCOMPARE(session.processed(), session.total());
            QVERIFY(measurements > 0);
            clippedSurfaces += clippedSurface;
            QElapsedTimer cleanup;
            cleanup.start();
            auto *controller = engine.incubationController();
            while (controller && controller->incubatingObjectCount() && cleanup.elapsed() < 5000) {
                controller->incubateFor(5);
                QCoreApplication::processEvents();
            }
            QVERIFY(!controller || controller->incubatingObjectCount() == 0);
            QCOMPARE(session.errorCount(), 0);
            QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        }
        qInfo().noquote() << QStringLiteral("%1: failures=%2/%3 late=%4 clipped surfaces=%5")
                                .arg(fileName).arg(failures).arg(trials).arg(late).arg(clippedSurfaces);
        QCOMPARE(failures, 0);
        QCOMPARE(clippedSurfaces, 0);
    }
};

QTEST_MAIN(ViewerListTest)
#include "tst_list.moc"
