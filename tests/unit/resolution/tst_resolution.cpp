// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QJsonDocument>
#include "tst_resolution.h"
#include <core/resolution/node.h>
#include <core/common/activation.h>
#include <core/processing/messageprocessor.h>
#include "node_handlers.h"
#include <QtTest>
#include <QAbstractItemModelTester>
#include <QElapsedTimer>
#include <algorithm>
#include <QQmlEngine>
using namespace a2ui;

static QJsonValue parse(const char *json) { return QJsonDocument::fromJson(json).object(); }
static std::shared_ptr<const Catalog> basic() { static auto c = std::make_shared<const Catalog>(Catalog::basic()); return c; }
static std::unique_ptr<SurfaceModel> surface(std::shared_ptr<const Catalog> c = basic()) {
    return std::make_unique<SurfaceModel>(QStringLiteral("s"), QMap<QString, std::shared_ptr<const Catalog>>{{c->api().id(), c}}, c->api().id());
}
static void update(SurfaceModel &s, QJsonArray objects) {
    QList<ComponentModel> models;
    for (auto v : objects) {
        auto o = v.toObject(); ComponentModel m;
        m.id = o.take(QStringLiteral("id")).toString(); m.type = o.take(QStringLiteral("component")).toString();
        m.catalog = s.resolveCatalog();
        if (o.contains(QStringLiteral("@metadata"))) m.metadata = o.take(QStringLiteral("@metadata")).toVariant();
        m.properties = o; models.append(m);
    }
    s.componentsModel().replaceComponents(models);
}
static void update(SurfaceModel &s, const char *json) { update(s, QJsonDocument::fromJson(json).array()); }
static QJsonValue value(ComponentNode *n, QString prop) {
    const auto p = n->props().value(prop);
    return p.metaType() == QMetaType::fromType<WritableBinding>() ? p.value<WritableBinding>().value : p.value<ResolvedBinding>().value;
}
void ResolutionTest::portsKeepUpstreamAssertions() {
    QMap<QString, QJsonObject> upstream;
    for (const auto &v : conformance::readJson(QStringLiteral(A2UI_NODE_FIXTURES "/core/node_resolution.json")).toArray()) {
        const auto o = v.toObject(); upstream.insert(o.value(QStringLiteral("name")).toString(), o);
    }
    for (const auto &v : conformance::readJson(QStringLiteral(A2UI_PORTS "/ports.json")).toArray()) {
        const auto port = v.toObject(), source = upstream.value(port.value(QStringLiteral("upstream_case")).toString());
        QVERIFY(!source.isEmpty()); QCOMPARE(port.value(QStringLiteral("expect")), source.value(QStringLiteral("expect")));
        const auto steps = port.value(QStringLiteral("steps")).toArray(), original = source.value(QStringLiteral("steps")).toArray();
        QCOMPARE(steps.size(), original.size());
        for (qsizetype i = 0; i < steps.size(); ++i) QCOMPARE(steps[i].toObject().value(QStringLiteral("expect")), original[i].toObject().value(QStringLiteral("expect")));
    }
}
void ResolutionTest::scenarios_data() {
        QTest::addColumn<conformance::Case>("scenario"); QTest::addColumn<QString>("fixtures");
        const auto upstream = conformance::readJson(QStringLiteral(A2UI_NODE_FIXTURES "/core/node_resolution.json")).toArray();
        for (const auto &v : upstream) {
            const auto o = v.toObject(); auto fixture = o.value(QStringLiteral("fixture")).toString(); fixture.replace(QStringLiteral(".yaml"), QStringLiteral(".json"));
            const auto f = conformance::readJson(QStringLiteral(A2UI_NODE_FIXTURES "/") + fixture).toObject();
            if (f.value(QStringLiteral("catalog")).toString().contains(QLatin1String("v0_"))) continue;
            const auto name = o.value(QStringLiteral("name")).toString();
            QTest::newRow(qPrintable(QStringLiteral("upstream/") + name)) << conformance::Case{QStringLiteral("core/node_resolution.yaml"), name, o} << QStringLiteral(A2UI_NODE_FIXTURES);
        }
        const auto ports = conformance::readJson(QStringLiteral(A2UI_PORTS "/ports.json")).toArray();
        QCOMPARE(ports.size(), 24);
        for (const auto &v : ports) {
            const auto o = v.toObject(); const auto name = o.value(QStringLiteral("upstream_case")).toString();
            QTest::newRow(qPrintable(QStringLiteral("port/") + name)) << conformance::Case{QStringLiteral("native-v1.0-port"), name, o} << QStringLiteral(A2UI_PORTS);
        }
    }
void ResolutionTest::scenarios() {
        QFETCH(conformance::Case, scenario); QFETCH(QString, fixtures);
        const auto result = conformance::runNodeCase(scenario, fixtures, QStringLiteral(A2UI_UPSTREAM));
        QVERIFY2(result.status == QLatin1String("passed"), qPrintable(result.reason));
    }
void ResolutionTest::staleCapabilitiesAndCleanupOrder() {
        auto s = surface(); s->dataModel().set(JsonPointer::parse(u"/name"), QStringLiteral("before"));
        update(*s, R"([{"id":"root","component":"Column","children":["field","button"]},{"id":"field","component":"TextField","label":"Name","value":{"@path":"/name"}},{"id":"button","component":"Button","child":"label","action":{"event":{"name":"save"}}},{"id":"label","component":"Text","text":"Save"}])");
        NodeResolver r(*s); auto *root = r.rootNode(); auto *field = root->children()->at(0); auto *button = root->children()->at(1);
        const auto binding = field->props().value(QStringLiteral("value")).value<WritableBinding>();
        const auto action = button->props().value(QStringLiteral("action")).value<NodeAction>();
        QStringList order;
        auto fieldDestroyed = field->onDestroyed([&] { order.append(QStringLiteral("field-destroyed")); });
        field->addCleanup([&] {
            QVERIFY(field->disposed()); QVERIFY_THROWS_EXCEPTION(A2uiStateError, binding.set(1));
            order.append(QStringLiteral("field-cleanup"));
        });
        root->addCleanup([&] { QVERIFY(field->disposed()); QCOMPARE(root->children()->rowCount(), 0); order.append(QStringLiteral("root-cleanup")); });
        auto rootDestroyed = root->onDestroyed([&] { order.append(QStringLiteral("root-destroyed")); });
        r.dispose(); r.dispose();
        QCOMPARE(order, QStringList({QStringLiteral("field-cleanup"), QStringLiteral("field-destroyed"), QStringLiteral("root-cleanup"), QStringLiteral("root-destroyed")}));
        QVERIFY(!action.invoke());
        QVERIFY_THROWS_EXCEPTION(A2uiStateError, binding.set(2));
        QCOMPARE(r.subscriptionStats().total(), 0);
        QCOMPARE(s->subscriptionStats().total(), 0);
        int late = 0; field->addCleanup([&] { ++late; }); QCOMPARE(late, 1);
    }
void ResolutionTest::reentrantWriteAndDeleteSurface() {
        auto s = surface(); s->dataModel().set(JsonPointer::parse(u"/x"), 0);
        update(*s, R"([{"id":"root","component":"Text","text":{"@path":"/x"}}])");
        NodeResolver r(*s); auto *n = r.rootNode(); int calls = 0, depth = 0;
        connect(n, &ComponentNode::propsChanged, this, [&] {
            QCOMPARE(++depth, 1); ++calls;
            if (calls == 1) s->dataModel().set(JsonPointer::parse(u"/x"), 2);
            else s.reset();
            --depth;
        });
        s->dataModel().set(JsonPointer::parse(u"/x"), 1);
        QCOMPARE(calls, 2); QVERIFY(n->disposed()); QVERIFY(!r.rootNode()); QCOMPARE(r.subscriptionStats().total(), 0);
    }
void ResolutionTest::resolverDestroyedInsideCallback() {
        auto s = surface(); update(*s, R"([{"id":"root","component":"Text","text":{"@path":"/x"}}])");
        auto r = std::make_unique<NodeResolver>(*s); auto *n = r->rootNode();
        QSignalSpy destroyed(n, &ComponentNode::disposedOnce);
        connect(n, &ComponentNode::propsChanged, this, [&] { r.reset(); });
        s->dataModel().set(JsonPointer::parse(u"/x"), QStringLiteral("new"));
        QVERIFY(!r); QCOMPARE(destroyed.count(), 1); QCOMPARE(s->subscriptionStats().total(), 0);
    }
