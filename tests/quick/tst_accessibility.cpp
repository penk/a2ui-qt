// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include <QFontInfo>
#include <algorithm>

using namespace quicktest;

static QList<QQuickItem *> options(QQuickItem *root)
{
    QList<QQuickItem *> found, pending{root};
    while (!pending.isEmpty()) {
        auto *item = pending.takeLast();
        pending += item->childItems();
        if (item->metaObject()->indexOfProperty("optionValue") >= 0) found << item;
    }
    std::sort(found.begin(), found.end(), [](const auto *a, const auto *b) {
        return a->property("optionValue").toString() < b->property("optionValue").toString();
    });
    return found;
}

static void update(Pipeline &p, const QJsonObject &definition)
{
    p.process(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")},
        {QStringLiteral("updateComponents"), QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")},
            {QStringLiteral("components"), QJsonArray{definition}}}}});
}

class AccessibilityTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QFontInfo(QGuiApplication::font()).family(); }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void optionNames_data()
    {
        QTest::addColumn<QString>("variant");
        QTest::addColumn<QString>("display");
        QTest::addColumn<int>("role");
        QTest::newRow("radio") << QStringLiteral("mutuallyExclusive") << QStringLiteral("checkbox") << int(QAccessible::RadioButton);
        QTest::newRow("checkbox") << QStringLiteral("multipleSelection") << QStringLiteral("checkbox") << int(QAccessible::CheckBox);
        QTest::newRow("chip") << QStringLiteral("multipleSelection") << QStringLiteral("chips") << int(QAccessible::CheckBox);
    }
    void optionNames()
    {
        QFETCH(QString, variant);
        QFETCH(QString, display);
        QFETCH(int, role);
        Pipeline p;
        auto definition = json(R"({"id":"root","component":"ChoicePicker","label":"Delivery","value":{"@path":"/selected"},"options":[{"label":"Collect at the desk","value":"a"},{"label":"Send to my address","value":"b"}]})");
        definition.insert(QStringLiteral("variant"), variant);
        definition.insert(QStringLiteral("displayStyle"), display);
        p.process(create(QJsonArray{definition}, {{QStringLiteral("selected"), QJsonArray{QStringLiteral("a")}}}));
        QVERIFY(p.errors.isEmpty());
        auto controls = options(p.item(QStringLiteral("root")));
        QCOMPARE(controls.size(), 2);
        for (auto *control : controls) {
            auto *iface = QAccessible::queryAccessibleInterface(control);
            QVERIFY(iface);
            QCOMPARE(iface->role(), QAccessible::Role(role));
            QCOMPARE(iface->text(QAccessible::Name), control->property("text").toString());
            QVERIFY(iface->state().focusable);
            QVERIFY(iface->state().checkable);
            QCOMPARE(bool(iface->state().checked), control->property("optionValue").toString() == QLatin1String("a"));
        }
        const QPointer<QQuickItem> second = controls[1];
        second->forceActiveFocus();
        QTest::keyClick(&p.window, Qt::Key_Space);
        QTRY_VERIFY(QAccessible::queryAccessibleInterface(second)->state().checked);
        QVERIFY(second->hasActiveFocus());
        QCOMPARE(options(p.item(QStringLiteral("root")))[1], second.data());
        auto list = definition.value(QStringLiteral("options")).toArray();
        auto option = list[1].toObject();
        option.insert(QStringLiteral("label"), QStringLiteral("Deliver to the office"));
        list[1] = option;
        definition.insert(QStringLiteral("options"), list);
        update(p, definition);
        QCOMPARE(options(p.item(QStringLiteral("root")))[1], second.data());
        QTRY_COMPARE(QAccessible::queryAccessibleInterface(second)->text(QAccessible::Name), QStringLiteral("Deliver to the office"));
        QVERIFY(QAccessible::queryAccessibleInterface(second)->state().checked);
        QVERIFY(second->hasActiveFocus());
        if (variant == QLatin1String("multipleSelection")) {
            QTest::keyClick(&p.window, Qt::Key_Space);
            QTRY_VERIFY(!QAccessible::queryAccessibleInterface(second)->state().checked);
        }
        QVERIFY(p.errors.isEmpty());
    }
    void basicDefaults_data()
    {
        QTest::addColumn<QString>("type");
        for (const auto &type : Catalog::basic().api().components().keys())
            QTest::newRow(qPrintable(type)) << type;
    }
    void basicDefaults()
    {
        QFETCH(QString, type);
        Pipeline p;
        QJsonObject definition{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), type}};
        if (type == QLatin1String("Text")) definition.insert(QStringLiteral("text"), QString{});
        if (type == QLatin1String("Icon")) definition.insert(QStringLiteral("name"), QStringLiteral("settings"));
        if (type == QLatin1String("Image") || type == QLatin1String("Video") || type == QLatin1String("AudioPlayer"))
            definition.insert(QStringLiteral("url"), QStringLiteral("https://example.test/asset"));
        if (type == QLatin1String("Button") || type == QLatin1String("Card")) definition.insert(QStringLiteral("child"), QStringLiteral("body"));
        if (type == QLatin1String("Button")) definition.insert(QStringLiteral("action"), json(R"({"event":{"name":"run"}})"));
        if (type == QLatin1String("Row") || type == QLatin1String("Column") || type == QLatin1String("List"))
            definition.insert(QStringLiteral("children"), QJsonArray{QStringLiteral("body")});
        if (type == QLatin1String("Modal")) {
            definition.insert(QStringLiteral("trigger"), QStringLiteral("body"));
            definition.insert(QStringLiteral("content"), QStringLiteral("body"));
        }
        if (type == QLatin1String("Tabs")) definition.insert(QStringLiteral("tabs"), QJsonArray{json(R"({"title":"Page","child":"body"})")});
        if (type == QLatin1String("ChoicePicker")) {
            definition.insert(QStringLiteral("options"), QJsonArray{json(R"({"label":"Option","value":"a"})")});
            definition.insert(QStringLiteral("value"), QJsonArray{});
        }
        if (type == QLatin1String("CheckBox")) {
            definition.insert(QStringLiteral("label"), QString{});
            definition.insert(QStringLiteral("value"), true);
        }
        if (type == QLatin1String("TextField")) {
            definition.insert(QStringLiteral("label"), QString{});
            definition.insert(QStringLiteral("value"), QStringLiteral("Entry"));
        }
        if (type == QLatin1String("Slider")) {
            definition.insert(QStringLiteral("value"), 4);
            definition.insert(QStringLiteral("max"), 10);
        }
        if (type == QLatin1String("DateTimeInput")) {
            definition.insert(QStringLiteral("enableDate"), true);
            definition.insert(QStringLiteral("value"), QStringLiteral("2026-03-10"));
        }
        p.process(create(QJsonArray{definition, json(R"({"id":"body","component":"Text","text":""})")}));
        QVERIFY2(p.errors.isEmpty(), qPrintable(QString::fromUtf8(QJsonDocument(p.errors).toJson())));
        auto *view = p.node(QStringLiteral("root"));
        QVERIFY(view && view->accessibilityTarget());
        auto *target = view->accessibilityTarget();
        auto *iface = QAccessible::queryAccessibleInterface(target);
        QVERIFY(iface);
        const auto role = iface->role();
        QQmlComponent bare(&p.engine, QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Basic/%1.qml").arg(type)));
        QVERIFY2(bare.isReady(), qPrintable(bare.errorString()));
        std::unique_ptr<QObject> object(bare.createWithInitialProperties({{QStringLiteral("node"), QVariant::fromValue(view->facade())}}));
        auto *native = qobject_cast<QQuickItem *>(object.get());
        QVERIFY2(native, qPrintable(bare.errorString()));
        native->setObjectName(view->implementation()->objectName());
        native->setParentItem(p.surface);
        native->setSize(view->implementation()->size());
        settle();
        QQuickItem *nativeTarget = native;
        if (type == QLatin1String("Button")) nativeTarget = native->property("control").value<QQuickItem *>();
        else if (type == QLatin1String("TextField") || type == QLatin1String("CheckBox")
                 || type == QLatin1String("Slider") || type == QLatin1String("DateTimeInput")) {
            nativeTarget = native->property("input").value<QQuickItem *>();
            if (!nativeTarget) nativeTarget = native->findChild<QQuickItem *>(QStringLiteral("input"));
        }
        QVERIFY(nativeTarget);
        QQmlComponent attach(&p.engine);
        attach.setData("import QtQuick\nQtObject { required property Item nativeItem; required property int itemRole; Component.onCompleted: nativeItem.Accessible.role = itemRole }",
            QUrl(QStringLiteral("qrc:/tests/native-accessibility.qml")));
        std::unique_ptr<QObject> attached(attach.createWithInitialProperties({{QStringLiteral("nativeItem"), QVariant::fromValue(nativeTarget)},
            {QStringLiteral("itemRole"), int(role)}}));
        QVERIFY2(attached, qPrintable(attach.errorString()));
        auto *nativeInterface = QAccessible::queryAccessibleInterface(nativeTarget);
        QVERIFY(nativeInterface);
        const auto defaultName = nativeInterface->text(QAccessible::Name);
        if (type == QLatin1String("DateTimeInput")) QCOMPARE(defaultName, QStringLiteral("Date date"));
        QCOMPARE(iface->text(QAccessible::Name), defaultName);
        for (const auto &name : {QStringLiteral("Override"), QString{}, defaultName}) {
            if (name == defaultName) definition.remove(QStringLiteral("@accessibility"));
            else definition.insert(QStringLiteral("@accessibility"), QJsonObject{{QStringLiteral("label"), name}});
            update(p, definition);
            QCOMPARE(view->accessibilityTarget(), target);
            iface = QAccessible::queryAccessibleInterface(target);
            QVERIFY(iface);
            QCOMPARE(iface->text(QAccessible::Name), name);
            QCOMPARE(iface->role(), role);
            QVERIFY(!iface->state().disabled);
        }
        QVERIFY(p.errors.isEmpty());
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join(QLatin1Char('\n'))));
    }
    void dateNames_data()
    {
        QTest::addColumn<bool>("date");
        QTest::addColumn<bool>("time");
        QTest::newRow("date") << true << false;
        QTest::newRow("time") << false << true;
        QTest::newRow("both") << true << true;
    }
    void dateNames()
    {
        QFETCH(bool, date);
        QFETCH(bool, time);
        Pipeline p;
        auto definition = json(R"({"id":"root","component":"DateTimeInput","value":""})");
        definition.insert(QStringLiteral("enableDate"), date);
        definition.insert(QStringLiteral("enableTime"), time);
        p.process(create(QJsonArray{definition}));
        QVERIFY(p.errors.isEmpty());
        auto *target = p.node(QStringLiteral("root"))->accessibilityTarget();
        const auto fallback = date ? QStringLiteral("Date date") : QStringLiteral("Time time");
        auto *iface = QAccessible::queryAccessibleInterface(target);
        QVERIFY(iface);
        QCOMPARE(iface->role(), QAccessible::EditableText);
        QCOMPARE(iface->text(QAccessible::Name), fallback);
        QVERIFY(iface->state().editable && iface->state().focusable);
        definition.insert(QStringLiteral("label"), QStringLiteral("Appointment"));
        update(p, definition);
        QCOMPARE(QAccessible::queryAccessibleInterface(target)->text(QAccessible::Name), QStringLiteral("Appointment"));
        definition.insert(QStringLiteral("@accessibility"), json(R"({"label":"Schedule"})"));
        update(p, definition);
        QCOMPARE(QAccessible::queryAccessibleInterface(target)->text(QAccessible::Name), QStringLiteral("Schedule"));
        definition.insert(QStringLiteral("@accessibility"), json(R"({"label":""})"));
        update(p, definition);
        QCOMPARE(QAccessible::queryAccessibleInterface(target)->text(QAccessible::Name), QString{});
        definition.remove(QStringLiteral("label"));
        definition.remove(QStringLiteral("@accessibility"));
        update(p, definition);
        QCOMPARE(p.node(QStringLiteral("root"))->accessibilityTarget(), target);
        QCOMPARE(QAccessible::queryAccessibleInterface(target)->text(QAccessible::Name), fallback);
    }
};
QTEST_MAIN(AccessibilityTest)
#include "tst_accessibility.moc"
