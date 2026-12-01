// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include "private.h"
#include <algorithm>
#include <atomic>

namespace a2ui::resolution {
ResolverState::~ResolverState() { if (arena) arena->deleteLater(); }
void ResolverState::schedule(ComponentNode *node) {
    if (disposed) return;
    if (node && !node->d->disposed) dirty.insert(node);
    // Path and function bindings also compute in this scheduler. A barrier lets
    // every binding in the current wave finish before assembling/publishing the
    // node snapshots, including when the template-count observer ran first.
    scheduler.enqueue(shared_from_this(), [weak = weak_from_this()] {
        if (auto s = weak.lock(); s && !s->disposed)
            s->scheduler.enqueue(s->flushKey, [weak] { if (auto owner = weak.lock(); owner && !owner->disposed) owner->flush(); }, ReactiveScheduler::Phase::Computation);
    }, ReactiveScheduler::Phase::Computation);
}
ComponentNode *ResolverState::mount(ComponentNode *parent, QString key, QString component, QString scope,
                                   std::optional<qsizetype> index, ComponentNode *old) {
    Q_UNUSED(key);
    if (disposed || !surface) return nullptr;
    const auto previous = old ? old->d : nullptr;
    const auto definition = surface->componentsModel().get(component);
    ComponentNode::NodeState state = definition ? ComponentNode::Resolved : ComponentNode::Pending;
    for (auto *p = parent; p; p = p->d->parent) if (p->componentId() == component && p->dataPath() == scope) { state = ComponentNode::Cyclic; break; }
    if (state == ComponentNode::Resolved && (!definition->catalog || !definition->catalog->api().components().contains(definition->type))) state = ComponentNode::UnknownType;
    if (old && !old->d->disposed && old->d->component == component && old->d->scope == scope && old->d->state == state
        && (!definition || (old->d->definition && old->d->definition->type == definition->type && old->d->definition->catalog == definition->catalog))) {
        if (old->d->definition != definition || dirty.contains(old)) refresh(old);
        return disposed || previous->disposed ? nullptr : old;
    }
    const int depth = parent ? parent->d->depth + 1 : 0;

    if (depth > limits::GraphDepth) throw A2uiRecursionError(QStringLiteral("Node graph depth limit exceeded"));
    if (liveCount >= limits::MountedNodes) throw A2uiStateError(QStringLiteral("Mounted node limit exceeded"));
    auto data = std::make_shared<NodeData>(ReactiveScheduler{});
    data->resolver = shared_from_this(); data->parent = parent; data->component = std::move(component);
    data->scope = std::move(scope); data->index = index; data->state = state; data->depth = depth;
    // Opaque position tokens survive replacement and explicit-list moves.
    // Their storage does not multiply ancestor ids/scopes by fan-out or depth.
    data->instance = old && old->componentId() == data->component && old->dataPath() == data->scope
        ? old->instanceId() : QStringLiteral("instance-%1").arg(++nextInstance);
    static std::atomic<quint64> nextIdentity{0};
    data->unique = QStringLiteral("a2ui-node-%1").arg(++nextIdentity);
    data->type = state == ComponentNode::Pending ? QStringLiteral("Placeholder") : definition ? definition->type : QStringLiteral("Placeholder");
    auto *node = new ComponentNode(data, arena);
    instances[data->component].insert(node); ++liveCount;
    created.push_back(node);
    refresh(node);
    if (disposed || data->disposed) return nullptr;
    // Retire only after the parent's props and model have been redirected.
    if (previous && !previous->disposed && previous->object) {
        previous->retiring = true;
        retired.push_back(previous->object);
    }
    return node;
}
void ResolverState::refresh(ComponentNode *node) {
    auto data = node->d;
    if (disposed || data->disposed || !surface) return;
    if (!data->initial) journal.emplace_back(data);
    dirty.remove(node); ++lastResolved;
    const auto oldProps = data->props; const auto oldMetadata = data->metadata;
    data->definition = surface->componentsModel().get(data->component);
    if (data->state == ComponentNode::Resolved) {
        data->impl = QVariant::fromValue(data->definition->catalog->api().components().value(data->type));
        auto props = GenericBinder::bind(*node);
        if (disposed || data->disposed) return;
        data->props = std::move(props);
    }
    data->metadata = data->state == ComponentNode::Resolved || data->state == ComponentNode::UnknownType ? data->definition->metadata : QVariant{};
    if (!data->initial && (oldProps != data->props || oldMetadata != data->metadata))
        publications.push_back({node, oldProps != data->props, oldMetadata != data->metadata, data->depth});
    data->initial = false;
    reportPlaceholder(node);
}
void ResolverState::reportPlaceholder(ComponentNode *node) {
    if (disposed || !surface) return;
    const auto data = node->d;
    if (data->state != ComponentNode::UnknownType && data->state != ComponentNode::Cyclic) return;
    const auto code = data->state == ComponentNode::Cyclic ? QStringLiteral("CYCLIC_REFERENCE") : QStringLiteral("UNKNOWN_COMPONENT_TYPE");
    const auto key = code + QLatin1Char(':') + data->component
        + (data->state == ComponentNode::Cyclic ? QLatin1Char('@') + data->scope : QString{});
    const quint64 generation = generations.value(data->component);
    if (reported.contains(key) && reported.value(key) == generation) return;
    reported.insert(key, generation);
    surface->report({QStringLiteral("IntegrityError"), code,
                     QStringLiteral("Cannot resolve component: ") + data->component, {}, {}, {}, {}});
}
void ResolverState::flush() {
    const auto self = shared_from_this();
    if (!rootDirty && dirty.isEmpty()) return;
    detail::EvaluationPassScope pass(surface ? detail::SurfaceAccess::lifetime(*surface).lock() : nullptr);
    if (recovery.active()) dirty.unite(std::exchange(retryDirty, {}));
    lastResolved = 0;
    const auto before = root;
    try {
        if (std::exchange(rootDirty, false)) {
            if (surface->componentsModel().get(QStringLiteral("root"))) {
                auto *mounted = mount(nullptr, {}, QStringLiteral("root"), QStringLiteral("/"), {}, root);
                if (disposed) return;
                root = mounted;
            }
            else {
                if (root) { root->d->retiring = true; retired.push_back(root); }
                root = nullptr;
            }
        }
        auto nodes = dirty.values();
        std::sort(nodes.begin(), nodes.end(), [](auto *a, auto *b) { return a->d->depth < b->d->depth; });
        for (auto *node : nodes) {
            bool retiring = false;
            for (auto *p = node; p; p = p->d->parent)
                if (p->d->retiring || p->d->disposed) { retiring = true; break; }
            if (!disposed && !retiring && dirty.contains(node)) refresh(node);
        }
    } catch (...) {
        const auto error = std::current_exception();
        rollback(before);
        failed(error);
        return;
    }
    if (disposed) return;
    // Commit only after every bind/mount in the generation has succeeded.
    journal.clear();
    created.clear();
    for (const auto &endpoint : deactivate) endpoint->active = false;
    deactivate.clear();
    recovery.reset();
    retryDirty.clear();
    const auto updates = std::exchange(listUpdates, {});
    for (const auto &update : updates) {
        if (disposed) return;
        if (update.list) update.list->reconcile(update.nodes);
    }
    auto retirement = std::exchange(retired, {});
    for (auto *node : retirement) retire(node);
    if (disposed) return;
    auto ready = std::exchange(publications, {});
    std::stable_sort(ready.begin(), ready.end(), [](const auto &a, const auto &b) { return a.depth > b.depth; });
    for (const auto &p : ready) {
        if (disposed) return;
        if (!p.node || p.node->disposed()) continue;
        if (p.props) ++propsEmissions;
        if (p.props) emit p.node->propsChanged();
        if (disposed) return;
        if (p.node && !p.node->disposed() && p.metadata) emit p.node->metadataChanged();
    }
    if (!disposed && object && before != root) emit object->rootNodeChanged();
}
void NodeBackup::restore()
{
    data->definition = std::move(definition);
    data->impl = std::move(impl);
    data->metadata = std::move(metadata);
    data->props = std::move(props);
    data->checks = std::move(checks);
    data->childSlots = std::move(childSlots);
    data->lists = std::move(lists);
    data->bindings = std::move(bindings);
    data->actions = std::move(actions);
    data->templates = std::move(templates);
}
void ResolverState::rollback(ComponentNode *previous)
{
    if (disposed) return;
    root = previous;
    for (auto *node : retired) node->d->retiring = false;
    retired.clear();
    retryDirty.unite(dirty);
    for (auto it = journal.rbegin(); it != journal.rend(); ++it) {
        if (it->data->object) retryDirty.insert(it->data->object);
        it->restore();
    }
    journal.clear();
    // New parents may reference old published children. Detach those links
    // before retiring the complete set of unpublished allocations.
    for (auto *node : created) {
        node->d->childSlots.clear();
        retryDirty.remove(node);
    }
    const auto partial = std::exchange(created, {});
    for (auto *node : partial) retire(node);
    dirty.clear();
    publications.clear();
    listUpdates.clear();
    deactivate.clear();
}
void ResolverState::failed(std::exception_ptr failure)
{
    if (disposed || !surface) return;
    // A failed initial mount has no template watch left to wake it. Observe
    // committed writes only while recovery is needed, without comparing a full
    // model snapshot on the normal leaf-write path.
    if (!recovery.active()) {
        recovery = surface->dataModel().changes().subscribe([weak = weak_from_this()](const JsonPointer &) {
            if (auto s = weak.lock(); s && !s->disposed) {
                s->rootDirty = true;
                if (s->root) s->dirty.insert(s->root);
                s->schedule(nullptr);
            }
        });
    }
    const auto lifetime = detail::SurfaceAccess::lifetime(*surface).lock();
    if (lifetime && lifetime->evaluationPass) {
        auto &reported = lifetime->evaluationPass->resolverFailures;
        if (reported.contains(this)) return;
        reported.insert(this);
    }
    A2uiErrorInfo info{QStringLiteral("StateError"), QStringLiteral("EXECUTION_ERROR"),
                       QStringLiteral("Node resolution failed"), {}, {}, {}, {}};
    try { std::rethrow_exception(failure); }
    catch (const A2uiError &error) { info.message = error.info().message; }
    catch (const std::exception &error) {
        info.message = QStringLiteral("An error occurred during function execution.");
        detail::SurfaceAccess::warnings(*surface).publish({QStringLiteral("StateError"), QStringLiteral("EXECUTION_ERROR"), QString::fromUtf8(error.what()), {}, {}, {}, {}});
    }
    catch (...) {}
    if (surface && !disposed) surface->report(std::move(info));
}
void ResolverState::retire(ComponentNode *node) {
    const auto data = node->d;
    if (std::exchange(data->disposed, true)) return;
    dirty.remove(node); retryDirty.remove(node); --liveCount;
    auto found = instances.find(data->component);
    if (found != instances.end()) { found->remove(node); if (found->isEmpty()) instances.erase(found); }
    for (const auto &[key, binding] : std::as_const(data->bindings).asKeyValueRange()) { Q_UNUSED(key); if (binding->endpoint) binding->endpoint->active = false; }
    for (const auto &[key, action] : std::as_const(data->actions).asKeyValueRange()) { Q_UNUSED(key); action->active = false; }
    data->bindings.clear(); data->actions.clear(); data->templates.clear();
    data->props.clear();
    data->metadata.clear();
    data->impl.clear();
    data->definition.reset();
    data->checks = {};
    QObject::disconnect(node, SIGNAL(propsChanged()), nullptr, nullptr);
    QObject::disconnect(node, SIGNAL(metadataChanged()), nullptr, nullptr);
    for (auto *list : std::as_const(data->lists)) list->reconcile({});
    const auto children = std::exchange(data->childSlots, {});
    for (auto *child : children) retire(child);
    const auto cleanups = std::exchange(data->cleanups, {});
    for (const auto &cleanup : cleanups) scheduler.invoke(cleanup);
    if (data->object) emit data->object->disposedChanged();
    data->destroyed.publish(0); data->destroyed.dispose();
    if (data->object) emit data->object->disposedOnce();
    while (!data->connectionLeases.empty()) { const auto lease = data->connectionLeases.begin()->second; lease->reset(); }
    if (data->object) data->object->deleteLater();
}
void ResolverState::stop() noexcept {
    const auto self = shared_from_this();
    if (std::exchange(disposed, true)) return;
    definitions.reset(); recovery.reset(); QObject::disconnect(teardown);
    const auto old = root; root = nullptr;
    if (old) retire(old);
    const auto leftovers = instances;
    for (const auto &group : leftovers) for (auto *node : group) retire(node);
    dirty.clear(); retryDirty.clear(); retired.clear(); publications.clear();
    journal.clear(); created.clear(); deactivate.clear(); listUpdates.clear();
    if (object && old) scheduler.invoke([self] { if (self->object) emit self->object->rootNodeChanged(); });
    while (!connectionLeases.empty()) { const auto lease = connectionLeases.begin()->second; lease->reset(); }
}
SubscriptionStats ResolverState::stats() const {
    SubscriptionStats result;
    if (disposed) return result;
    result.dataPaths = recovery.active() ? 1 : 0;
    result.structure = definitions.active() ? 1 : 0; result.quickBridges = quickListeners;
    result.surfaceEvents = teardown ? 1 : 0;
    // Data/function leases belong to this mount, not to other resolvers or the
    // processor's outbound forwarders. Dependency sets deduplicate each binding.
    for (const auto &group : instances) for (auto *node : group) {
        const auto data = node->d;
        result.nodeProps += data->propsListeners; result.nodeMetadata += data->metadataListeners; result.quickBridges += data->quickListeners;
        for (const auto &[key, b] : std::as_const(data->bindings).asKeyValueRange()) {
            Q_UNUSED(key); if (!b->subscription.handle.active()) continue;
            ++result.nodeProps;
            result.dataPaths += b->value.dependencies.paths.size();
            result.functions += b->subscription.handle.functionLeaseCount();
        }
        for (const auto &[key, t] : std::as_const(data->templates).asKeyValueRange()) { Q_UNUSED(key); result.dataPaths += t->subscription.handle.active(); }
    }
    return result;
}
}