void ResolutionTest::actionDeletesOwnSurfaceAndActivation() {
        auto s = surface(); HostFunctions host;
        // A local function may dispose its owner synchronously.
        auto api = basic()->api(); int invoked = 0;
        Catalog custom(api, {{QStringLiteral("openUrl"), [&](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
            if (!UserActivationScope::active()) return QJsonValue(false);
            ++invoked;
            s.reset();
            return QJsonValue();
        }}});
        s = surface(std::make_shared<Catalog>(custom));
        update(*s, R"([{"id":"root","component":"Button","child":"label","action":{"functionCall":{"@call":"openUrl","args":{"url":"https://example.test"}}}},{"id":"label","component":"Text","text":"go"}])");
        NodeResolver r(*s); auto *n = r.rootNode(); int errors = 0;
        auto sub = s->errors().subscribe([&](const A2uiErrorInfo &) { ++errors; });
        n->invokeAction(u"action"); QCOMPARE(invoked, 0); QCOMPARE(errors, 1); QVERIFY(!UserActivationScope::active());
        n->invokeAction(u"action", {}, ActivationIntent::UserGesture);
        QCOMPARE(invoked, 1); QVERIFY(!s); QVERIFY(n->disposed()); QCOMPARE(r.subscriptionStats().total(), 0); QVERIFY(!UserActivationScope::active());
    }
void ResolutionTest::modelsAndIndexedTemplateIdentity() {
        auto s = surface(); s->dataModel().set(JsonPointer::parse(u"/rows"), QJsonArray{QJsonObject{{QStringLiteral("id"), 9}, {QStringLiteral("name"), QStringLiteral("one")}}, QJsonObject{{QStringLiteral("id"), 8}, {QStringLiteral("name"), QStringLiteral("two")}}});
        update(*s, R"([{"id":"root","component":"Column","children":{"componentId":"item","path":"/rows"}},{"id":"item","component":"Text","text":{"@path":"name"}}])");
        NodeResolver r(*s); auto *m = r.rootNode()->children(); QAbstractItemModelTester tester(m, QAbstractItemModelTester::FailureReportingMode::Fatal);
        auto *a = m->at(0), *b = m->at(1); QPersistentModelIndex index(m->index(1));
        QSignalSpy resets(m, &QAbstractItemModel::modelReset), inserts(m, &QAbstractItemModel::rowsInserted), removes(m, &QAbstractItemModel::rowsRemoved);
        s->dataModel().set(JsonPointer::parse(u"/rows"), QJsonArray{QJsonObject{{QStringLiteral("id"), 8}, {QStringLiteral("name"), QStringLiteral("two")}}, QJsonObject{{QStringLiteral("id"), 9}, {QStringLiteral("name"), QStringLiteral("one")}}, QJsonObject{}});
        QCOMPARE(m->at(0), a); QCOMPARE(m->at(1), b); QCOMPARE(value(a, QStringLiteral("text")), QJsonValue(QStringLiteral("two"))); QCOMPARE(index.data(ChildListModel::NodeRole).value<ComponentNode *>(), b);
        QCOMPARE(inserts.count(), 1); QCOMPARE(resets.count(), 0);
        s->dataModel().set(JsonPointer::parse(u"/rows"), QJsonArray{}); QCOMPARE(removes.count(), 3); QVERIFY(a->disposed()); QVERIFY(b->disposed()); QCOMPARE(resets.count(), 0);
    }
void ResolutionTest::explicitMovesAndDuplicateReferences() {
        auto s = surface(); update(*s, R"([{"id":"root","component":"Column","children":["a","a","b"]},{"id":"a","component":"Text","text":"A"},{"id":"b","component":"Text","text":"B"}])");
        NodeResolver r(*s); auto *m = r.rootNode()->children(); QAbstractItemModelTester tester(m, QAbstractItemModelTester::FailureReportingMode::Fatal);
        auto *a0 = m->at(0), *a1 = m->at(1), *b = m->at(2); QVERIFY(a0 != a1); QVERIFY(a0->instanceId() != a1->instanceId());
        QPersistentModelIndex aIndex(m->index(0)); QSignalSpy moves(m, &QAbstractItemModel::rowsMoved), resets(m, &QAbstractItemModel::modelReset);
        update(*s, R"([{"id":"root","component":"Column","children":["b","a","a"]}])");
        QCOMPARE(m->at(0), b); QCOMPARE(m->at(1), a0); QCOMPARE(m->at(2), a1); QCOMPARE(aIndex.row(), 1); QCOMPARE(moves.count(), 1); QCOMPARE(resets.count(), 0);
    }
void ResolutionTest::metadataIndependentAndSharedMountLedger() {
        auto s = surface(); update(*s, R"([{"id":"root","component":"Text","text":{"@path":"/name"}}])");
        NodeResolver a(*s), b(*s); auto *n = a.rootNode();
        QSignalSpy props(n, &ComponentNode::propsChanged), metadata(n, &ComponentNode::metadataChanged);
        QObject bridge;
        auto propsLease = n->trackConnection(connect(n, &ComponentNode::propsChanged, &bridge, [] {}));
        auto metadataLease = n->trackConnection(connect(n, &ComponentNode::metadataChanged, &bridge, [] {}), NodeConnectionKind::Metadata);
        s->componentsModel().setMetadata(QStringLiteral("root"), parse(R"({"extensions":{"org_example_flag":true}})").toVariant());
        QCOMPARE(props.count(), 0); QCOMPARE(metadata.count(), 1);
        QCOMPARE(a.subscriptionStats().nodeProps, 2); // evaluator callback plus the registered adapter lease
        QCOMPARE(s->subscriptionStats().total(), a.subscriptionStats().total() + b.subscriptionStats().total()); QCOMPARE(a.subscriptionStats().nodeMetadata, 1);
        a.dispose(); QCOMPARE(a.subscriptionStats().total(), 0); QVERIFY(b.subscriptionStats().total() > 0);
        QSignalSpy other(b.rootNode(), &ComponentNode::propsChanged); s->dataModel().set(JsonPointer::parse(u"/name"), QStringLiteral("still live")); QCOMPARE(other.count(), 1);
        b.dispose(); QCOMPARE(s->subscriptionStats().total(), 0);
    }
static void templateTree(SurfaceModel &s, QJsonValue text) {
    update(s, QJsonArray{
        QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Column")},
                    {QStringLiteral("children"), QJsonObject{{QStringLiteral("componentId"), QStringLiteral("item")}, {QStringLiteral("path"), QStringLiteral("/rows")}}}},
        QJsonObject{{QStringLiteral("id"), QStringLiteral("item")}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), text}}
    });
}
static QJsonArray rowCount(int count) {
    QJsonArray rows;
    for (int i = 0; i < count; ++i) rows.append(i);
    return rows;
}
void ResolutionTest::mountLimitRecovery() {
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(2));
    templateTree(*s, QStringLiteral("hi"));
    NodeResolver r(*s);
    auto *root = r.rootNode();
    auto *first = root->children()->at(0);
    int errors = 0;
    auto lease = s->errors().subscribe([&](const A2uiErrorInfo &) { ++errors; });
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(25000));
    QCOMPARE(root->children()->rowCount(), 2);
    QCOMPARE(root->children()->at(0), first);
    QCOMPARE(errors, 1);
    QCOMPARE(r.diagnostics().mountedNodeCount, 3);
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(3));
    QCOMPARE(root->children()->rowCount(), 3);
    QCOMPARE(errors, 1);
}
void ResolutionTest::initialMountLimitRecovery() {
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(25000));
    templateTree(*s, QStringLiteral("hi"));
    int errors = 0;
    auto lease = s->errors().subscribe([&](const A2uiErrorInfo &) { ++errors; });
    NodeResolver r(*s);
    QVERIFY(!r.rootNode());
    QCOMPARE(r.diagnostics().mountedNodeCount, 0);
    QCOMPARE(errors, 1);
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(3));
    QVERIFY(r.rootNode());
    QCOMPARE(r.rootNode()->children()->rowCount(), 3);
    QCOMPARE(errors, 1);
}
void ResolutionTest::aggregateFormattedText() {
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(1000));
    s->dataModel().set(JsonPointer::parse(u"/source"), QString(10000, QLatin1Char('x')));
    templateTree(*s, QJsonObject{{QStringLiteral("@call"), QStringLiteral("formatString")},
        {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), QStringLiteral("${/source}")}}}});
    int errors = 0;
    auto lease = s->errors().subscribe([&](const A2uiErrorInfo &e) {
        QCOMPARE(e.code, QStringLiteral("EXPRESSION_ERROR"));
        ++errors;
    });
    NodeResolver r(*s);
    int failed = 0;
    for (int i = 0; i < 1000; ++i)
        failed += value(r.rootNode()->children()->at(i), QStringLiteral("text")).isNull();
    QVERIFY(failed > 0);
    QCOMPARE(errors, 1);
    QCOMPARE(s->diagnostics().evaluatedTextBytes, qsizetype((1000 - failed) * 20000));
    QVERIFY(s->diagnostics().peakEvaluatedTextBytes <= 16 * 1024 * 1024);
    s->dataModel().set(JsonPointer::parse(u"/source"), QStringLiteral("small"));
    QCOMPARE(s->diagnostics().evaluatedTextBytes, 10000);
    QCOMPARE(errors, 1);
    r.dispose();
    QCOMPARE(s->diagnostics().evaluatedTextBytes, 0);
}
void ResolutionTest::releaseBenchmarks() {
        auto s = surface(); QJsonArray rows;
        for (int i = 0; i < 1000; ++i) rows.append(QJsonObject{{QStringLiteral("name"), QString::number(i)}});
        s->dataModel().set(JsonPointer::parse(u"/rows"), rows);
        update(*s, R"([{"id":"root","component":"Column","children":{"componentId":"item","path":"/rows"}},{"id":"item","component":"Text","text":{"@path":"name"}}])");
        QElapsedTimer timer; timer.start(); NodeResolver r(*s); double build = timer.nsecsElapsed() / 1e6; const auto buildEmissions = r.diagnostics().propsEmissionCount; QCOMPARE(buildEmissions, 0);
        auto *root = r.rootNode(); auto *m = root->children();
        int emissions = 0; QObject context;
        auto watch = [&] { connect(root, &ComponentNode::propsChanged, &context, [&] { ++emissions; }); for (int i = 0; i < m->rowCount(); ++i) connect(m->at(i), &ComponentNode::propsChanged, &context, [&] { ++emissions; }); };
        watch(); QSignalSpy inserts(m, &QAbstractItemModel::rowsInserted), removes(m, &QAbstractItemModel::rowsRemoved);
        timer.restart(); s->dataModel().set(JsonPointer::parse(u"/rows/500/name"), QStringLiteral("changed")); double leaf = timer.nsecsElapsed()/1e6; QCOMPARE(emissions, 1); QCOMPARE(r.diagnostics().lastResolvedNodeCount, 1); const int leafEmits = emissions;
        emissions = 0; rows = s->dataModel().get(JsonPointer::parse(u"/rows")).toArray(); rows.insert(0, QJsonObject{{QStringLiteral("name"), QStringLiteral("inserted")}});
        timer.restart(); s->dataModel().set(JsonPointer::parse(u"/rows"), rows); double insert = timer.nsecsElapsed()/1e6; const int insertEmits = emissions; QCOMPARE(inserts.count(), 1);
        emissions = 0; rows.removeAt(0); timer.restart(); s->dataModel().set(JsonPointer::parse(u"/rows"), rows); double remove = timer.nsecsElapsed()/1e6; const int deleteEmits = emissions; QCOMPARE(removes.count(), 1); const int insertRows = inserts.count(), deleteRows = removes.count();
        QJsonArray definitions, ids;
        for (int i = 0; i < 500; ++i) { const QString id = QStringLiteral("c%1").arg(i); ids.append(id); definitions.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), id}}); }
        definitions.prepend(QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Column")}, {QStringLiteral("children"), ids}});
        update(*s, definitions); emissions = 0; QSignalSpy moves(m, &QAbstractItemModel::rowsMoved); QJsonArray reverse; for (qsizetype i = ids.size(); i > 0; --i) reverse.append(ids[i - 1]); ids = reverse;
        timer.restart(); update(*s, QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("root")}, {QStringLiteral("component"), QStringLiteral("Column")}, {QStringLiteral("children"), ids}}}); double reorder = timer.nsecsElapsed()/1e6;
        qInfo().noquote() << QStringLiteral("BENCH template_build_1000=%1ms emissions=%13; leaf=%2ms emissions=%3; insert0=%4ms emissions=%5 rowsInserted=%6; delete0=%7ms emissions=%8 rowsRemoved=%9; explicit_reverse_500=%10ms emissions=%11 rowsMoved=%12")
            .arg(build,0,'f',3).arg(leaf,0,'f',3).arg(leafEmits).arg(insert,0,'f',3).arg(insertEmits).arg(insertRows).arg(remove,0,'f',3).arg(deleteEmits).arg(deleteRows).arg(reorder,0,'f',3).arg(emissions).arg(moves.count()).arg(buildEmissions);
        QCOMPARE(emissions, 1); QCOMPARE(moves.count(), 499);
    }
