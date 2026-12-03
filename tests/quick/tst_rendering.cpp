// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QtQuickTest/quicktest.h>
#include <QJsonDocument>
#include "tst_rendering.h"
#include "pipeline.h"
#include <core/datamodel/datacontext.h>
#include <core/common/activation.h>
#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
using namespace quicktest;

void RenderingTest::surfaceQmlAndCustomFallbacks() {
    Pipeline p(false, unimplementedCatalog());
    p.process(create(components(R"([{"id":"root","component":"Row","children":["missing","unknown","later"]},{"id":"unknown","component":"Future"},{"id":"later","component":"FallbackOnly"},{"id":"cardText","component":"Text","text":"M5"}])")));
    delete p.surface;
    settle();
    QQmlComponent component(&p.engine);
    component.setData(R"(import QtQuick
import A2UI
A2uiSurface {
    width: 720; height: 600
    pendingFallback: Component { Item { required property var info; implicitWidth: 30; implicitHeight: 20 } }
    errorFallback: Component { Item { required property var info; implicitWidth: 40; implicitHeight: 20 } }
})", QUrl(QStringLiteral("qrc:/test-surface.qml")));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    auto *object = component.beginCreate(p.engine.rootContext());
    QVERIFY(object);
    component.setInitialProperties(object, {{QStringLiteral("surface"), QVariant::fromValue(p.model())}});
    p.surface = qobject_cast<A2uiSurface *>(object); QVERIFY(p.surface);
    p.surface->setParentItem(p.window.contentItem()); p.surface->setParent(p.window.contentItem());
    component.completeCreate();
    QVERIFY2(!component.isError(), qPrintable(component.errorString()));
    settle();
    QVERIFY(p.surface->ready());
    auto *missing = p.node(QStringLiteral("missing")); QVERIFY(missing && missing->hasContents());
    auto info = missing->implementation()->property("info").toMap();
    QCOMPARE(info.value(QStringLiteral("componentId")).toString(), QStringLiteral("missing"));
    QCOMPARE(info.value(QStringLiteral("parentComponentType")).toString(), QStringLiteral("Row"));
    QVERIFY(!info.contains(QStringLiteral("error")));
    QCOMPARE(p.item(QStringLiteral("unknown"))->property("info").toMap().value(QStringLiteral("error")).toMap().value(QStringLiteral("type")).toString(), QStringLiteral("unknown-type"));
    QCOMPARE(p.item(QStringLiteral("later"))->property("info").toMap().value(QStringLiteral("error")).toMap().value(QStringLiteral("type")).toString(), QStringLiteral("unresolved-reference"));
    const auto root = p.item(QStringLiteral("root"));
    p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"missing","component":"Text","text":"Arrived"}]}})"));
    QCOMPARE(p.item(QStringLiteral("root")), root);
    QCOMPARE(p.item(QStringLiteral("missing"))->property("text").toString(), QStringLiteral("Arrived"));
    p.surface->setErrorFallback({});
    QVERIFY(!p.node(QStringLiteral("unknown"))->hasContents());
    QVERIFY(!p.node(QStringLiteral("later"))->hasContents());
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}

void RenderingTest::hostNetworkAndDisabledServices() {
    QQmlEngine engine;
    A2uiHost host; host.configure(&engine);
    auto *manager = engine.networkAccessManager();
    auto *reply = manager->get(QNetworkRequest(QUrl(QStringLiteral("https://example.invalid/private"))));
    QSignalSpy finished(reply, &QNetworkReply::finished);
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(reply->error(), QNetworkReply::ContentAccessDenied); delete reply;
    QVERIFY(!host.mediaEnabled()); QVERIFY(!host.allowsMedia(QUrl(QStringLiteral("file:///untrusted"))));
    QVERIFY_THROWS_EXCEPTION(A2uiExpressionError, host.hostFunctions().openUrl(QUrl(QStringLiteral("https://example.com"))));
}

