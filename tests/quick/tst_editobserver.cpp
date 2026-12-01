// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include "mocksource.h"
#include <quick/contract/editobserver.h>
#include <QClipboard>
#include <QDropEvent>
#include <QInputMethodEvent>
#include <QMimeData>
#include <QSignalSpy>
#include <QKeySequence>
#include <QScopeGuard>

using namespace quicktest;

// A public QObject event target supplies a supported drop operation. TextEdit
// itself has no native Drop handler on 6.8/6.11; this verifies the observer's
// transaction and native-signal deduplication when a component handles a drop.
class DropEditor : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY textChanged)
public:
    QString text() const { return m_text; }
    void setText(QString text) { m_text = std::move(text); emit textChanged(); }
signals:
    void textChanged();
    void textEdited();
protected:
    bool event(QEvent *event) override {
        if (event->type() != QEvent::Drop) return QObject::event(event);
        auto *drop = static_cast<QDropEvent *>(event);
        setText(text() + drop->mimeData()->text());
        emit textEdited();
        drop->acceptProposedAction();
        return true;
    }
private:
    QString m_text;
};

class EditObserverTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"), 13)); }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void edits_data() {
        QTest::addColumn<QString>("operation");
        for (const auto *operation : {"key", "preedit", "ime", "selection-ime", "menu-paste", "menu-undo", "menu-redo", "middle", "programmatic"})
            QTest::newRow(operation) << QString::fromLatin1(operation);
    }
    void edits() {
        // Every way a person can change a long TextField writes exactly once;
        // model updates and bare preedit never write.
        QFETCH(QString, operation);
        MockSource source(QStringLiteral("TextField"));
        source.values = {{QStringLiteral("variant"), QStringLiteral("longText")},
            {QStringLiteral("value"), QStringLiteral("abc")}};
        Node node(&source);
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        a2ui::quick::initializeBasicResources();
        QQmlComponent component(&engine);
        component.loadUrl(QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Basic/TextField.qml")));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        QQuickWindow window;
        window.resize(500, 300);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{QStringLiteral("node"), QVariant::fromValue(&node)}}));
        auto *root = qobject_cast<QQuickItem *>(object.get());
        QVERIFY(root);
        root->setParentItem(window.contentItem());
        root->setSize({400, 250});
        window.show();
        settle();
        auto *area = root->property("input").value<QQuickItem *>();
        QVERIFY(area);
        area->forceActiveFocus();
        area->setProperty("cursorPosition", 3);
        if (operation == QLatin1String("programmatic")) {
            source.set(QStringLiteral("value"), QStringLiteral("remote"));
            QCOMPARE(area->property("text").toString(), QStringLiteral("remote"));
            QCOMPARE(source.writes, 0);
            return;
        }
        if (operation == QLatin1String("key")) {
            QTest::keyClick(&window, Qt::Key_X);
        } else if (operation == QLatin1String("preedit") || operation == QLatin1String("ime") || operation == QLatin1String("selection-ime")) {
            if (operation == QLatin1String("selection-ime")) QVERIFY(QMetaObject::invokeMethod(area, "selectAll"));
            QInputMethodEvent preedit(QStringLiteral("ni"), {});
            QCoreApplication::sendEvent(area, &preedit);
            QCOMPARE(source.writes, 0);
            if (operation == QLatin1String("preedit")) return;
            QInputMethodEvent commit;
            commit.setCommitString(QString::fromUtf8("你"));
            QCoreApplication::sendEvent(area, &commit);
            QCOMPARE(area->property("text").toString(), operation == QLatin1String("selection-ime")
                ? QString::fromUtf8("你") : QString::fromUtf8("abc你"));
        } else {
            if (operation == QLatin1String("menu-undo") || operation == QLatin1String("menu-redo")) {
                QTest::keyClick(&window, Qt::Key_X);
                if (operation == QLatin1String("menu-redo")) QVERIFY(QMetaObject::invokeMethod(area, "undo"));
                source.writes = 0;
            }
            auto *clipboard = QGuiApplication::clipboard();
            const auto oldClipboard = clipboard->text();
            clipboard->setText(QStringLiteral("pasted"));
            const auto restore = qScopeGuard([clipboard, oldClipboard] { clipboard->setText(oldClipboard); });
            if (operation == QLatin1String("middle")) {
                if (!clipboard->supportsSelection()) QSKIP("Platform has no primary-selection clipboard");
                const auto oldSelection = clipboard->text(QClipboard::Selection);
                const auto restoreSelection = qScopeGuard([clipboard, oldSelection] { clipboard->setText(oldSelection, QClipboard::Selection); });
                clipboard->setText(QStringLiteral("middle"), QClipboard::Selection);
                QTest::mouseClick(&window, Qt::MiddleButton, {}, area->mapToScene({20, 15}).toPoint());
            } else {
                QQmlComponent menu(&engine);
                menu.setData(R"(import QtQuick.Controls
Menu {
    id: editMenu
    required property var editor
    property string command
    MenuItem { objectName: "editCommand"; text: "Edit"; onTriggered: {
        if (editMenu.command === "menu-paste") editMenu.editor.paste()
        else if (editMenu.command === "menu-undo") editMenu.editor.undo()
        else editMenu.editor.redo()
    } }
})", QUrl(QStringLiteral("qrc:/edit-test-menu.qml")));
                QVERIFY2(menu.isReady(), qPrintable(menu.errorString()));
                std::unique_ptr<QObject> popup(menu.createWithInitialProperties({
                    {QStringLiteral("editor"), QVariant::fromValue(area)}, {QStringLiteral("command"), operation}}));
                QVERIFY(popup);
                QVERIFY(popup->setProperty("parent", QVariant::fromValue(window.contentItem())));
                QVERIFY(QMetaObject::invokeMethod(popup.get(), "open"));
                settle();
                auto *item = popup->findChild<QQuickItem *>(QStringLiteral("editCommand"));
                QVERIFY(item && item->isVisible());
                QTest::mouseClick(&window, Qt::LeftButton, {}, item->mapToScene({item->width() / 2, item->height() / 2}).toPoint());
            }
        }
        QCOMPARE(source.writes, 1);
        QCOMPARE(source.values.value(QStringLiteral("value")).toString(), area->property("text").toString());
    }
    void dropAndNativeDeduplication() {
        DropEditor target;
        EditObserver observer;
        observer.setTarget(&target);
        QSignalSpy edits(&observer, &EditObserver::edited);
        target.setText(QStringLiteral("programmatic"));
        QCOMPARE(edits.size(), 0);
        QMimeData data;
        data.setText(QStringLiteral(" drop"));
        QDropEvent drop({1, 1}, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&target, &drop);
        QCOMPARE(edits.size(), 1);
        QCOMPARE(target.text(), QStringLiteral("programmatic drop"));
    }
};
QTEST_MAIN(EditObserverTest)
#include "tst_editobserver.moc"
