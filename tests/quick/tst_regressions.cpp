// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include "mocksource.h"
#include <quick/contract/safeimage.h>
#include <QQmlContext>
#include <QQmlExpression>
#include <QBuffer>
#include <QInputMethodEvent>
#include <QImage>
#include <QHostAddress>
#include <QTcpServer>
#include <utility>
#include <QTcpSocket>
#include <QSignalSpy>
#include <QAbstractItemModelTester>
#include <QTemporaryDir>
#include <QFile>
#include <QQmlPropertyMap>
#include <memory>
#include <vector>

// Default construction of QQmlPropertyMap is deprecated from Qt 6.11.
struct PropertyMap : QQmlPropertyMap {
    PropertyMap() : QQmlPropertyMap(this, nullptr) {}
};

using namespace quicktest;

namespace {
const auto rootId = QStringLiteral("root");
const auto valueKey = QStringLiteral("value");

void updateRows(Pipeline &p, int count)
{
    QJsonArray rows;
    for (int i = 0; i < count; ++i) rows.append(i);
    p.processor->processMessages(QJsonObject{{"version", "1.0"}, {"updateDataModel", QJsonObject{
        {"surfaceId", "s"}, {"path", "/rows"}, {"value", rows}}}});
}

// Public-property popup double. Removing its panel during reparenting reaches
// PopupFence::sync's alive-but-no-panel early return deterministically.
class PopupDouble : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool modal MEMBER modal NOTIFY modalChanged)
    Q_PROPERTY(bool dim MEMBER dim NOTIFY dimChanged)
    Q_PROPERTY(bool visible MEMBER visible NOTIFY visibleChanged)
    Q_PROPERTY(bool opened READ isOpened)
    Q_PROPERTY(int closePolicy MEMBER closePolicy)
    Q_PROPERTY(QQuickItem *contentItem READ contentItem NOTIFY contentItemChanged)
public:
    using QObject::QObject;
    bool modal = false, dim = false, visible = false;
    int closePolicy = 0;
    QPointer<QQuickItem> content;
    bool isOpened() const { return visible; }
    QQuickItem *contentItem() const { return content; }
    void replaceContent(QQuickItem *item) { content = item; emit contentItemChanged(); }
    Q_INVOKABLE void close() { visible = false; emit visibleChanged(); }
signals:
    void modalChanged();
    void dimChanged();
    void visibleChanged();
    void contentItemChanged();
    void opened();
};
}

class Regressions : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"), 13)); }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void synchronousListGrowth_data();
    void synchronousListGrowth();
    void entriesBeforeInsert();
    void entryRetargetDuringLookup();
    void sourceReuseDuringTraversal();
    void sourceChurn();
    void hostImageConfiguration();
    void popupRecoveryAndBounds();
    void dynamicPopupBeforeShow();
    void destroyedFallbacks();
    void literalInputs();
    void refusedInputs_data();
    void refusedInputs();
    void sourceSwapIdentity_data();
    void sourceSwapIdentity();
    void nullSourceAndPendingRefresh();
    void refreshLimitAndRecovery();
};

void Regressions::synchronousListGrowth_data()
{
    QTest::addColumn<int>("rows");
    QTest::newRow("100") << 100;
    QTest::newRow("200") << 200;
    QTest::newRow("400") << 400;
}
void Regressions::synchronousListGrowth()
{
    QFETCH(int, rows);
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Column","children":{"componentId":"row","path":"/rows"}},{"id":"row","component":"Text","text":"row"}])"), {{"rows", QJsonArray{}}}));
    int inserted = 0;
    auto *children = p.node(rootId)->facade()->children();
    connect(children, &QAbstractItemModel::rowsInserted, this, [&](const QModelIndex &, int first, int last) { inserted += last - first + 1; });
    PropertyMap fallbackCounter;
    fallbackCounter.insert(QStringLiteral("count"), 0);
    p.engine.rootContext()->setContextProperty(QStringLiteral("fallbackCounter"), &fallbackCounter);
    QQmlComponent fallback(&p.engine);
    fallback.setData("import QtQuick\nItem { required property var info; Component.onCompleted: fallbackCounter.count++ }",
        QUrl(QStringLiteral("qrc:/first-decision-fallback.qml")));
    QVERIFY2(fallback.isReady(), qPrintable(fallback.errorString()));
    p.surface->setErrorFallback(&fallback);
    updateRows(p, rows);
    // Deliberately no settle: allowed content must exist before another frame.
    QCOMPARE(children->rowCount(), rows);
    QCOMPARE(views(p.surface).size(), rows + 1);
    for (auto *node : views(p.surface)) QVERIFY(node->implementation());
    QCOMPARE(inserted, rows);
    settle();
    QCOMPARE(inserted, rows);
    QCOMPARE(fallbackCounter.value(QStringLiteral("count")).toInt(), 0);
    // The surface must not retain a pointer to this stack-owned component when
    // fixture teardown destroys it.
    p.surface->setErrorFallback({});
}

