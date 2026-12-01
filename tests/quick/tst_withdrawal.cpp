// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include <quick/contract/childrenmodel.h>
#include <QQmlExpression>
#include <QInputMethodEvent>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QFile>
#include <QDataStream>
#ifdef A2UI_TEST_MULTIMEDIA
#include <QMediaPlayer>
#endif
using namespace quicktest;
using a2ui::quick::contract::Node;

namespace {
const auto rootId = QStringLiteral("root");
const auto valueKey = QStringLiteral("value");
const char *editor = R"([{"id":"root","component":"TextField","label":"Destination","value":{"@path":"/value"}}])";
const char *form = R"([{"id":"root","component":"Column","children":["field","send"]},{"id":"field","component":"TextField","label":"Field","value":{"@path":"/value"}},{"id":"send","component":"Button","child":"label","action":{"event":{"name":"send"}}},{"id":"label","component":"Text","text":"Send"}])";
void update(Pipeline &p, QString value) {
    p.processor->processMessages(QJsonObject{{"version","1.0"},{"updateDataModel",QJsonObject{{"surfaceId","s"},{"path","/value"},{"value",value}}}});
}
QString value(Pipeline &p) { return p.model()->dataModel().jsonSnapshot().toObject().value(valueKey).toString(); }
Node *facade(QQuickItem *item) { return item->property("node").value<Node *>(); }
QPoint center(QQuickItem *item) { return item->mapToScene(QPointF(item->width()/2, item->height()/2)).toPoint(); }
bool noAgentItems(QQuickItem *item) {
    if (item->objectName().startsWith(QLatin1String("a2ui."))) return false;
    for (auto *child : item->childItems()) if (!noAgentItems(child)) return false;
    return true;
}
// Check immediately: no event-loop turn may be needed for withdrawal.
void withdrawn(Pipeline &p, Node *held, const QString &expected) {
    QVERIFY(!p.surface->surface());
    QVERIFY(!p.surface->ready());
    QVERIFY(noAgentItems(p.window.contentItem()));
    QVERIFY(views(p.window.contentItem()).isEmpty());
    if (held) {
        QVERIFY(!held->write(valueKey, QStringLiteral("forbidden")));
        QVERIFY(!held->invokeAction(QStringLiteral("action")));
    }
    QCOMPARE(value(p), expected);
    QCOMPARE(p.model()->subscriptionStats().total(), 0);
}
void remount(Pipeline &p) {
    update(p, QStringLiteral("updated by agent"));
    QCOMPARE(value(p), QStringLiteral("updated by agent"));
    QCOMPARE(p.model()->subscriptionStats().total(),0);
    p.surface->setSurface(p.model());
    QVERIFY(p.surface->ready());
    const auto type=p.node(rootId)->facade()->type();
    if (type==QLatin1String("Modal")) return; // Its body is mounted on open below.
    auto *field = p.item(type==QLatin1String("Column") ? QStringLiteral("field") : rootId);
    QVERIFY(field);
    auto *input = field->property("input").value<QQuickItem *>();
    QVERIFY(input);
    QCOMPARE(input->property("text").toString(), QStringLiteral("updated by agent"));
}
}

class WithdrawalTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"),13)); }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void preedit();
    void ancestorRevocationBeforeHide();
    void toggleInsideNativeEdit();
    void outboundCallback();
    void teardownInsideErrorCallback_data();
    void teardownInsideErrorCallback();
    void modal_data();
    void modal();
    void datePopup();
    void sliderDrag();
    void pressedButton();
    void templates1000();
    void repeatedRemount();
    void qmlNull_data();
    void qmlNull();
    void replacementWhileWithdrawn();
    void retiredImplementation();
    void mediaReclamation_data();
    void mediaReclamation();
    void nativeMedia_data();
    void nativeMedia();
};
void WithdrawalTest::preedit() {
    Pipeline p;
    p.process(create(components(editor),{{"value","before"}}));
    auto *input = p.item(rootId)->property("input").value<QQuickItem *>(); QVERIFY(input);
    QPointer<Node> held=facade(p.item(rootId)); QVERIFY(held);
    input->forceActiveFocus(); QVERIFY(input->hasActiveFocus());
    QInputMethodEvent preedit(QStringLiteral("unfinished"), {});
    QCoreApplication::sendEvent(input, &preedit);
    QCOMPARE(input->property("preeditText").toString(), QStringLiteral("unfinished"));
    QCOMPARE(value(p), QStringLiteral("before"));
    p.surface->setSurface(nullptr);
    withdrawn(p, held, QStringLiteral("before"));
    QInputMethodEvent commit; commit.setCommitString(QStringLiteral("unfinished"));
    QCoreApplication::sendEvent(input, &commit);
    QCOMPARE(value(p), QStringLiteral("before"));
    remount(p);
    QVERIFY(!held->write(valueKey,QStringLiteral("still forbidden")));
    QVERIFY(!held->invokeAction(QStringLiteral("action")));
    QVERIFY(p.errors.isEmpty()); QVERIFY(p.outbound.isEmpty()); QVERIFY(p.warnings.isEmpty());
}
void WithdrawalTest::ancestorRevocationBeforeHide() {
    Pipeline p; p.process(create(components(form),{{"value","initial"}}));
    auto *field = facade(p.item(QStringLiteral("field")));
    auto *button = facade(p.item(QStringLiteral("send"))); QVERIFY(field && button);
    bool hidden=false, wrote=true, acted=true;
    QObject observer;
    connect(p.item(rootId), &QQuickItem::visibleChanged, &observer, [&] {
        hidden=true; wrote=field->write(valueKey, QStringLiteral("forbidden")); acted=button->invokeAction(QStringLiteral("action"));
    });
    p.surface->setSurface(nullptr);
    QVERIFY(hidden); QVERIFY(!wrote); QVERIFY(!acted); QVERIFY(p.actions.isEmpty());
    withdrawn(p, field, QStringLiteral("initial"));
    remount(p);
}
void WithdrawalTest::toggleInsideNativeEdit() {
    Pipeline p; p.process(create(components(editor),{{"value","initial"}}));
    auto *input=p.item(rootId)->property("input").value<QQuickItem *>(); QVERIFY(input);
    QPointer<Node> held=facade(p.item(rootId)); bool toggled=false;
    QObject observer;
    connect(p.node(rootId)->facade(), &Node::propsChanged, &observer, [&] {
        if (toggled) return;
        toggled=true; p.surface->setSurface(nullptr);
        withdrawn(p,held,QStringLiteral("x"));
    });
    input->forceActiveFocus(); QTest::keyClick(&p.window,Qt::Key_A,Qt::ControlModifier);
    QTest::keyClick(&p.window,Qt::Key_X);
    QVERIFY(toggled); withdrawn(p,held,QStringLiteral("x")); remount(p);
    QVERIFY(p.warnings.isEmpty());
}
void WithdrawalTest::outboundCallback() {
    Pipeline p; p.process(create(components(form),{{"value","initial"}}));
    QPointer<Node> held=facade(p.item(QStringLiteral("send"))); QVERIFY(held);
    bool called=false;
    p.processor->setOutboundListener([&](QJsonObject message) {
        validateOutbound(message); QVERIFY(message.contains(QStringLiteral("action")));
        called=true; p.surface->setSurface(nullptr); withdrawn(p,held,QStringLiteral("initial"));
    });
    QVERIFY(p.click(QStringLiteral("send"))); QVERIFY(called);
    withdrawn(p,nullptr,QStringLiteral("initial")); remount(p);
}
void WithdrawalTest::teardownInsideErrorCallback_data() {
    QTest::addColumn<bool>("remove"); QTest::newRow("withdraw")<<false; QTest::newRow("delete-surface")<<true;
}
void WithdrawalTest::teardownInsideErrorCallback() {
    QFETCH(bool,remove);
    Pipeline p; p.process(create(components(editor),{{"value","initial"}}));
    QPointer<Node> held=facade(p.item(rootId)); QPointer<SurfaceModel> model=p.model(); bool called=false;
    auto listener=model->errors().subscribe([&](const A2uiErrorInfo &) {
        called=true;
        if (remove) p.processor->processMessages(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
        else p.surface->setSurface(nullptr);
        QVERIFY(noAgentItems(p.window.contentItem()));
        QVERIFY(!held->write(valueKey,QStringLiteral("forbidden")));
        QVERIFY(!held->invokeAction(QStringLiteral("action")));
        if (model) QCOMPARE(model->subscriptionStats().total(),0);
    });
    model->report({QStringLiteral("StateError"),QStringLiteral("INVALID_STATE"),QStringLiteral("Test error"),{},{},{},{}});
    QVERIFY(called); QVERIFY(!p.surface->ready());
    if (!remove) { withdrawn(p,held,QStringLiteral("initial")); remount(p); }
    settle(); QVERIFY(p.warnings.isEmpty());
}
void WithdrawalTest::modal_data() {
    QTest::addColumn<bool>("windowPopups"); QTest::newRow("contained")<<false; QTest::newRow("window")<<true;
}
void WithdrawalTest::modal() {
    QFETCH(bool,windowPopups);
    Pipeline p;
    p.surface = new A2uiSurface(p.window.contentItem()); p.surface->setEngine(&p.engine);
    p.surface->setPosition({100,100}); p.surface->setSize({500,400}); p.surface->setWindowPopups(windowPopups);
    QQmlComponent chrome(&p.engine);
    chrome.setData("import QtQuick.Controls\nButton { property int clicks: 0; width: 80; height: 40; onClicked: clicks++ }",QUrl(QStringLiteral("qrc:/host-button.qml")));
    std::unique_ptr<QObject> outside(chrome.create()), inside(chrome.create());
    QVERIFY(outside && inside);
    auto *out=qobject_cast<QQuickItem *>(outside.get()), *in=qobject_cast<QQuickItem *>(inside.get());
    out->setParentItem(p.window.contentItem()); in->setParentItem(p.window.contentItem()); in->setPosition({110,110});
    p.process(create(components(R"([{"id":"root","component":"Modal","trigger":"open","content":"field"},{"id":"open","component":"Button","child":"label","action":{"event":{"name":"open"}}},{"id":"label","component":"Text","text":"Open"},{"id":"field","component":"TextField","label":"Inside","value":{"@path":"/value"}}])"),{{"value","before"}}));
    QVERIFY(p.click(QStringLiteral("open")));
    QPointer<QObject> popup=p.item(rootId)->property("popup").value<QObject *>(); QVERIFY(popup);
    QTRY_VERIFY(popup->property("opened").toBool());
    QPointer<Node> held=facade(p.item(QStringLiteral("field"))); QVERIFY(held);
    p.surface->setSurface(nullptr);
    QVERIFY(!popup->property("visible").toBool());
    withdrawn(p,held,QStringLiteral("before"));
    QTest::mouseClick(&p.window,Qt::LeftButton,{},center(out));
    QTest::mouseClick(&p.window,Qt::LeftButton,{},center(in));
    QCOMPARE(out->property("clicks").toInt(),1); QCOMPARE(in->property("clicks").toInt(),1);
    remount(p);
    // A host button overlaps the trigger until the first frame has laid it out.
    QTRY_COMPARE(p.node(QStringLiteral("open"))->accessibilityTarget()->width(), p.surface->width());
    QVERIFY(p.click(QStringLiteral("open")));
    popup=p.item(rootId)->property("popup").value<QObject *>(); QVERIFY(popup);
    QTRY_VERIFY(popup->property("opened").toBool());
    auto *restored=p.item(QStringLiteral("field")); QVERIFY(restored);
    QCOMPARE(restored->property("input").value<QQuickItem *>()->property("text").toString(),QStringLiteral("updated by agent"));
    QVERIFY(p.warnings.isEmpty());
}
void WithdrawalTest::datePopup() {
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"DateTimeInput","enableDate":true,"value":{"@path":"/value"}}])"),{{"value","2026-11-30"}}));
    auto *button=p.item(rootId)->findChild<QQuickItem *>(QStringLiteral("calendarButton")); QVERIFY(button);
    QPointer<Node> held=facade(p.item(rootId));
    QTest::mouseClick(&p.window,Qt::LeftButton,{},center(button)); settle();
    QPointer<QObject> popup;
    for (auto *object:p.item(rootId)->findChildren<QObject *>())
        if (object->metaObject()->indexOfProperty("closePolicy")>=0 && object->property("visible").toBool()) popup=object;
    QVERIFY(popup);
    p.surface->setSurface(nullptr);
    QVERIFY(!popup->property("visible").toBool()); withdrawn(p,held,QStringLiteral("2026-11-30"));
    update(p,QStringLiteral("2026-12-01")); p.surface->setSurface(p.model());
    QCOMPARE(p.item(rootId)->property("wire").toString(),QStringLiteral("2026-12-01"));
}
void WithdrawalTest::sliderDrag() {
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Slider","min":0,"max":100,"value":{"@path":"/amount"}}])"),{{"amount",20},{"value","before"}}));
    auto *slider=p.item(rootId)->property("control").value<QQuickItem *>(); QVERIFY(slider);
    QPointer<Node> held=facade(p.item(rootId));
    const auto start=slider->mapToScene({slider->width()*0.2,slider->height()/2}).toPoint();
    QTest::mousePress(&p.window,Qt::LeftButton,{},start);
    QTest::mouseMove(&p.window,start+QPoint(70,0));
    QVERIFY(slider->property("pressed").toBool());
    p.surface->setSurface(nullptr); withdrawn(p,held,QStringLiteral("before"));
    const auto snapshot=p.model()->dataModel().jsonSnapshot();
    QTest::mouseMove(&p.window,start+QPoint(150,0)); QTest::mouseRelease(&p.window,Qt::LeftButton,{},start+QPoint(150,0));
    QCOMPARE(p.model()->dataModel().jsonSnapshot(),snapshot);
    p.processor->processMessages(json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/amount","value":75}})"));
    p.surface->setSurface(p.model()); QVERIFY(p.surface->ready());
    QCOMPARE(p.item(rootId)->property("control").value<QQuickItem *>()->property("value").toDouble(),75.);
}
void WithdrawalTest::pressedButton() {
    Pipeline p; p.process(create(components(form),{{"value","before"}}));
    auto *button=p.node(QStringLiteral("send"))->accessibilityTarget(); QVERIFY(button);
    QPointer<Node> held=facade(p.item(QStringLiteral("send"))); const auto at=center(button);
    QTest::mousePress(&p.window,Qt::LeftButton,{},at); QVERIFY(button->property("pressed").toBool());
    p.surface->setSurface(nullptr); withdrawn(p,held,QStringLiteral("before"));
    QTest::mouseRelease(&p.window,Qt::LeftButton,{},at);
    QVERIFY(p.actions.isEmpty()); QVERIFY(p.outbound.isEmpty()); remount(p);
}
void WithdrawalTest::templates1000() {
    Pipeline p; QJsonArray rows; for(int i=0;i<1000;++i) rows.append(QJsonObject{{"value",QString::number(i)}});
    p.process(create(components(R"([{"id":"root","component":"List","children":{"componentId":"row","path":"/rows"}},{"id":"row","component":"TextField","label":"Row","value":{"@path":"value"}}])"),{{"rows",rows},{"value","before"}}));
    QCOMPARE(p.node(rootId)->facade()->children()->rowCount(),1000);
    auto *row=p.item(QStringLiteral("row")); QVERIFY(row);
    QPointer<Node> held=facade(row);
    p.surface->setSurface(nullptr); withdrawn(p,held,QStringLiteral("before"));
    rows[999]=QJsonObject{{"value","last updated"}};
    p.processor->processMessages(QJsonObject{{"version","1.0"},{"updateDataModel",QJsonObject{{"surfaceId","s"},{"path","/rows"},{"value",rows}}}});
    p.surface->setSurface(p.model());
    auto *children=p.node(rootId)->facade()->children(); QCOMPARE(children->rowCount(),1000);
    auto *last=children->data(children->index(999,0),contract::ChildrenModel::NodeRole).value<Node *>(); QVERIFY(last);
    QCOMPARE(last->props().value(valueKey).toString(),QStringLiteral("last updated"));
}
void WithdrawalTest::repeatedRemount() {
    Pipeline p; p.process(create(components(form),{{"value","before"}}));
    const auto subscriptions=p.model()->subscriptionStats().total(); QVERIFY(subscriptions>0);
    for(int i=0;i<50;++i) {
        QPointer<Node> held=facade(p.item(QStringLiteral("field")));
        p.surface->setSurface(nullptr); withdrawn(p,held,QStringLiteral("before"));
        p.surface->setSurface(p.model()); settle();
        QCOMPARE(p.model()->subscriptionStats().total(),subscriptions);
        QVERIFY(!held);
    }
}
void WithdrawalTest::qmlNull_data() {
    QTest::addColumn<QString>("expression"); QTest::newRow("null")<<QStringLiteral("null"); QTest::newRow("undefined")<<QStringLiteral("undefined");
}
void WithdrawalTest::qmlNull() {
    QFETCH(QString,expression);
    Pipeline p; p.process(create(components(editor),{{"value","before"}}));
    QPointer<Node> held=facade(p.item(rootId));
    QQmlExpression assign(p.engine.rootContext(),p.surface,QStringLiteral("surface = ")+expression);
    assign.evaluate(); QVERIFY2(!assign.hasError(),qPrintable(assign.error().toString()));
    withdrawn(p,held,QStringLiteral("before")); remount(p);
}
void WithdrawalTest::replacementWhileWithdrawn() {
    Pipeline p; p.process(create(components(editor),{{"value","before"}}));
    p.surface->setSurface(nullptr);
    // The host keeps its mount decision while the processor replaces the session surface.
    QObject::disconnect(&p.processor->model(),nullptr,&p.engine,nullptr);
    p.processor->processMessages(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
    p.processor->processMessages(create(components(editor),{{"value","replacement"}}));
    QVERIFY(!p.surface->surface()); QVERIFY(noAgentItems(p.window.contentItem()));
    QCOMPARE(p.model()->subscriptionStats().total(),0);
    p.surface->setSurface(p.model());
    QCOMPARE(p.item(rootId)->property("input").value<QQuickItem *>()->property("text").toString(),QStringLiteral("replacement"));
}
void WithdrawalTest::retiredImplementation() {
    Pipeline p; p.process(create(components(form),{{"value","before"}}));
    QPointer<Node> parent=facade(p.item(rootId));
    auto *children=parent->children();
    QPointer<Node> nested=children->data(children->index(0,0),contract::ChildrenModel::NodeRole).value<Node *>();
    QVERIFY(parent && nested);
    QVERIFY(nested->write(valueKey,QStringLiteral("before")));
    QPointer<Node> nestedButton=children->data(children->index(1,0),contract::ChildrenModel::NodeRole).value<Node *>();
    QVERIFY(nestedButton);
    bool hidden=false;
    QObject observer;
    connect(p.item(rootId),&QQuickItem::visibleChanged,&observer,[&] {
        hidden=true; QVERIFY(!parent->write(valueKey,"forbidden"));
        QVERIFY(!nested->write(valueKey,"forbidden")); QVERIFY(!nestedButton->invokeAction(QStringLiteral("action")));
    });
    // A type change clears the implementation while its Core surface stays mounted.
    p.processor->processMessages(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"Row","children":["field","send"]}]}})"));
    QVERIFY(hidden); QVERIFY(parent && nested);
    QVERIFY(!parent->write(valueKey,"forbidden")); QVERIFY(!nested->write(valueKey,"forbidden"));
    QVERIFY(!nestedButton->invokeAction(QStringLiteral("action")));
    QCOMPARE(value(p),QStringLiteral("before")); QVERIFY(p.actions.isEmpty());
}
void WithdrawalTest::mediaReclamation_data() {
    QTest::addColumn<QString>("type");
    QTest::newRow("audio")<<QStringLiteral("AudioPlayer");
    QTest::newRow("video")<<QStringLiteral("Video");
}
void WithdrawalTest::mediaReclamation() {
    QFETCH(QString,type);
    Pipeline p;
    p.process(create(QJsonArray{QJsonObject{{"id","root"},{"component",type},{"url",""}}},{{"value","before"}}));
    QPointer<QQuickItem> item=p.item(rootId); QVERIFY(item);
    // Stock media stays inert until a guarded host playback service exists.
    // QtMultimedia discovery alone does not enable playback in this catalog.
    QVERIFY(!item->property("playbackEnabled").toBool());
    auto *play=item->findChild<QQuickItem *>(QStringLiteral("mediaPlay")); QVERIFY(play); QVERIFY(!play->isEnabled());
    QPointer<Node> held=facade(item);
    p.surface->setSurface(nullptr); withdrawn(p,held,QStringLiteral("before"));
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    QVERIFY(!item); QVERIFY(!held);
    p.surface->setSurface(p.model()); QVERIFY(p.surface->ready());
    QVERIFY(!p.item(rootId)->property("playbackEnabled").toBool());
}
void WithdrawalTest::nativeMedia_data() { mediaReclamation_data(); }
void WithdrawalTest::nativeMedia() {
#ifndef A2UI_TEST_MULTIMEDIA
    QSKIP("QtMultimedia unavailable");
#else
    QFETCH(QString,type);
    QTemporaryDir directory; QVERIFY(directory.isValid());
    QFile file(directory.filePath(QStringLiteral("silence.wav"))); QVERIFY(file.open(QIODevice::WriteOnly));
    QDataStream stream(&file); stream.setByteOrder(QDataStream::LittleEndian);
    const QByteArray samples(16000, '\0');
    stream.writeRawData("RIFF",4); stream<<quint32(36+samples.size()); stream.writeRawData("WAVEfmt ",8);
    stream<<quint32(16)<<quint16(1)<<quint16(1)<<quint32(8000)<<quint32(16000)<<quint16(2)<<quint16(16);
    stream.writeRawData("data",4); stream<<quint32(samples.size()); stream.writeRawData(samples.constData(),samples.size());
    file.close();
    Pipeline p;
    p.process(create(QJsonArray{QJsonObject{{"id","root"},{"component",type},{"url",""}}},{{"value","before"}}));
    // A host may supply real media in a registered implementation. Attach a
    // real player to its native item to test deferred backend reclamation too.
    QPointer<QMediaPlayer> player=new QMediaPlayer(p.item(rootId));
    player->setLoops(QMediaPlayer::Infinite); player->setSource(QUrl::fromLocalFile(file.fileName())); player->play();
    QTRY_COMPARE(player->playbackState(),QMediaPlayer::PlayingState);
    QPointer<Node> held=facade(p.item(rootId));
    p.surface->setSurface(nullptr); withdrawn(p,held,QStringLiteral("before"));
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    QVERIFY(!player); // Its destructor stops playback before the next turn.
#endif
}
QTEST_MAIN(WithdrawalTest)
#include "tst_withdrawal.moc"