void RenderingTest::metadataAndInheritedAccessibility() {
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Column","children":["button"],"@accessibility":{"hidden":{"@path":"/hidden"}}},{"id":"button","component":"Button","child":"label","action":{"event":{"name":"tap"}},"@metadata":{"extensions":{"org_example_value":1}}},{"id":"label","component":"Text","text":{"@path":"/label"}}])"), {{QStringLiteral("hidden"), false}, {QStringLiteral("label"), QStringLiteral("First")}}));
    auto *button = p.node(QStringLiteral("button")); QVERIFY(button);
    auto *facade = button->facade();
    const auto before = p.model()->subscriptionStats().nodeMetadata;
    QSignalSpy props(facade, &contract::Node::propsChanged);
    QSignalSpy metadata(facade, &contract::Node::metadataChanged);
    settle();
    QCOMPARE(p.model()->subscriptionStats().nodeMetadata, before + 1);
    p.model()->componentsModel().setMetadata(QStringLiteral("button"), QVariantMap{{QStringLiteral("extensions"), QVariantMap{{QStringLiteral("org_example_value"), 2}}}});
    settle();
    QCOMPARE(props.size(), 0); QVERIFY(metadata.size() >= 1);
    QCOMPARE(facade->metadata().toMap().value(QStringLiteral("extensions")).toMap().value(QStringLiteral("org_example_value")).toInt(), 2);
    p.process(json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/hidden","value":true}})"));
    for (auto *view : views(p.surface)) {
        QVERIFY(view->accessibilityHidden());
        if (auto *bridge = view->accessibilityBridge()) {
            auto *attached = bridge->property("attached").value<QObject *>(); QVERIFY(attached); QVERIFY(attached->property("ignored").toBool());
        }
    }
    QVERIFY(!button->accessibilityTarget()->activeFocusOnTab());
    auto *model = p.model(); p.surface->setSurface(nullptr); QCOMPARE(model->subscriptionStats().total(), 0);
    settle();
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}

void RenderingTest::scaffolds_data() {
        QTest::addColumn<QString>("file");
        const QStringList files{QStringLiteral("scaffold-simple-text.json"), QStringLiteral("scaffold-row-layout.json"),
            QStringLiteral("scaffold-complex-layout.json"), QStringLiteral("scaffold-interactive-button.json"), QStringLiteral("scaffold-simple-login-form.json")};
        QCOMPARE(files.size(), 5);
        for (const auto &file : files) QTest::newRow(qPrintable(file)) << file;
    }