void Regressions::entriesBeforeInsert()
{
    // Guards ChildrenModel's live rowsInserted preparation before beginInsertRows,
    // and its entry() validation after calling host-supplied source code.
    class CheckingList : public MockList {
    public:
        mutable bool inside = false;
        mutable bool readInside = false;
        QVariant data(const QModelIndex &index, int role) const override {
            if (role == Qt::UserRole) readInside = readInside || inside;
            return MockList::data(index, role);
        }
    } source;
    ChildrenModel model;
    model.setSource(&source);
    connect(&model, &QAbstractItemModel::rowsAboutToBeInserted, this, [&] { source.inside = true; });
    connect(&model, &QAbstractItemModel::rowsInserted, this, [&] { source.inside = false; });
    MockSource leaf(QStringLiteral("Text"));
    source.insert(0, QStringLiteral("one"), &leaf);
    QCOMPARE(model.rowCount(), 1);
    QVERIFY(!source.readInside);
}

void Regressions::entryRetargetDuringLookup()
{
    // Guards entry() checking m_source/m_revision after the source's node-role
    // lookup invokes host code. A stale row must never reach beginInsertRows.
    class RetargetList : public MockList {
    public:
        mutable std::function<void()> callback;
        QVariant data(const QModelIndex &index, int role) const override {
            if (role == Qt::UserRole && callback) {
                const auto invoke = std::exchange(callback, {});
                invoke();
            }
            return MockList::data(index, role);
        }
    } original;
    MockSource oldLeaf(QStringLiteral("Text"), QStringLiteral("old"));
    MockSource newLeaf(QStringLiteral("Text"), QStringLiteral("new"));
    original.entries.append({QStringLiteral("old"), &oldLeaf});
    MockList replacement;
    replacement.entries.append({QStringLiteral("new"), &newLeaf});
    ChildrenModel model;
    original.callback = [&] { model.setSource(&replacement); };
    model.setSource(&original);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0, 0), ChildrenModel::InstanceIdRole).toString(), QStringLiteral("new"));
    auto *facade = model.data(model.index(0, 0), ChildrenModel::NodeRole).value<Node *>();
    QVERIFY(facade);
    QCOMPARE(facade->source(), &newLeaf);
}

void Regressions::sourceReuseDuringTraversal()
{
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Column","children":["child"]},{"id":"child","component":"Text","text":"child"}])")));
    NodeResolver resolver(*p.model());
    SourcePool pool;
    auto *root = pool.source(resolver.rootNode());
    QVERIFY(root);
    // Unwrapping a parent creates child sources. Repeated traversal must reuse them.
    auto *list = root->children();
    QVERIFY(list);
    const auto index = list->index(0, 0);
    auto *first = list->data(index, ChildListModel::NodeRole).value<contract::NodeSource *>();
    QVERIFY(first);
    QCOMPARE(first, pool.source(resolver.rootNode()->children()->at(0)));
    QCOMPARE(root, pool.source(resolver.rootNode()));
    QCOMPARE(pool.children().size(), 2);
}

