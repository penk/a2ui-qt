// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include <quick/surface/surfacecontext.h>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTimer>
#include <quick/registry/a2uicatalog.h>

using namespace quicktest;

static qint64 rssKiB()
{
    QFile file(QStringLiteral("/proc/self/status"));
    if (!file.open(QIODevice::ReadOnly)) return -1;
    for (const auto &line : file.readAll().split('\n')) {
        if (line.startsWith("VmRSS:"))
            return line.simplified().split(' ').value(1).toLongLong();
    }
    return -1;
}

static bool installCustomList(MessageProcessor &processor, QQmlEngine &engine)
{
    A2uiCatalog catalog;
    catalog.setCatalogId(QStringLiteral("urn:test:minimal-list"));
    return catalog.addComponent(QStringLiteral("CustomList"), json(R"({
        "type":"object", "properties":{
            "children":{"$ref":"common_types.json#/$defs/ChildList"}
        }, "required":["children"], "additionalProperties":false
    })"), QUrl::fromLocalFile(QStringLiteral(A2UI_SOURCE_DIR "/tests/quick/data/MinimalList.qml")))
        && catalog.install(processor, ImplementationRegistry::forEngine(&engine));
}

static QJsonArray fixture(int count, bool custom = false)
{
    QFile file(QStringLiteral(A2UI_SOURCE_DIR "/tests/quick/data/list.json"));
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read list fixture");
    auto messages = QJsonDocument::fromJson(file.readAll()).array();
    auto message = messages[0].toObject();
    auto surface = message.value(QStringLiteral("createSurface")).toObject();
    if (custom) {
        auto definitions = surface.value(QStringLiteral("components")).toArray();
        auto root = definitions[0].toObject();
        root[QStringLiteral("component")] = QStringLiteral("CustomList");
        root[QStringLiteral("@catalogId")] = QStringLiteral("urn:test:minimal-list");
        definitions[0] = root;
        surface[QStringLiteral("components")] = definitions;
    }
    auto data = surface.value(QStringLiteral("dataModel")).toObject();
    auto rows = data.value(QStringLiteral("rows")).toArray();
    while (rows.size() > count) rows.removeLast();
    data[QStringLiteral("rows")] = rows;
    surface[QStringLiteral("dataModel")] = data;
    message[QStringLiteral("createSurface")] = surface;
    messages[0] = message;
    return messages;
}