void ResolutionTest::engineWrappersAndDeferredDeletion() {
    auto s = surface(); update(*s, R"([{"id":"root","component":"Text","text":{"@path":"/x"}}])");
    NodeResolver r(*s); QPointer<ComponentNode> node = r.rootNode();
    {
        QQmlEngine engine;
        auto wrapper = engine.newQObject(node);
        QVERIFY(node->parent());
        auto *facade = new QObject;
        facade->setProperty("node", QVariant::fromValue(node.data()));
        int changes = 0;
        connect(node, &ComponentNode::propsChanged, facade, [&] { ++changes; });
        auto exposed = engine.newQObject(facade);
        QQmlEngine::setObjectOwnership(facade, QQmlEngine::JavaScriptOwnership);
        s->dataModel().set(JsonPointer::parse(u"/x"), QStringLiteral("live")); QCOMPARE(changes, 1);
        Q_UNUSED(wrapper); Q_UNUSED(exposed);
    }
    QVERIFY(node); QVERIFY(!node->disposed());
    s->dataModel().set(JsonPointer::parse(u"/x"), QStringLiteral("after engine"));
    r.dispose(); QVERIFY(node->disposed()); QCOMPARE(r.subscriptionStats().total(), 0);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); QVERIFY(!node);
}
void ResolutionTest::teardownInsideModelNotification() {
    auto s = surface(); update(*s, R"([{"id":"root","component":"Column","children":["a"]},{"id":"a","component":"Text","text":"A"},{"id":"b","component":"Text","text":"B"}])");
    auto r = std::make_unique<NodeResolver>(*s); auto *model = r->rootNode()->children();
    QAbstractItemModelTester tester(model, QAbstractItemModelTester::FailureReportingMode::Fatal);
    connect(model, &QAbstractItemModel::rowsAboutToBeInserted, this, [&] { s.reset(); r.reset(); });
    update(*s, R"([{"id":"root","component":"Column","children":["a","b"]}])");
    QVERIFY(!s); QVERIFY(!r); QCOMPARE(model->rowCount(), 0);
}
void ResolutionTest::checksSeverityAndInvocationTime() {
    auto s = surface(); s->dataModel().set(JsonPointer::parse(u"/valid"), QJsonObject{{QStringLiteral("valid"), false}, {QStringLiteral("code"), QStringLiteral("WARN")}, {QStringLiteral("message"), QStringLiteral("function message")}, {QStringLiteral("severity"), QStringLiteral("warning")}, {QStringLiteral("extra"), 7}});
    update(*s, R"([{"id":"root","component":"Button","child":"label","action":{"event":{"name":"go"}},"@checks":[{"condition":{"@path":"/valid"},"message":"rule message"}]},{"id":"label","component":"Text","text":"Go"}])");
    NodeResolver r(*s); auto *n = r.rootNode(); auto props = n->props(); QCOMPARE(props.value(QStringLiteral("isValid")), QVariant(true));
    const auto result = props.value(QStringLiteral("validationResults")).toList().first().toMap();
    QCOMPARE(result.value(QStringLiteral("message")), QVariant(QStringLiteral("function message"))); QCOMPARE(result.value(QStringLiteral("extra")), QVariant(7));
    int events = 0; auto event = s->actions().subscribe([&](const QJsonObject &) { ++events; });
    n->invokeAction(u"action"); QCOMPARE(events, 1);
    s->dataModel().set(JsonPointer::parse(u"/valid"), false); QCOMPARE(n->props().value(QStringLiteral("isValid")), QVariant(false));
    n->invokeAction(u"action"); QCOMPARE(events, 1);
    // Invoke before reactive publication in a transaction: checks use the
    // committed data at invocation, rather than capturing old normalized props.
    { auto transaction = s->dataModel().batch(); s->dataModel().set(JsonPointer::parse(u"/valid"), true); n->invokeAction(u"action"); }
    QCOMPARE(events, 2);
}
void ResolutionTest::nestedSchemaSlotsAndCapabilities() {
    const auto doc = parse(R"({"$id":"https://example.test/m3","catalogId":"m3","protocolVersion":"1.0","components":{"Probe":{"type":"object","properties":{"slots":{"type":"array","items":{"$ref":"common_types.json#/$defs/ComponentId"}},"settings":{"type":"object","properties":{"value":{"$ref":"common_types.json#/$defs/DynamicString"},"action":{"$ref":"common_types.json#/$defs/Action"}}},"checks":{"type":"string"},"metadata":{"type":"string"}},"required":[]},"Text":{"type":"object","properties":{"text":{"$ref":"common_types.json#/$defs/DynamicString"}}}}})").toObject();
    auto catalog = std::make_shared<Catalog>(CatalogApi::fromJson(doc)); auto s = surface(catalog);
    s->dataModel().set(JsonPointer::parse(u"/name"), QStringLiteral("old"));
    update(*s, R"([{"id":"root","component":"Probe","slots":["leaf"],"settings":{"value":{"@path":"/name"},"action":{"event":{"name":"nested"}}},"checks":"ordinary","metadata":"literal","@metadata":{"extensions":{"org_example_flag":true}}},{"id":"leaf","component":"Text","text":"leaf"}])");
    NodeResolver r(*s); auto *n = r.rootNode(); QCOMPARE(n->children()->rowCount(), 0);
    QVERIFY(n->childList(u"slots")); QCOMPARE(n->childList(u"slots")->rowCount(), 1); QVERIFY(!n->props().contains(QStringLiteral("isValid")));
    const auto children = n->props().value(QStringLiteral("slots")).toList(); QCOMPARE(children.size(), 1); QVERIFY(children.first().value<ComponentNode *>());
    QCOMPARE(n->props().value(QStringLiteral("metadata")), QVariant(QStringLiteral("literal"))); QVERIFY(n->metadata().isValid());
    auto old = n->props().value(QStringLiteral("settings")).toMap().value(QStringLiteral("value")).value<WritableBinding>();
    n->write(u"/settings/value", QStringLiteral("new")); QCOMPARE(s->dataModel().get(JsonPointer::parse(u"/name")), QJsonValue(QStringLiteral("new"))); QCOMPARE(old.value, QJsonValue(QStringLiteral("old")));
    int events = 0; auto sub = s->actions().subscribe([&](const QJsonObject &) { ++events; }); n->invokeAction(u"/settings/action"); QCOMPARE(events, 1);
    update(*s, R"([{"id":"root","component":"Probe","settings":{"value":"literal"}}])");
    QVERIFY_THROWS_EXCEPTION(A2uiStateError, old.set(QStringLiteral("stale")));
}
void ResolutionTest::placeholderReplacementModelAndRootRemoval() {
    auto s = surface(); update(*s, R"([{"id":"root","component":"Column","children":["pending","pending"]}])");
    NodeResolver r(*s); auto *m = r.rootNode()->children(); QAbstractItemModelTester tester(m, QAbstractItemModelTester::FailureReportingMode::Fatal);
    auto *a = m->at(0), *b = m->at(1); const auto identity = a->instanceId();
    QSignalSpy changes(m, &QAbstractItemModel::dataChanged), inserts(m, &QAbstractItemModel::rowsInserted), removals(m, &QAbstractItemModel::rowsRemoved);
    update(*s, R"([{"id":"pending","component":"Text","text":"ready"}])");
    QVERIFY(m->at(0) != a); QVERIFY(m->at(1) != b); QCOMPARE(m->at(0)->instanceId(), identity); QCOMPARE(changes.count(), 2); QCOMPARE(inserts.count(), 0); QCOMPARE(removals.count(), 0); QVERIFY(a->disposed()); QVERIFY(b->disposed());
    QSignalSpy rootChanged(&r, &NodeResolver::rootNodeChanged);
    s->componentsModel().removeComponent(u"root"); QVERIFY(!r.rootNode()); QCOMPARE(rootChanged.count(), 1); QCOMPARE(m->rowCount(), 0);
}
void ResolutionTest::placeholderGenerationsAndMetadata() {
    auto s = surface(); QJsonArray errors;
    auto sub = s->errors().subscribe([&](const A2uiErrorInfo &e) { a2ui::validateOutbound(a2ui::serializeError(e)); errors.append(e.code); });
    update(*s, R"([{"id":"root","component":"Column","children":["unknown","unknown"]},{"id":"unknown","component":"Unknown","value":{"@call":"mustNotRun"},"@metadata":{"extensions":{"org_example_flag":true}}}])");
    NodeResolver r(*s); QCOMPARE(errors.size(), 1);
    auto *a = r.rootNode()->children()->at(0); auto *b = r.rootNode()->children()->at(1);
    QVERIFY(a != b); QVERIFY(a->props().isEmpty()); QVERIFY(!a->impl().isValid()); QVERIFY(a->metadata().isValid());
    QSignalSpy metadata(a, &ComponentNode::metadataChanged), props(a, &ComponentNode::propsChanged);
    s->componentsModel().setMetadata(QStringLiteral("unknown"), parse(R"({"extensions":{"org_example_flag":false}})").toVariant());
    QCOMPARE(metadata.count(), 1); QCOMPARE(props.count(), 0); QCOMPARE(errors.size(), 1);
    update(*s, R"([{"id":"unknown","component":"Unknown","value":"new generation"}])"); QCOMPARE(errors.size(), 2);
    s->dataModel().set(JsonPointer::parse(u"/unrelated"), true); QCOMPARE(errors.size(), 2);
}
void ResolutionTest::repeatedDefinitionAtDifferentScopes() {
    auto s = surface(); s->dataModel().set({}, parse(R"({"next":[{}]})"));
    update(*s, R"([{"id":"root","component":"Card","child":"row"},{"id":"row","component":"Column","children":{"componentId":"root","path":"next"}}])");
    NodeResolver r(*s); auto *row = r.rootNode()->props().value(QStringLiteral("child")).value<ComponentNode *>();
    auto *nested = row->children()->at(0); QVERIFY(nested); QCOMPARE(nested->state(), ComponentNode::Resolved); QCOMPARE(nested->dataPath(), QStringLiteral("/next/0"));
    QVERIFY(nested->id() != r.rootNode()->id());
    auto *nestedRow = nested->props().value(QStringLiteral("child")).value<ComponentNode *>(); QCOMPARE(nestedRow->children()->rowCount(), 0);
}
void ResolutionTest::functionStreamAndMetadataFanout() {
    auto stream = std::make_shared<StateSource<QJsonValue>>(QStringLiteral("first"));
    int calls = 0;
    auto catalog = std::make_shared<Catalog>(basic()->api(), QMap<QString, FunctionImplementation>{{QStringLiteral("formatString"), [&, stream](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult { ++calls; return stream; }}});
    auto s = surface(catalog); s->dataModel().set(JsonPointer::parse(u"/rows"), QJsonArray{1,2});
    update(*s, R"([{"id":"root","component":"Column","children":{"componentId":"item","path":"/rows"}},{"id":"item","component":"Text","text":{"@call":"formatString","args":{"value":"ignored"}}}])");
    NodeResolver r(*s); auto *a = r.rootNode()->children()->at(0); auto *b = r.rootNode()->children()->at(1);
    QCOMPARE(calls, 2); QSignalSpy pa(a, &ComponentNode::propsChanged), pb(b, &ComponentNode::propsChanged), ma(a, &ComponentNode::metadataChanged), mb(b, &ComponentNode::metadataChanged), parent(r.rootNode(), &ComponentNode::propsChanged);
    const auto saved = a->props().value(QStringLiteral("text")).value<ResolvedBinding>();
    stream->set(QStringLiteral("second")); QCOMPARE(value(a, QStringLiteral("text")), QJsonValue(QStringLiteral("second"))); QCOMPARE(saved.value, QJsonValue(QStringLiteral("first"))); QCOMPARE(pa.count(), 1); QCOMPARE(pb.count(), 1); QCOMPARE(parent.count(), 0);
    s->componentsModel().setMetadata(QStringLiteral("item"), parse(R"({"extensions":{"org_example_flag":true}})").toVariant());
    QCOMPARE(ma.count(), 1); QCOMPARE(mb.count(), 1); QCOMPARE(pa.count(), 1); QCOMPARE(pb.count(), 1); QCOMPARE(parent.count(), 0);
    QVERIFY(r.subscriptionStats().functions > 0); r.dispose(); QCOMPARE(stream->subscriberCount(), 0); QCOMPARE(r.subscriptionStats().total(), 0);
    stream->set(QStringLiteral("late")); QCOMPARE(pa.count(), 1); QCOMPARE(pb.count(), 1);
}
void ResolutionTest::childPublishesBeforeTemplateParent() {
    auto s = surface(); s->dataModel().set(JsonPointer::parse(u"/rows"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("old")}}});
    update(*s, R"([{"id":"root","component":"Column","children":{"componentId":"item","path":"/rows"}},{"id":"item","component":"Text","text":{"@path":"name"}}])");
    NodeResolver r(*s); auto *root = r.rootNode(); auto *child = root->children()->at(0); QStringList order;
    connect(root, &ComponentNode::propsChanged, this, [&] { order.append(QStringLiteral("parent")); QCOMPARE(value(child, QStringLiteral("text")), QJsonValue(QStringLiteral("new"))); });
    connect(child, &ComponentNode::propsChanged, this, [&] { order.append(QStringLiteral("child")); });
    s->dataModel().set(JsonPointer::parse(u"/rows"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("new")}}, QJsonObject{{QStringLiteral("name"), QStringLiteral("added")}}});
    QCOMPARE(order, QStringList({QStringLiteral("child"), QStringLiteral("parent")}));
}
void ResolutionTest::registeredBridgesReleaseAfterDisposalNotification() {
    auto s = surface(); update(*s, R"([{"id":"root","component":"Text","text":"x"}])");
    NodeResolver r(*s); auto *node = r.rootNode(); int rootSignals = 0, disposedSignals = 0;
    QObject bridge;
    auto rootLease = r.trackConnection(connect(&r, &NodeResolver::rootNodeChanged, &bridge, [&] { ++rootSignals; }));
    auto nodeLease = node->trackConnection(connect(node, &ComponentNode::disposedOnce, &bridge, [&] { ++disposedSignals; }), NodeConnectionKind::QuickBridge);
    QCOMPARE(r.subscriptionStats().quickBridges, 2);
    r.dispose(); QCOMPARE(rootSignals, 1); QCOMPARE(disposedSignals, 1); QVERIFY(!rootLease.active()); QVERIFY(!nodeLease.active()); QCOMPARE(r.subscriptionStats().total(), 0); QCOMPARE(s->subscriptionStats().total(), 0);
}
void ResolutionTest::orderedCheckResultsAndMalformedFields() {
    auto s = surface(); s->dataModel().set({}, parse(R"({"a":{"valid":false,"severity":"warning","message":"warn","code":"W"},"b":{"valid":false,"severity":"info","message":"info"},"c":false})"));
    update(*s, R"([{"id":"root","component":"TextField","label":"x","value":"x","@checks":[{"condition":{"@path":"/a"}},{"condition":{"@path":"/b"}},{"condition":{"@path":"/c"},"message":"required"}]}])");
    NodeResolver r(*s); auto *n = r.rootNode(); auto props = n->props();
    QCOMPARE(props.value(QStringLiteral("isValid")), QVariant(false));
    QCOMPARE(props.value(QStringLiteral("validationErrors")).toList(), QVariantList{QStringLiteral("required")});
    auto results = props.value(QStringLiteral("validationResults")).toList(); QCOMPARE(results.size(), 3);
    QCOMPARE(results[0].toMap().value(QStringLiteral("code")), QVariant(QStringLiteral("W")));
    QCOMPARE(results[1].toMap().value(QStringLiteral("severity")), QVariant(QStringLiteral("info")));
    QCOMPARE(results[2].toMap().value(QStringLiteral("severity")), QVariant(QStringLiteral("error")));
    s->dataModel().set(JsonPointer::parse(u"/c"), true); QCOMPARE(n->props().value(QStringLiteral("isValid")), QVariant(true));
    int errors = 0; auto sub = s->errors().subscribe([&](const A2uiErrorInfo &e) { QCOMPARE(e.code, QStringLiteral("EXPRESSION_ERROR")); ++errors; });
    s->dataModel().set(JsonPointer::parse(u"/a"), parse(R"({"valid":false,"code":false})")); QCOMPARE(errors, 1); QCOMPARE(n->props().value(QStringLiteral("isValid")), QVariant(false));
    results = n->props().value(QStringLiteral("validationResults")).toList(); QCOMPARE(results[0].toMap().value(QStringLiteral("severity")), QVariant(QStringLiteral("error")));
}
void ResolutionTest::multipleSchemaCheckListsAggregate() {
    auto doc = parse(R"({"$id":"https://example.test/checks","catalogId":"check-lists","protocolVersion":"1.0","components":{"Probe":{"type":"object","properties":{"groups":{"type":"array","items":{"type":"object","properties":{"rules":{"type":"array","items":{"$ref":"common_types.json#/$defs/CheckRule"}}}}}}}}})").toObject();
    auto s = surface(std::make_shared<Catalog>(CatalogApi::fromJson(doc)));
    update(*s, R"([{"id":"root","component":"Probe","groups":[{"rules":[{"condition":false,"message":"first failure"}]},{"rules":[{"condition":true,"message":"passes"}]}]}])");
    NodeResolver r(*s); QCOMPARE(r.rootNode()->props().value(QStringLiteral("isValid")), QVariant(false));
    QCOMPARE(r.rootNode()->props().value(QStringLiteral("validationErrors")).toList(), QVariantList{QStringLiteral("first failure")});
    QCOMPARE(r.rootNode()->props().value(QStringLiteral("groups")).toList().size(), 2);
}
void ResolutionTest::aggregateGeneratedText_data()
{
    QTest::addColumn<bool>("dateFunction");
    QTest::newRow("object-to-string") << false;
    QTest::newRow("formatDate-result") << true;
}
void ResolutionTest::aggregateGeneratedText()
{
    QFETCH(bool, dateFunction);
    auto s = surface();
    const int count = dateFunction ? 10000 : 2000;
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(count));
    QJsonValue expression;
    if (dateFunction) {
        s->dataModel().set(JsonPointer::parse(u"/format"), QLatin1Char('\'') + QString(9000, QLatin1Char('x')) + QLatin1Char('\''));
        expression = QJsonObject{{QStringLiteral("@call"), QStringLiteral("formatDate")},
            {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), QStringLiteral("2024-01-02T03:04:05Z")},
                {QStringLiteral("format"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/format")}}}}}};
    } else {
        s->dataModel().set(JsonPointer::parse(u"/o"), QJsonObject{{QStringLiteral("value"), QString(50000, QLatin1Char('x'))}});
        expression = QJsonObject{{QStringLiteral("@path"), QStringLiteral("/o")}};
    }
    templateTree(*s, expression);
    int errors = 0;
    auto error = s->errors().subscribe([&](const A2uiErrorInfo &info) {
        QCOMPARE(info.code, QStringLiteral("EXPRESSION_ERROR"));
        ++errors;
    });
    NodeResolver resolver(*s);
    QVERIFY(resolver.rootNode());
    auto *list = resolver.rootNode()->children();
    QCOMPARE(list->rowCount(), count);
    qsizetype expected = 0;
    int failed = 0;
    for (int i = 0; i < count; ++i) {
        const auto text = value(list->at(i), QStringLiteral("text"));
        if (text.isNull()) ++failed;
        else expected += text.toString().size() * 2;
    }
    QVERIFY(failed > 0);
    QCOMPARE(errors, 1);
    QCOMPARE(s->diagnostics().evaluatedTextBytes, expected);
    QVERIFY(s->diagnostics().peakEvaluatedTextBytes <= limits::SurfaceTextBytes);
    if (dateFunction) s->dataModel().set(JsonPointer::parse(u"/format"), QStringLiteral("'ok'"));
    else s->dataModel().set(JsonPointer::parse(u"/o"), QJsonObject{{QStringLiteral("value"), QStringLiteral("ok")}});
    expected = 0;
    for (int i = 0; i < count; ++i) {
        const auto text = value(list->at(i), QStringLiteral("text"));
        QVERIFY(text.isString());
        expected += text.toString().size() * 2;
    }
    QCOMPARE(errors, 1);
    QCOMPARE(s->diagnostics().evaluatedTextBytes, expected);
    resolver.dispose();
    QCOMPARE(s->diagnostics().evaluatedTextBytes, 0);
}
void ResolutionTest::borrowedTextIsFree()
{
    const auto catalog = basic();
    SurfaceModel s(QStringLiteral("s"), {{catalog->api().id(), catalog}}, catalog->api().id(), false, {},
                   limits::SurfaceDataBytes, 4096);
    s.dataModel().set(JsonPointer::parse(u"/rows"), rowCount(1000));
    s.dataModel().set(JsonPointer::parse(u"/shared"), QString(10000, QLatin1Char('x')));
    templateTree(s, QJsonObject{{QStringLiteral("@path"), QStringLiteral("/shared")}});
    NodeResolver resolver(s);
    QCOMPARE(resolver.rootNode()->children()->rowCount(), 1000);
    for (int i = 0; i < 1000; ++i)
        QCOMPARE(value(resolver.rootNode()->children()->at(i), QStringLiteral("text")).toString().size(), 10000);
    QCOMPARE(s.diagnostics().evaluatedTextBytes, 0);
    QCOMPARE(s.diagnostics().peakEvaluatedTextBytes, 0);
}
void ResolutionTest::deepPartialMountRollback()
{
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/name"), QStringLiteral("old"));
    const auto original = QJsonDocument::fromJson(R"([
        {"id":"root","component":"Column","children":["field","change","branch","button"]},
        {"id":"field","component":"TextField","label":"Name","value":{"@path":"/name"}},
        {"id":"change","component":"Text","text":"before"},
        {"id":"branch","component":"Card","child":"leaf"},
        {"id":"leaf","component":"Text","text":"leaf"},
        {"id":"button","component":"Button","child":"buttonLabel","action":{"event":{"name":"save"}}},
        {"id":"buttonLabel","component":"Text","text":"Save"}
    ])").array();
    update(*s, original);
    NodeResolver resolver(*s);
    auto *root = resolver.rootNode();
    auto *list = root->children();
    QAbstractItemModelTester tester(list, QAbstractItemModelTester::FailureReportingMode::Fatal);
    auto *field = list->at(0);
    auto *change = list->at(1);
    auto *branch = list->at(2);
    auto *button = list->at(3);
    const auto beforeRoot = root->props(), beforeField = field->props(), beforeBranch = branch->props();
    const auto binding = beforeField.value(QStringLiteral("value")).value<WritableBinding>();
    const auto action = button->props().value(QStringLiteral("action")).value<NodeAction>();
    auto *leaf = beforeBranch.value(QStringLiteral("child")).value<ComponentNode *>();
    const auto count = resolver.diagnostics().mountedNodeCount;
    const auto subscriptions = resolver.subscriptionStats().total();
    const auto surfaceSubscriptions = s->subscriptionStats().total();
    QSignalSpy props(root, &ComponentNode::propsChanged), fieldProps(field, &ComponentNode::propsChanged);
    QSignalSpy inserts(list, &QAbstractItemModel::rowsInserted), removals(list, &QAbstractItemModel::rowsRemoved);
    QSignalSpy resets(list, &QAbstractItemModel::modelReset);
    int errors = 0, actions = 0;
    auto error = s->errors().subscribe([&](const A2uiErrorInfo &info) { QCOMPARE(info.code, QStringLiteral("EXECUTION_ERROR")); ++errors; });
    auto events = s->actions().subscribe([&](const QJsonObject &) { ++actions; });
    QJsonArray bad = QJsonDocument::fromJson(R"([
        {"id":"field","component":"TextField","label":"Changed","value":{"@path":"/other"}},
        {"id":"change","component":"TextField","label":"Replacement","value":{"@path":"/other"}},
        {"id":"branch","component":"Card","child":"deep0"}
    ])").array();
    for (int i = 0; i < 55; ++i)
        bad.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("deep%1").arg(i)},
            {QStringLiteral("component"), QStringLiteral("Card")},
            {QStringLiteral("child"), QStringLiteral("deep%1").arg(i + 1)}});
    update(*s, bad);
    QCOMPARE(errors, 1);
    QCOMPARE(root->props(), beforeRoot);
    QCOMPARE(field->props(), beforeField);
    QCOMPARE(branch->props(), beforeBranch);
    QCOMPARE(list->at(0), field);
    QCOMPARE(list->at(1), change);
    QCOMPARE(branch->props().value(QStringLiteral("child")).value<ComponentNode *>(), leaf);
    QVERIFY(!change->disposed());
    QVERIFY(!leaf->disposed());
    QCOMPARE(resolver.diagnostics().mountedNodeCount, count);
    // Exactly one extra lease belongs to recovery, none to partial mounts.
    QCOMPARE(resolver.subscriptionStats().total(), subscriptions + 1);
    QCOMPARE(s->subscriptionStats().total(), surfaceSubscriptions + 1);
    QCOMPARE(props.count(), 0);
    QCOMPARE(fieldProps.count(), 0);
    QCOMPARE(inserts.count(), 0);
    QCOMPARE(removals.count(), 0);
    QCOMPARE(resets.count(), 0);
    action.invoke();
    QCOMPARE(actions, 1);
    binding.set(QStringLiteral("survives"));
    QCOMPARE(s->dataModel().get(JsonPointer::parse(u"/name")), QJsonValue(QStringLiteral("survives")));
    QCOMPARE(errors, 2);
    update(*s, original);
    QCOMPARE(errors, 2);
    QCOMPARE(resolver.rootNode(), root);
    QCOMPARE(list->at(0), field);
    QCOMPARE(list->at(1), change);
    QCOMPARE(branch->props().value(QStringLiteral("child")).value<ComponentNode *>(), leaf);
    QCOMPARE(value(field, QStringLiteral("value")), QJsonValue(QStringLiteral("survives")));
    QCOMPARE(resolver.diagnostics().mountedNodeCount, count);
    QCOMPARE(resolver.subscriptionStats().total(), subscriptions);
    QCOMPARE(s->subscriptionStats().total(), surfaceSubscriptions);
    binding.set(QStringLiteral("still writable"));
    QCOMPARE(value(field, QStringLiteral("value")), QJsonValue(QStringLiteral("still writable")));
}
void ResolutionTest::rolledBackRetiredNodeRefreshes()
{
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/name"), QStringLiteral("before"));
    const auto original = QJsonDocument::fromJson(R"([
        {"id":"root","component":"Column","children":["branch","holder"]},
        {"id":"branch","component":"Card","child":"target"},
        {"id":"target","component":"Text","text":{"@path":"/name"}},
        {"id":"replacement","component":"Text","text":"replacement"},
        {"id":"holder","component":"Card","child":"breaker"},
        {"id":"breaker","component":"Card","child":"safe"},
        {"id":"safe","component":"Text","text":"safe"}
    ])").array();
    update(*s, original);
    NodeResolver resolver(*s);
    auto *branch = resolver.rootNode()->children()->at(0);
    auto *target = branch->props().value(QStringLiteral("child")).value<ComponentNode *>();
    QVERIFY(target);
    QSignalSpy changed(target, &ComponentNode::propsChanged);
    int errors = 0;
    auto error = s->errors().subscribe([&](const A2uiErrorInfo &info) {
        QCOMPARE(info.code, QStringLiteral("EXECUTION_ERROR"));
        ++errors;
    });
    auto bad = QJsonDocument::fromJson(R"([
        {"id":"branch","component":"Card","child":"replacement"},
        {"id":"breaker","component":"Card","child":"deep0"}
    ])").array();
    for (int i = 0; i < 55; ++i)
        bad.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("deep%1").arg(i)},
            {QStringLiteral("component"), QStringLiteral("Card")},
            {QStringLiteral("child"), QStringLiteral("deep%1").arg(i + 1)}});
    // branch refreshes at depth 1, retires target, then breaker fails at depth
    // 2. Rollback must restore target's eligibility as well as its identity.
    update(*s, bad);
    QCOMPARE(errors, 1);
    QCOMPARE(branch->props().value(QStringLiteral("child")).value<ComponentNode *>(), target);
    QVERIFY(!target->disposed());
    QCOMPARE(value(target, QStringLiteral("text")), QJsonValue(QStringLiteral("before")));
    update(*s, original);
    QCOMPARE(errors, 1);
    QCOMPARE(branch->props().value(QStringLiteral("child")).value<ComponentNode *>(), target);
    QCOMPARE(changed.count(), 0);

    // With recovery complete, this refresh visits only target. A stale retiring
    // flag would silently skip it even though its subscription receives data.
    s->dataModel().set(JsonPointer::parse(u"/name"), QStringLiteral("after"));
    QCOMPARE(value(target, QStringLiteral("text")), QJsonValue(QStringLiteral("after")));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(resolver.diagnostics().lastResolvedNodeCount, 1);
    QCOMPARE(errors, 1);
}
void ResolutionTest::listenerFailureRollback()
{
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(2));
    templateTree(*s, QStringLiteral("old"));
    NodeResolver resolver(*s);
    auto *root = resolver.rootNode();
    const auto props = root->props();
    const auto count = resolver.diagnostics().mountedNodeCount;
    std::vector<StateSubscription<QJsonValue>> fillers;
    const auto unused = JsonPointer::parse(u"/unused");
    while (s->dataModel().subscriptionStats().dataPaths < limits::Listeners)
        fillers.push_back(s->dataModel().subscribe(unused, [](QJsonValue) {}));
    int errors = 0;
    auto error = s->errors().subscribe([&](const A2uiErrorInfo &) { ++errors; });
    update(*s, R"([{"id":"item","component":"Text","text":{"@path":"/new"}}])");
    QCOMPARE(errors, 1);
    QCOMPARE(root->props(), props);
    QCOMPARE(value(root->children()->at(0), QStringLiteral("text")), QJsonValue(QStringLiteral("old")));
    QCOMPARE(resolver.diagnostics().mountedNodeCount, count);
    fillers.clear();
    s->dataModel().set(JsonPointer::parse(u"/new"), QStringLiteral("recovered"));
    QCOMPARE(errors, 1);
    QCOMPARE(value(root->children()->at(0), QStringLiteral("text")), QJsonValue(QStringLiteral("recovered")));
    QCOMPARE(resolver.diagnostics().mountedNodeCount, count);
    resolver.dispose();
    QCOMPARE(s->subscriptionStats().total(), 0);
}
void ResolutionTest::partialNodeLimitRollback()
{
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(2));
    update(*s, R"([
        {"id":"root","component":"Column","children":{"componentId":"item","path":"/rows"}},
        {"id":"item","component":"Column","children":["leaf"]},
        {"id":"leaf","component":"Text","text":"borrowed"}
    ])");
    NodeResolver resolver(*s);
    auto *root = resolver.rootNode();
    auto *first = root->children()->at(0);
    auto *leaf = first->children()->at(0);
    const auto props = first->props();
    const auto subscriptions = s->subscriptionStats().total();
    int errors = 0;
    auto error = s->errors().subscribe([&](const A2uiErrorInfo &) { ++errors; });
    // Row count passes the precheck; two nodes per row fail during mounting.
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(11000));
    QCOMPARE(errors, 1);
    QCOMPARE(resolver.diagnostics().mountedNodeCount, 5);
    QCOMPARE(root->children()->rowCount(), 2);
    QCOMPARE(root->children()->at(0), first);
    QCOMPARE(first->children()->at(0), leaf);
    QCOMPARE(first->props(), props);
    QCOMPARE(s->subscriptionStats().total(), subscriptions + 1);
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(3));
    QCOMPARE(errors, 1);
    QCOMPARE(root->children()->rowCount(), 3);
    QCOMPARE(root->children()->at(0), first);
    QCOMPARE(first->children()->at(0), leaf);
    QCOMPARE(resolver.diagnostics().mountedNodeCount, 7);
    QCOMPARE(s->subscriptionStats().total(), subscriptions + 1); // one new literal binding
    resolver.dispose();
    QCOMPARE(s->subscriptionStats().total(), 0);
}
void ResolutionTest::headlessGeneratedTextBudget()
{
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(2000));
    s->dataModel().set(JsonPointer::parse(u"/o"), QJsonObject{{QStringLiteral("value"), QString(50000, QLatin1Char('x'))}});
    templateTree(*s, QJsonObject{{QStringLiteral("@path"), QStringLiteral("/o")}});
    int errors = 0;
    auto error = s->errors().subscribe([&](const A2uiErrorInfo &info) {
        QCOMPARE(info.code, QStringLiteral("EXPRESSION_ERROR"));
        ++errors;
    });
    const auto snapshot = s->resolvedComponents();
    qsizetype generated = 0;
    int failed = 0, rows = 0;
    for (auto it = snapshot.cbegin(); it != snapshot.cend(); ++it) {
        if (!it.key().startsWith(QLatin1String("item_"))) continue;
        ++rows;
        const auto text = it.value().value(QStringLiteral("text"));
        failed += text.isNull();
        generated += text.toString().size() * 2;
    }
    QCOMPARE(rows, 2000);
    QVERIFY(failed > 0);
    QCOMPARE(errors, 1);
    QVERIFY(generated <= limits::SurfaceTextBytes);
    QCOMPARE(s->diagnostics().evaluatedTextBytes, 0); // ownership transferred to this snapshot
}
void ResolutionTest::explicitEvaluationPasses()
{
    const auto catalog = basic();
    SurfaceModel s(QStringLiteral("s"), {{catalog->api().id(), catalog}}, catalog->api().id(), false, {},
                   limits::SurfaceDataBytes, 200);
    s.dataModel().set(JsonPointer::parse(u"/rows"), rowCount(20));
    s.dataModel().set(JsonPointer::parse(u"/source"), QString(100, QLatin1Char('x')));
    templateTree(s, QJsonObject{{QStringLiteral("@call"), QStringLiteral("formatString")},
        {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), QStringLiteral("${/source}")}}}});
    int errors = 0;
    auto error = s.errors().subscribe([&](const A2uiErrorInfo &info) {
        QCOMPARE(info.code, QStringLiteral("EXPRESSION_ERROR"));
        ++errors;
    });
    s.resolvedComponents();
    QCOMPARE(errors, 1);
    s.resolvedComponents();
    QCOMPARE(errors, 2); // the next snapshot owns a fresh pass
    NodeResolver resolver(s);
    QCOMPARE(errors, 3);
    s.dataModel().set(JsonPointer::parse(u"/source"), QString(101, QLatin1Char('y')));
    QCOMPARE(errors, 4); // all reactive bindings share one computation pass
    for (int i = 0; i < 20; ++i)
        QVERIFY(value(resolver.rootNode()->children()->at(i), QStringLiteral("text")).isNull());
    s.dataModel().set(JsonPointer::parse(u"/source"), QStringLiteral("ok"));
    QCOMPARE(errors, 4);
    for (int i = 0; i < 20; ++i)
        QCOMPARE(value(resolver.rootNode()->children()->at(i), QStringLiteral("text")), QJsonValue(QStringLiteral("ok")));
}
void ResolutionTest::largeArrayBesideCalls()
{
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(50));
    s->dataModel().set(JsonPointer::parse(u"/large"), rowCount(50000));
    const auto number = [](int value) {
        return QJsonObject{{QStringLiteral("@call"), QStringLiteral("formatNumber")},
            {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), value}}}};
    };
    templateTree(*s, QJsonObject{
        {QStringLiteral("array"), QJsonObject{{QStringLiteral("@path"), QStringLiteral("/large")}}},
        {QStringLiteral("first"), number(1)}, {QStringLiteral("second"), number(2)}});
    int errors = 0;
    auto error = s->errors().subscribe([&](const A2uiErrorInfo &info) {
        QCOMPARE(info.code, QStringLiteral("EXPRESSION_ERROR"));
        ++errors;
    });
    NodeResolver resolver(*s);
    QCOMPARE(resolver.rootNode()->children()->rowCount(), 50);
    const auto first = value(resolver.rootNode()->children()->at(0), QStringLiteral("text"));
    QVERIFY(first.isString());
    QVERIFY(first.toString().contains(QStringLiteral("\"first\":\"1\"")));
    QVERIFY(first.toString().contains(QStringLiteral("\"second\":\"2\"")));
    QCOMPARE(errors, 1);
    QVERIFY(s->diagnostics().peakEvaluatedTextBytes <= limits::SurfaceTextBytes);
}
QTEST_GUILESS_MAIN(ResolutionTest)


