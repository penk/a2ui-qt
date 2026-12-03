// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QtQuickTest/quicktest.h>
#include <QJsonDocument>
#include "pipeline.h"
#include "mocksource.h"
#include <quick/contract/temporalvalue.h>
#include <QElapsedTimer>
#include <QLocale>
using namespace quicktest;

namespace {
struct Input {
    MockSource source;
    Node node;
    QQmlEngine engine;
    QQuickWindow window;
    QQuickItem *root = nullptr;
    QStringList warnings;
    Input(const QString &type, QVariantMap props) : source(type), node(&source) {
        source.values = std::move(props); emit source.propsChanged();
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        QObject::connect(&engine, &QQmlEngine::warnings, &engine, [this](const QList<QQmlError> &errors) { for (const auto &e : errors) warnings << e.toString(); });
        QQmlComponent component(&engine); component.loadUrl(QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Basic/%1.qml").arg(type)));
        if (!component.isReady()) qFatal("%s",qPrintable(component.errorString()));
        root = qobject_cast<QQuickItem *>(component.createWithInitialProperties({{QStringLiteral("node"),QVariant::fromValue(&node)}}));
        if (!root) qFatal("%s",qPrintable(component.errorString()));
        root->setParentItem(window.contentItem()); root->setParent(window.contentItem());
        root->setWidth(400); root->setHeight(root->implicitHeight()); window.resize(400,500); window.show(); settle();
    }
    ~Input() { delete root; settle(); }
    QQuickItem *control() const { return root->property("control").value<QQuickItem *>(); }
    void key(QQuickItem *target, Qt::Key key) { target->forceActiveFocus(); QTest::keyClick(&window,key); settle(); }
};
QVariantMap props(const char *text) { return json(text).toVariantMap(); }
QList<QQuickItem *> options(QQuickItem *root) {
    QList<QQuickItem *> out;
    std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        if (item->property("optionValue").isValid()) out << item;
        for (auto *child : item->childItems()) walk(child);
    }; walk(root); return out;
}
}
class InputsTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"),13)); }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void checkbox();
    void choices_data();
    void choices();
    void slider();
    void temporal();
    void dateEditor();
    void listIdentityAndScale();
    void listAlign_data();
    void listAlign();
    void accessibility();
    void checkHints();
    void pickerKeyboard();
};
void InputsTest::checkbox() {
    Input f(QStringLiteral("CheckBox"), props(R"({"label":"Agree","value":false})"));
    auto *c=f.control(); QVERIFY(c); QCOMPARE(f.source.writes,0);
    f.source.set(QStringLiteral("value"),true); settle(); QVERIFY(c->property("checked").toBool()); QCOMPARE(f.source.writes,0);
    f.key(c,Qt::Key_Space); QCOMPARE(f.source.writes,1); QCOMPARE(f.source.lastValue.toBool(),false);
    f.source.set(QStringLiteral("value"),true); settle(); QVERIFY(c->property("checked").toBool()); QCOMPARE(f.source.writes,1);
    f.key(c,Qt::Key_Return); QCOMPARE(f.source.writes,2); QCOMPARE(f.source.lastValue.toBool(),false);
    QVERIFY2(f.warnings.isEmpty(),qPrintable(f.warnings.join('\n')));
}
void InputsTest::choices_data() {
    QTest::addColumn<QString>("variant"); QTest::addColumn<QString>("style");
    for (const auto &v:{"multipleSelection","mutuallyExclusive"}) for (const auto &s:{"checkbox","chips"})
        QTest::newRow(qPrintable(QString::fromLatin1(v)+QLatin1Char('-')+QString::fromLatin1(s))) << QString::fromLatin1(v) << QString::fromLatin1(s);
}
void InputsTest::choices() {
    QFETCH(QString,variant); QFETCH(QString,style);
    auto p=props(R"({"label":"Options","filterable":true,"value":["a"],"options":[{"label":"Alpha","value":"a"},{"label":"Beta","value":"b"}]})");
    p[QStringLiteral("variant")]=variant; p[QStringLiteral("displayStyle")]=style;
    Input f(QStringLiteral("ChoicePicker"),p); auto opts=options(f.root); QCOMPARE(opts.size(),2); QCOMPARE(f.source.writes,0);
    f.key(opts[1],Qt::Key_Space); QCOMPARE(f.source.writes,1);
    auto selected=f.source.lastValue.toStringList(); QVERIFY(selected.contains(QStringLiteral("b"))); QCOMPARE(selected.contains(QStringLiteral("a")),variant==QLatin1String("multipleSelection"));
    f.source.set(QStringLiteral("value"),QStringList{QStringLiteral("a")}); settle(); QCOMPARE(f.source.writes,1);
    QVERIFY(opts[0]->property("checked").toBool()); QVERIFY(!opts[1]->property("checked").toBool());
    if (variant==QLatin1String("mutuallyExclusive")) { f.key(opts[0],Qt::Key_Right); QCOMPARE(f.source.lastValue.toStringList(),QStringList{QStringLiteral("b")}); }
    auto *filter=f.root->findChild<QQuickItem *>(QStringLiteral("choiceFilter")); QVERIFY(filter);
    filter->setProperty("text",QStringLiteral("bETA")); settle(); opts=options(f.root); QCOMPARE(opts.size(),1); QCOMPARE(opts[0]->property("optionValue").toString(),QStringLiteral("b"));
    const int count=f.source.writes; filter->setProperty("text",QStringLiteral("none")); settle(); QCOMPARE(options(f.root).size(),0); QCOMPARE(f.source.writes,count);
    QVERIFY2(f.warnings.isEmpty(),qPrintable(f.warnings.join('\n')));
}
void InputsTest::slider() {
    Input f(QStringLiteral("Slider"),props(R"({"label":"Level","min":0.5,"max":1.5,"steps":4,"value":0.5})"));
    auto *c=f.control(); QVERIFY(c); QCOMPARE(c->property("stepSize").toDouble(),0.25); QCOMPARE(f.source.writes,0);
    f.key(c,Qt::Key_Right); QCOMPARE(f.source.writes,1); QCOMPARE(f.source.lastValue.toDouble(),0.75);
    f.source.set(QStringLiteral("value"),1.5); settle(); QCOMPARE(c->property("value").toDouble(),1.5); QCOMPARE(f.source.writes,1);
    f.key(c,Qt::Key_Right); QCOMPARE(c->property("value").toDouble(),1.5);
    f.source.set(QStringLiteral("value"),-100); settle(); QCOMPARE(c->property("value").toDouble(),0.5); // no model repair write
    QCOMPARE(f.source.writes,1);
    auto *iface=QAccessible::queryAccessibleInterface(c); QVERIFY(iface); QCOMPARE(iface->role(),QAccessible::Slider); QVERIFY(iface->valueInterface());
    QCOMPARE(iface->valueInterface()->minimumValue().toDouble(),0.5); QCOMPARE(iface->valueInterface()->maximumValue().toDouble(),1.5);
    QVERIFY2(f.warnings.isEmpty(),qPrintable(f.warnings.join('\n')));
}
void InputsTest::temporal() {
    TemporalValue codec;
    const auto prior=QLocale();
    for (const auto &locale:{QLocale(QLocale::English,QLocale::UnitedStates),QLocale(QLocale::German,QLocale::Germany)}) {
        QLocale::setDefault(locale);
        for (const auto &wire:{QStringLiteral("2025-01-31"),QStringLiteral("09:30:00"),QStringLiteral("2025-01-31T09:30:00"),QStringLiteral("2025-01-31T09:30:00+02:00"),QStringLiteral("2025-01-31T09:30:00Z"),QStringLiteral("2025-01-31T09:30:00.123Z")}) {
            const bool date=wire.contains(QLatin1Char('-')), time=wire.contains(QLatin1Char(':'));
            const auto d=codec.describe(wire,date,time,{},{}); QVERIFY(d.value(QStringLiteral("valid")).toBool());
            const auto result=codec.edit(d.value(QStringLiteral("dateText")).toString(),d.value(QStringLiteral("timeText")).toString(),date,time,wire,{},{});
            QVERIFY2(result.value(QStringLiteral("valid")).toBool(),qPrintable(wire + QString::fromLatin1(QJsonDocument::fromVariant(d).toJson()) + QString::fromLatin1(QJsonDocument::fromVariant(result).toJson()))); QCOMPARE(result.value(QStringLiteral("value")).toString(),wire);
        }
    }
    QLocale::setDefault(prior);
    QVERIFY(!codec.describe(QStringLiteral("2025-02-30"),true,false,{},{}).value(QStringLiteral("valid")).toBool());
    QVERIFY(!codec.describe(QStringLiteral("2025-01-31"),true,false,QStringLiteral("2025-02-01"),{}).value(QStringLiteral("valid")).toBool());
    QVERIFY(!codec.describe(QStringLiteral("09:30:00"),false,true,{},QStringLiteral("09:00:00")).value(QStringLiteral("valid")).toBool());
    QVERIFY(!codec.describe(QStringLiteral("2025-01-31T09:30:00+02:00"),true,true,QStringLiteral("2025-01-31T08:00:00Z"),{}).value(QStringLiteral("valid")).toBool());
    QVERIFY(!codec.describe(QStringLiteral("bad"),true,true,{},{}).value(QStringLiteral("valid")).toBool());
    QVERIFY(!codec.describe(QStringLiteral("2025-01-31"),false,false,{},{}).value(QStringLiteral("valid")).toBool());
}
void InputsTest::dateEditor() {
    Input f(QStringLiteral("DateTimeInput"),props(R"({"label":"When","enableDate":true,"enableTime":true,"value":"2025-01-31T09:30:00+02:00","min":"2025-01-01T00:00:00+02:00","max":"2025-12-31T23:59:59+02:00"})"));
    QCOMPARE(f.source.writes,0);
    f.source.set(QStringLiteral("value"),QStringLiteral("2025-02-01T10:00:00+02:00")); settle(); QCOMPARE(f.source.writes,0);
    auto *date=f.root->findChild<QQuickItem *>(QStringLiteral("input")); QVERIFY(date);
    date->setProperty("text",QStringLiteral("2025-03-02")); f.key(date,Qt::Key_Return);
    QVERIFY2(f.source.writes==1,qPrintable(f.root->property("editError").toString())); QCOMPARE(f.source.lastValue.toString(),QStringLiteral("2025-03-02T10:00:00+02:00"));
    date->setProperty("text",QStringLiteral("2026-03-02")); f.key(date,Qt::Key_Return); QCOMPARE(f.source.writes,1); QVERIFY(!f.root->property("editError").toString().isEmpty());
    date->setProperty("text",QStringLiteral("invalid")); f.key(date,Qt::Key_Return); QCOMPARE(f.source.writes,1);
    QVERIFY2(f.warnings.isEmpty(),qPrintable(f.warnings.join('\n')));
}
void InputsTest::listIdentityAndScale() {
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"List","children":["a","b","c"]},{"id":"a","component":"Text","text":"A"},{"id":"b","component":"Text","text":"B"},{"id":"c","component":"Text","text":"C"}])")));
    QTRY_VERIFY_WITH_TIMEOUT(p.item(QStringLiteral("a")) && p.item(QStringLiteral("b")), 30000);
    QPointer<QQuickItem> a=p.item(QStringLiteral("a")), b=p.item(QStringLiteral("b")); QVERIFY(a && b);
    p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"List","children":["c","a","b"]}]}})"));
    QCOMPARE(p.item(QStringLiteral("a")),a.data()); QCOMPARE(p.item(QStringLiteral("b")),b.data());
    QTRY_VERIFY_WITH_TIMEOUT(p.item(QStringLiteral("c")) && p.item(QStringLiteral("c"))->mapToScene({0,0}).y()<a->mapToScene({0,0}).y(), 30000);
    p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"List","children":["a","b"]}]}})"));
    QCOMPARE(p.item(QStringLiteral("a")),a.data()); QCOMPARE(p.item(QStringLiteral("b")),b.data());
    Pipeline big;
    QJsonArray rows; for(int i=0;i<1000;++i) rows << QJsonObject{{"name",QStringLiteral("Row %1").arg(i)}};
    QElapsedTimer timer; timer.start();
    big.process(create(components(R"([{"id":"root","component":"List","children":{"componentId":"row","path":"/items"}},{"id":"row","component":"Text","text":{"@call":"formatString","args":{"value":"${@index()}: ${name}"}}}])"),QJsonObject{{"items",rows}}));
    QTRY_VERIFY_WITH_TIMEOUT(views(big.surface).size()-1>0 && views(big.surface).size()-1<100 && big.item(QStringLiteral("row")), 30000);
    const auto mounted=views(big.surface).size()-1;
    QVERIFY(mounted>0 && mounted<100); QCOMPARE(big.item(QStringLiteral("row"))->property("text").toString(),QStringLiteral("0\\: Row 0"));
    qInfo("List 1000 rows: %d mounted delegates, %lld ms to mount",int(mounted),timer.elapsed());
    auto *list=big.item(QStringLiteral("root"))->property("view").value<QQuickItem *>(); QVERIFY(list);
    QVERIFY(QMetaObject::invokeMethod(list,"positionViewAtEnd"));
    const auto last = [&] {
        for (auto *v : views(big.surface))
            if (v->implementation() && v->implementation()->property("text").toString() == QLatin1String("999\\: Row 999")) return true;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(last(), 30000); QVERIFY(views(big.surface).size()<100);
    QVERIFY2(big.warnings.isEmpty(),qPrintable(big.warnings.join('\n'))); QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
}
void InputsTest::listAlign_data() {
    QTest::addColumn<QString>("direction"); QTest::addColumn<QString>("align");
    for(auto d:{"horizontal","vertical"}) for(auto a:{"start","center","end","stretch"}) QTest::newRow(qPrintable(QString::fromLatin1(d)+QLatin1Char('-')+QString::fromLatin1(a))) << QString::fromLatin1(d) << QString::fromLatin1(a);
}
void InputsTest::listAlign() {
    QFETCH(QString,direction); QFETCH(QString,align);
    Pipeline p; auto items=components(R"([{"id":"root","component":"List","children":["a"]},{"id":"a","component":"Icon","name":"star"}])");
    auto root=items[0].toObject(); root[QStringLiteral("direction")]=direction; root[QStringLiteral("align")]=align; items[0]=root;
    p.process(create(items));
    QTRY_VERIFY_WITH_TIMEOUT(p.node(QStringLiteral("a")), 30000);
    auto *a=p.node(QStringLiteral("a")); QVERIFY(a);
    QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
    const bool horizontal=direction==QLatin1String("horizontal");
    const auto offset = [&] { const auto pos = a->mapToItem(p.item(QStringLiteral("root")), {0,0}); return horizontal ? pos.y() : pos.x(); };
    const auto available = [&] { return horizontal ? p.item(QStringLiteral("root"))->height() : p.item(QStringLiteral("root"))->width(); };
    const auto size = [&] { return horizontal ? a->height() : a->width(); };
    if(align==QLatin1String("stretch")) QTRY_COMPARE_WITH_TIMEOUT(size(),available(),30000);
    else if(align==QLatin1String("start")) QTRY_COMPARE_WITH_TIMEOUT(offset(),0.,30000);
    else if(align==QLatin1String("center")) QTRY_COMPARE_WITH_TIMEOUT(offset(),(available()-size())/2,30000);
    else QTRY_COMPARE_WITH_TIMEOUT(offset(),available()-size(),30000);
    QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
}
void InputsTest::accessibility() {
    Pipeline p; p.process(create(components(R"([{"id":"root","component":"Column","children":["c","s","p","d"]},{"id":"c","component":"CheckBox","label":"Agree","value":true},{"id":"s","component":"Slider","label":"Level","value":5,"max":10},{"id":"p","component":"ChoicePicker","label":"Options","options":[{"label":"A","value":"a"}],"value":["a"]},{"id":"d","component":"DateTimeInput","label":"Time","enableTime":true,"value":"09:00:00"}])")));
    for(const auto &id:{"c","s","p","d"}) { auto *v=p.node(QString::fromLatin1(id)); QVERIFY(v && v->accessibilityTarget()); auto *iface=QAccessible::queryAccessibleInterface(v->accessibilityTarget()); QVERIFY(iface); QVERIFY(!iface->text(QAccessible::Name).isEmpty()); }
    auto *c=QAccessible::queryAccessibleInterface(p.node(QStringLiteral("c"))->accessibilityTarget()); QCOMPARE(c->role(),QAccessible::CheckBox); QVERIFY(c->state().checked);
    auto *s=QAccessible::queryAccessibleInterface(p.node(QStringLiteral("s"))->accessibilityTarget()); QVERIFY(s->valueInterface()); QCOMPARE(s->valueInterface()->currentValue().toDouble(),5.);
    auto *oldEditor=p.node(QStringLiteral("d"))->accessibilityTarget();
    p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"d","component":"DateTimeInput","label":"Date","enableDate":true,"value":"2025-01-31"}]}})"));
    auto *newEditor=p.node(QStringLiteral("d"))->accessibilityTarget(); QVERIFY(newEditor && newEditor!=oldEditor); QVERIFY(newEditor->isVisible());
    QCOMPARE(QAccessible::queryAccessibleInterface(newEditor)->role(),QAccessible::EditableText);
    QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
}
void InputsTest::checkHints() {
    for (const auto &type:{"CheckBox","ChoicePicker","DateTimeInput","Slider"}) {
        auto values=props(R"({"label":"Input","value":false,"options":[],"max":10,"enableDate":true,"isValid":false,"validationErrors":["Blocked"],"validationResults":[{"valid":false,"severity":"warning","message":"Careful"},{"valid":false,"severity":"info","message":"Note"}]})");
        if (QByteArray(type)=="ChoicePicker") values[QStringLiteral("value")]=QVariantList{};
        if (QByteArray(type)=="DateTimeInput") values[QStringLiteral("value")]=QStringLiteral("2025-01-01");
        if (QByteArray(type)=="Slider") values[QStringLiteral("value")]=5;
        Input f(QString::fromLatin1(type),values);
        auto *messages=f.root->property("checkMessages").value<QQuickItem *>(); QVERIFY(messages);
        QStringList text;
        std::function<void(QQuickItem *)> walk=[&](QQuickItem *i) { if(i->isVisible() && i->property("text").isValid()) text<<i->property("text").toString(); for(auto *c:i->childItems()) walk(c); }; walk(messages);
        QVERIFY(text.contains(QStringLiteral("Blocked"))); QVERIFY(text.contains(QStringLiteral("Warning: Careful"))); QVERIFY(text.contains(QStringLiteral("Info: Note")));
        QVERIFY(!f.root->property("isValid").toBool()); QVERIFY(f.root->isEnabled()); // editable to repair an error
        f.source.set(QStringLiteral("isValid"),true); f.source.set(QStringLiteral("validationErrors"),QVariantList{}); settle();
        QVERIFY(f.root->property("isValid").toBool()); QCOMPARE(f.source.writes,0);
        QVERIFY2(f.warnings.isEmpty(),qPrintable(f.warnings.join('\n')));
    }
}
void InputsTest::pickerKeyboard() {
    Input f(QStringLiteral("DateTimeInput"),props(R"({"enableDate":true,"enableTime":true,"value":"2025-01-31T09:30:00"})"));
    auto *button=f.root->findChild<QQuickItem *>(QStringLiteral("calendarButton")); QVERIFY(button);
    f.key(button,Qt::Key_Space);
    auto *grid=f.root->findChild<QQuickItem *>(QStringLiteral("calendarGrid")); QVERIFY(grid);
    f.key(grid,Qt::Key_Right); f.key(grid,Qt::Key_Return);
    QCOMPARE(f.source.lastValue.toString(),QStringLiteral("2025-02-01T09:30:00")); QCOMPARE(f.source.writes,1);
    auto *timeButton=f.root->findChild<QQuickItem *>(QStringLiteral("timePickerButton")); QVERIFY(timeButton); f.key(timeButton,Qt::Key_Space);
    auto *hours=f.root->findChild<QQuickItem *>(QStringLiteral("hours")); QVERIFY(hours); f.key(hours,Qt::Key_Up); QCOMPARE(hours->property("value").toInt(),10);
    QCOMPARE(f.source.writes,1); // only Apply commits the popup's draft
    QVERIFY2(f.warnings.isEmpty(),qPrintable(f.warnings.join('\n')));
}
QTEST_MAIN(InputsTest)
#include "tst_inputs.moc"
