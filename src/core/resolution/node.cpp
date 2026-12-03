// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include "private.h"
#include <core/processing/agentcalls.h>
#include <QMetaMethod>

namespace a2ui::resolution {
QString propertyPath(QStringView text) {
    if (text.startsWith(QLatin1Char('/'))) return JsonPointer::parse(text).toString();
    return JsonPointer{}.child(text).toString();
}
QVariant propertyAt(const QVariantMap &props, QStringView text) {
    const auto segments = JsonPointer::parse(propertyPath(text)).segments();
    QVariant value = props;
    for (const auto &segment : segments) {
        if (value.metaType() == QMetaType::fromType<QVariantList>()) {
            bool ok = false; const int i = segment.toInt(&ok); const auto list = value.toList();
            if (!ok || i < 0 || i >= list.size()) return {};
            value = list[i];
        } else value = value.toMap().value(segment);
    }
    return value;
}
}
namespace a2ui {
using namespace resolution;
void WritableBinding::set(QJsonValue value) const {
    auto e = endpoint.lock();
    if (!e || !e->active || !e->node || e->node->disposed()) throw A2uiStateError(QStringLiteral("Writable binding disposed or replaced"));
    e->context.set(e->path, std::move(value));
}
bool WritableBinding::operator==(const WritableBinding &other) const {
    return value == other.value && !endpoint.owner_before(other.endpoint) && !other.endpoint.owner_before(endpoint);
}
bool NodeAction::invoke(ActionDispatchOptions options, ActivationIntent intent) const {
    const auto e = endpoint.lock();
    if (!e || !e->active || !e->node || e->node->disposed()) return false;
    const auto node = e->node->d;
    const auto resolver = node->resolver.lock();
    if (!resolver || resolver->disposed || !resolver->surface) return false;
    const auto surface = resolver->surface;
    const auto definition = node->definition;
    if (surface->componentsModel().get(node->component) != definition) return false;
    // Local predicates are fresh at press time. Only remote results belong to
    // the mounted binding; a press may neither resend nor forget a failure.
    bool valid = true;
    const auto bindings = node->bindings; // Host predicates may replace the node's bindings.
    for (const auto &binding : bindings) {
        if (binding->use != EvaluationUse::Check) continue;
        EvaluationOptions check{EvaluationUse::Check};
        check.memory = binding->value.callMemory.lock();
        check.remoteSnapshot = true;
        const auto result = e->context.evaluateChecks(QJsonArray{QJsonObject{{QStringLiteral("condition"), binding->payload}}}, check);
        valid &= result.value(QStringLiteral("isValid")).toBool();
        if (!surface || resolver->disposed || node->disposed || !e->active
            || surface->componentsModel().get(node->component) != definition) return false;
    }
    if (!e->active || !surface || resolver->disposed || node->disposed
        || surface->componentsModel().get(node->component) != definition) return false;
    if (!valid) {
        surface->report({QStringLiteral("ValidationError"), QStringLiteral("VALIDATION_FAILED"),
                         QStringLiteral("Action blocked by failed checks"), {}, {}, node->component, {}});
        return false;
    }
    const auto payload = e->action;
    const auto source = node->component, scope = node->scope;
    const auto index = node->index;
    const bool accepted = surface->dispatchAction(payload, source, std::move(options), scope, index, intent);
    // The action may have deleted the surface, resolver and node. No access to
    // those objects after dispatch; the endpoint's value state stays alive.
    return accepted;
}
bool NodeAction::operator==(const NodeAction &other) const {
    return !endpoint.owner_before(other.endpoint) && !other.endpoint.owner_before(endpoint);
}
ComponentNode::ComponentNode(std::shared_ptr<NodeData> data, QObject *parent) : QObject(parent), d(std::move(data)) { d->object = this; d->empty = new ChildListModel(this); }
ComponentNode::~ComponentNode() { if (auto r = d->resolver.lock(); !d->disposed && r) r->retire(this); }
QString ComponentNode::instanceId() const { return d->instance; }
QString ComponentNode::id() const { return d->unique; }
QString ComponentNode::componentId() const { return d->component; }
QString ComponentNode::type() const { return d->type; }
QString ComponentNode::catalogId() const { return d->definition && d->definition->catalog ? d->definition->catalog->api().id() : QString{}; }
QString ComponentNode::dataPath() const { return d->scope; }
ComponentNode::NodeState ComponentNode::state() const { return d->state; }
bool ComponentNode::isPlaceholder() const { return d->state != Resolved; }
bool ComponentNode::disposed() const { return d->disposed; }
QVariant ComponentNode::impl() const { return d->impl; }
static QVariant snapshotChildren(const QVariant &value, bool models, const ComponentNode *owner = nullptr, const QString &path = {})
{
    if (models && owner && !path.isEmpty())
        if (auto *list = owner->childList(path)) return QVariant::fromValue(list);
    if (value.metaType() == QMetaType::fromType<ChildListValue>()) {
        const QPointer<ChildListModel> list = value.value<ChildListValue>().model;
        if (models) return QVariant::fromValue(list.data());
        QVariantList result;
        for (int i = 0; list && i < list->rowCount(); ++i) {
            auto *node = list->at(i);
            result.append(QVariant::fromValue(node));
        }
        return result;
    }
    if (value.metaType() == QMetaType::fromType<QVariantMap>()) {
        auto map = value.toMap();
        for (auto it = map.begin(); it != map.end(); ++it)
            it.value() = snapshotChildren(it.value(), models, owner, JsonPointer::parse(path).child(it.key()).toString());
        return map;
    }
    if (value.metaType() == QMetaType::fromType<QVariantList>()) {
        auto list = value.toList();
        for (qsizetype i = 0; i < list.size(); ++i)
            list[i] = snapshotChildren(list[i], models, owner, path + QLatin1Char('/') + QString::number(i));
        return list;
    }
    return value;
}
QVariantMap ComponentNode::props() const {
    if (auto r = d->resolver.lock(); r && !r->onDemand) return d->props;
    return snapshotChildren(d->props, false).toMap();
}
QVariantMap ComponentNode::propsWithChildModels() const { return snapshotChildren(d->props, true, this).toMap(); }
std::shared_ptr<void> ComponentNode::retain()
{
    if (d->disposed) return {};
    std::vector<std::weak_ptr<NodeData>> ancestors;
    for (auto *node = this; node; node = node->d->parent) {
        ancestors.emplace_back(node->d);
    }
    for (const auto &weak : ancestors) if (auto data = weak.lock()) ++data->retainedSubtree;
    return std::shared_ptr<void>(d.get(), [ancestors = std::move(ancestors)](void *) {
        for (const auto &weak : ancestors) if (auto data = weak.lock()) {
            --data->retainedSubtree;
            if (auto resolver = data->resolver.lock()) resolver->queueTrim();
        }
    });
}
QVariant ComponentNode::metadata() const { return d->metadata; }
ChildListModel *ComponentNode::children() const { return d->lists.value(QStringLiteral("/children"), d->empty); }
ChildListModel *ComponentNode::childList(QStringView path) const { return d->lists.value(propertyPath(path), nullptr); }
void ComponentNode::write(QStringView path, QJsonValue value) {
    if (d->disposed) throw A2uiStateError(QStringLiteral("Node disposed"));
    const auto binding = propertyAt(d->props, path);
    if (binding.metaType() != QMetaType::fromType<WritableBinding>()) throw A2uiStateError(QStringLiteral("Property is not writable"));
    binding.value<WritableBinding>().set(std::move(value));
}
bool ComponentNode::invokeAction(QStringView path, ActionDispatchOptions options, ActivationIntent intent) {
    if (d->disposed) return false;
    QVariant action;
    try { action = propertyAt(d->props, path); }
    catch (const A2uiError &) { return false; }
    if (action.metaType() != QMetaType::fromType<NodeAction>()) return false;
    return action.value<NodeAction>().invoke(std::move(options), intent);
}
void ComponentNode::addCleanup(std::function<void()> cleanup) {
    const auto data = d;
    if (data->disposed) { if (auto r = data->resolver.lock()) r->scheduler.invoke(cleanup); else cleanup(); }
    else data->cleanups.push_back(std::move(cleanup));
}
Subscription ComponentNode::onDestroyed(std::function<void()> callback) {
    if (d->disposed) return {};
    return d->destroyed.subscribe([callback = std::move(callback)](int) { callback(); });
}
SubscriptionStats ComponentNode::subscriptionStats() const {
    SubscriptionStats stats;
    if (!d->disposed) {
        stats.nodeProps = d->propsListeners; stats.nodeMetadata = d->metadataListeners; stats.quickBridges = d->quickListeners;
        for (const auto &[path, binding] : std::as_const(d->bindings).asKeyValueRange()) {
            Q_UNUSED(path); if (!binding->subscription.handle.active()) continue;
            ++stats.nodeProps;
            stats.dataPaths += binding->value.dependencies.paths.size();
            stats.functions += binding->subscription.handle.functionLeaseCount();
        }
        for (const auto &[path, watcher] : std::as_const(d->templates).asKeyValueRange()) { Q_UNUSED(path); stats.dataPaths += watcher->subscription.handle.active(); }
    }
    return stats;
}
Subscription ComponentNode::trackConnection(QMetaObject::Connection connection, NodeConnectionKind kind) {
    const auto data = d;
    if (!connection || data->disposed) { QObject::disconnect(connection); return {}; }
    const auto id = ++data->nextLease;
    auto lease = std::make_shared<detail::Slot>();
    auto &count = kind == NodeConnectionKind::Props ? data->propsListeners : kind == NodeConnectionKind::Metadata ? data->metadataListeners : data->quickListeners;
    ++count;
    lease->unlink = [weak = std::weak_ptr<NodeData>(data), connection, kind, id] {
        QObject::disconnect(connection);
        if (auto owner = weak.lock()) {
            auto &count = kind == NodeConnectionKind::Props ? owner->propsListeners : kind == NodeConnectionKind::Metadata ? owner->metadataListeners : owner->quickListeners;
            --count; owner->connectionLeases.erase(id);
        }
    };
    data->connectionLeases.emplace(id, lease);
    return Subscription(lease);
}
NodeResolver::NodeResolver(SurfaceModel &surface, QObject *parent)
    : NodeResolver(surface, ChildResolution::Eager, parent) {}
NodeResolver::NodeResolver(SurfaceModel &surface, ChildResolution childResolution, QObject *parent)
    : QObject(parent), d(std::make_shared<ResolverState>(surface)) {
    d->onDemand = childResolution == ChildResolution::OnDemand;
    qRegisterMetaType<ResolvedBinding>(); qRegisterMetaType<WritableBinding>(); qRegisterMetaType<NodeAction>(); qRegisterMetaType<ComponentApi>();
    const auto state = d;
    state->object = this;
    // A private QObject parent owns every exported Core object. It is reclaimed
    // after notification stacks unwind, independently of the resolver wrapper.
    state->arena = new QObject;
    const auto weak = std::weak_ptr<ResolverState>(state);
    state->observer = std::make_shared<SurfaceLifetime::ResolverObserver>();
    state->observer->snapshot = [weak] {
        SubscriptionStats stats;
        if (auto s = weak.lock(); s && !s->disposed) {
            stats.surfaceEvents = s->teardown ? 1 : 0; stats.quickBridges = s->quickListeners;
            for (const auto &group : s->instances) for (auto *n : group) {
                stats.nodeProps += n->d->propsListeners;
                stats.nodeMetadata += n->d->metadataListeners; stats.quickBridges += n->d->quickListeners;
            }
        }
        return stats;
    };
    if (auto lifetime = detail::SurfaceAccess::lifetime(surface).lock()) {
        auto &observers = lifetime->resolverObservers;
        if (observers.size() >= limits::Listeners) std::erase_if(observers, [](const auto &entry) { return entry.expired(); });
        if (observers.size() >= limits::Listeners) throw A2uiStateError(QStringLiteral("Resolver listener limit exceeded"));
        observers.push_back(state->observer);
    }
    if (surface.isDisposed()) { state->stop(); return; }
    state->definitions = surface.componentsModel().changes().subscribe([weak](const ComponentChange &change) {
        if (auto s = weak.lock(); s && !s->disposed) {
            if (change.kind != ComponentChange::Metadata) ++s->generations[change.id];
            if (s->recovery.active()) {
                s->rootDirty = true;
                if (s->root) s->dirty.insert(s->root);
            }
            if (change.id == QLatin1String("root")) s->rootDirty = true;
            const auto instances = s->instances.value(change.id);
            for (auto *node : instances) {
                const auto data = node->d;
                const auto model = s->surface->componentsModel().get(change.id);
                const bool replace = !model || !data->definition || model->type != data->definition->type || model->catalog != data->definition->catalog;
                s->schedule(replace && data->parent ? data->parent.data() : node);
            }
            s->schedule(nullptr);
        }
    });
    state->teardown = connect(&surface, &SurfaceModel::aboutToDispose, this, [weak] { if (auto s = weak.lock()) s->stop(); });
    state->rootDirty = true;
    state->schedule(nullptr);
}
NodeResolver::~NodeResolver() { const auto state = d; state->object = nullptr; state->stop(); }
ComponentNode *NodeResolver::rootNode() const { return d->root; }
SubscriptionStats NodeResolver::subscriptionStats() const { return d->stats(); }
void NodeResolver::dispose() noexcept { const auto state = d; state->stop(); }
Subscription NodeResolver::trackConnection(QMetaObject::Connection connection) {
    const auto state = d;
    if (!connection || state->disposed) { QObject::disconnect(connection); return {}; }
    const auto id = ++state->nextLease; ++state->quickListeners;
    auto lease = std::make_shared<detail::Slot>();
    lease->unlink = [weak = std::weak_ptr<ResolverState>(state), connection, id] {
        QObject::disconnect(connection);
        if (auto owner = weak.lock()) { --owner->quickListeners; owner->connectionLeases.erase(id); }
    };
    state->connectionLeases.emplace(id, lease); return Subscription(lease);
}
NodeResolverDiagnostics NodeResolver::diagnostics() const
{
    return {d->liveCount, d->lastResolved, d->propsEmissions};
}

}