void ResolutionTest::actionReplacementInsideBatch_data() {
    QTest::addColumn<bool>("replaceChecks");
    QTest::newRow("payload") << false;
    QTest::newRow("checks") << true;
}
void ResolutionTest::actionReplacementInsideBatch() {
    QFETCH(bool, replaceChecks);
    auto s = surface();
    update(*s, R"([{"id":"root","component":"Button","child":"label","action":{"event":{"name":"old"}}},{"id":"label","component":"Text","text":"Go"}])");
    NodeResolver resolver(*s);
    const auto action = resolver.rootNode()->props().value(QStringLiteral("action")).value<NodeAction>();
    int events = 0;
    auto subscription = s->actions().subscribe([&](const QJsonObject &) { ++events; });
    {
        auto batch = s->dataModel().batch();
        auto definition = *s->componentsModel().get(u"root");
        if (replaceChecks)
            definition.properties.insert(QStringLiteral("@checks"), QJsonArray{QJsonObject{{QStringLiteral("condition"), false}}});
        else
            definition.properties.insert(QStringLiteral("action"), QJsonObject{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("new")}}}});
        s->componentsModel().replaceComponents({definition});
        QVERIFY(!action.invoke());
        QCOMPARE(events, 0);
    }
    QCOMPARE(resolver.rootNode()->invokeAction(u"action"), !replaceChecks);
    QCOMPARE(events, replaceChecks ? 0 : 1);
    if (replaceChecks) return;
    // A metadata update is not a replacement.
    s->componentsModel().setExtension(QStringLiteral("root"), QStringLiteral("example"), 1);
    QVERIFY(resolver.rootNode()->invokeAction(u"action"));
    QCOMPARE(events, 2);
}


