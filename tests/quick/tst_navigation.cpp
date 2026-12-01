// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "tst_navigation.h"
#include "pipeline.h"
#include "mocksource.h"
#include <quick/contract/mediaguard.h>
#include <QBuffer>
#include <QNetworkAccessManager>
#include <QQmlNetworkAccessManagerFactory>
using namespace quicktest;

#ifndef Q_MOC_RUN
namespace {
const char *modalNodes = R"([{"id":"root","component":"Modal","trigger":"trigger","content":"body"},{"id":"trigger","component":"Button","child":"label","action":{"event":{"name":"open"}}},{"id":"label","component":"Text","text":"Open dialog"},{"id":"body","component":"Column","children":["field","button"]},{"id":"field","component":"TextField","label":"Inside","value":{"@path":"/value"}},{"id":"button","component":"Button","child":"buttonText","action":{"event":{"name":"inside"}}},{"id":"buttonText","component":"Text","text":"Inside"}])";
const char *tabNodes = R"([{"id":"root","component":"Tabs","tabs":[{"title":"First","child":"a"},{"title":"Second","child":"b"}]},{"id":"a","component":"Text","text":"First"},{"id":"b","component":"TextField","label":"Second","value":{"@path":"/value"}}])";
QObject *popup(Pipeline &p) { return p.item(QStringLiteral("root"))->property("popup").value<QObject *>(); }
class RecordingService : public MediaService {
public:
    int opens = 0;
    QIODevice *open(const QUrl &, QObject *) override { ++opens; return nullptr; }
};
class CountingManager : public QNetworkAccessManager {
public:
    using QNetworkAccessManager::QNetworkAccessManager;
    int *requests = nullptr;
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &, QIODevice *data) override {
        ++*requests;
        return QNetworkAccessManager::createRequest(op, QNetworkRequest(QUrl(QStringLiteral("data:text/plain,blocked"))), data);
    }
};
class CountingFactory : public QQmlNetworkAccessManagerFactory {
public:
    int requests = 0;
    QNetworkAccessManager *create(QObject *parent) override {
        auto *manager = new CountingManager(parent); manager->requests = &requests; return manager;
    }
};
}
#endif
void NavigationTest::initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"),13)); }
void NavigationTest::init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
void NavigationTest::tabs() {
        Pipeline p; p.process(create(components(tabNodes),QJsonObject{{"value","value"}}));
        auto *root=p.item(QStringLiteral("root")); QVERIFY(root);
        QVERIFY(p.item(QStringLiteral("a"))); QVERIFY(!p.item(QStringLiteral("b")));
        QPointer<QQuickItem> first=p.item(QStringLiteral("a"));
        auto *bar=root->property("bar").value<QQuickItem *>(); QVERIFY(bar);
        QQuickItem *firstTab=nullptr;
        QVERIFY(QMetaObject::invokeMethod(bar,"itemAt",Q_RETURN_ARG(QQuickItem *,firstTab),Q_ARG(int,0)));
        QVERIFY(firstTab); firstTab->forceActiveFocus();
        QTest::keyClick(&p.window,Qt::Key_Right); settle();
        QCOMPARE(root->property("selectedIndex").toInt(),1);
        QVERIFY(!first); QVERIFY(!p.item(QStringLiteral("a"))); QVERIFY(p.item(QStringLiteral("b")));
        QVERIFY(p.input(QStringLiteral("b"),QStringLiteral("edited")));
        QCOMPARE(p.model()->dataModel().jsonSnapshot().toObject().value(QStringLiteral("value")).toString(),QStringLiteral("edited"));
        p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"Tabs","tabs":[{"title":"Only","child":"a"}]}]}})"));
        QCOMPARE(root->property("selectedIndex").toInt(),0); QVERIFY(p.item(QStringLiteral("a"))); QVERIFY(!p.item(QStringLiteral("b")));
        QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }
void NavigationTest::tabsKeepSelectionOnPropsUpdate() {
        // Every props emission delivers a new tabs array. Neither the selection
        // nor the mounted editor may be lost when only a title changes.
        Pipeline p; p.process(create(components(R"([{"id":"root","component":"Tabs","tabs":[{"title":{"@path":"/t"},"child":"a"},{"title":"Second","child":"b"}]},{"id":"a","component":"Text","text":"First"},{"id":"b","component":"TextField","label":"Second","value":{"@path":"/value"}}])"),QJsonObject{{"value","value"},{"t","One"}}));
        auto *root=p.item(QStringLiteral("root")); QVERIFY(root);
        auto *bar=root->property("bar").value<QQuickItem *>(); QVERIFY(bar);
        QQuickItem *tab=nullptr;
        QVERIFY(QMetaObject::invokeMethod(bar,"itemAt",Q_RETURN_ARG(QQuickItem *,tab),Q_ARG(int,0)));
        tab->forceActiveFocus(); QTest::keyClick(&p.window,Qt::Key_Right); settle();
        QCOMPARE(root->property("selectedIndex").toInt(),1);
        QPointer<QQuickItem> editor=p.item(QStringLiteral("b")); QVERIFY(editor);
        for(const auto *title:{"Two","Three"}) {
            p.process(json(QStringLiteral(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/t","value":"%1"}})").arg(QLatin1String(title)).toUtf8().constData()));
            settle();
            QCOMPARE(root->property("selectedIndex").toInt(),1);
            QCOMPARE(bar->property("currentIndex").toInt(),1);
            QVERIFY(editor); QCOMPARE(p.item(QStringLiteral("b")),editor.data());
            QVERIFY(QMetaObject::invokeMethod(bar,"itemAt",Q_RETURN_ARG(QQuickItem *,tab),Q_ARG(int,0)));
            QCOMPARE(tab->property("text").toString(),QString::fromLatin1(title));
        }
        QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }
void NavigationTest::choiceKeepsControlsAndState() {
        const char *variants[]={"mutuallyExclusive","multipleSelection"};
        for(const auto *variant:variants) {
            Pipeline p; p.process(create(components(QStringLiteral(R"([{"id":"root","component":"ChoicePicker","label":"Pick","variant":"%1","options":[{"label":"A","value":"a"},{"label":"B","value":"b"}],"value":{"@path":"/v"}}])").arg(QLatin1String(variant)).toUtf8().constData()),QJsonObject{{"v",QJsonArray{"a"}}}));
            auto *root=p.item(QStringLiteral("root")); QVERIFY(root);
            auto option=[&](const QString &value)->QQuickItem * {
                QList<QQuickItem *> todo{root};
                while(!todo.isEmpty()) { auto *i=todo.takeFirst(); if(i->property("optionValue").toString()==value) return i; todo+=i->childItems(); }
                return nullptr;
            };
            auto click=[&](QQuickItem *i) { QTest::mouseClick(&p.window,Qt::LeftButton,{},i->mapToScene(QPointF(i->width()/2,i->height()/2)).toPoint()); settle(); };
            QPointer<QQuickItem> b=option(QStringLiteral("b")); QVERIFY(b); b->forceActiveFocus();
            click(b);
            // The clicked control survives its own write and keeps focus.
            QVERIFY(b); QCOMPARE(option(QStringLiteral("b")),b.data()); QVERIFY(b->hasActiveFocus());
            QVERIFY(b->property("checked").toBool());
            const bool multiple=QLatin1String(variant)==QLatin1String("multipleSelection");
            QCOMPARE(option(QStringLiteral("a"))->property("checked").toBool(),multiple);
            if(!multiple) { click(b); QVERIFY(b->property("checked").toBool()); }
            // Model-driven updates still reach a control the user has clicked.
            p.process(json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/v","value":["a"]}})")); settle();
            QVERIFY(!b->property("checked").toBool()); QVERIFY(option(QStringLiteral("a"))->property("checked").toBool());
            QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
        }
        // A literal value has no write endpoint, so the display must not change.
        Pipeline p; p.process(create(components(R"([{"id":"root","component":"CheckBox","label":"Fixed","value":true}])")));
        auto *root=p.item(QStringLiteral("root")); QVERIFY(root);
        auto *input=root->property("control").value<QQuickItem *>(); QVERIFY(input);
        QTest::mouseClick(&p.window,Qt::LeftButton,{},input->mapToScene(QPointF(10,input->height()/2)).toPoint()); settle();
        QVERIFY(input->property("checked").toBool());
    }