class ListScalingTest : public QObject
{
    Q_OBJECT
private slots:
    void boundedRows_data() {
        QTest::addColumn<bool>("custom");
        QTest::newRow("basic") << false;
        QTest::newRow("custom") << true;
    }
    void boundedRows();
    void minimalList_data() {
        QTest::addColumn<bool>("nested");
        QTest::newRow("root") << false;
        QTest::newRow("nested") << true;
    }
    void minimalList();
    void explicitRows();
    void rowEndpoints();
    void nonVirtualizedRows();
    void mount_data()
    {
        QTest::addColumn<int>("rows");
        QTest::addColumn<bool>("quick");
        QTest::addColumn<bool>("custom");
        QTest::newRow("core-1000") << 1000 << false << false;
        QTest::newRow("core-10000") << 10000 << false << false;
        QTest::newRow("quick-1000") << 1000 << true << false;
        QTest::newRow("quick-10000") << 10000 << true << false;
        QTest::newRow("custom-1000") << 1000 << true << true;
        QTest::newRow("custom-10000") << 10000 << true << true;
    }
    void mount()
    {
        QFETCH(int, rows);
        QFETCH(bool, quick);
        QFETCH(bool, custom);
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        MessageProcessor processor({A2uiBasicCatalog::createCatalog(&engine)});
        if (custom) QVERIFY(installCustomList(processor, engine));
        const auto messages = fixture(rows, custom);
        QElapsedTimer timer;
        timer.start();
        processor.processMessages(messages);
        const double processingMs = timer.nsecsElapsed() / 1e6;
        auto *model = processor.model().surface(u"bench");
        QVERIFY(model);
        if (!quick) {
            timer.restart();
            NodeResolver resolver(*model, NodeResolver::ChildResolution::OnDemand);
            const double coreMs = timer.nsecsElapsed() / 1e6;
            QVERIFY(resolver.rootNode());
            QCOMPARE(resolver.rootNode()->children()->rowCount(), rows);
            qInfo().noquote() << QStringLiteral("MEASURE core rows=%1 processing_ms=%2 mount_ms=%3 nodes=%4 data_subscriptions=%5 rss_kib=%6")
                .arg(rows).arg(processingMs, 0, 'f', 3).arg(coreMs, 0, 'f', 3)
                .arg(resolver.diagnostics().mountedNodeCount).arg(model->dataModel().subscriptionStats().dataPaths).arg(rssKiB());
            resolver.dispose();
            QCOMPARE(model->subscriptionStats().total(), 0);
            return;
        }
        QQuickWindow window;
        window.resize(320, 240);
        A2uiSurface surface(window.contentItem());
        surface.setSize(QSizeF(320, 240));
        surface.setEngine(&engine);
        QSignalSpy failures(&surface, &A2uiSurface::mountFailed);
        window.show();
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        bool rendered = false;
        double firstFrameMs = 0;
        connect(&window, &QQuickWindow::frameSwapped, &loop, [&] {
            for (auto *v : views(&surface)) {
                auto *item = v->implementation();
                if (item && v->coreNode()->componentId() == QLatin1String("entry")
                    && item->width() > 0 && item->height() > 0) {
                    rendered = true;
                    firstFrameMs = timer.nsecsElapsed() / 1e6;
                    loop.quit();
                    return;
                }
            }
        });
        timer.restart();
        surface.setSurface(model);
        const double synchronousMs = timer.nsecsElapsed() / 1e6;
        timeout.start(10000);
        window.requestUpdate();
        loop.exec();
        QVERIFY(failures.isEmpty());
        QVERIFY(rendered);
        auto *context = dynamic_cast<SurfaceContext *>(contract::ViewContext::get(&surface)->factory());
        QVERIFY(context);
        qInfo().noquote() << QStringLiteral("MEASURE %1 rows=%2 processing_ms=%3 synchronous_ms=%4 first_frame_ms=%5 nodes=%6 data_subscriptions=%7 rss_kib=%8 delegates=%9")
            .arg(custom ? QStringLiteral("custom") : QStringLiteral("quick")).arg(rows).arg(processingMs, 0, 'f', 3).arg(synchronousMs, 0, 'f', 3).arg(firstFrameMs, 0, 'f', 3)
            .arg(context->resolver.diagnostics().mountedNodeCount).arg(model->dataModel().subscriptionStats().dataPaths)
            .arg(rssKiB()).arg(views(&surface).size() - 1);
        surface.setSurface(nullptr);
        QCOMPARE(model->subscriptionStats().total(), 0);
    }
};

static SurfaceContext *context(Pipeline &p)
{
    return dynamic_cast<SurfaceContext *>(contract::ViewContext::get(p.surface)->factory());
}
static NodeView *rowView(Pipeline &p, const QString &id, int row)
{
    const auto path = QStringLiteral("/rows/%1").arg(row);
    for (auto *view : views(p.surface))
        if (view->coreNode() && view->coreNode()->componentId() == id
            && view->coreNode()->dataPath() == path && view->implementation()) return view;
    return nullptr;
}
static void position(QQuickItem *view, int row)
{
    if (!QMetaObject::invokeMethod(view, "positionViewAtIndex", Q_ARG(int, row), Q_ARG(int, 0)))
        qFatal("ListView positionViewAtIndex unavailable");
}
static QQuickItem *nativeList(Pipeline &p)
{
    auto *root = p.item(QStringLiteral("root"));
    if (p.node(QStringLiteral("root"))->facade()->type() == QLatin1String("CustomList")) return root;
    return root->property("view").value<QQuickItem *>();
}

