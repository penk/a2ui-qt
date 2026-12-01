// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "node_handlers.h"
#include <core/resolution/node.h>
#include <core/processing/messageprocessor.h>
#include <QAbstractItemModelTester>
#include <QSignalSpy>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <map>

namespace conformance {
namespace {
using namespace a2ui;
[[noreturn]] void fail(QString message) { throw std::runtime_error(message.toStdString()); }
void require(bool value, QString message) { if (!value) fail(std::move(message)); }
QString json(QJsonValue value) { return QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact)); }
void equal(QJsonValue actual, QJsonValue expected, QString at) {
    require(actual == expected, at + QStringLiteral(": actual ") + json(actual) + QStringLiteral(" expected ") + json(expected));
}
void keys(QJsonObject object, QStringList allowed) {
    for (auto it = object.begin(); it != object.end(); ++it) require(allowed.contains(it.key()), QStringLiteral("Unknown node harness key: ") + it.key());
}
struct Observation {
    QPointer<ComponentNode> node;
    QString position;
    std::unique_ptr<QSignalSpy> props, metadata, destroyed;
    QVariantMap lastProps;
    bool emitted = false;
};
class Runner {
public:
    QString fixtureRoot, upstreamRoot;
    QJsonArray events, functions, errors;
    std::unique_ptr<MessageProcessor> processor;
    QPointer<SurfaceModel> surface;
    std::unique_ptr<NodeResolver> resolver;
    std::map<ComponentNode *, std::unique_ptr<Observation>> observations;
    QSet<ChildListModel *> testedModels;
    QObject connections;
    std::vector<Subscription> subscriptions;
    QMap<QString, ComponentNode *> positions;
    std::vector<QPair<QVariant, QJsonValue>> snapshots;
    Runner(QString fixtures, QString upstream) : fixtureRoot(std::move(fixtures)), upstreamRoot(std::move(upstream)) {}
    ~Runner() { if (resolver) resolver->dispose(); }
    QJsonObject fixture(QString path) {
        if (path.endsWith(QLatin1String(".yaml"))) { path.chop(5); path += QStringLiteral(".json"); }
        return readJson(QDir(fixtureRoot).filePath(path)).toObject();
    }
    void attach(SurfaceModel *s) {
        surface = s;
        subscriptions.push_back(s->actions().subscribe([this](const QJsonObject &action) {
            validateOutbound({{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("action"), action}});
            QJsonObject value{{QStringLiteral("name"), action.value(QStringLiteral("name"))}, {QStringLiteral("source_component_id"), action.value(QStringLiteral("sourceComponentId"))}, {QStringLiteral("context"), action.value(QStringLiteral("context"))}};
            if (action.contains(QStringLiteral("metadata"))) value.insert(QStringLiteral("metadata"), action.value(QStringLiteral("metadata")));
            events.append(value);
        }));
        subscriptions.push_back(s->errors().subscribe([this](const A2uiErrorInfo &error) {
            errors.append(QJsonObject{{QStringLiteral("code"), error.code}, {QStringLiteral("surfaceId"), error.surfaceId.value_or(QString{})}});
        }));
        resolver = std::make_unique<NodeResolver>(*s);
        QObject::connect(resolver.get(), &NodeResolver::rootNodeChanged, &connections, [this] { observe(); });
        observe();
    }
    void update(QJsonArray components) {
        require(surface, QStringLiteral("No surface for components")); QList<ComponentModel> batch;
        for (auto value : components) {
            auto object = value.toObject(); ComponentModel c;
            c.id = object.take(QStringLiteral("id")).toString(); c.type = object.take(QStringLiteral("component")).toString();
            const auto catalogId = object.take(QStringLiteral("@catalogId"));
            c.catalog = surface->resolveCatalog(catalogId.isString() ? std::optional<QString>(catalogId.toString()) : std::nullopt);
            // Fixture component metadata is model-level (documented upstream),
            // unlike @metadata in protocol messages. No wire syntax conversion.
            const auto metadata = object.contains(QStringLiteral("metadata")) ? object.take(QStringLiteral("metadata")) : object.take(QStringLiteral("@metadata"));
            if (!metadata.isUndefined() && !metadata.isNull()) c.metadata = metadata.toVariant();
            c.properties = object; batch.append(c);
        }
        surface->componentsModel().replaceComponents(batch);
    }
    void seed(QJsonObject initial) {
        const auto path = initial.value(QStringLiteral("catalog")).toString();
        require(!path.contains(QLatin1String("v0_")), QStringLiteral("Legacy fixture is not executable in Core"));
        const auto doc = readJson(QDir(upstreamRoot + QStringLiteral("/conformance")).filePath(path)).toObject();
        auto api = CatalogApi::fromJson(doc); QMap<QString, FunctionImplementation> recorders;
        for (auto it = api.functions().begin(); it != api.functions().end(); ++it) {
            const auto name = it.key();
            recorders.insert(name, [this, name](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult {
                functions.append(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("args"), args}}); return QJsonValue(QJsonValue::Null);
            });
        }
        Catalog catalog(api, recorders);
        ProcessorOptions options; ValidationConfig config;
        config.allowDanglingReferences = config.allowMissingRoot = config.allowOrphanComponents = config.allowUnknownElements = true;
        options.validationConfig = config;
        processor = std::make_unique<MessageProcessor>(QList<Catalog>{catalog}, options);
        QObject::connect(&processor->model(), &SurfaceGroupModel::surfaceAdded, &connections, [this](SurfaceModel *s) { attach(s); });
        if (initial.value(QStringLiteral("surface")) == QJsonValue(false)) return;
        auto s = std::make_unique<SurfaceModel>(QStringLiteral("s"), QMap<QString, std::shared_ptr<const Catalog>>{{api.id(), std::make_shared<Catalog>(catalog)}}, api.id());
        s->dataModel().set({}, initial.value(QStringLiteral("data")));
        auto *raw = s.get();
        // Seed components before mounting; initial resolution never emits props.
        surface = raw; update(initial.value(QStringLiteral("components")).toArray());
        processor->model().addSurface(std::move(s));
    }
    void visitValue(QVariant value, QString position, QMap<QString, ComponentNode *> &out) {
        if (value.metaType() == QMetaType::fromType<ComponentNode *>()) {
            auto *node = value.value<ComponentNode *>(); require(node, QStringLiteral("Null mounted child")); visit(node, position, out);
        } else if (value.metaType() == QMetaType::fromType<QVariantMap>()) {
            const auto map = value.toMap(); for (auto it = map.begin(); it != map.end(); ++it) visitValue(it.value(), position + QLatin1Char('/') + it.key(), out);
        } else if (value.metaType() == QMetaType::fromType<QVariantList>()) {
            const auto list = value.toList(); QSet<QString> siblings;
            for (qsizetype i = 0; i < list.size(); ++i) {
                if (list[i].metaType() == QMetaType::fromType<ComponentNode *>()) {
                    const auto *node = list[i].value<ComponentNode *>(); require(!siblings.contains(node->instanceId()), QStringLiteral("Duplicate sibling instanceId")); siblings.insert(node->instanceId());
                }
                visitValue(list[i], position + QLatin1Char('/') + QString::number(i), out);
            }
        }
    }
    void visit(ComponentNode *node, QString position, QMap<QString, ComponentNode *> &out) {
        require(!out.values().contains(node), QStringLiteral("Same node mounted at two positions"));
        require(!node->disposed(), QStringLiteral("Disposed node remains mounted")); out.insert(position, node);
        auto &observation = observations[node];
        if (!observation) {
            observation = std::make_unique<Observation>(); observation->node = node;
            observation->props = std::make_unique<QSignalSpy>(node, &ComponentNode::propsChanged);
            observation->metadata = std::make_unique<QSignalSpy>(node, &ComponentNode::metadataChanged);
            observation->destroyed = std::make_unique<QSignalSpy>(node, &ComponentNode::disposedOnce);
            QObject::connect(node, &ComponentNode::propsChanged, &connections, [this, node] {
                auto &o = observations.at(node); o->lastProps = node->props(); o->emitted = true; observe();
            });
        }
        observation->position = position;
        auto testModel = [&](ChildListModel *model) {
            if (!testedModels.contains(model)) { testedModels.insert(model); new QAbstractItemModelTester(model, QAbstractItemModelTester::FailureReportingMode::Fatal, model); }
        };
        testModel(node->children());
        visitValue(node->props(), position, out);
    }
    void observe() {
        QMap<QString, ComponentNode *> now;
        if (resolver && resolver->rootNode()) visit(resolver->rootNode(), QStringLiteral("root"), now);
        positions = now;
    }
    QJsonValue serialized(QVariant value) const {
        if (value.metaType() == QMetaType::fromType<WritableBinding>()) return QJsonObject{{QStringLiteral("value"), value.value<WritableBinding>().value}, {QStringLiteral("writable"), true}};
        if (value.metaType() == QMetaType::fromType<ResolvedBinding>()) return QJsonObject{{QStringLiteral("value"), value.value<ResolvedBinding>().value}, {QStringLiteral("writable"), false}};
        if (value.metaType() == QMetaType::fromType<NodeAction>()) return QJsonObject{{QStringLiteral("action"), true}};
        if (value.metaType() == QMetaType::fromType<ComponentNode *>()) return QJsonObject{{QStringLiteral("node"), positions.key(value.value<ComponentNode *>())}};
        if (value.metaType() == QMetaType::fromType<QVariantMap>()) {
            QJsonObject out; const auto map = value.toMap(); for (auto it = map.begin(); it != map.end(); ++it) out.insert(it.key(), serialized(it.value())); return out;
        }
        if (value.metaType() == QMetaType::fromType<QVariantList>()) { QJsonArray out; for (const auto &v : value.toList()) out.append(serialized(v)); return out; }
        return QJsonValue::fromVariant(value);
    }
    void remember(QVariant value) {
        if (value.metaType() == QMetaType::fromType<WritableBinding>() || value.metaType() == QMetaType::fromType<ResolvedBinding>()) snapshots.push_back({value, serialized(value)});
        else if (value.metaType() == QMetaType::fromType<QVariantMap>()) for (const auto &v : value.toMap()) remember(v);
        else if (value.metaType() == QMetaType::fromType<QVariantList>()) for (const auto &v : value.toList()) remember(v);
    }
    void check(QJsonObject expect, QMap<QString, ComponentNode *> before = {}, bool initial = false) {
        keys(expect, {QStringLiteral("nodes"), QStringLiteral("emissions"), QStringLiteral("created_emissions"), QStringLiteral("metadata_emissions"), QStringLiteral("same_nodes"), QStringLiteral("replaced_nodes"), QStringLiteral("destroyed"), QStringLiteral("data"), QStringLiteral("events"), QStringLiteral("functions"), QStringLiteral("errors")});
        observe();
        const auto expectedNodes = expect.value(QStringLiteral("nodes")).toObject();
        require(expectedNodes.keys() == positions.keys(), QStringLiteral("Mounted positions differ: actual ") + positions.keys().join(QLatin1Char(',')) + QStringLiteral(" expected ") + expectedNodes.keys().join(QLatin1Char(',')));
        for (auto it = expectedNodes.begin(); it != expectedNodes.end(); ++it) {
            auto *n = positions.value(it.key()); const auto e = it.value().toObject();
            keys(e, {QStringLiteral("component_id"), QStringLiteral("type"), QStringLiteral("state"), QStringLiteral("data_path"), QStringLiteral("props"), QStringLiteral("metadata"), QStringLiteral("isValid"), QStringLiteral("validationErrors"), QStringLiteral("validationResults")});
            QJsonObject actual{{QStringLiteral("component_id"), n->componentId()}, {QStringLiteral("type"), n->type()}, {QStringLiteral("data_path"), n->dataPath()}, {QStringLiteral("state"), QStringList{QStringLiteral("resolved"), QStringLiteral("pending"), QStringLiteral("unknown-type"), QStringLiteral("cyclic")}[n->state()]}, {QStringLiteral("metadata"), n->metadata().isValid() ? QJsonValue::fromVariant(n->metadata()) : QJsonValue(QJsonValue::Null)}};
            for (auto field = e.begin(); field != e.end(); ++field) {
                if (field.key() == QLatin1String("props")) {
                    const auto props = field.value().toObject();
                    for (auto p = props.begin(); p != props.end(); ++p) { require(n->props().contains(p.key()), QStringLiteral("Missing prop: ") + p.key()); equal(serialized(n->props().value(p.key())), p.value(), it.key() + QLatin1Char('/') + p.key()); }
                } else if (field.key() == QLatin1String("isValid") || field.key() == QLatin1String("validationErrors") || field.key() == QLatin1String("validationResults")) equal(serialized(n->props().value(field.key())), field.value(), field.key());
                else equal(actual.value(field.key()), field.value(), it.key() + QLatin1Char('/') + field.key());
            }
            remember(n->props());
        }
        for (const auto &[value, snapshot] : snapshots) equal(serialized(value), snapshot, QStringLiteral("Immutable binding snapshot"));
        for (const auto &v : expect.value(QStringLiteral("same_nodes")).toArray()) require(before.contains(v.toString()) && before.value(v.toString()) == positions.value(v.toString()), QStringLiteral("Node identity changed: ") + v.toString());
        for (const auto &v : expect.value(QStringLiteral("replaced_nodes")).toArray()) require(before.contains(v.toString()) && positions.contains(v.toString()) && before.value(v.toString()) != positions.value(v.toString()), QStringLiteral("Node was not replaced: ") + v.toString());
        QSet<ComponentNode *> retained;
        for (auto it = before.begin(); it != before.end(); ++it) if (positions.values().contains(it.value())) retained.insert(it.value());
        if (!initial) for (const auto &[ptr, o] : observations) {
            if (retained.contains(ptr)) {
                const auto address = positions.key(ptr);
                equal(o->props->count(), expect.value(QStringLiteral("emissions")).toObject().value(address).toInt(), QStringLiteral("Props emissions at ") + address);
                equal(o->metadata->count(), expect.value(QStringLiteral("metadata_emissions")).toObject().value(address).toInt(), QStringLiteral("Metadata emissions at ") + address);
                if (o->emitted) require(o->lastProps == ptr->props(), QStringLiteral("Last props emission was incomplete at ") + address);
            }
            const int destroyed = expect.value(QStringLiteral("destroyed")).toObject().value(o->position).toInt();
            // Multiple generations may have last occupied one address. Only
            // instances present before this step can match its destruction.
            const bool wasMounted = before.values().contains(ptr);
            equal(o->destroyed->count(), wasMounted ? destroyed : 0, QStringLiteral("Destruction count at ") + o->position);
            if (o->destroyed->count()) require(!o->node || o->node->disposed(), QStringLiteral("Destruction did not mark disposed"));
        }
        const auto created = expect.value(QStringLiteral("created_emissions")).toObject();
        for (auto it = created.begin(); it != created.end(); ++it) { require(positions.contains(it.key()), QStringLiteral("Missing created node")); equal(observations.at(positions.value(it.key()))->props->count(), it.value(), QStringLiteral("Created emissions at ") + it.key()); }
        const auto data = expect.value(QStringLiteral("data")).toObject();
        for (auto it = data.begin(); it != data.end(); ++it) { require(surface, QStringLiteral("No surface data")); equal(surface->dataModel().get(JsonPointer::parse(it.key())), it.value(), QStringLiteral("Data ") + it.key()); }
        equal(events, expect.value(QStringLiteral("events")).toArray(), QStringLiteral("Events"));
        equal(functions, expect.value(QStringLiteral("functions")).toArray(), QStringLiteral("Functions"));
        equal(errors, expect.value(QStringLiteral("errors")).toArray(), QStringLiteral("Errors"));
    }
    void clear() {
        events = {}; functions = {}; errors = {};
        for (const auto &[ptr, o] : observations) { Q_UNUSED(ptr); o->props->clear(); o->metadata->clear(); o->destroyed->clear(); o->emitted = false; }
    }
    void step(QJsonObject operation) {
        keys(operation, {QStringLiteral("op"), QStringLiteral("path"), QStringLiteral("value"), QStringLiteral("components"), QStringLiteral("component_id"), QStringLiteral("node"), QStringLiteral("property"), QStringLiteral("metadata"), QStringLiteral("messages"), QStringLiteral("expect")});
        const auto before = positions; clear(); const auto op = operation.value(QStringLiteral("op")).toString();
        if (op == QLatin1String("set_data")) { require(surface, QStringLiteral("No surface")); surface->dataModel().set(JsonPointer::parse(operation.value(QStringLiteral("path")).toString()), operation.value(QStringLiteral("value"))); }
        else if (op == QLatin1String("update_components")) update(operation.value(QStringLiteral("components")).toArray());
        else if (op == QLatin1String("remove_component")) surface->componentsModel().removeComponent(operation.value(QStringLiteral("component_id")).toString());
        else if (op == QLatin1String("write") || op == QLatin1String("invoke")) {
            auto *node = positions.value(operation.value(QStringLiteral("node")).toString()); require(node, QStringLiteral("Unknown operation node"));
            const auto property = operation.value(QStringLiteral("property")).toString();
            if (op == QLatin1String("write")) node->write(property, operation.value(QStringLiteral("value")));
            else { ActionDispatchOptions options; if (operation.contains(QStringLiteral("metadata"))) options.metadata = operation.value(QStringLiteral("metadata")).toVariant(); node->invokeAction(property, options, ActivationIntent::UserGesture); }
        } else if (op == QLatin1String("process_messages")) processor->processMessages(operation.value(QStringLiteral("messages")));
        else if (op == QLatin1String("dispose")) resolver->dispose();
        else fail(QStringLiteral("Unknown node operation: ") + op);
        check(operation.value(QStringLiteral("expect")).toObject(), before);
    }
};
}
Outcome runNodeCase(const Case &test, const QString &fixtureRoot, const QString &upstreamRoot) {
    Runner runner(fixtureRoot, upstreamRoot);
    try {
        keys(test.data, {QStringLiteral("name"), QStringLiteral("features"), QStringLiteral("description"), QStringLiteral("action"), QStringLiteral("fixture"), QStringLiteral("expect"), QStringLiteral("steps"), QStringLiteral("upstream_case"), QStringLiteral("port_note")});
        runner.seed(runner.fixture(test.data.value(QStringLiteral("fixture")).toString()));
        runner.check(test.data.value(QStringLiteral("expect")).toObject(), {}, true);
        const auto steps = test.data.value(QStringLiteral("steps")).toArray();
        for (qsizetype i = 0; i < steps.size(); ++i) {
            try { runner.step(steps[i].toObject()); } catch (const std::exception &e) { fail(QStringLiteral("step %1: %2").arg(i + 1).arg(QString::fromUtf8(e.what()))); }
        }
        if (runner.resolver) { runner.resolver->dispose(); require(runner.resolver->subscriptionStats().total() == 0, QStringLiteral("Resolver ledger leaked")); }
        if (runner.surface) require(runner.surface->subscriptionStats().dataPaths == 0 && runner.surface->componentsModel().changes().subscriberCount() == 0, QStringLiteral("Upstream sources retain resolver subscriptions"));
        return {QStringLiteral("passed"), {}};
    } catch (const std::exception &e) { return {QStringLiteral("failed"), QString::fromUtf8(e.what())}; }
}
void registerNodeHandlers(Registry &registry) {
    registry.registerHandler(QStringLiteral("core/node_resolution.yaml"), QStringLiteral("resolve_nodes"), [](const Case &test) {
        return runNodeCase(test, QStringLiteral(A2UI_NODE_FIXTURES), QStringLiteral(A2UI_UPSTREAM_ROOT));
    });
}
}
