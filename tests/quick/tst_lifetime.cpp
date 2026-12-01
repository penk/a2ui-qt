// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include "mocksource.h"
#include <quick/contract/flexlayout.h>
#include <QTemporaryDir>
#include <QFile>
#include <QQmlContext>
using namespace quicktest;

class LifetimeTest : public QObject {
    Q_OBJECT
    std::function<void()> m_callback;
public slots:
    void notification() { auto callback = m_callback; if (callback) callback(); }
private slots:
    void initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"),13)); }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void syncDeletesView_data() {
        QTest::addColumn<bool>("width");
        QTest::newRow("width") << true; QTest::newRow("height") << false;
    }
    void syncDeletesView() {
        QFETCH(bool,width);
        Pipeline p; p.process(create(components(R"([{"id":"root","component":"Text","text":"Hello"}])")));
        auto *context=SurfaceContext::get(p.surface);
        QPointer<NodeView> victim=new NodeView(&context->rootFacade,context,p.window.contentItem());
        QPointer<QQuickItem> implementation=victim->implementation(); QVERIFY(implementation);
        if(width) connect(victim,&QQuickItem::implicitWidthChanged,this,[victim] { delete victim.data(); });
        else connect(victim,&QQuickItem::implicitHeightChanged,this,[victim] { delete victim.data(); });
        // Calls NodeView::sync synchronously. Removing its QPointer checks must
        // produce ASan heap-use-after-free after this notification deletes it.
        if(width) implementation->setImplicitWidth(implementation->implicitWidth()+1);
        else implementation->setImplicitHeight(implementation->implicitHeight()+1);
        QVERIFY(!victim); settle(); QVERIFY(!implementation);
        QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }
    void facadeDeleteDuringProps() {
        MockSource source(QStringLiteral("Text"));
        QPointer<Node> node=new Node(&source);
        connect(node,&Node::propsChanged,this,[node]{delete node.data();});
        source.set(QStringLiteral("text"),QStringLiteral("changed"));
        QVERIFY(!node);
    }
    void childViewAndLayoutNotifications() {
        Pipeline p; p.process(create(components(R"([{"id":"root","component":"Text","text":"Hello"}])")));
        auto *context=SurfaceContext::get(p.surface);
        QPointer<ChildView> child=new ChildView(p.window.contentItem());
        ViewContext::get(child)->setFactory(context);
        QQmlComponent c(&p.engine);
        c.setData("import QtQuick\nimport A2UI.Contract\nChildView {}",QUrl(QStringLiteral("qrc:/child.qml")));
        auto *obj=c.beginCreate(p.engine.rootContext()); QVERIFY(obj);
        auto *slot=qobject_cast<ChildView *>(obj); QVERIFY(slot);
        slot->setParentItem(p.window.contentItem());
        ViewContext::get(slot)->setFactory(context);
        c.setInitialProperties(slot,{{QStringLiteral("node"),QVariant::fromValue(&context->rootFacade)}});
        c.completeCreate();
        QPointer<ChildView> alive=slot;
        connect(slot,&ChildView::rendersChanged,this,[slot]{delete slot;});
        // A retarget synchronously publishes visibility, size, and emit chains.
        slot->setNode(nullptr); QVERIFY(!alive);
        delete child;
        QPointer<FlexLayout> layout=new FlexLayout;
        auto *leaf=new ChildView(layout); Q_UNUSED(leaf);
        connect(layout,&QQuickItem::implicitWidthChanged,this,[layout]{delete layout.data();});
        // Empty layout is also safe to reclaim during a size publication.
        layout->setImplicitWidth(12); QVERIFY(!layout);
    }
    void teardown_data() {
        QTest::addColumn<QString>("point"); QTest::addColumn<bool>("deleteSurface");
        for(const auto &point:{"clicked","props","opened","closed","tab","scroll"}) for(bool remove:{false,true})
            QTest::newRow(qPrintable(QString::fromLatin1(point)+(remove ? QStringLiteral("-deleteSurface"):QStringLiteral("-unmount")))) << QString::fromLatin1(point) << remove;
    }
    void teardown() {
        QFETCH(QString,point); QFETCH(bool,deleteSurface);
        Pipeline p;
        if(point==QLatin1String("opened") || point==QLatin1String("closed"))
            p.process(create(components(R"([{"id":"root","component":"Modal","trigger":"trigger","content":"body"},{"id":"trigger","component":"Button","child":"label","action":{"event":{"name":"open"}}},{"id":"label","component":"Text","text":"Open"},{"id":"body","component":"TextField","label":"Inside","value":{"@path":"/value"}}])")));
        else if(point==QLatin1String("tab"))
            p.process(create(components(R"([{"id":"root","component":"Tabs","tabs":[{"title":"First","child":"a"},{"title":"Second","child":"b"}]},{"id":"a","component":"Text","text":"A"},{"id":"b","component":"TextField","label":"B","value":{"@path":"/value"}}])")));
        else if(point==QLatin1String("scroll")) {
            QJsonArray rows; for(int i=0;i<1000;++i) rows << QString::number(i);
            p.process(create(components(R"([{"id":"root","component":"List","children":{"componentId":"row","path":"/items"}},{"id":"row","component":"Text","text":{"@path":"."}}])"),QJsonObject{{"items",rows}}));
        } else p.process(create(components(R"([{"id":"root","component":"Button","child":"label","action":{"event":{"name":"click"}}},{"id":"label","component":"Text","text":{"@path":"/value"}}])"),QJsonObject{{"value","Before"}}));
        auto *model=p.model(); QVERIFY(model);
        QPointer<SurfaceModel> modelGuard=model;
        bool called=false;
        m_callback=[&] {
            if(called) return;
            called=true;
            if(deleteSurface) p.processor->processMessages(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
            else p.surface->setSurface(nullptr);
        };
        if(point==QLatin1String("clicked")) {
            auto *target=p.node(QStringLiteral("root"))->accessibilityTarget();
            QVERIFY(connect(target,SIGNAL(clicked()),this,SLOT(notification())));
            QVERIFY(p.click(QStringLiteral("root")));
        } else if(point==QLatin1String("props")) {
            connect(p.node(QStringLiteral("label"))->facade(),&Node::propsChanged,this,&LifetimeTest::notification);
            p.process(json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/value","value":"After"}})"));
        } else if(point==QLatin1String("tab")) {
            auto *root=p.item(QStringLiteral("root"));
            QVERIFY(connect(root,SIGNAL(selectedIndexChanged()),this,SLOT(notification())));
            root->setProperty("selectedIndex",1);
        } else if(point==QLatin1String("scroll")) {
            auto *list=p.item(QStringLiteral("root"))->property("view").value<QQuickItem *>(); QVERIFY(list);
            QVERIFY(connect(list,SIGNAL(contentYChanged()),this,SLOT(notification())));
            QVERIFY(QMetaObject::invokeMethod(list,"positionViewAtEnd"));
        } else {
            auto *dialog=p.item(QStringLiteral("root"))->property("popup").value<QObject *>(); QVERIFY(dialog);
            if(point==QLatin1String("closed")) {
                QVERIFY(p.click(QStringLiteral("trigger"))); QTRY_VERIFY(dialog->property("opened").toBool());
                QVERIFY(connect(dialog,SIGNAL(closed()),this,SLOT(notification())));
                QVERIFY(QMetaObject::invokeMethod(dialog,"close"));
            } else {
                QVERIFY(connect(dialog,SIGNAL(opened()),this,SLOT(notification())));
                QVERIFY(p.click(QStringLiteral("trigger")));
            }
        }
        QTRY_VERIFY(called); settle(); m_callback={};
        QVERIFY(!p.surface->ready());
        if(modelGuard) QCOMPARE(modelGuard->subscriptionStats().total(),0);
        QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }
    void completedUnmount() {
        Pipeline p;
        // Host-authored test implementation: completion synchronously unmounts
        // through a context property while NodeView::refresh is creating it.
        QTemporaryDir directory; QVERIFY(directory.isValid());
        QFile file(directory.filePath(QStringLiteral("Complete.qml"))); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("import QtQuick\nimport A2UI.Contract\nItem { required property Node node; implicitWidth: 100; implicitHeight: 50; Component.onCompleted: lifetimeProbe.notification() }"); file.close();
        auto catalog=Catalog::basic();
        ImplementationRegistry::forEngine(&p.engine).registerComponent(catalog.api().id(),{catalog.api().components().value(QStringLiteral("Text")),QUrl::fromLocalFile(file.fileName()),{}}, true);
        p.engine.rootContext()->setContextProperty(QStringLiteral("lifetimeProbe"),this);
        bool called=false;
        m_callback=[&] { called=true; p.surface->setSurface(nullptr); };
        p.process(create(components(R"([{"id":"root","component":"Text","text":"Hello"}])")));
        m_callback={}; QVERIFY(called); QVERIFY(!p.surface->ready());
        QCOMPARE(p.model()->subscriptionStats().total(),0);
        QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }
};
QTEST_MAIN(LifetimeTest)
#include "tst_lifetime.moc"
