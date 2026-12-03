// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "../quick/pipeline.h"
#include <quick/registry/a2uidatacatalog.h>
#include <QFontInfo>
#include <algorithm>

using namespace quicktest;

static QList<QQuickItem *> headings(QQuickItem *root)
{
    QList<QQuickItem *> result, pending{root};
    while (!pending.isEmpty()) {
        auto *item = pending.takeLast();
        pending += item->childItems();
        if (item->metaObject()->indexOfProperty("index") >= 0
            && item->metaObject()->indexOfProperty("model") >= 0
            && item->metaObject()->indexOfProperty("text") >= 0) result << item;
    }
    std::sort(result.begin(), result.end(), [](const auto *a, const auto *b) {
        return a->property("index").toInt() < b->property("index").toInt();
    });
    return result;
}

class TableAccessibilityTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QFontInfo(QGuiApplication::font()).family(); }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void sortNames()
    {
        Pipeline p;
        p.processor->addCatalog(A2uiDataCatalog::createCatalog(&p.engine));
        auto definition = json(R"({"id":"root","component":"Table","@accessibility":{"label":"Directory"},"columns":[{"key":"name","title":"Name"},{"key":"office","title":"Office"}],"rows":[{"id":"a","name":"Taylor","office":"West"},{"id":"b","name":"Morgan","office":"East"}]})");
        auto message = create(QJsonArray{definition});
        auto surface = message.value(QStringLiteral("createSurface")).toObject();
        surface.insert(QStringLiteral("catalogId"), QStringLiteral("urn:a2ui-qt:data:1"));
        message.insert(QStringLiteral("createSurface"), surface);
        p.process(message);
        QVERIFY(p.errors.isEmpty());
        auto *root = p.item(QStringLiteral("root"));
        QVERIFY(root);
        auto *header = root->findChild<QQuickItem *>(QStringLiteral("tableHeader"));
        QVERIFY(header);
        QTRY_COMPARE(headings(header).size(), 2);
        for (auto *button : headings(header)) {
            auto *iface = QAccessible::queryAccessibleInterface(button);
            QVERIFY(iface);
            QCOMPARE(iface->role(), QAccessible::Button);
            QCOMPARE(iface->text(QAccessible::Name), button->property("index").toInt() == 0 ? QStringLiteral("Name") : QStringLiteral("Office"));
            QCOMPARE(iface->text(QAccessible::Description), QStringLiteral("Not sorted"));
            QVERIFY(iface->state().focusable && !iface->state().disabled);
        }
        for (int step = 0; step < 3; ++step) {
            const int column = step == 2 ? 1 : 0;
            auto *button = headings(header)[column];
            QTest::mouseClick(&p.window, Qt::LeftButton, Qt::NoModifier,
                button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
            for (auto *heading : headings(header)) {
                auto *iface = QAccessible::queryAccessibleInterface(heading);
                QVERIFY(iface);
                const int index = heading->property("index").toInt();
                QCOMPARE(iface->text(QAccessible::Name), index == 0 ? QStringLiteral("Name") : QStringLiteral("Office"));
                QCOMPARE(iface->text(QAccessible::Description), index != column ? QStringLiteral("Not sorted")
                    : step == 1 ? QStringLiteral("Sorted descending") : QStringLiteral("Sorted ascending"));
                QCOMPARE(iface->role(), QAccessible::Button);
                QVERIFY(!iface->state().pressed);
            }
        }
        auto columns = definition.value(QStringLiteral("columns")).toArray();
        auto first = columns[0].toObject();
        first.insert(QStringLiteral("title"), QStringLiteral("Record name"));
        columns[0] = first;
        definition.insert(QStringLiteral("columns"), columns);
        p.process(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")},
            {QStringLiteral("updateComponents"), QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")},
                {QStringLiteral("components"), QJsonArray{definition}}}}});
        QTRY_COMPARE(headings(header).size(), 2);
        QTRY_COMPARE(QAccessible::queryAccessibleInterface(headings(header)[0])->text(QAccessible::Name), QStringLiteral("Record name"));
        for (auto *heading : headings(header))
            QCOMPARE(QAccessible::queryAccessibleInterface(heading)->text(QAccessible::Description), QStringLiteral("Not sorted"));
        QVERIFY(p.errors.isEmpty());
    }
};
QTEST_MAIN(TableAccessibilityTest)
#include "tst_accessibility.moc"
