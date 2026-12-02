// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "viewersession.h"
#include "viewerintegration.h"
#include <quick/surface/a2uisurface.h>
#include <QDir>
#include <QPalette>
#include <QQuickWindow>
#include <QtTest>

class GalleryTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"), 13)); }
    void allExamples_data() {
        QTest::addColumn<QString>("file");
        QTest::addColumn<bool>("dark");
        const auto files = QDir(QStringLiteral(A2UI_EXAMPLES)).entryList({QStringLiteral("*.json")}, QDir::Files);
        QCOMPARE(files.size(), 43);
        for (const auto &file : files) for (bool dark : {false, true})
            QTest::newRow(qPrintable(file + (dark ? QStringLiteral("-dark") : QStringLiteral("-light")))) << file << dark;
    }
    void allExamples() {
        QFETCH(QString, file);
        QFETCH(bool, dark);
        QTest::failOnWarning(QRegularExpression(QStringLiteral(".*")));
        QStringList warnings;
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        prepareViewerIntegration(engine);
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &list) {
            for (const auto &warning : list) warnings << warning.toString();
        });
        QPalette palette;
        if (dark) {
            palette.setColor(QPalette::Window, QColor(QStringLiteral("#202020")));
            palette.setColor(QPalette::WindowText, Qt::white);
            palette.setColor(QPalette::Text, Qt::white);
            palette.setColor(QPalette::ButtonText, Qt::white);
            palette.setColor(QPalette::Base, QColor(QStringLiteral("#303030")));
        }
        QGuiApplication::setPalette(palette);
        QQuickWindow window;
        window.resize(720, 800);
        window.setColor(palette.color(QPalette::Window));
        a2ui::quick::A2uiSurface surface(window.contentItem());
        surface.setEngine(&engine);
        surface.setSize({720, 800});
        ViewerSession session;
        connect(&session, &ViewerSession::surfaceChanged, &surface, [&] { surface.setSurface(session.surface()); });
        window.show();
        QVERIFY(session.loadFile(QStringLiteral(A2UI_EXAMPLES "/") + file));
        session.advance(session.total());
        QTest::qWait(30);
        QCOMPARE(session.processed(), session.total());
        QCOMPARE(session.errorCount(), 0);
        QVERIFY(session.surface());
        QVERIFY(surface.ready());
        QVERIFY(surface.implicitHeight() > 0);
        // Error counts cannot see content spilling out of the surface. Clipping
        // views (a horizontal List) legitimately hold wider content.
        for (const qreal width : {720., 480., 360.}) {
            surface.setSize({width, 800});
            int componentRoots = 0;
            // Layout follows the resize on a later frame; wait for it, however slow the machine.
            const auto overflow = [&] {
                QList<QQuickItem *> todo{&surface};
                componentRoots = 0;
                while (!todo.isEmpty()) {
                    auto *item = todo.takeFirst();
                    if (!item->isVisible() || (item != &surface && item->clip())) continue;
                    if (item->objectName().startsWith(QLatin1String("a2ui."))) {
                        ++componentRoots;
                        const auto rect = item->mapRectToItem(&surface, QRectF(0, 0, item->width(), item->height()));
                        if (rect.left() < -1 || rect.right() > width + 1)
                            return QStringLiteral("%1 spans %2..%3 in a surface of width %4")
                                .arg(item->objectName()).arg(rect.left()).arg(rect.right()).arg(width);
                    }
                    todo += item->childItems();
                }
                return QString();
            };
            QTRY_VERIFY2(overflow().isEmpty(), qPrintable(overflow()));
            QVERIFY2(componentRoots > 0, qPrintable(file + QStringLiteral(": overflow walk visited no component roots")));
        }
        auto *model = session.surface();
        surface.setSurface(nullptr);
        QCOMPARE(model->subscriptionStats().total(), 1); // ViewerSession retains its data pane observer until reset.
        session.reset();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join(QLatin1Char('\n'))));
    }
};
QTEST_MAIN(GalleryTest)
#include "tst_gallery.moc"