void Regressions::sourceChurn()
{
    // Guards disposedOnce removing the pool entry and deleteLater on the bridge.
    // Keep a facade beyond disposal to exercise its QPointer destruction handler.
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Column","children":{"componentId":"row","path":"/rows"}},{"id":"row","component":"Text","text":"row"}])"), {{"rows", QJsonArray{1}}}));
    auto *children = p.node(rootId)->facade()->children();
    auto *first = children->data(children->index(0, 0), ChildrenModel::NodeRole).value<Node *>();
    QVERIFY(first);
    Node retained(first->source());
    for (int i = 0; i < 200; ++i) updateRows(p, i % 2 == 0 ? 20 : 0);
    settle();
    QCOMPARE(SurfaceContext::get(p.surface)->sources.children().size(), 1);
    QCOMPARE(SurfaceContext::get(p.surface)->sources.size(), 1);
    QVERIFY(!retained.source());
    QVERIFY(!retained.write(valueKey, 1));
    QVERIFY(!retained.invokeAction(QStringLiteral("action")));
}

void Regressions::hostImageConfiguration()
{
    // Guards A2uiHost::configure -> ImageResources::configureDynamic, including
    // later changes to the allowlist/base URL without configuring the engine again.
    Pipeline p;
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QImage pixel(1, 1, QImage::Format_ARGB32);
    pixel.fill(Qt::green);
    QByteArray png;
    QBuffer buffer(&png);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(pixel.save(&buffer, "PNG"));
    int requests = 0;
    connect(&server, &QTcpServer::newConnection, this, [&] {
        auto *socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
            if (!socket->canReadLine()) return;
            socket->readAll();
            ++requests;
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: "
                + QByteArray::number(png.size()) + "\r\nConnection: close\r\n\r\n" + png);
            socket->disconnectFromHost();
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    });
    const QUrl base(QStringLiteral("http://127.0.0.1:%1/images/").arg(server.serverPort()));
    p.host.setBaseUrl(base);
    QVERIFY(contract::ImageResources::allowedUrl(&p.engine, QStringLiteral("pixel.png")).isEmpty());
    p.process(create(components(R"([{"id":"root","component":"Image","url":"pixel.png"}])")));
    QVERIFY(!p.item(rootId)->property("ready").toBool());
    QCOMPARE(requests, 0);
    p.host.setNetworkAllowlist([port = server.serverPort()](const QUrl &url) {
        return url.host() == QLatin1String("127.0.0.1") && url.port() == port;
    });
    QCOMPARE(contract::ImageResources::allowedUrl(&p.engine, QStringLiteral("pixel.png")), base.resolved(QUrl(QStringLiteral("pixel.png"))));
    p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"Image","url":"allowed.png"}]}})"));
    QTRY_VERIFY(p.item(rootId)->property("ready").toBool());
    QCOMPARE(requests, 1);
    p.host.setBaseUrl(base.resolved(QUrl(QStringLiteral("../other/"))));
    QCOMPARE(contract::ImageResources::allowedUrl(&p.engine, QStringLiteral("next.png")).path(), QStringLiteral("/other/next.png"));
    p.host.setNetworkAllowlist({});
    QVERIFY(contract::ImageResources::allowedUrl(&p.engine, QStringLiteral("next.png")).isEmpty());
}