void ResolutionTest::onDemandRows()
{
    auto s = surface();
    QJsonArray rows;
    for (int i = 0; i < 10000; ++i)
        rows.append(QJsonObject{{QStringLiteral("name"), QString::number(i)}});
    s->dataModel().set(JsonPointer::parse(u"/rows"), rows);
    templateTree(*s, QJsonObject{{QStringLiteral("@path"), QStringLiteral("name")}});
    NodeResolver resolver(*s, NodeResolver::ChildResolution::OnDemand);
    auto *root = resolver.rootNode();
    auto *list = root->children();
    QCOMPARE(list->rowCount(), 10000);
    QCOMPARE(resolver.diagnostics().mountedNodeCount, 1);
    QCOMPARE(s->dataModel().subscriptionStats().dataPaths, 1);
    const auto id = list->data(list->index(5000), ChildListModel::InstanceIdRole);
    QVERIFY(!id.toString().isEmpty());
    QCOMPARE(resolver.diagnostics().mountedNodeCount, 1);
    QPointer<ComponentNode> retained = list->at(5000);
    auto lease = retained->retain();
    QCOMPARE(retained->instanceId(), id.toString());
    QCOMPARE(retained->dataPath(), QStringLiteral("/rows/5000"));
    QCOMPARE(value(retained, QStringLiteral("text")), QJsonValue(QStringLiteral("5000")));
    QPointer<ComponentNode> evicted = list->at(10);
    const auto evictedId = evicted->instanceId();
    for (int i = 11; i < 100; ++i) QVERIFY(list->at(i));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(resolver.diagnostics().mountedNodeCount, 34); // root, retained row, 32 cached rows
    QCOMPARE(s->dataModel().subscriptionStats().dataPaths, 34);
    QSignalSpy props(root, &ComponentNode::propsChanged), metadata(root, &ComponentNode::metadataChanged);
    s->componentsModel().setExtension(QStringLiteral("root"), QStringLiteral("test"), true);
    QCOMPARE(props.count(), 0);
    QCOMPARE(metadata.count(), 1);
    QVERIFY(!evicted);
    QVERIFY(retained && !retained->disposed());
    QCOMPARE(list->at(5000), retained.data());
    auto *recreated = list->at(10);
    QCOMPARE(recreated->instanceId(), evictedId);
    QCOMPARE(value(recreated, QStringLiteral("text")), QJsonValue(QStringLiteral("10")));
    retained->write(u"text", QStringLiteral("written"));
    QCOMPARE(s->dataModel().get(JsonPointer::parse(u"/rows/5000/name")), QJsonValue(QStringLiteral("written")));
    rows.removeLast();
    s->dataModel().set(JsonPointer::parse(u"/rows"), rows);
    QCOMPARE(list->at(5000), retained.data());
    QCOMPARE(list->data(list->index(5000), ChildListModel::InstanceIdRole), id);
    lease.reset();
    resolver.dispose();
    QCOMPARE(s->subscriptionStats().total(), 0);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(!retained);
}

