// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include "surface.h"
#include "agentcalls.h"
#include "messageprocessor.h"
#include <core/datamodel/datacontext.h>
#include <core/common/activation.h>
#include <QDateTime>
#include <QRegularExpression>
#include <QPointer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <functional>

namespace a2ui {
QJsonObject ComponentModel::json() const
{
    auto result = properties;
    result.insert(QStringLiteral("id"), id); result.insert(QStringLiteral("component"), type);
    if (metadata.isValid()) result.insert(QStringLiteral("@metadata"), QJsonValue::fromVariant(metadata));
    return result;
}
static void collectReferences(const PropertyPlan &plan, QJsonValue value, const JsonPointer &path,
                              const CatalogApi &api, QList<ComponentReference> &out)
{
    if (plan.kind == PropertyKind::ComponentId) {
        if (value.isString()) out.append({value.toString(), path});
        return;
    }
    if (plan.kind == PropertyKind::ChildList) {
        if (value.isArray()) {
            const auto array = value.toArray();
            for (qsizetype i = 0; i < array.size(); ++i)
                out.append({array[i].toString(), path.child(QString::number(i))});
        } else if (value.isObject()) {
            out.append({value.toObject().value(QStringLiteral("componentId")).toString(),
                        path.child(u"componentId"), true});
        }
        return;
    }
    for (const auto &branch : plan.alternatives) {
        if (api.matches(branch.schema, value)) {
            collectReferences(branch, value, path, api, out);
            return;
        }
    }
    if (value.isArray() && plan.items) {
        const auto array = value.toArray();
        for (qsizetype i = 0; i < array.size(); ++i)
            collectReferences(*plan.items, array[i], path.child(QString::number(i)), api, out);
    }
    if (value.isObject()) {
        const auto object = value.toObject();
        for (auto it = plan.properties.begin(); it != plan.properties.end(); ++it)
            if (object.contains(it.key()))
                collectReferences(it.value(), object.value(it.key()), path.child(it.key()), api, out);
    }
}
QList<ComponentReference> SurfaceComponentsModel::references(const ComponentModel &component)
{
    QList<ComponentReference> result;
    const auto found = component.catalog->api().components().constFind(component.type);
    if (found == component.catalog->api().components().cend()) return result;
    for (auto it = found->properties.begin(); it != found->properties.end(); ++it)
        if (it.key() != QLatin1String("id") && component.properties.contains(it.key()))
            collectReferences(it.value(), component.properties.value(it.key()),
                              JsonPointer{}.child(it.key()), component.catalog->api(), result);
    return result;
}
SurfaceComponentsModel::SurfaceComponentsModel(ReactiveScheduler scheduler) : m_scheduler(std::move(scheduler)), m_changes(m_scheduler) {}
std::optional<ComponentModel> SurfaceComponentsModel::get(QStringView id) const { const auto i = m_components.constFind(id.toString()); if (i == m_components.cend()) return {}; return i.value(); }
static QString allowedText(const QStringList &items) { QStringList quoted; for (const auto &item : items) quoted.append(QLatin1Char('\'') + item + QLatin1Char('\'')); return QLatin1Char('[') + quoted.join(QStringLiteral(", ")) + QLatin1Char(']'); }
static void validateGraph(const QMap<QString, ComponentModel> &graph, const ValidationConfig &config, const QMap<QString, qsizetype> &indices)
{
    QMap<QString, QList<ComponentReference>> edges;
    for (auto it = graph.begin(); it != graph.end(); ++it) edges.insert(it.key(), SurfaceComponentsModel::references(it.value()));
    auto basePath = [&](const QString &id) { return QStringLiteral("/components/") + QString::number(indices.value(id, 0)); };
    auto api = [](const ComponentModel &c) -> const ComponentApi * { const auto found = c.catalog->api().components().constFind(c.type); return found == c.catalog->api().components().cend() ? nullptr : &found.value(); };
    auto parentCheck = [&](const QString &parent, const QString &parentType, const ComponentModel &child) {
        const auto a = api(child);
        if (a && a->allowedParents && !a->allowedParents->contains(parentType)) validationFailure(
            QStringLiteral("Component '%1' (%2) cannot be placed under parent '%3' (%4). Allowed parents: %5.").arg(child.id, child.type, parent, parentType, allowedText(*a->allowedParents)), basePath(child.id), QStringLiteral("UNALLOWED_PARENT"));
    };
    if (graph.contains(QStringLiteral("root"))) parentCheck(QStringLiteral("Surface"), QStringLiteral("Surface"), graph.value(QStringLiteral("root")));
    for (auto it = graph.begin(); it != graph.end(); ++it) {
        const auto p = api(it.value());
        for (const auto &ref : edges.value(it.key())) if (graph.contains(ref.id)) {
            const auto child = graph.value(ref.id);
            if (p && p->allowedChildren && !p->allowedChildren->contains(child.type)) validationFailure(
                QStringLiteral("Container '%1' (%2) cannot contain child '%3' (%4). Allowed children: %5.").arg(it.key(), it->type, child.id, child.type, allowedText(*p->allowedChildren)), basePath(it.key()) + ref.path.toString(), QStringLiteral("UNALLOWED_CHILD"));
            parentCheck(it.key(), it->type, child);
        }
    }
    if (!config.allowMissingRoot && !graph.contains(QStringLiteral("root"))) throw A2uiIntegrityError(QStringLiteral("Missing root component: No component has id='root'"));
    if (!config.allowDanglingReferences) for (auto it = edges.begin(); it != edges.end(); ++it) for (const auto &ref : it.value()) if (!graph.contains(ref.id)) {
        QString field = ref.path.toString().mid(1); field.replace(QRegularExpression(QStringLiteral("/([0-9]+)")), QStringLiteral("[\\1]")); field.replace(QLatin1Char('/'), QLatin1Char('.'));
        throw A2uiIntegrityError(QStringLiteral("Dangling reference: Component '%1' references non-existent component '%2' in field '%3'").arg(it.key(), ref.id, field));
    }
    QSet<QString> active, done, reachable; QMap<QString, int> heights;
    std::function<int(const QString &)> visit = [&](const QString &id) -> int {
        if (active.contains(id)) throw A2uiRecursionError(QStringLiteral("Circular component reference (Circular reference detected) involving component '%1'").arg(id));
        if (done.contains(id)) return heights.value(id);
        active.insert(id); int height = 0;
        // Bound the active stack before descending, including relaxed configs.
        if (active.size() > 51) throw A2uiRecursionError(QStringLiteral("Global recursion limit exceeded: logical depth > 50"));
        for (const auto &ref : edges.value(id)) {
            if (ref.id == id) throw A2uiRecursionError(QStringLiteral("Self-reference detected: ") + id);
            if (graph.contains(ref.id)) height = qMax(height, visit(ref.id) + 1);
        }
        if (height > 50) throw A2uiRecursionError(QStringLiteral("Global recursion limit exceeded: logical depth > 50"));
        active.remove(id); done.insert(id); heights.insert(id, height); return height;
    };
    // All definitions participate, including orphaned and empty-template subgraphs.
    if (graph.contains(QStringLiteral("root"))) visit(QStringLiteral("root"));
    for (auto it = graph.begin(); it != graph.end(); ++it) visit(it.key());
    QList<QString> todo; if (graph.contains(QStringLiteral("root"))) todo.append(QStringLiteral("root"));
    while (!todo.isEmpty()) { const auto id = todo.takeLast(); if (reachable.contains(id)) continue; reachable.insert(id); for (const auto &ref : edges.value(id)) if (graph.contains(ref.id)) todo.append(ref.id); }
    if (!config.allowOrphanComponents && graph.contains(QStringLiteral("root"))) for (auto it = graph.begin(); it != graph.end(); ++it) if (!reachable.contains(it.key())) throw A2uiIntegrityError(QStringLiteral("Component '%1' is not reachable from 'root'").arg(it.key()));
}
void SurfaceComponentsModel::validateComponentsUpdate(const QList<ComponentModel> &batch, const ValidationConfig &config) const
{
    auto graph = m_components; QMap<QString, qsizetype> indices;
    for (qsizetype i = 0; i < batch.size(); ++i) {
        if (indices.contains(batch[i].id)) throw A2uiIntegrityError(QStringLiteral("Duplicate component ID: ") + batch[i].id);
        indices.insert(batch[i].id, i); graph.insert(batch[i].id, batch[i]);
    }
    validateGraph(graph, config, indices);
}
void SurfaceComponentsModel::validateTopology(const ValidationConfig &config) const { validateGraph(m_components, config, {}); }
QList<A2uiErrorInfo> SurfaceComponentsModel::validateReferences(const ValidationConfig &config) const
{
    try { validateTopology(config); return {}; } catch (const A2uiError &e) { return {e.info()}; }
}
void SurfaceComponentsModel::addComponent(ComponentModel c)
{
    if (m_disposed) throw A2uiStateError(QStringLiteral("Components disposed"));
    if (m_components.contains(c.id)) throw A2uiStateError(QStringLiteral("Duplicate component ID: ") + c.id);
    auto id = c.id; m_components.insert(id, std::move(c)); m_changes.publish({ComponentChange::Created, id});
}
void SurfaceComponentsModel::replaceComponents(const QList<ComponentModel> &batch)
{
    if (m_disposed) throw A2uiStateError(QStringLiteral("Components disposed"));
    ReactiveBatch transaction(m_scheduler);
    for (const auto &c : batch) {
        const auto old = get(c.id);
        if (!old) { addComponent(c); continue; }
        if (*old == c) continue;
        if (old->type != c.type || old->catalog != c.catalog) { removeComponent(c.id); addComponent(c); }
        else { m_components.insert(c.id, c); m_changes.publish({old->properties == c.properties ? ComponentChange::Metadata : ComponentChange::Updated, c.id}); }
    }
}
void SurfaceComponentsModel::removeComponent(QStringView id) { if (m_components.remove(id.toString())) m_changes.publish({ComponentChange::Removed, id.toString()}); }
void SurfaceComponentsModel::setMetadata(QString id, QVariant metadata)
{
    validateMetadata(metadata.isValid() ? QJsonValue::fromVariant(metadata) : QJsonValue(QJsonValue::Undefined));
    auto c = get(id); if (!c) throw A2uiStateError(QStringLiteral("Unknown component: ") + id);
    if (c->metadata == metadata) return;
    c->metadata = std::move(metadata);
    m_components.insert(id, *c);
    m_changes.publish({ComponentChange::Metadata, id});
}
static QVariant withExtension(QVariant metadata, QString key, QJsonValue value, bool remove)
{
    auto o = QJsonValue::fromVariant(metadata).toObject(); auto extensions = o.value(QStringLiteral("extensions")).toObject();
    if (remove) extensions.remove(key); else extensions.insert(key, value);
    if (extensions.isEmpty()) return {};
    o.insert(QStringLiteral("extensions"), extensions); validateMetadata(o); return o.toVariantMap();
}
void SurfaceComponentsModel::setExtension(QString id, QString key, QJsonValue value) { auto c = get(id); if (!c) throw A2uiStateError(QStringLiteral("Unknown component: ") + id); setMetadata(id, withExtension(c->metadata, key, value, false)); }
void SurfaceComponentsModel::removeExtension(QStringView id, QStringView key) { auto c = get(id); if (!c) throw A2uiStateError(QStringLiteral("Unknown component: ") + id.toString()); setMetadata(id.toString(), withExtension(c->metadata, key.toString(), {}, true)); }
void SurfaceComponentsModel::dispose() noexcept { m_disposed = true; m_changes.dispose(); m_components.clear(); }
SurfaceModel::SurfaceModel(QString id, QMap<QString, std::shared_ptr<const Catalog>> catalogs, std::optional<QString> defaultCatalog, bool send, HostFunctions host, qsizetype maxDataModelBytes, qsizetype maxEvaluatedTextBytes)
    : m_id(std::move(id)), m_catalogs(std::move(catalogs)), m_default(std::move(defaultCatalog)), m_sendDataModel(send),
      m_data(QJsonObject{}, m_scheduler, {256, limits::ArrayPadding, maxDataModelBytes}), m_components(m_scheduler), m_metadata({}, m_scheduler), m_actions(m_scheduler), m_errors(m_scheduler), m_warnings(m_scheduler), m_host(std::move(host)), m_lifetime(std::make_shared<SurfaceLifetime>())
{
    m_lifetime->owner = this;
    m_scheduler.setComputationScope([weak = std::weak_ptr<SurfaceLifetime>(m_lifetime)]() -> std::shared_ptr<void> {
        const auto lifetime = weak.lock();
        if (!lifetime || !lifetime->owner) return {};
        return std::make_shared<detail::EvaluationPassScope>(lifetime);
    });
    m_lifetime->maxEvaluatedTextBytes = maxEvaluatedTextBytes;
    if (m_default) resolveCatalog(m_default);
    m_scheduler.setErrorHandler([weak = std::weak_ptr<SurfaceLifetime>(m_lifetime)](std::exception_ptr failure) {
        if (auto s = weak.lock(); s && s->owner) {
            // Diagnostics themselves may have throwing listeners. Guard both
            // channels before publishing either, without a recursive warning.
            static thread_local bool reporting = false;
            if (reporting) return;
            struct Guard { bool &flag; ~Guard() { flag = false; } } guard{reporting};
            reporting = true;
            try { std::rethrow_exception(failure); }
            catch (const std::exception &e) {
                detail::SurfaceAccess::warnings(*s->owner).publish({QStringLiteral("Error"), QStringLiteral("EXECUTION_ERROR"), QString::fromUtf8(e.what()), {}, {}, {}, {}});
            } catch (...) {}
            if (s->owner) s->owner->report({QStringLiteral("Error"), QStringLiteral("EXECUTION_ERROR"), QStringLiteral("An error occurred during function execution."), {}, {}, {}, {}});
        }
    });
}
SurfaceModel::~SurfaceModel() { dispose(); }
std::shared_ptr<const Catalog> SurfaceModel::resolveCatalog(std::optional<QString> id) const
{
    if (m_disposed) throw A2uiStateError(QStringLiteral("Surface disposed"));
    if (!id) id = m_default;
    if (!id) throw A2uiCatalogError(QStringLiteral("Surface '%1' has no default catalogId").arg(m_id));
    const auto catalog = m_catalogs.value(*id);
    if (!catalog) throw A2uiCatalogError(QStringLiteral("Catalog not found: %1; Catalog '%1' is not supported by surface '%2'.").arg(*id, m_id));
    return catalog;
}
void SurfaceModel::setMetadata(QVariant value) { if (m_disposed) throw A2uiStateError(QStringLiteral("Surface disposed")); validateMetadata(value.isValid() ? QJsonValue::fromVariant(value) : QJsonValue(QJsonValue::Undefined)); m_metadata.set(value); }
void SurfaceModel::setExtension(QString key, QJsonValue value) { setMetadata(withExtension(metadata(), key, value, false)); }
void SurfaceModel::removeExtension(QStringView key) { setMetadata(withExtension(metadata(), key.toString(), {}, true)); }
void SurfaceModel::report(A2uiErrorInfo error) { if (m_disposed) return; error.surfaceId = m_id; m_errors.publish(std::move(error)); }
SubscriptionStats SurfaceModel::subscriptionStats() const
{
    auto stats = m_data.subscriptionStats();
    stats.functions += m_lifetime->actionSubscriptions;
    stats.structure = m_components.changes().subscriberCount();
    const auto lifetime = m_lifetime;
    for (const auto &weak : lifetime->evaluations) {
        if (auto slot = weak.lock(); slot && slot->active) {
            ++stats.nodeProps;
            stats.functions += slot->functionLeases;
        }
    }
    const auto observers = lifetime->resolverObservers;
    for (const auto &weak : observers) if (auto observer = weak.lock()) {
        const auto mount = observer->snapshot();
        stats.nodeProps += mount.nodeProps; stats.nodeMetadata += mount.nodeMetadata;
        stats.surfaceEvents += mount.surfaceEvents; stats.quickBridges += mount.quickBridges;
    }
    return stats;
}
void SurfaceModel::dispose() noexcept
{
    if (std::exchange(m_disposed, true)) return;
    const QPointer<SurfaceModel> guard(this);
    const auto lifetime = m_lifetime;
    const auto scheduler = m_scheduler;
    lifetime->owner = nullptr;
    setAgentFunctionCaller({});
    finishSurfaceActions(*lifetime);
    const auto evaluations = std::exchange(lifetime->evaluations, {});
    for (const auto &weak : evaluations) {
        if (auto slot = weak.lock()) slot->reset();
    }
    DataContext::releaseSurfaceText(*lifetime);
    if (!guard) return;
    scheduler.invoke([guard] {
        if (guard) emit guard->aboutToDispose();
    });
    if (!guard) return;
    m_components.dispose();
    if (!guard) return;
    m_data.dispose(true);
    if (!guard) return;
    m_metadata.dispose(true);
    if (!guard) return;
    m_actions.dispose();
    if (!guard) return;
    m_errors.dispose();
    if (!guard) return;
    m_warnings.dispose();
    if (!guard) return;
    m_catalogs.clear();
    m_default.reset();
    m_host = {};
    scheduler.invoke([guard] {
        if (guard) emit guard->disposed();
    });
}
SurfaceModel *SurfaceGroupModel::surface(QStringView id)
{
    const auto found = m_surfaces.find(id.toString());
    return found == m_surfaces.end() ? nullptr : found->second.get();
}
const SurfaceModel *SurfaceGroupModel::surface(QStringView id) const
{
    const auto found = m_surfaces.find(id.toString());
    return found == m_surfaces.end() ? nullptr : found->second.get();
}
QStringList SurfaceGroupModel::surfaceIds() const { QStringList ids; for (const auto &[id, surface] : m_surfaces) { Q_UNUSED(surface); ids.append(id); } return ids; }
void SurfaceGroupModel::addSurface(std::unique_ptr<SurfaceModel> surface)
{
    if (m_disposed) throw A2uiStateError(QStringLiteral("Surface group disposed"));
    auto *ptr = surface.get(); const auto id = ptr->id();
    if (m_surfaces.contains(id) || m_removing.contains(id)) throw A2uiIntegrityError(QStringLiteral("Surface already exists: ") + id);
    m_surfaces.emplace(id, std::move(surface)); m_scheduler.invoke([this, ptr] { emit surfaceAdded(ptr); });
}
SurfaceGroupModel::~SurfaceGroupModel() { dispose(); }
void SurfaceGroupModel::deleteSurface(QStringView id)
{
    const auto name = id.toString();
    const auto found = m_surfaces.find(name);
    if (found == m_surfaces.end()) return;
    const QPointer<SurfaceGroupModel> guard(this);
    const auto scheduler = m_scheduler;
    auto removed = std::move(found->second);
    m_surfaces.erase(found);
    m_removing.insert(name);
    scheduler.invoke([guard, name] {
        if (guard) emit guard->surfaceAboutToBeRemoved(name);
    });
    // The extracted surface is independent of the group, which the preceding
    // callback may already have destroyed. Finish its disposal using locals.
    removed->dispose();
    removed.release()->deleteLater();
    scheduler.invoke([guard, name] {
        if (guard) emit guard->surfaceRemoved(name);
    });
    if (guard) guard->m_removing.remove(name);
}
void SurfaceGroupModel::dispose() noexcept
{
    if (std::exchange(m_disposed, true)) return;
    const QPointer<SurfaceGroupModel> guard(this);
    while (guard && !guard->m_surfaces.empty())
        guard->deleteSurface(guard->m_surfaces.begin()->first);
}
}