void NavigationTest::modal() {
        Pipeline p; p.process(create(components(modalNodes),QJsonObject{{"value","initial"}}));
        QVERIFY(!p.item(QStringLiteral("body"))); QVERIFY(p.click(QStringLiteral("trigger")));
        QObject *dialog=popup(p); QVERIFY(dialog); QTRY_VERIFY(dialog->property("opened").toBool());
        QVERIFY(p.item(QStringLiteral("body"))); QCOMPARE(p.actions.size(),1);
        QVERIFY(p.item(QStringLiteral("body"))->width() > 100);
        QVERIFY(p.item(QStringLiteral("field"))->width() > 100);
        QVERIFY(p.input(QStringLiteral("field"),QStringLiteral("edited")));
        QCOMPARE(p.model()->dataModel().jsonSnapshot().toObject().value(QStringLiteral("value")).toString(),QStringLiteral("edited"));
        // Native popup confines forward and backward tab navigation.
        for (int i=0;i<12;++i) {
            QTest::keyClick(&p.window,Qt::Key_Tab,i%2 ? Qt::ShiftModifier : Qt::NoModifier);
            auto *focus=p.window.activeFocusItem(); QVERIFY(focus);
            bool inside=false; for(auto *a=focus;a;a=a->parentItem()) if(a->objectName()==QLatin1String("modalClose") || a==p.item(QStringLiteral("body")) || a==dialog->property("contentItem").value<QQuickItem *>()) inside=true;
            QVERIFY(inside);
        }
        QTest::keyClick(&p.window,Qt::Key_Escape); settle(); QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(!p.item(QStringLiteral("body")));
        QVERIFY(p.click(QStringLiteral("trigger"))); QTRY_VERIFY(dialog->property("opened").toBool());
        QTest::mouseClick(&p.window,Qt::LeftButton,Qt::NoModifier,QPoint(5,590)); settle(); QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }
void NavigationTest::popupFallbackAndAccessibility() {
        Pipeline p(true); p.process(create(components(R"([{"id":"root","component":"Modal","trigger":"trigger","content":"missing","@accessibility":{"hidden":true}},{"id":"trigger","component":"Button","child":"label","action":{"event":{"name":"open"}}},{"id":"label","component":"Text","text":"Open"}])")));
        QQmlComponent fallback(&p.engine); fallback.setData("import QtQuick\nItem { required property var info; implicitWidth: 123; implicitHeight: 45 }",QUrl(QStringLiteral("qrc:/fallback.qml")));
        QVERIFY(fallback.isReady()); p.surface->setPendingFallback(&fallback);
        QVERIFY(p.click(QStringLiteral("trigger"))); QTRY_VERIFY(popup(p)->property("opened").toBool());
        auto *missing=p.node(QStringLiteral("missing")); QVERIFY(missing && missing->hasContents());
        QCOMPARE(missing->implementation()->implicitWidth(),123.);
        auto info=missing->implementation()->property("info").toMap(); QCOMPARE(info.value(QStringLiteral("parentComponentType")).toString(),QStringLiteral("Modal"));
        QVERIFY(missing->accessibilityHidden());
        p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"missing","component":"TextField","label":"Popup field","value":"x","@accessibility":{"label":"Explicit popup field"}}]}})"));
        missing=p.node(QStringLiteral("missing")); QVERIFY(missing && missing->accessibilityTarget());
        auto *iface=QAccessible::queryAccessibleInterface(missing->accessibilityTarget()); QVERIFY(iface);
        QCOMPARE(iface->text(QAccessible::Name),QStringLiteral("Explicit popup field"));
        QVERIFY(missing->accessibilityHidden());
        QVERIFY(!missing->accessibilityTarget()->activeFocusOnTab());
        p.surface->setSurface(nullptr); settle(); QVERIFY(!p.surface->ready());
        QCOMPARE(p.model()->subscriptionStats().total(),0);
        QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }
void NavigationTest::media() {
        Pipeline p; CountingFactory factory; p.engine.setNetworkAccessManagerFactory(&factory);
        ImageResources::configure(&p.engine,QUrl(QStringLiteral("https://example.test/base/")),[](const QUrl &){return true;});
        RecordingService service; QCOMPARE(MediaGuard::service(&p.engine),nullptr);
        MediaGuard::setService(&p.engine,&service); QCOMPARE(MediaGuard::service(&p.engine),&service);
        p.process(create(components(R"([{"id":"root","component":"Column","children":["video","audio"]},{"id":"video","component":"Video","url":"https://example.test/video.mp4","@accessibility":{"label":"Trailer"}},{"id":"audio","component":"AudioPlayer","url":"https://example.test/audio.mp3","description":"Episode"}])")));
        for(const auto &id:{QStringLiteral("video"),QStringLiteral("audio")}) {
            auto *item=p.item(id); QVERIFY(item); QVERIFY(item->implicitHeight()>0); QVERIFY(item->width()>0);
            QVERIFY(!item->property("playbackEnabled").toBool());
            auto *play=item->findChild<QQuickItem *>(QStringLiteral("mediaPlay")); QVERIFY(play && !play->isEnabled());
            auto *seek=item->findChild<QQuickItem *>(QStringLiteral("mediaSeek")); QVERIFY(seek && !seek->isEnabled());
            auto *guard=item->property("guard").value<MediaGuard *>(); QVERIFY(guard); QVERIFY(!guard->approvedSource().isEmpty());
            QVERIFY(!QAccessible::queryAccessibleInterface(p.node(id)->accessibilityTarget())->text(QAccessible::Name).isEmpty());
        }
        for(const auto &url:{QStringLiteral("file:///etc/passwd"),QStringLiteral("qrc:/secret"),QStringLiteral("//evil.test/x"),QStringLiteral("javascript:alert(1)"),QStringLiteral("https:evil.test"),QStringLiteral("/\t/evil.test")}) {
            auto *guard=p.item(QStringLiteral("video"))->property("guard").value<MediaGuard *>(); guard->setSource(url); QVERIFY(guard->approvedSource().isEmpty());
        }
        QImage image(2,2,QImage::Format_ARGB32); image.fill(Qt::red); QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly); image.save(&buffer,"PNG");
        const auto poster=QStringLiteral("data:image/png;base64,")+QString::fromLatin1(bytes.toBase64());
        QJsonObject video{{"id","video"},{"component","Video"},{"url","https://example.test/changed.mp4"},{"posterUrl",poster}};
        p.process(QJsonObject{{"version","1.0"},{"updateComponents",QJsonObject{{"surfaceId","s"},{"components",QJsonArray{video}}}}});
        auto *safe=p.item(QStringLiteral("video"))->findChild<SafeImage *>(QStringLiteral("mediaPoster")); QVERIFY(safe && safe->ready());
        QCOMPARE(service.opens,0); QCOMPARE(factory.requests,0); // approved media never reaches even QNAM
        QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
        // QNAM factory is host-owned and must outlive the engine.
        p.engine.setNetworkAccessManagerFactory(nullptr);
    }
QTEST_MAIN(NavigationTest)
