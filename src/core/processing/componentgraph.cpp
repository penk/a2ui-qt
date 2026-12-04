// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "componentgraph.h"
#include <QJsonArray>
#include <QRegularExpression>

namespace a2ui::detail {
void ComponentGraph::validateUpdate(const SurfaceComponentsModel &model, const QList<ComponentModel> &batch,
                                    const ValidationConfig &config, bool indexScope)
{
    QSet<QString> ids;
    for (qsizetype i = 0; i < batch.size(); ++i) {
        if (ids.contains(batch[i].id)) throw A2uiIntegrityError(QStringLiteral("Duplicate component ID: ") + batch[i].id);
        ids.insert(batch[i].id);
    }
    if (!model.m_graph) model.m_graph = std::make_shared<ComponentGraph>();
    if (model.m_graph->synchronize(model)) {
        model.m_graph->validate(batch, config, indexScope);
    } else {
        model.m_graph.reset();
        validateUnindexed(model, batch, config, indexScope);
    }
}
ComponentGraph::Transaction::~Transaction()
{
    for (auto it = undo.rbegin(); it != undo.rend(); ++it) (*it)();
    // Discard placeholders no longer referenced, including ones from a refused
    // batch. Node addresses remain stable for the entire transaction.
    for (const auto &id : touched) {
        const auto found = graph.m_nodes.find(id);
        if (found != graph.m_nodes.end() && !found->second.definition && found->second.incoming.empty())
            graph.m_nodes.erase(found);
    }
}
void ComponentGraph::Transaction::addIncoming(Node &node, const QString &parent, qsizetype position)
{
    if (!node.incoming.contains(parent)) {
        undo.emplace_back([&node, parent] { node.incoming.erase(parent); });
        node.incoming.try_emplace(parent);
    }
    member(node.incoming.at(parent), position, true);
}
void ComponentGraph::Transaction::removeIncoming(Node &node, const QString &parent, qsizetype position)
{
    auto &positions = node.incoming.at(parent);
    member(positions, position, false);
    if (positions.empty()) {
        auto saved = std::make_shared<decltype(node.incoming)::node_type>();
        undo.emplace_back([&node, saved] { node.incoming.insert(std::move(*saved)); });
        *saved = node.incoming.extract(parent);
    }
}
std::shared_ptr<const ComponentGraph::Definition> ComponentGraph::definition(const ComponentModel &component)
{
    auto result = std::make_shared<Definition>();
    result->component = component;
    result->edges = SurfaceComponentsModel::references(component);
    QList<QJsonValue> todo{component.properties};
    while (!todo.isEmpty()) {
        const auto value = todo.takeLast();
        if (value.isObject()) {
            const auto object = value.toObject();
            if (object.value(QStringLiteral("@call")) == QLatin1String("@index")) result->index = true;
            for (const auto &child : object) todo.append(child);
        } else if (value.isArray()) for (const auto &child : value.toArray()) todo.append(child);
    }
    return result;
}
static const ComponentApi *api(const ComponentModel &component)
{
    const auto &components = component.catalog->api().components();
    const auto found = components.constFind(component.type);
    return found == components.cend() ? nullptr : &found.value();
}
bool ComponentGraph::composition(const ComponentModel &parent, const ComponentModel &child)
{
    const auto *p = api(parent), *c = api(child);
    return (!p || !p->allowedChildren || p->allowedChildren->contains(child.type))
        && (!c || !c->allowedParents || c->allowedParents->contains(parent.type));
}
void ComponentGraph::edge(const Edge &edge, bool attach, Transaction &t)
{
    const auto &[parentId, position] = edge;
    auto &parent = m_nodes.at(parentId);
    const auto &reference = parent.definition->edges[position];
    t.touched.insert(reference.id);
    auto &child = m_nodes[reference.id];
    const int delta = attach ? 1 : -1;
    if (attach) t.addIncoming(child, parentId, position);
    else t.removeIncoming(child, parentId, position);
    if (!child.definition) t.member(m_dangling, edge, attach);
    else {
        if (!composition(parent.definition->component, child.definition->component))
            t.member(m_compositionErrors, edge, attach);
        t.set(parent.childHeights[child.height], parent.childHeights[child.height] + delta);
    }
    t.set(child.reachableInputs, child.reachableInputs + delta * int(parent.reachable));
    if (!reference.collection) t.set(child.normalInputs, child.normalInputs + delta * int(parent.normal));
}
bool ComponentGraph::update(const std::map<QString, std::shared_ptr<const Definition>> &changes, Transaction &t)
{
    std::set<Edge> before, after;
    std::set<QString> heights, reachabilitySeeds;
    // Detach precisely the outgoing edges of changed definitions and the
    // incoming edges whose target definition changes (including dangling ones).
    for (const auto &[id, replacement] : changes) {
        t.touched.insert(id);
        const auto &node = m_nodes[id];
        if (node.definition)
            for (qsizetype i = 0; i < node.definition->edges.size(); ++i) before.emplace(id, i);
        if (replacement)
            for (qsizetype i = 0; i < replacement->edges.size(); ++i) after.emplace(id, i);
        for (const auto &[parent, positions] : node.incoming) {
            for (const auto i : positions) before.emplace(parent, i);
            if (!changes.contains(parent))
                for (const auto i : positions) after.emplace(parent, i);
        }
        heights.insert(id); reachabilitySeeds.insert(id);
    }
    for (const auto &e : before) {
        heights.insert(e.first);
        reachabilitySeeds.insert(m_nodes.at(e.first).definition->edges[e.second].id);
        edge(e, false, t);
    }
    for (const auto &[id, replacement] : changes) {
        auto &node = m_nodes.at(id);
        changeNode(id, node, t, [&] { t.set(node.definition, replacement); });
    }
    for (const auto &e : after) {
        heights.insert(e.first);
        reachabilitySeeds.insert(m_nodes.at(e.first).definition->edges[e.second].id);
        edge(e, true, t);
    }
    // A histogram avoids rescanning a wide parent's other children when just
    // one child arrives or changes height. Cycles increase their height until
    // saturated height 51; no unbounded DFS stack. Allow temporary overflow
    // to settle: a batch can add a back edge while cutting its former path.
    while (!heights.empty()) {
        const auto id = *heights.begin(); heights.erase(heights.begin());
        auto &node = m_nodes.at(id);
        int height = 0;
        if (node.definition)
            for (int i = 51; i >= 0; --i) if (node.childHeights[i]) { height = qMin(i + 1, 51); break; }
        if (height == node.height) continue;
        for (const auto &[parentId, positions] : node.incoming) {
            auto &parent = m_nodes.at(parentId);
            if (node.definition) {
                t.set(parent.childHeights[node.height], parent.childHeights[node.height] - int(positions.size()));
                t.set(parent.childHeights[height], parent.childHeights[height] + int(positions.size()));
            }
            heights.insert(parentId);
        }
        t.set(m_overdepth, m_overdepth + int(height > 50) - int(node.height > 50));
        t.set(node.height, height);
    }
    if (m_overdepth) return false;
    // The topology is now a DAG. Count rooted incoming edges, separately for
    // all edges and for paths without a collection boundary (@index scope).
    // A removed edge can affect descendants, but never unrelated definitions.
    // Parents precede children in a DAG when ordered by descending height.
    // This prevents transient reachability from bouncing through shared paths.
    std::set<std::pair<int, QString>, std::greater<>> reachability;
    for (const auto &id : reachabilitySeeds) reachability.emplace(m_nodes.at(id).height, id);
    while (!reachability.empty()) {
        const auto id = reachability.begin()->second; reachability.erase(reachability.begin());
        auto &node = m_nodes.at(id);
        const bool root = id == QLatin1String("root") && bool(node.definition);
        const bool reachable = bool(node.definition) && (root || node.reachableInputs > 0);
        const bool normal = bool(node.definition) && (root || node.normalInputs > 0);
        const int rootedDelta = int(reachable) - int(node.reachable);
        const int normalDelta = int(normal) - int(node.normal);
        if (!rootedDelta && !normalDelta) continue;
        changeNode(id, node, t, [&] { t.set(node.reachable, reachable); t.set(node.normal, normal); });
        if (!node.definition) continue;
        for (const auto &reference : node.definition->edges) {
            auto &child = m_nodes.at(reference.id);
            t.set(child.reachableInputs, child.reachableInputs + rootedDelta);
            if (!reference.collection) t.set(child.normalInputs, child.normalInputs + normalDelta);
            reachability.emplace(child.height, reference.id);
        }
    }
    return true;
}
bool ComponentGraph::synchronize(const SurfaceComponentsModel &model)
{
    std::map<QString, std::shared_ptr<const Definition>> changes;
    if (!m_initialized) {
        const auto snapshot = model.snapshot();
        for (auto it = snapshot.cbegin(); it != snapshot.cend(); ++it) changes.emplace(it.key(), definition(it.value()));
    } else for (const auto &id : m_dirty) {
        const auto component = model.get(id);
        changes.emplace(id, component ? definition(*component) : nullptr);
    }
    Transaction t(*this);
    if (!update(changes, t)) return false;
    t.commit();
    m_initialized = true;
    m_dirty.clear();
    return true;
}
bool ComponentGraph::accepts(const QList<ComponentModel> &batch, const ValidationConfig &config, bool indexScope)
{
    std::map<QString, std::shared_ptr<const Definition>> changes;
    for (const auto &component : batch) changes.emplace(component.id, definition(component));
    Transaction t(*this);
    if (!update(changes, t)) return false;
    const auto root = m_nodes.find(QStringLiteral("root"));
    const bool hasRoot = root != m_nodes.end() && bool(root->second.definition);
    if (hasRoot) {
        const auto *a = api(root->second.definition->component);
        if (a && a->allowedParents && !a->allowedParents->contains(QStringLiteral("Surface"))) return false;
    }
    return m_compositionErrors.empty() && (config.allowMissingRoot || hasRoot)
        && (config.allowDanglingReferences || m_dangling.empty())
        && (config.allowOrphanComponents || !hasRoot || m_orphans.empty())
        && (!indexScope || !m_indexErrors);
}
static QString allowedText(const QStringList &items)
{
    QStringList quoted;
    for (const auto &item : items) quoted.append(QLatin1Char('\'') + item + QLatin1Char('\''));
    return QLatin1Char('[') + quoted.join(QStringLiteral(", ")) + QLatin1Char(']');
}
void ComponentGraph::diagnose(const ValidationConfig &config, const QMap<QString, qsizetype> &indices,
                              bool indexScope, bool topology) const
{
    const auto basePath = [&](const QString &id) { return QStringLiteral("/components/") + QString::number(indices.value(id, 0)); };
    const auto parentCheck = [&](const QString &parent, const QString &type, const ComponentModel &child) {
        const auto *a = api(child);
        if (a && a->allowedParents && !a->allowedParents->contains(type))
            validationFailure(QStringLiteral("Component '%1' (%2) cannot be placed under parent '%3' (%4). Allowed parents: %5.")
                .arg(child.id, child.type, parent, type, allowedText(*a->allowedParents)), basePath(child.id), QStringLiteral("UNALLOWED_PARENT"));
    };
    const auto root = m_nodes.find(QStringLiteral("root"));
    const bool hasRoot = root != m_nodes.end() && bool(root->second.definition);
    if (hasRoot) parentCheck(QStringLiteral("Surface"), QStringLiteral("Surface"), root->second.definition->component);
    // Ordered error sets preserve the full validator's parent/edge order,
    // including the precedence of allowedChildren over allowedParents.
    if (!m_compositionErrors.empty()) {
        const auto &[id, position] = *m_compositionErrors.begin();
        const auto &parent = *m_nodes.at(id).definition;
        const auto &ref = parent.edges[position];
        const auto &child = m_nodes.at(ref.id).definition->component;
        const auto *a = api(parent.component);
        if (a && a->allowedChildren && !a->allowedChildren->contains(child.type))
            validationFailure(QStringLiteral("Container '%1' (%2) cannot contain child '%3' (%4). Allowed children: %5.")
                .arg(id, parent.component.type, child.id, child.type, allowedText(*a->allowedChildren)),
                basePath(id) + ref.path.toString(), QStringLiteral("UNALLOWED_CHILD"));
        parentCheck(id, parent.component.type, child);
    }
    if (!config.allowMissingRoot && !hasRoot)
        throw A2uiIntegrityError(QStringLiteral("Missing root component: No component has id='root'"));
    if (!config.allowDanglingReferences && !m_dangling.empty()) {
        const auto &[id, position] = *m_dangling.begin();
        const auto &ref = m_nodes.at(id).definition->edges[position];
        QString field = ref.path.toString().mid(1);
        field.replace(QRegularExpression(QStringLiteral("/([0-9]+)")), QStringLiteral("[\\1]"));
        field.replace(QLatin1Char('/'), QLatin1Char('.'));
        throw A2uiIntegrityError(QStringLiteral("Dangling reference: Component '%1' references non-existent component '%2' in field '%3'").arg(id, ref.id, field));
    }
    if (!topology) {
        // Only a cyclic/over-depth candidate needs this diagnostic traversal.
        // It uses indexed definitions/edges directly, without a candidate copy,
        // and preserves the historical DFS error when faults coexist. Work is
        // bounded by the admitted graph and the 51-entry active stack.
        QSet<QString> active, done;
        QMap<QString, int> heights;
        std::function<int(const QString &)> visit = [&](const QString &id) {
            if (active.contains(id)) throw A2uiRecursionError(QStringLiteral("Circular component reference (Circular reference detected) involving component '%1'").arg(id));
            if (done.contains(id)) return heights.value(id);
            active.insert(id);
            int height = 0;
            if (active.size() > 51) throw A2uiRecursionError(QStringLiteral("Global recursion limit exceeded: logical depth > 50"));
            for (const auto &ref : m_nodes.at(id).definition->edges) {
                if (ref.id == id) throw A2uiRecursionError(QStringLiteral("Self-reference detected: ") + id);
                const auto child = m_nodes.find(ref.id);
                if (child != m_nodes.end() && child->second.definition) height = qMax(height, visit(ref.id) + 1);
            }
            if (height > 50) throw A2uiRecursionError(QStringLiteral("Global recursion limit exceeded: logical depth > 50"));
            active.remove(id); done.insert(id); heights.insert(id, height);
            return height;
        };
        if (hasRoot) visit(QStringLiteral("root"));
        for (const auto &[id, node] : m_nodes) if (node.definition) visit(id);
        // Reaching here indicates an index invariant error, never a reason to
        // turn a possibly invalid candidate into an accepted update.
        throw A2uiStateError(QStringLiteral("Component graph depth index is inconsistent"));
    }
    if (!config.allowOrphanComponents && hasRoot && !m_orphans.empty())
        throw A2uiIntegrityError(QStringLiteral("Component '%1' is not reachable from 'root'").arg(*m_orphans.begin()));
    if (indexScope && m_indexErrors)
        validationFailure(QStringLiteral("@index function can only be evaluated inside a collection template iteration scope."));
}
void ComponentGraph::validate(const QList<ComponentModel> &batch, const ValidationConfig &config, bool indexScope)
{
    std::map<QString, std::shared_ptr<const Definition>> changes;
    QMap<QString, qsizetype> indices;
    for (qsizetype i = 0; i < batch.size(); ++i) {
        changes.emplace(batch[i].id, definition(batch[i]));
        indices.insert(batch[i].id, i);
    }
    Transaction t(*this);
    const bool topology = update(changes, t);
    diagnose(config, indices, indexScope, topology);
}
void ComponentGraph::validateUnindexed(const SurfaceComponentsModel &model, const QList<ComponentModel> &batch,
                                      const ValidationConfig &config, bool indexScope)
{
    // A caller can install cyclic definitions directly or with validation
    // disabled, then submit a repairing batch. Build that candidate once;
    // no assumption about the old graph's topology is valid in this case.
    ComponentGraph graph;
    std::map<QString, std::shared_ptr<const Definition>> changes;
    const auto snapshot = model.snapshot();
    for (auto it = snapshot.cbegin(); it != snapshot.cend(); ++it) changes.emplace(it.key(), definition(it.value()));
    QMap<QString, qsizetype> indices;
    for (qsizetype i = 0; i < batch.size(); ++i) {
        changes.insert_or_assign(batch[i].id, definition(batch[i]));
        indices.insert(batch[i].id, i);
    }
    Transaction t(graph);
    const bool topology = graph.update(changes, t);
    graph.diagnose(config, indices, indexScope, topology);
}

}