namespace a2ui {
QMap<QString, QJsonObject> SurfaceModel::resolvedComponents(bool coerceProperties)
{
    detail::EvaluationPassScope pass(m_lifetime);
    QMap<QString, QJsonObject> result;
    // The snapshot under construction retains these generated values too.
    // Keep their leases until the complete result transfers to its caller.
    std::vector<Evaluation> evaluations;
    const auto graph = m_components.snapshot();
    for (auto it = graph.begin(); it != graph.end(); ++it) result.insert(it.key(), it.value().json());
    qsizetype nodes = 0;
    QSet<QPair<QString, QString>> active;
    std::function<void(QString, DataContext, QString, int)> resolve;
    resolve = [&](QString id, DataContext context, QString suffix, int depth) {
        // Snapshots can inspect graphs committed without validation too. Stop
        // at the same ancestor/scope boundary as the living resolver; that
        // resolver owns placeholder diagnostics, so do not report them twice.
        const auto key = qMakePair(id, context.path().toString());
        if (active.contains(key)) return;
        if (depth > 50 || ++nodes > limits::MountedNodes) throw A2uiRecursionError(QStringLiteral("Resolved node limit exceeded"));
        active.insert(key);
        const auto cleanup = qScopeGuard([&] { active.remove(key); });
        const auto found = graph.constFind(id); if (found == graph.cend()) return;
        const auto catalog = found->catalog; const auto api = catalog->api().components().constFind(found->type);
        if (api == catalog->api().components().cend()) return;
        auto output = found->json();
        std::function<QJsonValue(const PropertyPlan &, QJsonValue)> bind;
        bind = [&](const PropertyPlan &p, QJsonValue value) -> QJsonValue {
            if (p.kind == PropertyKind::Action || p.kind == PropertyKind::CheckRules) return value;
            if (p.kind == PropertyKind::ComponentId) { resolve(value.toString(), context, suffix, depth + 1); return value; }
            if (p.kind == PropertyKind::ChildList) {
                if (value.isArray()) for (const auto &v : value.toArray()) resolve(v.toString(), context, suffix, depth + 1);
                else if (value.isObject()) {
                    const auto child = value.toObject(); const auto path = child.value(QStringLiteral("path")).toString(); const auto items = context.get(path).toArray();
                    for (qsizetype i = 0; i < items.size(); ++i) resolve(child.value(QStringLiteral("componentId")).toString(), context.nested(path).nested(QString::number(i), i), suffix + QLatin1Char('_') + QString::number(i), depth + 1);
                }
                return value;
            }
            if (p.kind == PropertyKind::DynamicValue && !p.alternatives.isEmpty())
                for (const auto &branch : p.alternatives) if (catalog->api().matches(branch.schema, value)) return bind(branch, value);
            if (p.kind != PropertyKind::Literal) {
                const auto evaluated = context.resolveDynamicValue(value, {EvaluationUse::Binding, Caller::Renderer, false,
                    coerceProperties ? DataContext::coercionFor(p.kind) : EvaluationCoercion::None});
                if (evaluated.failure) return QJsonValue(QJsonValue::Null);
                evaluations.push_back(evaluated);
                return evaluated.value;
            }
            for (const auto &branch : p.alternatives) if (catalog->api().matches(branch.schema, value)) return bind(branch, value);
            if (value.isObject()) {
                auto object = value.toObject();
                for (auto it = p.properties.begin(); it != p.properties.end(); ++it) if (object.contains(it.key())) object.insert(it.key(), bind(it.value(), object.value(it.key())));
                return object;
            }
            if (value.isArray() && p.items) { auto array = value.toArray(); for (qsizetype i = 0; i < array.size(); ++i) array[i] = bind(*p.items, array[i]); return array; }
            return value;
        };
        for (auto it = api->properties.begin(); it != api->properties.end(); ++it) if (found->properties.contains(it.key())) output.insert(it.key(), bind(it.value(), found->properties.value(it.key())));
        if (api->checkable) {
            const auto checks = context.evaluateChecks(found->properties.value(QStringLiteral("@checks")).toArray());
            for (auto it = checks.begin(); it != checks.end(); ++it) output.insert(it.key(), it.value());
        }
        result.insert(id + suffix, output);
    };
    if (!m_disposed && graph.contains(QStringLiteral("root"))) resolve(QStringLiteral("root"), DataContext(m_data, {}, *this), {}, 0);
    return result;
}
}
