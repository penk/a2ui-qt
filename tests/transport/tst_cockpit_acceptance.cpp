// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "tst_cockpit_acceptance.h"
#include "../quick/pipeline.h"
#include <cockpithost.h>
#include <catalogsample.h>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QProcess>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QSignalSpy>
using namespace quicktest;

class AgentProcess : public QProcess {
public:
    ~AgentProcess() override {
        if (state()!=NotRunning) { terminate(); if(!waitForFinished(3000)) { kill(); waitForFinished(3000); } }
    }
};
static NodeView *component(QQuickWindow *window,const QString &id)
{
    return view(window->contentItem(),id);
}
static void nativeClick(QQuickWindow *window,QQuickItem *target)
{
    QTest::mouseClick(window,Qt::LeftButton,{},target->mapToScene(QPointF(target->width()/2,target->height()/2)).toPoint());
    settle();
}
static void reveal(QQuickWindow *window,QQuickItem *item)
{
    auto *scroll=window->findChild<QQuickItem *>(QStringLiteral("agentPanelScroll"));
    if (!scroll) return;
    const auto rect=item->mapRectToItem(scroll,item->boundingRect());
    auto offset=scroll->property("contentY").toDouble();
    if(rect.bottom()>scroll->height()) offset+=rect.bottom()-scroll->height()+8;
    else if(rect.top()<0) offset+=rect.top()-8;
    const auto max=std::max(0.,scroll->property("contentHeight").toDouble()-scroll->height());
    scroll->setProperty("contentY",std::clamp(offset,0.,max));settle();
}
static bool snapshot(QQuickWindow *window, const QString &name)
{
    const auto directory = qEnvironmentVariable("A2UI_DESKTOP_SHOTS");
    if (directory.isEmpty()) return true;
    if (!QDir().mkpath(directory)) return false;
    QTest::qWait(100);
    const auto image = window->grabWindow();
    return !image.isNull() && image.save(QDir(directory).filePath(name));
}
static QJsonObject createPlan(const QSignalSpy &spy,int row)
{
    return spy.at(row).at(0).toJsonObject().value(QStringLiteral("createSurface")).toObject();
}
static QList<QJsonObject> plans(const QSignalSpy &spy)
{
    QList<QJsonObject> result;
    for(int row=0;row<spy.size();++row) { auto plan=createPlan(spy,row);if(!plan.isEmpty())result<<plan; }
    return result;
}
static QSet<QString> types(const QJsonObject &plan)
{
    QSet<QString> result;
    for(const auto &item:plan.value(QStringLiteral("components")).toArray()) result.insert(item.toObject().value(QStringLiteral("component")).toString());
    return result;
}
void CockpitAcceptanceTest::initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"),13)); }
void CockpitAcceptanceTest::malformedOfflineAndLongTraffic()
{
    QQmlEngine engine;engine.addImportPath(QStringLiteral(A2UI_QML_DIR));CockpitHost host(&engine);
    host.playOffline(QJsonArray{QJsonObject{{"version","1.0"},{"madeUpMessage",QJsonObject{}}},json(R"({"version":"1.0","createSurface":{"surfaceId":"after-invalid","catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json","components":[{"id":"root","component":"Text","text":"Still running"}]}})")});
    QTRY_VERIFY(host.surface());QVERIFY(host.unexpectedErrors()>0);QVERIFY(host.traffic().join('\n').contains(QStringLiteral("Offline message rejected")));
    QQmlComponent entry(&engine,QUrl::fromLocalFile(QStringLiteral(A2UI_COCKPIT_DIR "/TrafficEntry.qml")));
    QVERIFY2(entry.isReady(),qPrintable(entry.errorString()));
    std::unique_ptr<QObject> object(entry.createWithInitialProperties({{"message",QString(4000,QLatin1Char('x'))},{"ink",QColor(Qt::black)},{"muted",QColor(Qt::gray)},{"accent",QColor(Qt::green)},{"width",222}}));
    QVERIFY(object);
    auto *item=qobject_cast<QQuickItem *>(object.get());QVERIFY(item);
    QQuickWindow window;window.resize(280,200);item->setParentItem(window.contentItem());window.show();settle();
    QVERIFY(item->implicitHeight()<100);
    for(auto *child:item->childItems()) if(child->metaObject()->indexOfProperty("paintedWidth")>=0)
        QVERIFY(child->property("paintedWidth").toDouble()<=child->width()+1);
}
void CockpitAcceptanceTest::liveJourney()
{
#if !A2UI_HAS_WEBSOCKETS
    QSKIP("Qt WebSockets unavailable");
#else
    QTemporaryDir temp;AgentProcess agent;
    agent.setProgram(QStringLiteral(A2UI_AGENT_RUNNER));
    const auto ready=temp.filePath(QStringLiteral("ready"));
    agent.setArguments({QStringLiteral("--scripted"),QStringLiteral("--port"),QStringLiteral("0"),QStringLiteral("--ready-file"),ready});agent.start();QVERIFY(agent.waitForStarted());
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready)||agent.state()==QProcess::NotRunning,30000);
    QVERIFY2(QFile::exists(ready),agent.readAllStandardError().constData());
    QFile port(ready);QVERIFY(port.open(QIODevice::ReadOnly));
    QQmlApplicationEngine engine;engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
    CockpitHost host(&engine);
    QVERIFY(host.driving()); QVERIFY(!host.displayedSurface());
    host.setDriving(false);
    QSignalSpy inbound(&host,&CockpitHost::agentMessageReceived),outbound(&host,&CockpitHost::rendererFrameSent),turns(&host,&CockpitHost::agentTurnEnded);
    engine.rootContext()->setContextProperty(QStringLiteral("cockpit"),&host);engine.rootContext()->setContextProperty(QStringLiteral("initialDark"),true);
    QStringList warnings;connect(&engine,&QQmlEngine::warnings,&engine,[&](const QList<QQmlError>&list){for(const auto &warning:list)warnings<<warning.toString();});
    engine.load(QUrl::fromLocalFile(QStringLiteral(A2UI_COCKPIT_DIR "/Main.qml")));QVERIFY2(!engine.rootObjects().isEmpty(),qPrintable(warnings.join('\n')));
    auto *window=qobject_cast<QQuickWindow *>(engine.rootObjects().first());QVERIFY(window);
    // Delete QML before host locals leave scope, including on an assertion failure.
    std::unique_ptr<QObject> root(window);
    QVERIFY(host.startWebSocket(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(QString::fromUtf8(port.readAll())))));
    QTRY_VERIFY_WITH_TIMEOUT(host.surface()&&turns.size()>=1,15000);settle();
    QCOMPARE(plans(inbound).size(),1);QVERIFY(types(plans(inbound).last()).contains(QStringLiteral("Climate")));
    auto *field=component(window,QStringLiteral("destination"));QVERIFY(field&&field->implementation());
    QCOMPARE(field->implementation()->objectName(),QStringLiteral("a2ui.%1.destination").arg(host.surface()->id()));
    auto *input=field->implementation()->property("input").value<QQuickItem *>();QVERIFY(input);reveal(window,input);input->forceActiveFocus();
    QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);for(const auto c:QStringLiteral("Harbor"))QTest::keyClick(window,c.toLatin1());settle();
    auto *submit=component(window,QStringLiteral("submit"));QVERIFY(submit&&submit->accessibilityTarget());reveal(window,submit);nativeClick(window,submit->accessibilityTarget());
    QTRY_VERIFY(host.surface()->dataModel().get(JsonPointer::parse(u"/status")).toString().contains(QStringLiteral("Harbor")));
    bool receivedAction=false;
    for(const auto &row:outbound) {
        const auto frame=row[0].toJsonObject(),action=frame.value(QStringLiteral("message")).toObject().value(QStringLiteral("action")).toObject();
        if(action.value(QStringLiteral("name"))!=QLatin1String("planTrip"))continue;
        receivedAction=true;QCOMPARE(action.value(QStringLiteral("context")).toObject().value(QStringLiteral("destination")).toString(),QStringLiteral("Harbor"));
        QCOMPARE(frame.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("a2uiRendererDataModel")).toObject().value(QStringLiteral("surfaces")).toObject().value(host.surface()->id()).toObject().value(QStringLiteral("trip")).toObject().value(QStringLiteral("destination")).toString(),QStringLiteral("Harbor"));
    }
    QVERIFY(receivedAction);
    auto *toggle=window->findChild<QQuickItem *>(QStringLiteral("drivingToggle"));QVERIFY(toggle);
    // Finish the action turn before measuring the state-only toggle.
    QTRY_VERIFY(turns.size()>=2);
    QVERIFY(snapshot(window, QStringLiteral("cockpit-dark.png")));
    const auto frames=outbound.size(); const auto planCount=plans(inbound).size();
    auto *original=host.surface();
    QPointer<contract::Node> held=field->implementation()->property("node").value<contract::Node *>();
    nativeClick(window,toggle);QVERIFY(host.driving());
    QVERIFY(!host.displayedSurface()); QCOMPARE(host.surface(),original);
    QCOMPARE(outbound.size(),frames); QCOMPARE(plans(inbound).size(),planCount);
    QVERIFY(views(window->contentItem()).isEmpty());
    QVERIFY(snapshot(window, QStringLiteral("cockpit-driving-dark.png")));
    QCOMPARE(original->subscriptionStats().total(),0);
    if (held) { QVERIFY(!held->write(QStringLiteral("value"),QStringLiteral("forbidden"))); QVERIFY(!held->invokeAction(QStringLiteral("action"))); }
    auto *appearance=window->findChild<QQuickItem *>(QStringLiteral("appearanceToggle"));QVERIFY(appearance);
    const auto dark=window->property("dark").toBool(); nativeClick(window,appearance); QCOMPARE(window->property("dark").toBool(),!dark);
    QVERIFY(snapshot(window, QStringLiteral("cockpit-driving-light.png")));
    // Park, then send one more native action. Withdraw from its outbound
    // callback, before the remote agent can return its data-model update.
    nativeClick(window,toggle);QVERIFY(!host.driving()); QCOMPARE(outbound.size(),frames);
    original->dataModel().set(JsonPointer::parse(u"/status"),QStringLiteral("Waiting for agent"));
    bool withdrewInOutbound=false;
    const auto connection=connect(&host,&CockpitHost::rendererFrameSent,&host,[&](const QJsonObject &frame) {
        if(!frame.value(QStringLiteral("message")).toObject().contains(QStringLiteral("action")))return;
        const auto before=outbound.size(); host.setDriving(true);
        QCOMPARE(outbound.size(),before); withdrewInOutbound=true;
    });
    submit=component(window,QStringLiteral("submit"));QVERIFY(submit&&submit->accessibilityTarget());
    reveal(window,submit);nativeClick(window,submit->accessibilityTarget());
    QVERIFY(withdrewInOutbound); QVERIFY(host.driving()); QVERIFY(!host.displayedSurface());
    disconnect(connection);
    QTRY_VERIFY(original->dataModel().get(JsonPointer::parse(u"/status")).toString().contains(QStringLiteral("Harbor")));
    QTRY_VERIFY(turns.size()>=3);
    const auto afterAction=outbound.size(); QCOMPARE(afterAction,frames+1);
    QVERIFY(views(window->contentItem()).isEmpty()); QCOMPARE(original->subscriptionStats().total(),0);
    nativeClick(window,toggle);QVERIFY(!host.driving()); QCOMPARE(outbound.size(),afterAction);
    QCOMPARE(host.displayedSurface(),original);
    field=component(window,QStringLiteral("destination"));QVERIFY(field&&field->implementation());
    input=field->implementation()->property("input").value<QQuickItem *>();QVERIFY(input);
    QCOMPARE(input->property("text").toString(),QStringLiteral("Harbor"));
    auto *status=component(window,QStringLiteral("status"));QVERIFY(status&&status->implementation());
    QVERIFY(status->implementation()->property("text").toString().contains(QStringLiteral("Harbor")));
    QVERIFY(snapshot(window, QStringLiteral("cockpit-light.png")));
    // A replacement created while withdrawn must never reach the display.
    nativeClick(window,toggle);QVERIFY(host.driving());
    auto replacement=plans(inbound).first(); replacement.insert(QStringLiteral("surfaceId"),QStringLiteral("replacement"));
    replacement.insert(QStringLiteral("dataModel"),original->dataModel().jsonSnapshot());
    host.playOffline(QJsonArray{QJsonObject{{"version","1.0"},{"createSurface",replacement}}});
    QTRY_VERIFY(host.surface() && host.surface()->id()==QLatin1String("replacement"));
    QVERIFY(!host.displayedSurface()); QVERIFY(views(window->contentItem()).isEmpty());
    QCOMPARE(host.surface()->subscriptionStats().total(),0); QCOMPARE(outbound.size(),afterAction);
    nativeClick(window,toggle);QVERIFY(!host.driving()); QCOMPARE(outbound.size(),afterAction);
    QTRY_VERIFY(component(window,QStringLiteral("destination"))&&component(window,QStringLiteral("preview")));
    const auto restored=types(replacement);QVERIFY(restored.contains(QStringLiteral("Climate")));QVERIFY(restored.contains(QStringLiteral("Video")));QVERIFY(restored.contains(QStringLiteral("TextField")));
    for(auto *view:views(window->contentItem()))if(view->implementation())QCOMPARE(view->implementation()->objectName(),QStringLiteral("a2ui.%1.%2").arg(host.surface()->id(),view->facade()->componentId()));
    for(const auto &row:outbound) {auto frame=row[0].toJsonObject();if(frame.contains(QStringLiteral("message")))validateOutbound(frame.value(QStringLiteral("message")).toObject());}
    QCOMPARE(host.unexpectedErrors(),0);QVERIFY2(warnings.isEmpty(),qPrintable(warnings.join('\n')));
    root.reset();host.stop();
    qInfo()<<"live cockpit: create, native edit/action+model, withdraw, agent update, park, replacement while driving; objectNames resolved";
