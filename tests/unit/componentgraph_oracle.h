// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Frozen pre-incremental validator and @index traversal. Test-only oracle;
// intentionally independent of the index and its cached summaries.
#pragma once
#include <core/processing/surface.h>
#include <QRegularExpression>
#include <QJsonArray>
namespace graph_oracle {
using namespace a2ui;
static QString allowedText(const QStringList &items) { QStringList quoted; for (const auto &item : items) quoted.append(QLatin1Char('\'') + item + QLatin1Char('\'')); return QLatin1Char('[') + quoted.join(QStringLiteral(", ")) + QLatin1Char(']'); }
static void fullGraphOracle(const QMap<QString, ComponentModel> &graph, const ValidationConfig &config, const QMap<QString, qsizetype> &indices)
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
static void indexScope(const QMap<QString, ComponentModel> &graph)
{
        QSet<QPair<QString, bool>> visited;
        QList<QPair<QString, bool>> todo{{QStringLiteral("root"), false}};
        while (!todo.isEmpty()) {
            const auto scope = todo.takeLast();
            if (visited.contains(scope) || !graph.contains(scope.first)) continue;
            visited.insert(scope);
            const auto component = graph.value(scope.first);
            if (!scope.second) {
                QList<QJsonValue> values{component.properties};
                while (!values.isEmpty()) {
                    const auto value = values.takeLast();
                    if (value.isObject()) {
                        const auto o = value.toObject();
                        if (o.value(QStringLiteral("@call")) == QLatin1String("@index")) validationFailure(QStringLiteral("@index function can only be evaluated inside a collection template iteration scope."));
                        for (const auto &child : o) values.append(child);
                    } else if (value.isArray()) for (const auto &child : value.toArray()) values.append(child);
                }
            }
            for (const auto &ref : SurfaceComponentsModel::references(component)) todo.append({ref.id, scope.second || ref.collection});
        }
}
// Keep the candidate and the exception boundary in the same frame. With
// GCC ASan, unwinding through a forwarding lambda that owns a by-value map
// argument can strand fake-stack frames until that size class is exhausted.
// The full-graph algorithm above deliberately remains independent and frozen.
static std::optional<A2uiErrorInfo> validate(const QMap<QString, ComponentModel> &source,
                                          const QList<ComponentModel> &batch,
                                          const ValidationConfig &config, bool scope)
{
    auto graph = source;
    QMap<QString, qsizetype> indices;
    try {
        for (qsizetype i = 0; i < batch.size(); ++i) {
            if (indices.contains(batch[i].id)) throw A2uiIntegrityError(QStringLiteral("Duplicate component ID: ") + batch[i].id);
            indices.insert(batch[i].id, i);
            graph.insert(batch[i].id, batch[i]);
        }
        fullGraphOracle(graph, config, indices);
        if (scope) indexScope(graph);
    } catch (const A2uiError &error) {
        return error.info();
    }
    return {};
}
}