void ListScalingTest::boundedRows()
{
    QFETCH(bool, custom);
    auto messages = fixture(10000, custom);
    auto envelope = messages[0].toObject();
    auto create = envelope.value(QStringLiteral("createSurface")).toObject();
    auto definitions = create.value(QStringLiteral("components")).toArray();
    definitions[1] = json(R"({"id":"entry","component":"Text",
        "text":{"@call":"formatString","args":{"value":"${@index()}: ${name}"}}})");
    create[QStringLiteral("components")] = definitions;
    envelope[QStringLiteral("createSurface")] = create;
    messages[0] = envelope;
    Pipeline p;
    if (custom) QVERIFY(installCustomList(*p.processor, p.engine));
    p.process(messages);
    p.surface->setSize(QSizeF(320, 240));
    auto *ctx = context(p);
    QVERIFY(ctx);
    auto *list = nativeList(p);
    QVERIFY(list);
    QTRY_VERIFY(rowView(p, QStringLiteral("entry"), 0));
    const auto initial = ctx->resolver.diagnostics().mountedNodeCount;
    QVERIFY(initial > 1 && initial < 128);
    QVERIFY(p.model()->dataModel().subscriptionStats().dataPaths < 128);
    QPointer<NodeView> root = p.node(QStringLiteral("root"));
    QPointer<ComponentNode> first = rowView(p, QStringLiteral("entry"), 1)->coreNode();
    auto *model = ctx->resolver.rootNode()->children();
    QSignalSpy resets(model, &QAbstractItemModel::modelReset);
    QSignalSpy inserts(model, &QAbstractItemModel::rowsInserted);
    QSignalSpy removes(model, &QAbstractItemModel::rowsRemoved);
    const auto id0 = model->data(model->index(0), ChildListModel::InstanceIdRole);
    const auto subscriptions = p.model()->dataModel().subscriptionStats().dataPaths;
    // An unseen leaf update must not resolve or subscribe its row.
    p.model()->dataModel().set(JsonPointer::parse(u"/rows/9000/name"), QStringLiteral("unseen"));
    QCOMPARE(ctx->resolver.diagnostics().mountedNodeCount, initial);
    QCOMPARE(p.model()->dataModel().subscriptionStats().dataPaths, subscriptions);

    for (int target : {9999, 7000, 5000}) {
        bool visible = false;
        for (int attempt = 0; attempt < 4 && !visible; ++attempt) {
            QSignalSpy frame(&p.window, &QQuickWindow::frameSwapped);
            position(list, target);
            p.window.requestUpdate();
            QVERIFY(!frame.isEmpty() || frame.wait(2000));
            visible = rowView(p, QStringLiteral("entry"), target);
        }
        QVERIFY2(visible, qPrintable(QStringLiteral("Row %1 missing after layout").arg(target)));
        QCOMPARE(rowView(p, QStringLiteral("entry"), target)->facade()->props().value(QStringLiteral("text")).toString(),
                 QStringLiteral("%1: List row %2").arg(target).arg(target, 5, 10, QLatin1Char('0')));
        // GC timing belongs to Qt. Force one collection to test the release
        // policy independently of the engine's allocation-triggered schedule.
        p.engine.collectGarbage();
        settle();
        QVERIFY(ctx->resolver.diagnostics().mountedNodeCount < 128);
        QVERIFY(p.model()->dataModel().subscriptionStats().dataPaths < 128);
    }
    QVERIFY(!first || first->disposed());
    QPointer<NodeView> middle = rowView(p, QStringLiteral("entry"), 5000);
    QPointer<ComponentNode> middleNode = middle->coreNode();
    auto rows = p.model()->dataModel().get(JsonPointer::parse(u"/rows")).toArray();
    rows.insert(0, QJsonObject{{QStringLiteral("name"), QStringLiteral("inserted")}});
    p.model()->dataModel().set(JsonPointer::parse(u"/rows"), rows);
    settle();
    QCOMPARE(rowView(p, QStringLiteral("entry"), 5000), middle.data());
    QCOMPARE(middle->coreNode(), middleNode.data());
    QCOMPARE(middle->facade()->props().value(QStringLiteral("text")).toString(), QStringLiteral("5000: List row 04999"));
    rows.removeAt(0);
    p.model()->dataModel().set(JsonPointer::parse(u"/rows"), rows);
    settle();
    QCOMPARE(rowView(p, QStringLiteral("entry"), 5000), middle.data());
    QCOMPARE(middle->facade()->props().value(QStringLiteral("text")).toString(), QStringLiteral("5000: List row 05000"));
    const auto moved = rows[5000];
    rows[5000] = rows[5001];
    rows[5001] = moved;
    p.model()->dataModel().set(JsonPointer::parse(u"/rows"), rows);
    settle();
    QCOMPARE(rowView(p, QStringLiteral("entry"), 5000), middle.data());
    QCOMPARE(middle->facade()->props().value(QStringLiteral("text")).toString(), QStringLiteral("5000: List row 05001"));
    position(list, 0);
    QTRY_VERIFY(rowView(p, QStringLiteral("entry"), 0));
    QCOMPARE(rowView(p, QStringLiteral("entry"), 0)->facade()->props().value(QStringLiteral("text")).toString(), QStringLiteral("0: List row 00000"));
    QCOMPARE(model->data(model->index(0), ChildListModel::InstanceIdRole), id0);
    QCOMPARE(p.node(QStringLiteral("root")), root.data());
    QCOMPARE(resets.count(), 0);
    QCOMPARE(inserts.count(), 1);
    QCOMPARE(removes.count(), 1);
    p.engine.collectGarbage();
    settle();
    QVERIFY(ctx->resolver.diagnostics().mountedNodeCount < 128);
    QVERIFY(p.errors.isEmpty());
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    auto *surface = p.model();
    p.surface->setSurface(nullptr);
    QCOMPARE(surface->subscriptionStats().total(), 0);
}