#endif
}
void CockpitAcceptanceTest::hostWithdrawalOrderAndActions()
{
    QQmlEngine engine; engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
    CockpitHost host(&engine); QVERIFY(host.driving()); QVERIFY(!host.displayedSurface());
    host.playOffline(QJsonArray{create(components(R"([{"id":"root","component":"Text","text":"Agent text"}])"))});
    QTRY_VERIFY(host.surface()); QVERIFY(!host.displayedSurface());
    A2uiSurface view; view.setEngine(&engine);
    QStringList notifications;
    connect(&host,&CockpitHost::displayedSurfaceChanged,&view,[&] {
        view.setSurface(host.displayedSurface()); notifications<<QStringLiteral("display");
    });
    connect(&host,&CockpitHost::trafficChanged,&view,[&] {
        QCOMPARE(view.surface(),host.displayedSurface()); notifications<<QStringLiteral("traffic");
    });
    connect(&host,&CockpitHost::drivingChanged,&view,[&] {
        QCOMPARE(view.surface(),host.displayedSurface()); notifications<<QStringLiteral("driving");
    });
    host.setDriving(false); QVERIFY(view.ready());
    QCOMPARE(notifications.first(),QStringLiteral("display")); notifications.clear();
    host.surface()->dispatchAction(QJsonObject{{"event",QJsonObject{{"name","planTrip"}}}},QStringLiteral("root"));
    notifications.clear();
    host.setDriving(true); QVERIFY(!view.ready()); QVERIFY(!host.displayedSurface());
    // The earlier action queued a host acknowledgement. Driving cancels its
    // effect at execution time, and new actions have no host effect either.
    const auto traffic=host.traffic();
    host.surface()->dispatchAction(QJsonObject{{"event",QJsonObject{{"name","planTrip"}}}},QStringLiteral("root"));
    QCOMPARE(host.traffic(),traffic);
    QTest::qWait(220); QCOMPARE(host.traffic(),traffic);
    QCOMPARE(notifications.first(),QStringLiteral("display"));
    QCOMPARE(host.surface()->subscriptionStats().total(),0);
}
QTEST_MAIN(CockpitAcceptanceTest)
