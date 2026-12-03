// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QtQuickTest/quicktest.h>
#include "pipeline.h"
#include <quick/registry/a2uicatalog.h>
#include <core/common/limits.h>
#include <QTemporaryDir>
#include <QFile>
#include <QMetaProperty>
#include <QQmlContext>
using namespace quicktest;

template<class Builder>
bool installBoth(Builder &builder, MessageProcessor &processor, ImplementationRegistry &registry)
{
    if constexpr (requires { builder.install(processor, registry); }) {
        return builder.install(processor, registry);
    } else {
        try { processor.addCatalog(builder.install(registry)); }
        catch (...) { return false; }
        return true;
    }
}
template<class Builder>
void functionsAndComponents()
{
    if constexpr (requires(Builder builder) { builder.addFunction(QString{}, QJsonObject{}, FunctionImplementation{}); }) {
        Pipeline p;
        Builder builder;
        builder.setCatalogId(QStringLiteral("urn:test:mixed"));
        QTemporaryDir directory;
        QFile file(directory.filePath(QStringLiteral("Tile.qml")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("import QtQuick\nimport A2UI.Contract\nText { required property Node node; text: node.props.label ?? \"\"; textFormat: Text.PlainText }");
        file.close();
        QVERIFY(builder.addComponent(QStringLiteral("Tile"), json(R"({"type":"object","properties":{"label":{"$ref":"common_types.json#/$defs/DynamicString"}}})"), QUrl::fromLocalFile(file.fileName())));
        int calls = 0;
        QVERIFY(builder.addFunction(QStringLiteral("caption"), json(R"({"type":"object","properties":{"args":{"type":"object","additionalProperties":false}},"required":["args"],"returnType":"string"})"),
            [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
                ++calls;
                return QJsonValue(QStringLiteral("From function"));
            }));
        const auto document = builder.generatedDocument();
        QVERIFY(document.value(QStringLiteral("$defs")).toObject().value(QStringLiteral("anyFunction")).isObject());
        QVERIFY(installBoth(builder, *p.processor, ImplementationRegistry::forEngine(&p.engine)));
        p.process(create(components(R"([{"id":"root","component":"Tile","@catalogId":"urn:test:mixed","label":{"@call":"caption","catalogId":"urn:test:mixed","args":{}}}])")));
        QVERIFY(p.item(QStringLiteral("root")));
        QCOMPARE(p.item(QStringLiteral("root"))->property("text").toString(), QStringLiteral("From function"));
        QVERIFY(calls > 0);
        QVERIFY(p.errors.isEmpty());
        QVERIFY(p.warnings.isEmpty());
    } else {
        QFAIL("C++ catalog builder has no addFunction operation");
    }
}
template<class Builder>
void accessibilityAndMargin()
{
    if constexpr (requires(Builder builder) { builder.addComponent(QString{}, QJsonObject{}, QUrl{}, QString{}); }) {
        Pipeline p;
        Builder builder;
        builder.setCatalogId(QStringLiteral("urn:test:target"));
        QTemporaryDir directory;
        QFile file(directory.filePath(QStringLiteral("Target.qml")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"(import QtQuick
import A2UI.Contract
Item {
    required property Node node
    implicitWidth: 200
    implicitHeight: 40
    property real contractMargin: 3
    property Item editor: actual
    property Item input: decoy
    Item { id: actual; objectName: "actual"; width: 100; height: 40 }
    Item { id: decoy; objectName: "decoy" }
})");
        file.close();
        QVERIFY(builder.addComponent(QStringLiteral("Target"), json(R"({"type":"object"})"), QUrl::fromLocalFile(file.fileName()), QStringLiteral("editor")));
        QVERIFY(installBoth(builder, *p.processor, ImplementationRegistry::forEngine(&p.engine)));
        p.process(create(components(R"([{"id":"root","component":"Target","@catalogId":"urn:test:target"}])")));
        auto *view = p.node(QStringLiteral("root"));
        QVERIFY(view);
        QCOMPARE(view->accessibilityTarget()->objectName(), QStringLiteral("actual"));
        QSignalSpy changed(view, &contract::AbstractNodeView::contractMarginChanged);
        p.item(QStringLiteral("root"))->setProperty("contractMargin", 17);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(view->contractMargin(), 17.);
    } else {
        QFAIL("Catalog registration has no accessibility target");
    }
}
template<class Surface>
bool hasPublicViewContext()
{
    return requires(Surface &surface) { surface.viewContext(); };
}
class ReleaseApiTest : public QObject {
    Q_OBJECT
    QPointer<QQmlComponent> selectedFallback;
public slots:
    void destroySelectedFallback() { delete selectedFallback.data(); }
private slots:
    void surfaceContextIsInternal()
    {
        QVERIFY(!hasPublicViewContext<A2uiSurface>());
    }
    void basicSharedEngine()
    {
        QQmlEngine engine;
        MessageProcessor first({A2uiBasicCatalog::createCatalog(&engine)});
        try {
            MessageProcessor second({A2uiBasicCatalog::createCatalog(&engine)});
            QVERIFY(second.model().surfaceIds().isEmpty());
            QVERIFY(first.model().surfaceIds().isEmpty());
        } catch (const A2uiCatalogError &error) {
            QFAIL(error.what());
        }
    }
    void basicKeepsHostOverride()
    {
        Pipeline p;
        QTemporaryDir directory;
        QFile file(directory.filePath(QStringLiteral("HostText.qml")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("import QtQuick\nimport A2UI.Contract\nItem { required property Node node; property bool hostView: true; implicitWidth: 10; implicitHeight: 10 }");
        file.close();
        auto &registry = ImplementationRegistry::forEngine(&p.engine);
        const auto basic = Catalog::basic();
        registry.registerComponent(basic.api().id(), {basic.api().components().value(QStringLiteral("Text")),
            QUrl::fromLocalFile(file.fileName()), {}}, true);
        A2uiBasicCatalog::createCatalog(&p.engine);
        p.process(create(components(R"([{"id":"root","component":"Text","text":"Hello"}])")));
        auto *item = p.node(QStringLiteral("root"))->implementation();
        QVERIFY(item && item->property("hostView").toBool());
    }
    void basicConflictIsAtomic()
    {
        QQmlEngine engine;
        auto &registry = ImplementationRegistry::forEngine(&engine);
        const auto basic = Catalog::basic();
        auto other = basic.api().components().value(QStringLiteral("Button"));
        other.schema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}};
        registry.registerComponent(basic.api().id(), {other, QUrl(QStringLiteral("qrc:/host/Button.qml")), {}});
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, A2uiBasicCatalog::createCatalog(registry));
        // Both repeated refusals leave even the early Text entry uninstalled.
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, A2uiBasicCatalog::createCatalog(registry));
        try {
            registry.registerComponent(basic.api().id(), {basic.api().components().value(QStringLiteral("Text")),
                QUrl(QStringLiteral("qrc:/host/Text.qml")), {}});
        } catch (const A2uiCatalogError &error) {
            QFAIL(error.what());
        }
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, registry.registerComponent(basic.api().id(),
            {basic.api().components().value(QStringLiteral("Button")), QUrl(QStringLiteral("qrc:/other.qml")), {}}));
    }
    void fallbackDestroyedDuringRefresh_data()
    {
        QTest::addColumn<QString>("phase");
        QTest::newRow("clear") << QStringLiteral("clear");
        QTest::newRow("initial-properties") << QStringLiteral("initial");
        QTest::newRow("completed") << QStringLiteral("completed");
    }
    void fallbackDestroyedDuringRefresh()
    {
        QFETCH(QString, phase);
        Pipeline p;
        auto initial = create({});
        auto body = initial.value(QStringLiteral("createSurface")).toObject();
        body.remove(QStringLiteral("components"));
        initial.insert(QStringLiteral("createSurface"), body);
        p.process(initial);
        QQmlComponent old(&p.engine);
        old.setData("import QtQuick\nItem { required property var info; implicitWidth: 10; implicitHeight: 10 }", QUrl(QStringLiteral("qrc:/old.qml")));
        QVERIFY2(old.isReady(), qPrintable(old.errorString()));
        p.surface->setPendingFallback(&old);
        QVERIFY(p.surface->ready());
        auto *previous = SurfaceContext::get(p.surface)->rootView->implementation();
        QVERIFY(previous);
        selectedFallback = new QQmlComponent(&p.engine);
        p.engine.rootContext()->setContextProperty(QStringLiteral("killer"), this);
        QByteArray qml = "import QtQuick\nItem { required property var info; ";
        if (phase == QLatin1String("initial")) qml += "onInfoChanged: killer.destroySelectedFallback(); ";
        if (phase == QLatin1String("completed")) qml += "Component.onCompleted: killer.destroySelectedFallback(); ";
        qml += "}";
        selectedFallback->setData(qml, QUrl(QStringLiteral("qrc:/selected.qml")));
        QVERIFY2(selectedFallback->isReady(), qPrintable(selectedFallback->errorString()));
        if (phase == QLatin1String("clear"))
            connect(previous, &QQuickItem::visibleChanged, this, &ReleaseApiTest::destroySelectedFallback);
        p.surface->setPendingFallback(selectedFallback);
        QVERIFY(!selectedFallback);
        QVERIFY(!p.surface->pendingFallback());
        QVERIFY(!p.surface->ready());
        QVERIFY(p.errors.isEmpty());
    }

    void initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Sans Serif"), 13)); }
    void refusedAction()
    {
        Pipeline p;
        p.process(create(components(R"([{"id":"root","component":"Button","child":"label","action":{"event":{"name":"go"}},"@checks":[{"condition":{"@path":"/valid"},"message":"Blocked"}]},{"id":"label","component":"Text","text":"Go"}])"), {{"valid", false}}));
        QVERIFY(!p.node(QStringLiteral("root"))->facade()->invokeAction(QStringLiteral("action")));
        QCOMPARE(p.actions.size(), 0);
    }
    void nestedWrite()
    {
        Pipeline p;
        A2uiCatalog builder;
        builder.setCatalogId(QStringLiteral("urn:test:nested"));
        QTemporaryDir directory;
        QFile file(directory.filePath(QStringLiteral("Nested.qml")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("import QtQuick\nimport A2UI.Contract\nItem { required property Node node; implicitWidth: 100; implicitHeight: 40 }");
        file.close();
        QVERIFY(builder.addComponent(QStringLiteral("Nested"), json(R"({"type":"object","properties":{"entry":{"type":"object","properties":{"value":{"$ref":"common_types.json#/$defs/DynamicString"}}}}})"), QUrl::fromLocalFile(file.fileName())));
        QVERIFY(installBoth(builder, *p.processor, ImplementationRegistry::forEngine(&p.engine)));
        p.process(create(components(R"([{"id":"root","component":"Nested","@catalogId":"urn:test:nested","entry":{"value":{"@path":"/value"}}}])"), {{"value", "before"}}));
        auto *node = p.node(QStringLiteral("root"))->facade();
        QVERIFY(node->write(QStringLiteral("/entry/value"), QStringLiteral("after")));
        QCOMPARE(p.model()->dataModel().jsonSnapshot().toObject().value(QStringLiteral("value")).toString(), QStringLiteral("after"));
        QVERIFY(!node->write(QStringLiteral("/entry/absent"), QStringLiteral("refused")));
    }
    void privateTypes()
    {
        Pipeline p;
        QFile directory(QStringLiteral(A2UI_QML_DIR) + QStringLiteral("/A2UI/Basic/qmldir"));
        QVERIFY(directory.open(QIODevice::ReadOnly));
        const auto metadata = directory.readAll();
        QVERIFY(metadata.contains("internal Text "));
        const auto *meta = &contract::ViewContext::staticMetaObject;
        QVERIFY(!meta->property(meta->indexOfProperty("factory")).isWritable());
    }
    void mixedCatalog() { functionsAndComponents<A2uiCatalog>(); }
    void authorContract() { accessibilityAndMargin<A2uiCatalog>(); }
    void atomicSetup()
    {
        Pipeline p;
        A2uiCatalog builder;
        builder.setCatalogId(Catalog::basic().api().id());
        QTemporaryDir directory;
        QFile file(directory.filePath(QStringLiteral("Replacement.qml")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("import QtQuick\nimport A2UI.Contract\nText { required property Node node; text: \"REPLACED\" }");
        file.close();
        QVERIFY(builder.addComponent(QStringLiteral("Text"), json(R"({"type":"object"})"), QUrl::fromLocalFile(file.fileName())));
        QVERIFY(!installBoth(builder, *p.processor, ImplementationRegistry::forEngine(&p.engine)));
        p.process(create(components(R"([{"id":"root","component":"Text","text":"Original"}])")));
        QVERIFY(p.item(QStringLiteral("root")));
        QCOMPARE(p.item(QStringLiteral("root"))->property("text").toString(), QStringLiteral("Original"));
    }
    void creationErrors()
    {
        Pipeline p;
        QTemporaryDir directory;
        QFile file(directory.filePath(QStringLiteral("WrongRoot.qml")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("import QtQml\nimport A2UI.Contract\nQtObject { required property Node node }");
        file.close();
        auto &registry = ImplementationRegistry::forEngine(&p.engine);
        const auto basic = Catalog::basic();
        // Existing API replacement path: exercise a valid Component with a nonvisual root.
        registry.registerComponent(basic.api().id(), {basic.api().components().value(QStringLiteral("Text")), QUrl::fromLocalFile(file.fileName()), {}}, true);
        auto initial = create({});
        auto body = initial.value(QStringLiteral("createSurface")).toObject();
        body.remove(QStringLiteral("components"));
        initial.insert(QStringLiteral("createSurface"), body);
        p.process(initial);
        QSignalSpy failed(p.surface, SIGNAL(mountFailed(QString)));
        QVERIFY(failed.isValid());
        p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"Text","text":"A"}]}})"));
        QCOMPARE(failed.size(), 1);
        const auto message = failed.first().first().toString();
        QVERIFY(message.contains(basic.api().id()));
        QVERIFY(message.contains(QStringLiteral("Text")));
        QVERIFY(message.contains(QStringLiteral("WrongRoot.qml")));
        QVERIFY(!p.surface->surface());
        QVERIFY(!p.surface->ready());
        QVERIFY(p.errors.isEmpty());
    }
    void creationErrorFallback()
    {
        Pipeline p;
        auto initial = create({});
        auto body = initial.value(QStringLiteral("createSurface")).toObject();
        body.remove(QStringLiteral("components"));
        initial.insert(QStringLiteral("createSurface"), body);
        p.process(initial);
        QTemporaryDir directory;
        QFile file(directory.filePath(QStringLiteral("WrongRoot.qml")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("import QtQml\nimport A2UI.Contract\nQtObject { required property Node node }");
        file.close();
        const auto basic = Catalog::basic();
        ImplementationRegistry::forEngine(&p.engine).registerComponent(basic.api().id(),
            {basic.api().components().value(QStringLiteral("Text")), QUrl::fromLocalFile(file.fileName()), {}}, true);
        QQmlComponent fallback(&p.engine);
        fallback.setData("import QtQuick\nItem { required property var info; property string kind: info.error.type; implicitWidth: 42; implicitHeight: 15 }", QUrl(QStringLiteral("qrc:/creation-fallback.qml")));
        QVERIFY2(fallback.isReady(), qPrintable(fallback.errorString()));
        p.surface->setErrorFallback(&fallback);
        QSignalSpy failed(p.surface, SIGNAL(mountFailed(QString)));
        p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"Text","text":"A"}]}})"));
        QCOMPARE(failed.size(), 1);
        QVERIFY(p.surface->ready());
        QVERIFY(p.item(QStringLiteral("root")));
        QCOMPARE(p.item(QStringLiteral("root"))->property("kind").toString(), QStringLiteral("creation-failed"));
        p.node(QStringLiteral("root"))->refresh();
        p.node(QStringLiteral("root"))->refresh();
        QCOMPARE(failed.size(), 1);
        QVERIFY(p.errors.isEmpty());
        // Clear before host-owned fallback destruction triggers a legitimate withdrawal.
        p.surface->setSurface(nullptr);
    }
    void destroyFromReady()
    {
        Pipeline p;
        p.process(create(components(R"([{"id":"root","component":"Text","text":"A"}])")));
        p.surface->setSurface(nullptr);
        connect(p.surface, &A2uiSurface::readyChanged, &p.engine, [&] { delete p.surface; });
        p.surface->setSurface(p.model());
        QVERIFY(!p.surface);
        QCOMPARE(p.model()->subscriptionStats().total(), 0);
    }
    void transition_data()
    {
        QTest::addColumn<QString>("signal");
        QTest::addColumn<bool>("withdraw");
        for (const auto &signal : {QStringLiteral("ready"), QStringLiteral("surface"), QStringLiteral("dispose")}) {
            QTest::newRow(qPrintable(signal + QStringLiteral("-select"))) << signal << false;
            QTest::newRow(qPrintable(signal + QStringLiteral("-withdraw"))) << signal << true;
        }
    }
    void transition()
    {
        QFETCH(QString, signal);
        QFETCH(bool, withdraw);
        Pipeline p;
        p.process(create(components(R"([{"id":"root","component":"Text","text":"A"}])")));
        MessageProcessor other({Catalog::basic()});
        other.processMessages(create(components(R"([{"id":"root","component":"Text","text":"B"}])"), {}, QStringLiteral("b")));
        other.processMessages(create(components(R"([{"id":"root","component":"Text","text":"C"}])"), {}, QStringLiteral("c")));
        auto *b = other.model().surface(u"b");
        auto *c = other.model().surface(u"c");
        bool called = false;
        auto reenter = [&] {
            if (called) return;
            called = true;
            p.surface->setSurface(withdraw ? nullptr : c);
        };
        if (signal == QLatin1String("ready")) connect(p.surface, &A2uiSurface::readyChanged, &p.engine, reenter);
        if (signal == QLatin1String("surface")) connect(p.surface, &A2uiSurface::surfaceChanged, &p.engine, reenter);
        if (signal == QLatin1String("dispose")) {
            connect(p.model(), &SurfaceModel::aboutToDispose, &p.engine, reenter);
            p.model()->dispose();
        } else {
            p.surface->setSurface(b);
        }
        QVERIFY(called);
        QCOMPARE(p.surface->surface(), withdraw ? nullptr : c);
        if (withdraw) {
            QVERIFY(!p.surface->ready());
            QVERIFY(views(p.window.contentItem()).isEmpty());
        } else {
            QVERIFY(p.surface->ready());
            QVERIFY(p.item(QStringLiteral("root")));
            QCOMPARE(p.item(QStringLiteral("root"))->property("text").toString(), QStringLiteral("C"));
        }
        p.surface->setSurface(nullptr);
    }
    void mountFailureContained()
    {
        Pipeline p;
        p.process(create(components(R"([{"id":"root","component":"Text","text":"A"}])")));
        p.surface->setSurface(nullptr);
        settle();
        std::vector<std::unique_ptr<NodeResolver>> resolvers;
        for (int i = 0; i < limits::Listeners; ++i) resolvers.push_back(std::make_unique<NodeResolver>(*p.model()));
        QSignalSpy failed(p.surface, SIGNAL(mountFailed(QString)));
        QVERIFY(failed.isValid());
        bool threw = false;
        try { p.surface->setSurface(p.model()); }
        catch (...) { threw = true; }
        QVERIFY(!threw);
        QCOMPARE(failed.size(), 1);
        QVERIFY(!p.surface->surface());
        QVERIFY(!p.surface->ready());
        p.engine.rootContext()->setContextProperty(QStringLiteral("mountModel"), p.model());
        QQmlComponent component(&p.engine);
        component.setData("import A2UI\nA2uiSurface { surface: mountModel; property int failures: 0; onMountFailed: ++failures }", QUrl(QStringLiteral("qrc:/complete-failure.qml")));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.create());
        auto *view = qobject_cast<A2uiSurface *>(object.get());
        QVERIFY(view);
        QVERIFY(!view->surface());
        QVERIFY(!view->ready());
        QCOMPARE(view->property("failures").toInt(), 1);
        auto retry = connect(p.surface, &A2uiSurface::mountFailed, &p.engine, [&] { p.surface->setSurface(p.model()); });
        p.surface->setSurface(p.model());
        QVERIFY(!p.surface->surface());
        disconnect(retry);
        // Really destroy the view inside the failure callback.
        connect(p.surface, &A2uiSurface::mountFailed, &p.engine, [&] { delete p.surface; });
        p.surface->setSurface(p.model());
        QVERIFY(!p.surface);
    }
    void localUrlPolicy()
    {
        QQmlEngine engine;
        auto &registry = ImplementationRegistry::forEngine(&engine);
        bool rejected = false;
        try {
            registry.registerComponent(Catalog::basic().api().id(), {Catalog::basic().api().components().value(QStringLiteral("Text")), QUrl(QStringLiteral("https://example.test/Bad.qml")), {}});
        } catch (const A2uiCatalogError &) { rejected = true; }
        QVERIFY(rejected);
    }
    void propertyNotifications()
    {
        A2uiCatalog catalog;
        const auto *meta = catalog.metaObject();
        QCOMPARE(meta->property(meta->indexOfProperty("catalogId")).notifySignal().name(), QByteArray("catalogIdChanged"));
        QCOMPARE(meta->property(meta->indexOfProperty("lastError")).notifySignal().name(), QByteArray("lastErrorChanged"));
    }
    void errorTransitions()
    {
        Pipeline p;
        QQmlComponent definition(&p.engine);
        definition.setData("import A2UI\nA2uiCatalog { catalogId: \"urn:test:notify\" }", QUrl(QStringLiteral("qrc:/notify.qml")));
        QVERIFY2(definition.isReady(), qPrintable(definition.errorString()));
        std::unique_ptr<QObject> object(definition.create());
        auto *builder = qobject_cast<A2uiCatalog *>(object.get());
        QVERIFY(builder);
        QSignalSpy errors(builder, SIGNAL(lastErrorChanged()));
        QSignalSpy failed(builder, SIGNAL(registrationFailed(QString)));
        QVERIFY(errors.isValid());
        QVERIFY(failed.isValid());
        QVERIFY(!builder->addComponent(QStringLiteral("Surface"), {}, QUrl(QStringLiteral("qrc:/bad.qml"))));
        QCOMPARE(errors.size(), 1);
        QCOMPARE(failed.size(), 1);
        QVERIFY(builder->addComponent(QStringLiteral("Tile"), json(R"({"type":"object"})"), QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Basic/Text.qml"))));
        QCOMPARE(errors.size(), 2);
        QVERIFY(builder->lastError().isEmpty());
        QVERIFY(!builder->addComponent(QStringLiteral("Surface"), {}, QUrl(QStringLiteral("qrc:/bad.qml"))));
        QCOMPARE(errors.size(), 3);
        QVERIFY2(builder->registerWithEngine(), qPrintable(builder->lastError()));
        QCOMPARE(errors.size(), 4);
        QVERIFY(builder->lastError().isEmpty());
        QSignalSpy id(builder, SIGNAL(catalogIdChanged()));
        builder->setCatalogId(builder->catalogId());
        QCOMPARE(id.size(), 0);
        builder->setCatalogId(QStringLiteral("urn:test:notify2"));
        QCOMPARE(id.size(), 1);
    }
    void typedFallbacks()
    {
        A2uiSurface surface;
        const auto *meta = surface.metaObject();
        QCOMPARE(meta->property(meta->indexOfProperty("pendingFallback")).metaType(), QMetaType::fromType<QQmlComponent *>());
        QCOMPARE(meta->property(meta->indexOfProperty("errorFallback")).metaType(), QMetaType::fromType<QQmlComponent *>());
    }
    void dateGeometry_data()
    {
        QTest::addColumn<int>("width");
        for (int width : {320, 440, 640}) QTest::newRow(qPrintable(QString::number(width))) << width;
    }
    void dateGeometry()
    {
        QFETCH(int, width);
        Pipeline p;
        QFile example(QStringLiteral(A2UI_SOURCE_DIR) + QStringLiteral("/third_party/a2ui/catalogs/basic/v1/examples/task-card.json"));
        QVERIFY(example.open(QIODevice::ReadOnly));
        p.process(QJsonDocument::fromJson(example.readAll()).object().value(QStringLiteral("messages")));
        p.window.resize(width, 600);
        p.surface->setWidth(width);
        QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
        auto *date = p.item(QStringLiteral("due_date_input"));
        QVERIFY(date);
        for (const auto &name : {QStringLiteral("input"), QStringLiteral("timeInput")}) {
            auto *field = date->findChild<QQuickItem *>(name);
            QVERIFY(field);
            const auto textWidth = [&] { return field->property("contentWidth").toReal(); };
            const auto available = [&] { return field->width() - field->property("leftPadding").toReal() - field->property("rightPadding").toReal(); };
            QVERIFY2(!field->property("text").toString().isEmpty(), "Date/time must be populated");
            QTRY_VERIFY2_WITH_TIMEOUT(available() >= textWidth(), qPrintable(QStringLiteral("%1 at %2: usable %3, text %4").arg(name).arg(width).arg(available()).arg(textWidth())), 30000);
            QTRY_VERIFY_WITH_TIMEOUT(field->x() >= 0, 30000);
            QTRY_VERIFY_WITH_TIMEOUT(field->x() + field->width() <= date->width() + 1, 30000);
        }
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
        QVERIFY(p.errors.isEmpty());
    }
};
QTEST_MAIN(ReleaseApiTest)
#include "tst_release_api.moc"