void ListScalingTest::explicitRows()
{
    QJsonArray ids{QStringLiteral("a"), QStringLiteral("b")};
    for (int i = 2; i < 10000; ++i) ids.append(QStringLiteral("entry"));
    auto definitions = components(R"([
        {"id":"root","component":"List","children":[]},
        {"id":"a","component":"Text","text":"A"},
        {"id":"b","component":"Text","text":"B"},
        {"id":"entry","component":"Text","text":"Other"}
    ])");
    auto root = definitions[0].toObject();
    root[QStringLiteral("children")] = ids;
    definitions[0] = root;
    Pipeline p;
    p.process(create(definitions));
    QTRY_VERIFY(p.node(QStringLiteral("a")) && p.node(QStringLiteral("b")));
    QVERIFY(context(p)->resolver.diagnostics().mountedNodeCount < 128);
    QPointer<NodeView> a = p.node(QStringLiteral("a")), b = p.node(QStringLiteral("b"));
    QPointer<ComponentNode> coreA = a->coreNode();
    auto *model = context(p)->resolver.rootNode()->children();
    QSignalSpy moves(model, &QAbstractItemModel::rowsMoved), resets(model, &QAbstractItemModel::modelReset);
    ids[0] = QStringLiteral("b");
    ids[1] = QStringLiteral("a");
    root[QStringLiteral("children")] = ids;
    p.process(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")},
        {QStringLiteral("updateComponents"), QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")},
          {QStringLiteral("components"), QJsonArray{root}}}}});
    QCOMPARE(p.node(QStringLiteral("a")), a.data());
    QCOMPARE(p.node(QStringLiteral("b")), b.data());
    QCOMPARE(a->coreNode(), coreA.data());
    QCOMPARE(moves.count(), 1);
    QCOMPARE(resets.count(), 0);
    QVERIFY(context(p)->resolver.diagnostics().mountedNodeCount < 128);
    QVERIFY(p.errors.isEmpty());
    QPointer<SurfaceModel> surface = p.model();
    p.process(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
    QVERIFY(!p.surface->surface());
    QVERIFY(!surface || surface->subscriptionStats().total() == 0);
}