void RenderingTest::scaffolds() {
        QFETCH(QString, file);
        Pipeline p;
        QFile f(QStringLiteral(A2UI_SOURCE_DIR "/third_party/a2ui/catalogs/basic/v1/examples/") + file);
        QVERIFY(f.open(QIODevice::ReadOnly));
        p.process(QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("messages")));
        QVERIFY(p.surface->ready());
        QTRY_VERIFY(p.surface->implicitWidth() > 0);
        QTRY_VERIFY(p.surface->implicitHeight() > 0);
        for (const auto &model : p.model()->componentsModel().snapshot()) {
            auto *item = p.item(model.id);
            QVERIFY2(item, qPrintable(model.id));
            QCOMPARE(item->objectName(), QStringLiteral("a2ui.%1.%2").arg(p.model()->id(), model.id));
            QCOMPARE(item->property("a2uiComponentId").toString(), model.id);
            QCOMPARE(item->property("a2uiType").toString(), model.type);
            QCOMPARE(item->property("a2uiDataPath").toString(), p.node(model.id)->coreNode()->dataPath());
            QCOMPARE(item->property("a2uiInstanceId").toString(), p.node(model.id)->coreNode()->instanceId());
        }
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
        QCOMPARE(p.errors, QJsonArray{});
        QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
        const auto image = p.window.grabWindow();
        QVERIFY(!image.isNull());
        QVERIFY(QDir().mkpath(QStringLiteral(A2UI_OUTPUT_DIR)));
        QVERIFY(image.save(QStringLiteral(A2UI_OUTPUT_DIR "/") + file.chopped(5) + QStringLiteral(".png")));
        auto *model = p.model();
        p.surface->setSurface(nullptr);
        QCOMPARE(model->subscriptionStats().total(), 0);
        settle();
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    }
void RenderingTest::inputActionAndActivation() {
        Pipeline p;
        p.process(create(components(R"([{"id":"root","component":"Column","children":["field","mirror","button"]},{"id":"field","component":"TextField","label":"Name","value":{"@path":"/name"}},{"id":"mirror","component":"Text","text":{"@path":"/name"}},{"id":"button","component":"Button","child":"label","action":{"event":{"name":"save","context":{"name":{"@path":"/name"}}}}},{"id":"label","component":"Text","text":"Save"}])"), {{QStringLiteral("name"), QStringLiteral("First")}}));
        QTRY_VERIFY(p.item(QStringLiteral("field"))->height() > 0);
        QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
        QVERIFY(p.input(QStringLiteral("field"), QStringLiteral("Second")));
        QCOMPARE(p.model()->dataModel().jsonSnapshot().toObject().value(QStringLiteral("name")), QStringLiteral("Second"));
        QCOMPARE(p.item(QStringLiteral("mirror"))->property("text").toString(), QStringLiteral("Second"));
        QVERIFY(p.click(QStringLiteral("button")));
        QCOMPARE(p.actions.size(), 1);
        QCOMPARE(p.actions[0].toObject().value(QStringLiteral("context")).toObject().value(QStringLiteral("name")), QStringLiteral("Second"));
        p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"button","component":"Button","child":"label","action":{"functionCall":{"@call":"openUrl","args":{"url":"https://example.com"}}}}]}})"));
        QVERIFY(p.click(QStringLiteral("button")));
        QCOMPARE(p.urlOpens, 1);
        p.node(QStringLiteral("button"))->coreNode()->invokeAction(QStringLiteral("action"));
        QCOMPARE(p.urlOpens, 1);
        QCOMPARE(p.errors.size(), 1);
        QVERIFY(!UserActivationScope::active());
        auto *fieldRoot = p.item(QStringLiteral("field"));
        p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"field","component":"TextField","label":"Name","variant":"longText","value":{"@path":"/name"}}]}})"));
        QCOMPARE(p.item(QStringLiteral("field")), fieldRoot);
        QCOMPARE(p.node(QStringLiteral("field"))->accessibilityTarget(), fieldRoot->property("input").value<QQuickItem *>());
        QCOMPARE(p.node(QStringLiteral("field"))->accessibilityTarget()->property("text").toString(), QStringLiteral("Second"));
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    }
void RenderingTest::identityAndFallbacks() {
        Pipeline p;
        const auto alternate = A2uiBasicCatalog::createCatalog(&p.engine, QStringLiteral("https://example.test/alternate"));
        p.processor->addCatalog(alternate);
        p.process(create(components(R"([{"id":"root","component":"Row","children":["a","pending","b"]},{"id":"a","component":"Text","text":"A"},{"id":"b","component":"Text","text":"B"}])")));
        auto *a = p.item(QStringLiteral("a")); auto *b = p.item(QStringLiteral("b")); auto *root = p.item(QStringLiteral("root"));
        QVERIFY(!p.node(QStringLiteral("pending"))->hasContents());
        QCOMPARE(p.node(QStringLiteral("pending"))->implicitWidth(), 0);
        p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"Row","children":["b","pending","a"]},{"id":"pending","component":"Text","text":"Arrived"}]}})"));
        QCOMPARE(p.item(QStringLiteral("a")), a); QCOMPARE(p.item(QStringLiteral("b")), b); QCOMPARE(p.item(QStringLiteral("root")), root);
        QVERIFY(p.item(QStringLiteral("pending")));
        QPointer<QQuickItem> old = p.item(QStringLiteral("pending"));
        p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"pending","component":"TextField","label":"Changed","value":""}]}})"));
        QVERIFY(p.item(QStringLiteral("pending"))); QVERIFY(old.isNull());
        QPointer<QQuickItem> previousCatalog = p.item(QStringLiteral("pending"));
        p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"pending","component":"TextField","@catalogId":"https://example.test/alternate","label":"Other catalog","value":""}]}})"));
        QVERIFY(p.item(QStringLiteral("pending"))); QVERIFY(previousCatalog.isNull());
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    }
void RenderingTest::hostileGraphAndScale() {
        Pipeline p;
        QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, p.process(create(components(R"([{"id":"root","component":"Column","children":["cycle"]},{"id":"cycle","component":"Row","children":["root"]}])"))));
        QVERIFY(!p.model());
        p.clearEvents();
        p.process(create(components(R"([{"id":"root","component":"Column","children":["unknown","cycle"]},{"id":"unknown","component":"Future"},{"id":"cycle","component":"Row","children":[]}])")));
        // Processor rejects cyclic wire graphs with validation enabled. Also
        // exercise the resolver/adapter defense on an intentionally invalid
        // model supplied through the public Core construction API.
        p.model()->componentsModel().replaceComponents({{QStringLiteral("cycle"), QStringLiteral("Row"), p.model()->resolveCatalog(), {{QStringLiteral("children"), QJsonArray{QStringLiteral("root")}}}, {}}});
        settle();
        QCOMPARE(p.errors.size(), 2);
        QVERIFY(!p.node(QStringLiteral("unknown"))->hasContents());
        for (auto *v : views(p.surface)) if (v->stateName() != QLatin1String("resolved")) { QVERIFY(!v->hasContents()); QCOMPARE(v->implicitWidth(), 0); }
        p.process(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
        QJsonArray rows; for (int i=0; i<1000; ++i) rows << QJsonObject{{QStringLiteral("name"), QString::number(i)}};
        p.process(create(components(R"([{"id":"root","component":"Column","children":{"componentId":"row","path":"/rows"}},{"id":"row","component":"Text","text":{"@path":"name"}}])"), {{QStringLiteral("rows"), rows}}));
        QCOMPARE(views(p.surface).size(), 1001);
        QCOMPARE(p.model()->subscriptionStats().dataPaths, 1001);
        auto *model = p.model(); p.surface->setSurface(nullptr); QCOMPARE(model->subscriptionStats().total(), 0);
        p.process(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
        QJsonArray deep;
        for (int i=0; i<50; ++i) deep << QJsonObject{{QStringLiteral("id"), i ? QStringLiteral("n%1").arg(i) : QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Column")}, {QStringLiteral("children"), QJsonArray{QStringLiteral("n%1").arg(i+1)}}};
        deep << QJsonObject{{QStringLiteral("id"), QStringLiteral("n50")}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), QStringLiteral("Deep")}};
        p.clearEvents(); p.process(create(deep)); QCOMPARE(views(p.surface).size(), 51); QCOMPARE(p.errors, QJsonArray{});
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    }
void RenderingTest::rapidLifecycleAndReentrantDelete() {
        Pipeline p;
        const auto message = create(components(R"([{"id":"root","component":"Button","child":"label","action":{"event":{"name":"delete"}}},{"id":"label","component":"Text","text":"Delete"}])"));
        for (int i=0; i<200; ++i) {
            p.process(message);
            auto *model = p.model();
            // Check the ledger during synchronous disposal, before the group
            // reclaims the model. Every delete below targets a mounted surface.
            bool disposed = false;
            connect(model, &SurfaceModel::disposed, &p.engine, [model, &disposed] {
                QCOMPARE(model->subscriptionStats().total(), 0);
                disposed = true;
            });
            p.process(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
            QVERIFY(disposed); QVERIFY(!p.surface->surface()); QVERIFY(!p.surface->ready());
        }
        p.process(message); QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
        auto lease = p.model()->actions().subscribe([&](const QJsonObject &) {
            p.processor->processMessages(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
        });
        QVERIFY(p.click(QStringLiteral("root"))); QVERIFY(!p.surface->surface()); QVERIFY(!p.surface->ready());
        QCOMPARE(p.processor->model().surfaceIds().size(), 0);
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    }
void RenderingTest::engineDestroyedFirstAndSwap() {
        auto engine = std::make_unique<QQmlEngine>(); engine->addImportPath(QStringLiteral(A2UI_QML_DIR));
        MessageProcessor processor({A2uiBasicCatalog::createCatalog(engine.get())});
        processor.processMessages(create(components(R"([{"id":"root","component":"Text","text":"First"}])")));
        A2uiSurface surface; surface.setEngine(engine.get()); surface.setSurface(processor.model().surface(QStringLiteral("s")));
        QVERIFY(surface.ready());
        processor.processMessages(create(components(R"([{"id":"root","component":"Text","text":"Second"}])"), {}, QStringLiteral("t")));
        auto *old = surface.surface(); surface.setSurface(processor.model().surface(QStringLiteral("t"))); QCOMPARE(old->subscriptionStats().total(), 0);
        auto *current = surface.surface(); engine.reset(); QCOMPARE(current->subscriptionStats().total(), 0); QVERIFY(!surface.ready()); settle();
    }
void RenderingTest::activationGuardMutationRegression() {
        auto document = Catalog::basic().api().document();
        auto functions = document.value(QStringLiteral("functions")).toObject();
        auto probe = functions.value(QStringLiteral("openUrl")).toObject();
        // Use a generic gated function implementation: openUrl has an additional
        // internal guard and cannot detect removal of DataContext's check alone.
        auto properties = probe.value(QStringLiteral("properties")).toObject();
        properties[QStringLiteral("@call")] = QJsonObject{{QStringLiteral("const"), QStringLiteral("activationProbe")}};
        probe[QStringLiteral("properties")] = properties;
        functions[QStringLiteral("activationProbe")] = probe; document[QStringLiteral("functions")] = functions;
        auto defs = document.value(QStringLiteral("$defs")).toObject(); auto any = defs.value(QStringLiteral("anyFunction")).toObject(); auto alternatives = any.value(QStringLiteral("oneOf")).toArray();
        alternatives << QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/functions/activationProbe")}}; any[QStringLiteral("oneOf")] = alternatives; defs[QStringLiteral("anyFunction")] = any; document[QStringLiteral("$defs")] = defs;
        int calls = 0;
        auto catalog = std::make_shared<Catalog>(CatalogApi::fromJson(document), QMap<QString, FunctionImplementation>{{QStringLiteral("activationProbe"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++calls; return QJsonValue(QJsonValue::Null); }}});
        SurfaceModel surface(QStringLiteral("s"), {{catalog->api().id(), catalog}}, catalog->api().id());
        DataContext context(surface.dataModel(), {}, surface);
        const auto expression = json(R"({"@call":"activationProbe","args":{"url":"https://example.com"}})");
        const auto result = context.resolveDynamicValue(expression);
        QVERIFY(result.failure.has_value()); QCOMPARE(calls, 0);
    }
void RenderingTest::duplicateSurfaceMutationRegression() {
        MessageProcessor processor({Catalog::basic()});
        QJsonArray outbound;
        processor.setOutboundListener([&](QJsonObject message) { validateOutbound(message); outbound << message; });
        const auto message = create(components(R"([{"id":"root","component":"Text","text":"Original"}])"));
        processor.processMessages(message); auto *original = processor.model().surface(QStringLiteral("s"));
        bool rejected = false;
        try { processor.processMessages(message); } catch (const A2uiError &) { rejected = true; }
        QVERIFY(rejected); QCOMPARE(processor.model().surface(QStringLiteral("s")), original);
        // Group insertion has a second duplicate guard. Prove the processor
        // rejects before constructing/validating any proposed replacement.
        auto duplicate = message;
        auto body = duplicate.value(QStringLiteral("createSurface")).toObject();
        body[QStringLiteral("catalogId")] = QStringLiteral("https://example.invalid/unavailable");
        duplicate[QStringLiteral("createSurface")] = body;
        QVERIFY_THROWS_EXCEPTION(A2uiIntegrityError, processor.processMessages(duplicate));
        // The original surface and its event forwarding remain usable.
        outbound = {};
        original->dispatchAction(json(R"({"event":{"name":"still-live"}})"), QStringLiteral("root"));
        QCOMPARE(outbound.size(), 1);
        QCOMPARE(outbound[0].toObject().value(QStringLiteral("action")).toObject().value(QStringLiteral("name")), QStringLiteral("still-live"));
        processor.processMessages(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
        processor.processMessages(message); QVERIFY(processor.model().surface(QStringLiteral("s")));
    }
QTEST_MAIN(RenderingTest)