void Regressions::popupRecoveryAndBounds()
{
    // Guards PopupFence's qScopeGuard on the alive-but-no-panel return and both
    // fence/observer destruction pruning paths during repeated delegate churn.
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Text","text":"host"}])")));
    auto *boundary = SurfaceContext::get(p.surface)->popups;
    const auto baseFences = boundary->fenceCount();
    const auto baseObserved = boundary->observedObjectCount();
    auto *owner = new QQuickItem(p.window.contentItem());
    auto *popup = new PopupDouble(owner);
    auto *panel = new QQuickItem(owner);
    auto *content = new QQuickItem(panel);
    popup->replaceContent(content);
    boundary->watch(owner);
    QCOMPARE(boundary->fenceCount(), baseFences + 1);
    // Legally clear content from the reparent notification. Deleting the item
    // inside its own setParentItem would invalidate Qt's notification stack.
    // The fence survives and takes the no-current-panel early return.
    const auto replacementDuringReparent = connect(panel, &QQuickItem::parentChanged, this,
        [popup](QQuickItem *) { popup->replaceContent(nullptr); });
    popup->visible = true;
    emit popup->visibleChanged();
    disconnect(replacementDuringReparent);
    auto *replacement = new QQuickItem(owner);
    auto *replacementContent = new QQuickItem(replacement);
    popup->replaceContent(replacementContent);
    QVERIFY(replacement->parentItem());
    QCOMPARE(replacement->parentItem()->parentItem(), boundary->area());
    p.surface->setWidth(300);
    QCOMPARE(replacement->parentItem()->width(), boundary->area()->width());
    delete owner;
    settle();
    QCOMPARE(boundary->fenceCount(), baseFences);
    QCOMPARE(boundary->observedObjectCount(), baseObserved);
    for (int i = 0; i < 200; ++i) {
        auto *delegate = new QQuickItem(p.window.contentItem());
        new PopupDouble(delegate);
        boundary->watch(delegate);
        delete delegate;
    }
    QCOMPARE(boundary->fenceCount(), baseFences);
    QCOMPARE(boundary->observedObjectCount(), baseObserved);
}

void Regressions::dynamicPopupBeforeShow()
{
    // Guards watching before completeCreate and synchronous PopupObserver
    // discovery. Inspection occurs in the same handler immediately after open(),
    // before returning to an event loop, frame or input dispatch.
    Pipeline p;
    QTemporaryDir directory;
    QFile file(directory.filePath(QStringLiteral("Dynamic.qml")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(R"(import QtQuick
import QtQuick.Controls
import A2UI.Contract
Item {
    id: root
    required property Node node
    implicitWidth: 200
    implicitHeight: 50
    property var popup
    Component {
        id: factory
        Popup { width: 140; height: 80; modal: true; contentItem: Rectangle { color: "green" } }
    }
    function openDynamic() { popup = factory.createObject(root); popup.open() }
})");
    file.close();
    const auto catalog = Catalog::basic();
    ImplementationRegistry::forEngine(&p.engine).registerComponent(catalog.api().id(),
        {catalog.api().components().value(QStringLiteral("Text")), QUrl::fromLocalFile(file.fileName()), {}}, true);
    p.process(create(components(R"([{"id":"root","component":"Text","text":"popup"}])")));
    auto *root = p.item(rootId);
    QVERIFY(root);
    QVERIFY(QMetaObject::invokeMethod(root, "openDynamic", Qt::DirectConnection));
    auto *popup = root->property("popup").value<QObject *>();
    QVERIFY(popup);
    auto *content = popup->property("contentItem").value<QQuickItem *>();
    QVERIFY(content && content->parentItem() && content->parentItem()->parentItem());
    QCOMPARE(content->parentItem()->parentItem()->parentItem(), SurfaceContext::get(p.surface)->popupArea());
    QVERIFY(!popup->property("modal").toBool());
    // Replace a real open Controls popup's content and verify containment still
    // follows the surface, in addition to the deterministic early-return double.
    auto *replacement = new QQuickItem(root);
    QVERIFY(popup->setProperty("contentItem", QVariant::fromValue(replacement)));
    p.surface->setWidth(350);
    QVERIFY(replacement->parentItem() && replacement->parentItem()->parentItem());
    QCOMPARE(replacement->parentItem()->parentItem()->parentItem(), SurfaceContext::get(p.surface)->popupArea());
}

void Regressions::destroyedFallbacks()
{
    // Guards A2uiSurface::setFallback: a fallback destroyed by its host must not
    // stay behind as a dangling pointer for the next failing component.
    Pipeline p(false, unimplementedCatalog());
    p.process(create(components(R"([{"id":"root","component":"Text","text":"host"}])")));
    for (const bool error : {true, false}) {
        auto component = std::make_unique<QQmlComponent>(&p.engine);
        component->setData("import QtQuick\nItem { required property var info; implicitHeight: 9 }", QUrl(QStringLiteral("qrc:/fallback.qml")));
        QVERIFY2(component->isReady(), qPrintable(component->errorString()));
        auto *value = component.get();
        if (error) p.surface->setErrorFallback(value);
        else p.surface->setPendingFallback(value);
        QSignalSpy changed(p.surface, &A2uiSurface::fallbacksChanged);
        component.reset();
        QCOMPARE(changed.size(), 1);
        QVERIFY(!p.surface->errorFallback());
        QVERIFY(!p.surface->pendingFallback());
    }
    p.surface->setSurface(nullptr);
    p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"FallbackOnly"}]}})"));
    p.surface->setSurface(p.model());
    QVERIFY(!p.item(rootId)); // No implementation and no stale fallback.

}
void Regressions::literalInputs()
{
    // Guards Slider/TextField writeValue() reconciling unchanged model state.
    // ComponentSource::write returns false for a literal, which never notifies.
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Column","children":["slider","field"]},{"id":"slider","component":"Slider","min":0,"max":10,"value":5},{"id":"field","component":"TextField","label":"Literal","value":"fixed"}])")));
    auto *slider = p.item(QStringLiteral("slider"))->property("control").value<QQuickItem *>();
    auto *field = p.item(QStringLiteral("field"))->property("input").value<QQuickItem *>();
    QVERIFY(slider && field);
    slider->forceActiveFocus();
    QTest::keyClick(&p.window, Qt::Key_Right);
    QCOMPARE(slider->property("value").toDouble(), 5.);
    field->forceActiveFocus();
    QTest::keyClick(&p.window, Qt::Key_X);
    QCOMPARE(field->property("text").toString(), QStringLiteral("fixed"));
}