void ListScalingTest::rowEndpoints()
{
    auto rows = fixture(10000)[0].toObject().value(QStringLiteral("createSurface")).toObject()
                    .value(QStringLiteral("dataModel")).toObject();
    Pipeline p;
    p.process(create(components(R"([
        {"id":"root","component":"List","children":{"componentId":"entry","path":"/rows"}},
        {"id":"entry","component":"Column","children":["field","button"]},
        {"id":"field","component":"TextField","label":"Name","value":{"@path":"name"}},
        {"id":"button","component":"Button","child":"label",
         "@accessibility":{"label":{"@path":"name"}},
         "@checks":[{"condition":{"@call":"required","args":{"value":{"@path":"name"}}},"message":"Name required"}],
         "action":{"event":{"name":"save","context":{"name":{"@path":"name"},"index":{"@call":"@index"}}}}},
        {"id":"label","component":"Text","text":"Save"}
    ])"), rows));
    auto *list = nativeList(p);
    QVERIFY(list);
    position(list, 5000);
    QTRY_VERIFY(rowView(p, QStringLiteral("field"), 5000) && rowView(p, QStringLiteral("button"), 5000));
    p.engine.collectGarbage();
    settle();
    QVERIFY(rowView(p, QStringLiteral("field"), 5000) && rowView(p, QStringLiteral("button"), 5000));
    auto *field = rowView(p, QStringLiteral("field"), 5000)->facade();
    auto *button = rowView(p, QStringLiteral("button"), 5000);
    QVERIFY(field->write(QStringLiteral("value"), QStringLiteral("edited")));
    QCOMPARE(p.model()->dataModel().get(JsonPointer::parse(u"/rows/5000/name")), QJsonValue(QStringLiteral("edited")));
    QTRY_COMPARE(button->facade()->props().value(QStringLiteral("isValid")), QVariant(true));
    auto *accessible = QAccessible::queryAccessibleInterface(button->accessibilityTarget());
    QVERIFY(accessible);
    QTRY_COMPARE(accessible->text(QAccessible::Name), QStringLiteral("edited"));
    QVERIFY(button->facade()->invokeAction(QStringLiteral("action")));
    QCOMPARE(p.actions.size(), 1);
    QCOMPARE(p.actions[0].toObject().value(QStringLiteral("context")).toObject(),
             (QJsonObject{{QStringLiteral("name"), QStringLiteral("edited")}, {QStringLiteral("index"), 5000}}));
    QVERIFY(field->write(QStringLiteral("value"), QStringLiteral("")));
    QTRY_COMPARE(button->facade()->props().value(QStringLiteral("isValid")), QVariant(false));
    QVERIFY(!button->facade()->invokeAction(QStringLiteral("action")));
    QCOMPARE(p.actions.size(), 1);
    QCOMPARE(p.errors.size(), 1);
    QVERIFY(context(p)->resolver.diagnostics().mountedNodeCount < 256);
    p.surface->setSurface(nullptr);
    QCOMPARE(p.model()->subscriptionStats().total(), 0);
}


void ListScalingTest::nonVirtualizedRows()
{
    auto message = fixture(1000)[0].toObject();
    auto surface = message.value(QStringLiteral("createSurface")).toObject();
    auto definitions = surface.value(QStringLiteral("components")).toArray();
    auto root = definitions[0].toObject();
    root[QStringLiteral("component")] = QStringLiteral("Column");
    definitions[0] = root;
    surface[QStringLiteral("components")] = definitions;
    message[QStringLiteral("createSurface")] = surface;
    Pipeline p;
    p.process(message);
    QCOMPARE(context(p)->resolver.diagnostics().mountedNodeCount, 1001);
    QCOMPARE(views(p.surface).size(), 1001);
    p.engine.collectGarbage();
    settle();
    QCOMPARE(context(p)->resolver.diagnostics().mountedNodeCount, 1001);
    QCOMPARE(views(p.surface).size(), 1001);
    QVERIFY(p.errors.isEmpty());
    p.surface->setSurface(nullptr);
    QCOMPARE(p.model()->subscriptionStats().total(), 0);
}


void ListScalingTest::minimalList()
{
    QFETCH(bool, nested);
    auto message = fixture(10000, true)[0].toObject();
    auto surface = message.value(QStringLiteral("createSurface")).toObject();
    if (nested) {
        auto definitions = surface.value(QStringLiteral("components")).toArray();
        auto list = definitions[0].toObject();
        list[QStringLiteral("id")] = QStringLiteral("list");
        definitions[0] = list;
        definitions.prepend(json(R"({"id":"root","component":"Column","children":["list"]})"));
        surface[QStringLiteral("components")] = definitions;
        message[QStringLiteral("createSurface")] = surface;
    }
    Pipeline p;
    QVERIFY(installCustomList(*p.processor, p.engine));
    p.mount(nullptr);
    p.window.resize(320, 240);
    p.surface->setSize(QSizeF(320, 240));
    p.process(message);
    auto *list = p.item(nested ? QStringLiteral("list") : QStringLiteral("root"));
    QVERIFY(list);
    QCOMPARE(list->property("count").toInt(), 10000);
    QTRY_VERIFY(rowView(p, QStringLiteral("entry"), 0));
    QVERIFY(context(p)->resolver.diagnostics().mountedNodeCount < 64);
    QVERIFY(p.model()->dataModel().subscriptionStats().dataPaths < 64);
    qInfo().noquote() << QStringLiteral("BOUNDED custom nested=%1 rows=10000 nodes=%2 data_subscriptions=%3")
        .arg(nested).arg(context(p)->resolver.diagnostics().mountedNodeCount)
        .arg(p.model()->dataModel().subscriptionStats().dataPaths);
    position(list, 9999);
    QTRY_VERIFY(rowView(p, QStringLiteral("entry"), 9999));
    QCOMPARE(rowView(p, QStringLiteral("entry"), 9999)->facade()->props().value(QStringLiteral("text")),
             QVariant(QStringLiteral("List row 09999")));
    position(list, 0);
    QTRY_VERIFY(rowView(p, QStringLiteral("entry"), 0));
    p.engine.collectGarbage();
    settle();
    QVERIFY(context(p)->resolver.diagnostics().mountedNodeCount < 96);
    QVERIFY(p.errors.isEmpty());
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    p.surface->setSurface(nullptr);
    QCOMPARE(p.model()->subscriptionStats().total(), 0);
}

QTEST_MAIN(ListScalingTest)
#include "tst_list_scaling.moc"
