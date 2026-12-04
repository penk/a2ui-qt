// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include <QFontInfo>
#include <QFontMetricsF>
#include <QScopedPointer>

using namespace quicktest;

static QList<QQuickItem *> findItems(QQuickItem *root, const char *property)
{
    QList<QQuickItem *> result, pending{root};
    while (!pending.isEmpty()) {
        auto *item = pending.takeLast();
        pending += item->childItems();
        if (item->metaObject()->indexOfProperty(property) >= 0) result << item;
    }
    return result;
}

static void size(Pipeline &p, int width)
{
    p.window.resize(width, 1200);
    p.surface->setSize(QSizeF(width, 1200));
}

class ReadabilityTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        auto font = QGuiApplication::font();
        QFontInfo(font).family();
        font.setPixelSize(16);
        QGuiApplication::setFont(font);
    }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void optionWrapping_data()
    {
        QTest::addColumn<QString>("variant");
        QTest::addColumn<QString>("display");
        QTest::addColumn<int>("width");
        for (int width : {360, 720, 1200}) {
            QTest::newRow(qPrintable(QStringLiteral("radio-%1").arg(width))) << QStringLiteral("mutuallyExclusive") << QStringLiteral("checkbox") << width;
            QTest::newRow(qPrintable(QStringLiteral("checkbox-%1").arg(width))) << QStringLiteral("multipleSelection") << QStringLiteral("checkbox") << width;
            QTest::newRow(qPrintable(QStringLiteral("chip-%1").arg(width))) << QStringLiteral("multipleSelection") << QStringLiteral("chips") << width;
        }
    }
    void optionWrapping()
    {
        QFETCH(QString, variant);
        QFETCH(QString, display);
        QFETCH(int, width);
        Pipeline p;
        const auto label = QStringLiteral("Deliver the archived documents to the reception desk and ask the coordinator to sign the collection form.");
        auto picker = json(R"({"id":"picker","component":"ChoicePicker","value":{"@path":"/selected"}})");
        picker.insert(QStringLiteral("variant"), variant);
        picker.insert(QStringLiteral("displayStyle"), display);
        picker.insert(QStringLiteral("options"), QJsonArray{QJsonObject{{QStringLiteral("label"), label}, {QStringLiteral("value"), QStringLiteral("a")}}});
        p.process(create(QJsonArray{json(R"({"id":"root","component":"Column","align":"start","children":["picker"]})"), picker},
            {{QStringLiteral("selected"), QJsonArray{}}}));
        QVERIFY(p.errors.isEmpty());
        size(p, width);
        auto *root = p.item(QStringLiteral("picker"));
        QVERIFY(root);
        QTRY_COMPARE(findItems(root, "optionValue").size(), 1);
        auto *control = findItems(root, "optionValue").first();
        auto *text = control->property("contentItem").value<QQuickItem *>();
        QVERIFY(text);
        QTRY_VERIFY(!text->property("truncated").toBool());
        QVERIFY(text->property("lineCount").toInt() > 1);
        QVERIFY(text->height() >= text->property("contentHeight").toReal() - 1);
        QVERIFY(control->height() >= text->height());
        QCOMPARE(text->property("text").toString(), label);
        QCOMPARE(text->property("textFormat").toInt(), 0);
        auto *iface = QAccessible::queryAccessibleInterface(control);
        QVERIFY(iface);
        QCOMPARE(iface->text(QAccessible::Name), label);
        QVERIFY(iface->state().focusable);
        auto *indicator = control->property("indicator").value<QQuickItem *>();
        if (display != QLatin1String("chips")) QVERIFY(indicator && indicator->width() > 0);
        control->forceActiveFocus();
        QTest::keyClick(&p.window, Qt::Key_Space);
        QTRY_VERIFY(QAccessible::queryAccessibleInterface(control)->state().checked);
        QVERIFY(control->hasActiveFocus());
        QCOMPARE(findItems(root, "optionValue").first(), control);
        if (indicator) QCOMPARE(control->property("indicator").value<QQuickItem *>(), indicator);
        QVERIFY(p.errors.isEmpty());
    }
    void tabTitles_data()
    {
        QTest::addColumn<int>("width");
        for (int width : {360, 720, 1200}) QTest::newRow(qPrintable(QString::number(width))) << width;
    }
    void tabTitles()
    {
        QFETCH(int, width);
        Pipeline p;
        const auto title = QStringLiteral("Documents awaiting confirmation from the regional archive coordinator before the next collection appointment");
        p.process(create(QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Tabs")},
                {QStringLiteral("tabs"), QJsonArray{QJsonObject{{QStringLiteral("title"), title}, {QStringLiteral("child"), QStringLiteral("body")}},
                    json(R"({"title":"Ready","child":"other"})")}}},
            json(R"({"id":"body","component":"Text","text":"Documents"})"),
            json(R"({"id":"other","component":"Text","text":"Collection"})")}));
        QVERIFY(p.errors.isEmpty());
        QTRY_VERIFY(p.window.isActive());
        size(p, width);
        QTRY_COMPARE(p.window.width(), width);
        auto *root = p.item(QStringLiteral("root"));
        QVERIFY(root);
        QList<QQuickItem *> buttons;
        for (auto *item : findItems(root, "checkable"))
            if (item->property("text").toString() == title || item->property("text").toString() == QLatin1String("Ready")) buttons << item;
        QCOMPARE(buttons.size(), 2);
        auto *longTab = buttons[0]->property("text").toString() == title ? buttons[0] : buttons[1];
        auto *shortTab = longTab == buttons[0] ? buttons[1] : buttons[0];
        auto *text = longTab->property("contentItem").value<QQuickItem *>();
        QVERIFY(text);
        QTRY_VERIFY(text->property("lineCount").toInt() > 1);
        QVERIFY(text->property("lineCount").toInt() <= 2);
        auto *iface = QAccessible::queryAccessibleInterface(longTab);
        QVERIFY(iface);
        QCOMPARE(iface->role(), QAccessible::PageTab);
        QCOMPARE(iface->text(QAccessible::Name), title);
        QVERIFY(iface->state().focusable && iface->state().selected);
        QCOMPARE(QAccessible::queryAccessibleInterface(shortTab)->text(QAccessible::Name), QStringLiteral("Ready"));
        auto *tip = longTab->findChild<QObject *>(QStringLiteral("tabTitleTip"));
        QVERIFY(tip);
        QTRY_COMPARE(shortTab->mapToScene(QPointF(shortTab->width(), 0)).x(), qreal(width));
        const auto longPoint = longTab->mapToScene(longTab->boundingRect().center()).toPoint();
        const auto shortPoint = shortTab->mapToScene(shortTab->boundingRect().center()).toPoint();
        QTest::mouseMove(&p.window, QPoint(width / 2, 500));
        QTRY_VERIFY(!longTab->property("hovered").toBool());
        QTest::mouseMove(&p.window, longPoint);
        QTRY_VERIFY(longTab->property("hovered").toBool());
        if (text->property("truncated").toBool()) QTRY_VERIFY(tip->property("opened").toBool());
        QTest::mouseClick(&p.window, Qt::LeftButton, Qt::NoModifier, shortPoint);
        QTRY_VERIFY(QAccessible::queryAccessibleInterface(shortTab)->state().selected);
        QTRY_VERIFY(!tip->property("visible").toBool());
        QTest::mouseClick(&p.window, Qt::LeftButton, Qt::NoModifier, longPoint);
        QTRY_VERIFY(QAccessible::queryAccessibleInterface(longTab)->state().selected);
        QVERIFY(!tip->property("visible").toBool());
        // Keep the pointer over the tab beyond the hover delay.
        QTest::qWait(600);
        QVERIFY(!tip->property("visible").toBool());
        QTest::mouseMove(&p.window, QPoint(width / 2, 500));
        QTRY_VERIFY(!longTab->property("hovered").toBool());
        shortTab->forceActiveFocus();
        QTRY_VERIFY(shortTab->hasActiveFocus());
        longTab->forceActiveFocus(Qt::TabFocusReason);
        QTRY_VERIFY(longTab->property("visualFocus").toBool());
        QCOMPARE(tip->property("text").toString(), title);
        if (text->property("truncated").toBool()) {
            QTRY_VERIFY(tip->property("opened").toBool());
            auto *label = tip->property("contentItem").value<QQuickItem *>();
            QVERIFY(label);
            QCOMPARE(label->property("textFormat").toInt(), 0);
            QCOMPARE(label->property("text").toString(), title);
            QVERIFY(!label->property("truncated").toBool());
            QVERIFY(label->height() >= label->property("contentHeight").toReal() - 1);
        }
        auto *body = p.item(QStringLiteral("body"));
        QVERIFY(body);
        auto *bar = root->property("bar").value<QQuickItem *>();
        QVERIFY(bar);
        QTRY_VERIFY(body->mapToScene(QPointF()).y() >= bar->mapToScene(QPointF()).y() + bar->height() - 1);
        QTRY_VERIFY(shortTab->mapToScene(QPointF(shortTab->width(), 0)).x() <= p.window.width());
        QTest::mouseClick(&p.window, Qt::LeftButton, Qt::NoModifier,
            shortTab->mapToScene(QPointF(shortTab->width() / 2, shortTab->height() / 2)).toPoint());
        QTRY_VERIFY(QAccessible::queryAccessibleInterface(shortTab)->state().selected);
        QVERIFY(!QAccessible::queryAccessibleInterface(longTab)->state().selected);
        QCOMPARE(QAccessible::queryAccessibleInterface(longTab)->text(QAccessible::Name), title);
        QTRY_VERIFY(!tip->property("visible").toBool());
        QTest::keyClick(&p.window, Qt::Key_Left);
        QTRY_VERIFY(longTab->hasActiveFocus());
        if (text->property("truncated").toBool()) QTRY_VERIFY(tip->property("opened").toBool());
        QTest::keyClick(&p.window, Qt::Key_Right);
        QTRY_VERIFY(shortTab->hasActiveFocus());
        QTRY_VERIFY(QAccessible::queryAccessibleInterface(shortTab)->state().selected);
        QTRY_VERIFY(!tip->property("visible").toBool());

        QScopedPointer<QPointingDevice> touch(QTest::createTouchDevice());
        const auto tap = [&](const QPoint &point) {
            QTest::touchEvent(&p.window, touch.data()).press(0, point, &p.window);
            QTest::touchEvent(&p.window, touch.data()).release(0, point, &p.window);
        };
        tap(shortPoint);
        QTRY_VERIFY(QAccessible::queryAccessibleInterface(shortTab)->state().selected);
        tap(longPoint);
        QTRY_VERIFY(QAccessible::queryAccessibleInterface(longTab)->state().selected);
        QVERIFY(!tip->property("visible").toBool());
        QTest::qWait(600);
        QVERIFY(!tip->property("visible").toBool());

        shortTab->forceActiveFocus(Qt::BacktabFocusReason);
        QTest::keyClick(&p.window, Qt::Key_Backtab, Qt::ShiftModifier);
        QTRY_VERIFY(longTab->hasActiveFocus());
        if (text->property("truncated").toBool()) QTRY_VERIFY(tip->property("opened").toBool());
        tap(shortPoint);
        QTRY_VERIFY(QAccessible::queryAccessibleInterface(shortTab)->state().selected);
        QTRY_VERIFY(!tip->property("visible").toBool());

        QCOMPARE(QAccessible::queryAccessibleInterface(longTab)->text(QAccessible::Name), title);
        QVERIFY(p.errors.isEmpty());
    }
    void proseCards_data()
    {
        QTest::addColumn<bool>("nested");
        QTest::addColumn<bool>("prose");
        QTest::addColumn<bool>("nestedCard");
        QTest::newRow("direct-prose") << false << true << false;
        QTest::newRow("nested-prose") << true << true << false;
        QTest::newRow("direct-short") << false << false << false;
        QTest::newRow("nested-short") << true << false << false;
        QTest::newRow("nested-card-prose") << false << true << true;
        QTest::newRow("nested-card-short") << false << false << true;
    }
    void proseCards()
    {
        QFETCH(bool, nested);
        QFETCH(bool, prose);
        QFETCH(bool, nestedCard);
        Pipeline p;
        QJsonArray definitions{json(R"({"id":"root","component":"Row","children":["a","b"]})")};
        const auto paragraph = QStringLiteral("The archive team keeps a record of each delivery so the next shift can find the documents and arrange their return. ").repeated(5);
        for (const auto &id : {QStringLiteral("a"), QStringLiteral("b")}) {
            const auto leaf = id + QStringLiteral("Text");
            const auto column = id + QStringLiteral("Column");
            const auto inner = id + QStringLiteral("Inner");
            definitions << QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("component"), QStringLiteral("Card")},
                {QStringLiteral("child"), nestedCard ? inner : nested ? column : leaf}};
            if (nestedCard) definitions << QJsonObject{{QStringLiteral("id"), inner}, {QStringLiteral("component"), QStringLiteral("Card")},
                {QStringLiteral("child"), leaf}};
            if (nested) definitions << QJsonObject{{QStringLiteral("id"), column}, {QStringLiteral("component"), QStringLiteral("Column")},
                {QStringLiteral("children"), QJsonArray{leaf}}};
            definitions << QJsonObject{{QStringLiteral("id"), leaf}, {QStringLiteral("component"), QStringLiteral("Text")},
                {QStringLiteral("text"), prose ? paragraph : QStringLiteral("Ready")}};
        }
        p.process(create(definitions));
        QVERIFY(p.errors.isEmpty());
        auto *a = p.item(QStringLiteral("a"));
        auto *b = p.item(QStringLiteral("b"));
        auto *text = p.item(QStringLiteral("aText"));
        QVERIFY(a && b && text);
        for (int width : {360, 720, 1200, 360}) {
            size(p, width);
            QTRY_VERIFY(!p.window.grabWindow().isNull());
            if (prose && width == 360) QTRY_VERIFY(b->mapToScene(QPointF()).y() >= a->mapToScene(QPointF(0, a->height())).y());
            else {
                QTRY_VERIFY(qAbs(a->mapToScene(QPointF()).y() - b->mapToScene(QPointF()).y()) < 1);
                QVERIFY(b->mapToScene(QPointF()).x() >= a->mapToScene(QPointF(a->width(), 0)).x());
            }
            QCOMPARE(p.item(QStringLiteral("a")), a);
            QCOMPARE(p.item(QStringLiteral("b")), b);
            QCOMPARE(p.item(QStringLiteral("aText")), text);
            if (prose) {
                const auto font = text->property("contentItem").value<QObject *>()->property("font").value<QFont>();
                const qreal readable = 20 * QFontMetricsF(font).averageCharWidth();
                QVERIFY(p.node(QStringLiteral("aText"))->contractMinimumWidth() >= readable);
                QVERIFY(p.node(QStringLiteral("a"))->contractMinimumWidth() >= readable + 32);
                QVERIFY(text->width() >= readable);
            }
        }
        if (prose) {
            const auto minimum = p.node(QStringLiteral("aText"))->contractMinimumWidth();
            auto font = p.surface->font();
            font.setPixelSize(28);
            p.surface->setFont(font);
            QTRY_VERIFY(p.node(QStringLiteral("aText"))->contractMinimumWidth() > minimum * 1.5);
            size(p, 720);
            QTRY_VERIFY(b->mapToScene(QPointF()).y() >= a->mapToScene(QPointF(0, a->height())).y());
        }
        QVERIFY(p.errors.isEmpty());
    }
};
QTEST_MAIN(ReadabilityTest)
#include "tst_readability.moc"