void Regressions::refusedInputs_data()
{
    QTest::addColumn<QString>("type");
    QTest::addColumn<QString>("variant");
    QTest::newRow("slider") << QStringLiteral("Slider") << QString{};
    QTest::newRow("short") << QStringLiteral("TextField") << QStringLiteral("shortText");
    QTest::newRow("long") << QStringLiteral("TextField") << QStringLiteral("longText");
}
void Regressions::refusedInputs()
{
    // Guards reconciliation after a contract source refuses/throws, as distinct
    // from Core literals; accepted edits must retain their cursor/selection.
    QFETCH(QString, type);
    QFETCH(QString, variant);
    MockSource source(type);
    source.values = {{QStringLiteral("label"), QStringLiteral("Input")}, {QStringLiteral("min"), 0},
        {QStringLiteral("max"), 10}, {QStringLiteral("variant"), variant},
        {valueKey, type == QLatin1String("Slider") ? QVariant(5) : QVariant(QStringLiteral("fixed"))}};
    Node node(&source);
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
    QQmlComponent component(&engine);
    component.loadUrl(QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Basic/%1.qml").arg(type)));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    QQuickWindow window;
    window.resize(500, 400);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{QStringLiteral("node"), QVariant::fromValue(&node)}}));
    auto *root = qobject_cast<QQuickItem *>(object.get());
    QVERIFY(root);
    root->setParentItem(window.contentItem());
    root->setSize({400, 250});
    window.show();
    auto *input = root->property(type == QLatin1String("Slider") ? "control" : "input").value<QQuickItem *>();
    QVERIFY(input);
    for (bool throwing : {false, true}) {
        source.writable = false;
        source.throws = throwing;
        input->forceActiveFocus();
        QTest::keyClick(&window, type == QLatin1String("Slider") ? Qt::Key_Right : Qt::Key_X);
        if (type == QLatin1String("Slider")) QCOMPARE(input->property("value").toDouble(), 5.);
        else QCOMPARE(input->property("text").toString(), QStringLiteral("fixed"));
    }
    source.writable = true;
    source.throws = false;
    if (type == QLatin1String("TextField")) {
        input->setProperty("cursorPosition", 2);
        QTest::keyClick(&window, Qt::Key_X);
        QCOMPARE(input->property("text").toString(), QStringLiteral("fixxed"));
        QCOMPARE(input->property("cursorPosition").toInt(), 3);
        QInputMethodEvent composing(QStringLiteral("preedit"), {});
        QCoreApplication::sendEvent(input, &composing);
        QVERIFY(input->property("inputMethodComposing").toBool());
        // Equal model notifications must not rewrite text/cancel preedit.
        emit source.propsChanged();
        QVERIFY(input->property("inputMethodComposing").toBool());
        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral("y"));
        QCoreApplication::sendEvent(input, &commit);
        QCOMPARE(input->property("text").toString(), source.values.value(valueKey).toString());
    } else {
        QTest::keyClick(&window, Qt::Key_Right);
        QCOMPARE(input->property("value").toDouble(), 5.1);
        // Range changes must keep the declared from/to bindings intact.
        source.set(QStringLiteral("max"), 20);
        QCOMPARE(input->property("to").toDouble(), 20.);
        source.set(QStringLiteral("min"), 1);
        QCOMPARE(input->property("from").toDouble(), 1.);
    }
}