void ResolutionTest::onDemandReplacementAndRollback()
{
    auto s = surface();
    QJsonArray rows;
    for (int i = 0; i < 10000; ++i)
        rows.append(QJsonObject{{QStringLiteral("name"), QString::number(i)}});
    s->dataModel().set(JsonPointer::parse(u"/rows"), rows);
    templateTree(*s, QStringLiteral("before"));
    NodeResolver resolver(*s, NodeResolver::ChildResolution::OnDemand);
    auto *root = resolver.rootNode();
    auto *list = root->children();
    QPointer<ComponentNode> old = list->at(9999);
    auto lease = old->retain();
    const auto id = old->instanceId();
    QSignalSpy changes(list, &QAbstractItemModel::dataChanged);
    QSignalSpy rootProps(root, &ComponentNode::propsChanged);
    update(*s, R"([{"id":"item","component":"TextField","label":"New","value":{"@path":"name"}}])");
    QVERIFY(old->disposed());
    auto *replacement = list->at(9999);
    QCOMPARE(replacement->instanceId(), id);
    QCOMPARE(replacement->type(), QStringLiteral("TextField"));
    QCOMPARE(changes.count(), 1);
    QCOMPARE(rootProps.count(), 1);
    replacement->write(u"value", QStringLiteral("last"));
    QCOMPARE(s->dataModel().get(JsonPointer::parse(u"/rows/9999/name")), QJsonValue(QStringLiteral("last")));
    // Snapshot reads still expand lists for a headless consumer. A small list
    // suffices to check shape and immutable membership across later updates.
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(2));
    const auto snapshot = root->props();
    const auto children = snapshot.value(QStringLiteral("children")).toList();
    QCOMPARE(children.size(), 2);
    QVERIFY(children[0].value<ComponentNode *>());
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(3));
    QCOMPARE(snapshot.value(QStringLiteral("children")).toList().size(), 2);
    QCOMPARE(root->props().value(QStringLiteral("children")).toList().size(), 3);
    // Failure in a newly requested subtree must not dispose existing rows.
    QJsonArray definitions;
    for (int i = 0; i < 55; ++i)
        definitions.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("deep%1").arg(i)},
            {QStringLiteral("component"), QStringLiteral("Card")},
            {QStringLiteral("child"), QStringLiteral("deep%1").arg(i + 1)}});
    definitions.append(parse(R"({"id":"root","component":"Column","children":["item","deep0"]})"));
    int errors = 0;
    auto error = s->errors().subscribe([&](const A2uiErrorInfo &) { ++errors; });
    update(*s, definitions);
    auto *good = list->at(0);
    QVERIFY(good);
    const auto count = resolver.diagnostics().mountedNodeCount;
    QVERIFY(!list->at(1));
    QCOMPARE(errors, 1);
    QCOMPARE(resolver.diagnostics().mountedNodeCount, count);
    QCOMPARE(list->at(0), good);
    QVERIFY(!good->disposed());
    update(*s, R"([{"id":"deep0","component":"Text","text":"fixed"}])");
    auto *fixed = list->at(1);
    QVERIFY(fixed);
    QCOMPARE(value(fixed, QStringLiteral("text")), QJsonValue(QStringLiteral("fixed")));
    resolver.dispose();
    QCOMPARE(s->subscriptionStats().total(), 0);
}


void ResolutionTest::onDemandEvictionDeletesResolver()
{
    auto s = surface();
    s->dataModel().set(JsonPointer::parse(u"/rows"), rowCount(1000));
    templateTree(*s, QStringLiteral("row"));
    auto resolver = std::make_unique<NodeResolver>(*s, NodeResolver::ChildResolution::OnDemand);
    auto *list = resolver->rootNode()->children();
    for (int i = 0; i < 100; ++i) {
        auto *row = list->at(i);
        if (i == 50) row->addCleanup([&] {
            resolver.reset();
            // Reclaim other cached rows while the eviction callback is active.
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        });
    }
    QCoreApplication::processEvents();
    QVERIFY(!resolver);
    QCOMPARE(s->subscriptionStats().total(), 0);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}
