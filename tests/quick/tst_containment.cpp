// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include "tst_containment.h"
#include <QTemporaryDir>
#include <QFile>
using namespace quicktest;

static QQuickItem *chrome(Pipeline &p)
{
    QQmlComponent component(&p.engine);
    component.setData("import QtQuick.Controls\nButton { objectName: 'hostChrome'; width: 100; height: 48; x: 10; y: 10; text: 'Host'; property int presses: 0; onClicked: presses++ }", QUrl(QStringLiteral("qrc:/chrome.qml")));
    auto *item = qobject_cast<QQuickItem *>(component.create());
    if (item) { item->setParent(p.window.contentItem()); item->setParentItem(p.window.contentItem()); }
    return item;
}
static void click(Pipeline &p, QQuickItem *item)
{
    QTest::mouseClick(&p.window, Qt::LeftButton, {}, item->mapToScene(QPointF(item->width()/2, item->height()/2)).toPoint());
    settle();
}
static void registration(Pipeline &p, const QString &file, const QString &type)
{
    const auto basic = Catalog::basic();
    ImplementationRegistry::forEngine(&p.engine).registerComponent(basic.api().id(),
        {basic.api().components().value(type), QUrl::fromLocalFile(file), {}}, true);
}
void ContainmentTest::initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"),13)); }
void ContainmentTest::defaultClipAndInput()
{
    Pipeline p; auto *host = chrome(p); QVERIFY(host);
    QTemporaryDir temp; QFile file(temp.filePath(QStringLiteral("Escaping.qml"))); QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("import QtQuick\nimport A2UI.Contract\nItem { required property Node node; implicitWidth:400; implicitHeight:900; Rectangle { x:-200; y:-200; width:1000; height:1500; color:'red'; MouseArea { anchors.fill:parent; onClicked:node.invokeAction('action') } } }"); file.close();
    registration(p,file.fileName(),QStringLiteral("Button"));
    p.process(create(components(R"([{"id":"root","component":"Button","child":"label","action":{"event":{"name":"agent"}}},{"id":"label","component":"Text","text":"Label"}])")));
    p.surface->setPosition({120,100}); p.surface->setSize({400,280}); settle();
    QVERIFY(p.surface->clip());
    auto image=p.window.grabWindow(); QVERIFY(!image.isNull());
    QCOMPARE(image.pixelColor(70,150),QColor(Qt::white)); QCOMPARE(image.pixelColor(150,150),QColor(Qt::red));
    QTest::mouseClick(&p.window,Qt::LeftButton,{},QPoint(70,150)); settle(); QVERIFY(p.actions.isEmpty());
    QTest::mouseClick(&p.window,Qt::LeftButton,{},QPoint(150,150)); settle(); QCOMPARE(p.actions.size(),1);
    click(p,host); QCOMPARE(host->property("presses").toInt(),1); QCOMPARE(p.actions.size(),1);
    p.surface->setClip(false); settle(); image=p.window.grabWindow(); QCOMPARE(image.pixelColor(70,150),QColor(Qt::red));
    QTest::mouseClick(&p.window,Qt::LeftButton,{},QPoint(70,150)); settle(); QCOMPARE(p.actions.size(),1);
    QTest::mouseClick(&p.window,Qt::LeftButton,{},QPoint(150,150)); settle(); QCOMPARE(p.actions.size(),2);
    // A native grab started inside must retain its normal drag/release path.
    QTest::mousePress(&p.window,Qt::LeftButton,{},QPoint(150,150));
    QTest::mouseMove(&p.window,QPoint(70,150));
    QTest::mouseRelease(&p.window,Qt::LeftButton,{},QPoint(70,150)); settle();
    QCOMPARE(p.actions.size(),3);
    QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
}
void ContainmentTest::popup_data()
{
    QTest::addColumn<QString>("kind"); QTest::addColumn<bool>("windowOverlay");
    QTest::addColumn<bool>("nativeWindow");
    QTest::addColumn<bool>("oversized");
    for (const auto &kind : {QStringLiteral("modal"),QStringLiteral("combo"),QStringLiteral("date"),QStringLiteral("time")})
        for (bool window : {false,true}) QTest::newRow(qPrintable(kind+(window?QStringLiteral("-window"):QStringLiteral("-surface")))) << kind << window << false << false;
    QTest::newRow("combo-native-window-contained") << QStringLiteral("combo") << false << true << false;
    QTest::newRow("combo-oversized-contained") << QStringLiteral("combo") << false << false << true;
}
void ContainmentTest::popup()
{
    QFETCH(QString,kind); QFETCH(bool,windowOverlay);
    QFETCH(bool,nativeWindow);
    QFETCH(bool,oversized);
    Pipeline p; auto *host=chrome(p); QVERIFY(host);
    QTemporaryDir temp;
    if(kind==QLatin1String("combo")) {
        QFile file(temp.filePath(QStringLiteral("Combo.qml"))); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray("import QtQuick\nimport QtQuick.Controls\nimport A2UI.Contract\nComboBox { required property Node node; implicitWidth:280; model:['First','Second','Third','Fourth']; Component.onCompleted: { popup.modal=true; popup.dim=true;")
            + (nativeWindow ? "popup.popupType=Popup.Window;" : "")
            + (oversized ? "popup.width=800; popup.height=600; popup.background.color='magenta';" : "") + "} }");file.close();
        registration(p,file.fileName(),QStringLiteral("Text"));
        p.process(create(components(R"([{"id":"root","component":"Text","text":"Combo"}])")));
    } else if(kind==QLatin1String("modal")) p.process(create(components(R"([{"id":"root","component":"Modal","trigger":"trigger","content":"body"},{"id":"trigger","component":"Button","child":"label","action":{"event":{"name":"open"}}},{"id":"label","component":"Text","text":"Open"},{"id":"body","component":"TextField","label":"Popup editor","value":{"@path":"/value"}}])")));
    else p.process(create(components(kind==QLatin1String("date") ? R"([{"id":"root","component":"DateTimeInput","enableDate":true,"value":"2026-11-29"}])" : R"([{"id":"root","component":"DateTimeInput","enableTime":true,"value":"12:30:00"}])")));
    QVERIFY(p.item(QStringLiteral("root")));
    p.surface->setPosition({120,100});p.surface->setSize({400,280});p.surface->setWindowPopups(windowOverlay);settle();
    const auto before=p.window.grabWindow().pixelColor(50,450);
    QObject *popup=nullptr;
    if(kind==QLatin1String("modal")) { popup=p.item(QStringLiteral("root"))->property("popup").value<QObject *>(); QVERIFY(p.click(QStringLiteral("trigger"))); }
    else if(kind==QLatin1String("combo")) { popup=p.item(QStringLiteral("root"))->property("popup").value<QObject *>(); click(p,p.item(QStringLiteral("root"))); }
    else {
        auto *button=p.item(QStringLiteral("root"))->findChild<QQuickItem *>(kind==QLatin1String("date")?QStringLiteral("calendarButton"):QStringLiteral("timePickerButton")); QVERIFY(button);
        for(auto *object:button->children()) if(object->metaObject()->indexOfProperty("closePolicy")>=0) popup=object;
        click(p,button);
    }
    QVERIFY(popup); QTRY_VERIFY(popup->property("opened").toBool());
    auto *content=popup->property("contentItem").value<QQuickItem *>(); QVERIFY(content && content->parentItem());
    auto *panel=content->parentItem(); auto *area=SurfaceContext::get(p.surface)->popupArea(); QVERIFY(area);
    if(!windowOverlay) {
        QCOMPARE(panel->parentItem()->parentItem(),area); QVERIFY(area->clip());
        QCOMPARE(area->mapToScene(QPointF{}),QPointF(120,100)); QCOMPARE(area->size(),QSizeF(400,280));
        QVERIFY(!popup->property("modal").toBool()); QVERIFY(!popup->property("dim").toBool());
        QCOMPARE(popup->property("popupType").toInt(),0);
        QCOMPARE(p.window.grabWindow().pixelColor(50,450),before);
        if(oversized) QCOMPARE(p.window.grabWindow().pixelColor(600,160),QColor(Qt::white));
    } else {
        QVERIFY(panel->parentItem()!=area);
        if(kind==QLatin1String("modal") || kind==QLatin1String("combo")) QVERIFY(popup->property("modal").toBool());
    }
    const auto actions=p.actions.size(); click(p,host);
    const bool globalModal=windowOverlay && (kind==QLatin1String("modal") || kind==QLatin1String("combo"));
    QCOMPARE(host->property("presses").toInt(),globalModal?0:1);
    QCOMPARE(p.actions.size(),actions);
    if(oversized) {
        // This point lies in the popup's requested geometry, outside the clipped
        // surface. It must never select a ComboBox delegate through the overlay.
        click(p,p.item(QStringLiteral("root")));QTRY_VERIFY(popup->property("opened").toBool());
        const auto previous=p.item(QStringLiteral("root"))->property("currentIndex");
        QTest::mouseClick(&p.window,Qt::LeftButton,{},QPoint(600,160));settle();
        QCOMPARE(p.item(QStringLiteral("root"))->property("currentIndex"),previous);
        QCOMPARE(p.window.grabWindow().pixelColor(600,160),QColor(Qt::white));
    }
    QVERIFY(QMetaObject::invokeMethod(popup,"close")); settle();
    QTest::mouseClick(&p.window,Qt::LeftButton,{},QPoint(50,450)); settle(); QCOMPARE(p.actions.size(),actions);
    QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
}
void ContainmentTest::scrolledViewport()
{
    Pipeline p; p.process(create(components(R"([{"id":"root","component":"Text","text":"Tall surface"}])")));
    auto *viewport=new QQuickItem(p.window.contentItem()); viewport->setPosition({100,100}); viewport->setSize({400,200});viewport->setClip(true);
    p.surface->setParentItem(viewport);p.surface->setPosition({0,-150});p.surface->setSize({400,900});settle();
    auto *area=SurfaceContext::get(p.surface)->popupArea(); QVERIFY(area);
    QCOMPARE(area->mapToScene(QPointF{}),QPointF(100,100)); QCOMPARE(area->size(),QSizeF(400,200));
    p.surface->setY(-300);settle(); QCOMPARE(area->mapToScene(QPointF{}),QPointF(100,100));
    QCOMPARE(area->size(),QSizeF(400,200));
}
QTEST_MAIN(ContainmentTest)