void Regressions::sourceSwapIdentity_data()
{
    QTest::addColumn<bool>("listView");
    QTest::newRow("Repeater-500") << false;
    QTest::newRow("ListView-500") << true;
}
void Regressions::sourceSwapIdentity()
{
    // Guards ChildrenModel's Fenwick-ranked beginMoveRows/endMoveRows path.
    // A layoutChanged/modelReset implementation destroys the actual Qt Quick
    // delegates, even if C++ facade pointers and persistent indexes survive.
    QFETCH(bool, listView);
    MockList first, second;
    std::vector<std::unique_ptr<MockSource>> oldSources, newSources;
    for (int i = 0; i < 500; ++i) {
        const auto id = QString::number(i);
        auto oldSource = std::make_unique<MockSource>(QStringLiteral("TextField"), id);
        oldSource->values = {{valueKey, QStringLiteral("row %1").arg(i)}};
        auto newSource = std::make_unique<MockSource>(QStringLiteral("TextField"), id);
        newSource->values = oldSource->values;
        first.entries.append({id, oldSource.get()});
        oldSources.push_back(std::move(oldSource));
        newSources.push_back(std::move(newSource));
    }
    for (int i = 0; i < 500; ++i) {
        const int row = (i * 37) % 500;
        second.entries.append({QString::number(row), newSources[row].get()});
    }
    ChildrenModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    model.setSource(&first);
    QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
    QSignalSpy layouts(&model, &QAbstractItemModel::layoutChanged);
    QSignalSpy moves(&model, &QAbstractItemModel::rowsMoved);
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
    engine.rootContext()->setContextProperty(QStringLiteral("bridgeModel"), &model);
    QQmlComponent component(&engine);
    const QByteArray container = listView
        ? "ListView { width: 400; height: 15000; cacheBuffer: 30000; reuseItems: false; model: bridgeModel; delegate: editor }"
        : "Repeater { model: bridgeModel; delegate: editor }";
    component.setData(QByteArray(R"(import QtQuick
import QtQuick.Controls
import A2UI.Contract
Item {
    Component {
        id: editor
        TextField {
            required property Node node
            objectName: "delegate." + node.componentId
            width: 300
            height: 30
            text: node.props.value
            onTextEdited: node.write("value", text)
        }
    }
)") + container + "\n}", QUrl(QStringLiteral("qrc:/swap-test.qml")));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    QQuickWindow window;
    window.resize(400, 300);
    std::unique_ptr<QObject> object(component.create());
    auto *root = qobject_cast<QQuickItem *>(object.get());
    QVERIFY(root);
    root->setParentItem(window.contentItem());
    root->setSize({400, 300});
    window.show();
    const auto delegates = [root] {
        QHash<QString, QPointer<QQuickItem>> result;
        std::function<void(QQuickItem *)> visit = [&](QQuickItem *item) {
            if (item->objectName().startsWith(QLatin1String("delegate."))) result.insert(item->objectName(), item);
            for (auto *child : item->childItems()) visit(child);
        };
        visit(root);
        return result;
    };
    QTRY_COMPARE(delegates().size(), 500);
    const auto before = delegates();
    auto *focused = before.value(QStringLiteral("delegate.5")).data();
    QVERIFY(focused);
    focused->forceActiveFocus();
    focused->setProperty("cursorPosition", 3);
    QVERIFY(focused->hasActiveFocus());
    model.setSource(&second);
    settle();
    const auto after = delegates();
    QCOMPARE(after.size(), 500);
    for (auto it = before.cbegin(); it != before.cend(); ++it) {
        QVERIFY(it.value());
        QCOMPARE(after.value(it.key()).data(), it.value().data());
    }
    QCOMPARE(resets.size(), 0);
    QCOMPARE(layouts.size(), 0);
    QVERIFY(!moves.isEmpty());
    QVERIFY(focused->hasActiveFocus());
    QCOMPARE(focused->property("cursorPosition").toInt(), 3);
    for (int row = 0; row < 500; ++row)
        QCOMPARE(model.data(model.index(row, 0), ChildrenModel::InstanceIdRole).toString(), QString::number((row * 37) % 500));
}

void Regressions::nullSourceAndPendingRefresh()
{
    // Guards setupAccessibility's nullable source and refresh's currentSource
    // check, then the m_refreshPending repeat when a notification retargets it.
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"TextField","label":"Field","value":"fixed"}])")));
    auto *view = p.node(rootId);
    auto *facade = view->facade();
    QPointer<NodeSource> source = facade->source();
    QVERIFY(source);
    // Model a queued editor-retarget callback whose native implementation
    // outlives the model facade's source notification connection.
    QObject::disconnect(facade, nullptr, view, nullptr);
    facade->setSource(nullptr);
    QVERIFY(view->implementation());
    QVERIFY(QMetaObject::invokeMethod(view, "retargetAccessibility", Qt::DirectConnection));
    QVERIFY(QMetaObject::invokeMethod(view, "retargetAccessibility", Qt::QueuedConnection));
    settle();
    QVERIFY(view->accessibilityBridge());
    view->refresh();
    QVERIFY(!view->implementation());
    facade->setSource(source);
    view->refresh();
    QVERIFY(view->implementation());
    auto *implementationFacade = view->implementation()->property("node").value<Node *>();
    QVERIFY(implementationFacade);
    implementationFacade->setSource(nullptr);
    bool changedDuringFastPath = false;
    const auto fastPath = connect(implementationFacade, &Node::propsChanged, this, [&] {
        if (changedDuringFastPath) return;
        changedDuringFastPath = true;
        facade->setSource(nullptr);
        view->refresh();
    });
    view->refresh();
    QVERIFY(changedDuringFastPath);
    QVERIFY(!view->implementation());
    disconnect(fastPath);
    facade->setSource(source);
    view->refresh();
    QVERIFY(view->implementation());
    bool retargeted = false;
    const auto connection = connect(view, &NodeView::accessibilityChanged, this, [&] {
        if (retargeted) return;
        retargeted = true;
        facade->setSource(nullptr);
        view->refresh();
    });
    view->refresh();
    QVERIFY(retargeted);
    QVERIFY(!view->implementation());
    disconnect(connection);
    facade->setSource(source);
    view->refresh();
    QVERIFY(view->implementation());
}

void Regressions::refreshLimitAndRecovery()
{
    // Guards NodeView::maximumPasses and clearing m_refreshing before report.
    // Replacing the bounded loop with do/while hangs this regression test.
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Text","text":"stable"}])")));
    auto *view = p.node(rootId);
    int callbacks = 0;
    const auto connection = connect(view, &NodeView::accessibilityChanged, this, [&] {
        ++callbacks;
        view->refresh();
    });
    p.clearEvents();
    view->refresh();
    QVERIFY(callbacks > 1 && callbacks <= 8);
    QCOMPARE(p.errors.size(), 1);
    QVERIFY(p.errors.first().toObject().value(QStringLiteral("message")).toString().contains(QLatin1String("reentrancy limit")));
    disconnect(connection);
    view->refresh();
    QVERIFY(view->implementation());
    QCOMPARE(p.errors.size(), 1);
}

QTEST_MAIN(Regressions)
#include "tst_regressions.moc"
