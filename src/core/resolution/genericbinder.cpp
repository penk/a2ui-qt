// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "private.h"
#include <QJsonArray>
#include <cmath>

namespace a2ui {
using namespace resolution;
static QVariant literal(QJsonValue value) {
    if (value.isUndefined()) return {};
    if (value.isNull()) return QVariant::fromValue(nullptr);
    if (value.isDouble()) {
        const double n = value.toDouble();
        if (std::abs(n) <= 9007199254740991.0 && std::trunc(n) == n) return QVariant::fromValue(qint64(n));
    }
    return value.toVariant();
}
template<typename T>
static void pruneEntries(QMap<QString, T> &entries, const QSet<QString> &used)
{
    QStringList unused;
    for (auto it = entries.cbegin(); it != entries.cend(); ++it)
        if (!used.contains(it.key())) unused.append(it.key());
    for (const auto &key : unused) entries.remove(key);
}
static std::shared_ptr<BoundValue> bindValue(const std::shared_ptr<NodeData> &data,
                                           const std::shared_ptr<ResolverState> &resolver,
                                           ComponentNode *node, const DataContext &context,
                                           const QString &path, QJsonValue payload,
                                           PropertyKind kind, EvaluationUse use,
                                           const PropertyPlan *valuePlan = nullptr)
{
    const auto weakData = std::weak_ptr<NodeData>(data);
    auto entry = data->bindings.value(path);
    const auto valueSchema = valuePlan ? valuePlan->schema : QJsonValue(QJsonValue::Undefined);
    if (!entry || entry->payload != payload || entry->kind != kind || entry->valueSchema != valueSchema) {
        if (entry && entry->endpoint) resolver->deactivate.push_back(entry->endpoint);
        auto replacement = std::make_shared<BoundValue>();
        replacement->payload = payload;
        replacement->kind = kind; replacement->use = use;
        replacement->valueSchema = valueSchema;
        if (payload.isObject() && payload.toObject().value(QStringLiteral("@path")).isString()) {
            replacement->endpoint = std::make_shared<Endpoint>(node, context);
            replacement->endpoint->path = payload.toObject().value(QStringLiteral("@path")).toString();
        }
        const auto weak = std::weak_ptr<BoundValue>(replacement);
        EvaluationOptions options{use, Caller::Renderer, false, DataContext::coercionFor(kind)};
        if (valuePlan) {
            options.valuePlan = std::make_shared<const PropertyPlan>(*valuePlan);
            options.valueCatalog = data->definition->catalog;
            options.errorContext = QStringLiteral("Property '%1': ").arg(path);
        }
        replacement->subscription = context.subscribeDynamicValue(payload, options,
            [weak, weakData](const Evaluation &value) {
                if (auto b = weak.lock()) {
                    const bool changed = b->value != value;
                    b->value = value;
                    if (auto n = weakData.lock(); n && !n->initial && !n->disposed && changed)
                        if (auto r = n->resolver.lock()) r->schedule(n->object);
                }
            });
        if (resolver->disposed || data->disposed) {
            replacement->subscription.handle.reset();
            return replacement;
        }
        replacement->value = replacement->subscription.value();
        entry = std::move(replacement);
        data->bindings.insert(path, entry);
    }
    return entry;
}
QVariantMap GenericBinder::bind(ComponentNode &node) {
    const auto data = node.d;
    const auto resolver = data->resolver.lock();
    if (!resolver || resolver->disposed || !resolver->surface || !data->definition) return {};
    const auto catalog = data->definition->catalog;
    const auto &api = catalog->api().components().value(data->type);
    const DataContext context(resolver->surface->dataModel(), JsonPointer::parse(data->scope), *resolver->surface, data->index);
    const auto weakData = std::weak_ptr<NodeData>(data);
    QSet<QString> usedBindings, usedActions, usedTemplates, usedLists;
    QMap<QString, ComponentNode *> childSlots;
    QMap<QString, QList<ChildListModel::Entry>> lists;
    QVariantMap normalized;
    QJsonArray checkRules;
    auto binding = [&](QString path, QJsonValue payload, PropertyKind kind, EvaluationUse use,
                       const PropertyPlan *valuePlan = nullptr) {
        usedBindings.insert(path);
        return bindValue(data, resolver, &node, context, path, std::move(payload), kind, use, valuePlan);
    };
    auto child = [&](QString key, QString component, QString scope, std::optional<qsizetype> index) -> QVariant {
        auto *mounted = resolver->mount(&node, key, component, scope, index, data->childSlots.value(key));
        if (mounted) childSlots.insert(key, mounted);
        return QVariant::fromValue(mounted);
    };
    std::function<QVariant(const PropertyPlan &, QJsonValue, QString, int)> walk;
    walk = [&](const PropertyPlan &plan, QJsonValue payload, QString path, int depth) -> QVariant {
        if (resolver->disposed || data->disposed) return {};
        if (depth > limits::GraphDepth) throw A2uiRecursionError(QStringLiteral("Binder property depth limit exceeded"));
        auto kind = plan.kind;
        if (kind == PropertyKind::Literal && plan.items && plan.items->kind == PropertyKind::ComponentId)
            kind = PropertyKind::ChildList;
        // Inline primitive + binding/call unions carry their coercion in the
        // schema, even when the catalog plan's common kind is DynamicValue.
        if (kind == PropertyKind::DynamicValue && !plan.dynamicUnion && !plan.alternatives.isEmpty()) {
            QSet<QString> primitiveTypes;
            bool other = false;
            for (const auto &branch : plan.alternatives) {
                if (branch.kind != PropertyKind::Literal) continue;
                const auto type = branch.schema.toObject().value(QStringLiteral("type")).toString();
                if (type == QLatin1String("null")) continue;
                if (type.isEmpty()) other = true; else primitiveTypes.insert(type);
            }
            if (!other && primitiveTypes == QSet<QString>{QStringLiteral("boolean")}) kind = PropertyKind::DynamicBoolean;
            if (!other && !primitiveTypes.isEmpty() && (primitiveTypes - QSet<QString>{QStringLiteral("number"), QStringLiteral("integer")}).isEmpty()) kind = PropertyKind::DynamicNumber;
        }
        if (kind >= PropertyKind::DynamicString && kind <= PropertyKind::DynamicValue) {
            const auto b = binding(path, payload, kind, EvaluationUse::Binding, plan.dynamicUnion ? &plan : nullptr);
            if (resolver->disposed || data->disposed) return {};
            const auto value = b->value.value;
            if (b->endpoint) { WritableBinding out; out.value = value; out.endpoint = b->endpoint; return QVariant::fromValue(out); }
            return QVariant::fromValue(ResolvedBinding{value});
        }
        if (kind == PropertyKind::Action) {
            usedActions.insert(path);
            auto e = data->actions.value(path);
            if (!e || e->action != payload.toObject()) {
                if (e) resolver->deactivate.push_back(e);
                e = std::make_shared<Endpoint>(&node, context); e->action = payload.toObject();
                data->actions.insert(path, e);
            }
            NodeAction action; action.endpoint = e; return QVariant::fromValue(action);
        }
        if (kind == PropertyKind::ComponentId) return child(path, payload.toString(), data->scope, data->index);
        if (kind == PropertyKind::ChildList) {
            usedLists.insert(path);
            if (!data->lists.contains(path)) data->lists.insert(path, new ChildListModel(&node));
            auto *model = data->lists.value(path);
            model->m_owner = &node;
            QVariantList values; QList<ChildListModel::Entry> nodes;
            auto listChild = [&](const QString &key, const QString &component, const QString &scope,
                                 std::optional<qsizetype> index) {
                ComponentNode *mounted = nullptr;
                if (!resolver->onDemand || data->childSlots.contains(key)) {
                    mounted = child(key, component, scope, index).value<ComponentNode *>();
                    if (mounted && resolver->onDemand) mounted->d->lazy = true;
                }
                nodes.append(model->prepare(key, component, scope, index, mounted));
                if (!resolver->onDemand) values.append(QVariant::fromValue(mounted));
            };
            if (payload.isArray()) {
                QHash<QString, int> occurrences;
                for (const auto &id : payload.toArray()) {
                    const QString name = id.toString();
                    const auto key = path + QStringLiteral("/id:%1:%2:%3").arg(name.size()).arg(name).arg(occurrences[name]++);
                    listChild(key, name, data->scope, data->index);
                }
            } else {
                const auto spec = payload.toObject(); const auto templatePath = spec.value(QStringLiteral("path")).toString();
                usedTemplates.insert(path);
                auto watch = data->templates.value(path);
                if (!watch || watch->path != templatePath) {
                    auto next = std::make_shared<TemplateWatch>(); next->path = templatePath;
                    next->count = context.get(templatePath).toArray().size();
                    const auto weak = std::weak_ptr<TemplateWatch>(next);
                    next->subscription = context.subscribe(templatePath, [weak, weakData](QJsonValue value) {
                        if (auto t = weak.lock()) {
                            const auto count = value.toArray().size();
                            if (count == t->count) return;
                            t->count = count;
                            if (auto n = weakData.lock(); n && !n->disposed) if (auto r = n->resolver.lock()) r->schedule(n->object);
                        }
                    });
                    if (resolver->disposed || data->disposed) {
                        next->subscription.handle.reset();
                        return {};
                    }
                    watch = std::move(next);
                    data->templates.insert(path, watch);
                }
                // Even a one-node row cannot fit when its count alone exceeds
                // the mount cap. Refuse before building thousands of nodes.
                if (watch->count > limits::MountedNodes - data->depth - 1)
                    throw A2uiStateError(QStringLiteral("Mounted node limit exceeded"));
                const auto scope = context.resolvePath(templatePath);
                for (qsizetype i = 0; i < watch->count; ++i) {
                    const QString key = path + QStringLiteral("/index:%1").arg(i);
                    listChild(key, spec.value(QStringLiteral("componentId")).toString(), scope.child(QString::number(i)).toString(), i);
                }
            }
            lists.insert(path, nodes);
            if (!resolver->onDemand) return values;
            ChildListValue value{model, {}, {}};
            for (const auto &entry : nodes) {
                value.instances.append(entry.instance);
                value.generations.append(entry.generation);
            }
            return QVariant::fromValue(value);
        }
        if (kind == PropertyKind::CheckRules || (plan.items && plan.items->kind == PropertyKind::CheckRules)) {
            QJsonArray results, errors; bool valid = true;
            const auto rules = payload.isArray() ? payload.toArray() : QJsonArray{payload};
            for (qsizetype i = 0; i < rules.size(); ++i) {
                const auto rule = rules[i].toObject(); checkRules.append(rule);
                const auto b = binding(path + QStringLiteral("/check:%1").arg(i), rule.value(QStringLiteral("condition")), PropertyKind::DynamicValue, EvaluationUse::Check);
                if (resolver->disposed || data->disposed) return {};
                if (b->value.pending && !b->value.failure) continue;
                auto result = b->value.value.toObject();
                if (result.value(QStringLiteral("valid")).isBool()) {
                    const auto severity = result.value(QStringLiteral("severity"));
                    const bool malformed = (result.contains(QStringLiteral("code")) && !result.value(QStringLiteral("code")).isString())
                        || (result.contains(QStringLiteral("message")) && !result.value(QStringLiteral("message")).isString())
                        || (!severity.isUndefined() && severity != QLatin1String("error") && severity != QLatin1String("warning") && severity != QLatin1String("info"));
                    if (malformed) {
                        const auto message = QStringLiteral("Invalid ValidationResult fields");
                        resolver->surface->report({QStringLiteral("ExpressionError"), QStringLiteral("EXPRESSION_ERROR"), message, {}, {}, {}, {}});
                        if (resolver->disposed || data->disposed) return {};
                        result = {{QStringLiteral("valid"), false}, {QStringLiteral("message"), message}, {QStringLiteral("severity"), QStringLiteral("error")}};
                    }
                }
                if (!result.value(QStringLiteral("valid")).isBool()) result = {{QStringLiteral("valid"), !b->value.failure && dynamicBoolean(b->value.value)}};
                if (!result.contains(QStringLiteral("severity"))) result.insert(QStringLiteral("severity"), QStringLiteral("error"));
                if (!result.contains(QStringLiteral("message"))) {
                    if (rule.contains(QStringLiteral("message"))) result.insert(QStringLiteral("message"), rule.value(QStringLiteral("message")));
                    else if (b->value.failure) result.insert(QStringLiteral("message"), b->value.failure->message);
                }
                if (result.value(QStringLiteral("valid")).toBool()) continue;
                if (result.value(QStringLiteral("severity")) == QLatin1String("error")) { valid = false; if (result.contains(QStringLiteral("message"))) errors.append(result.value(QStringLiteral("message"))); }
                results.append(result);
            }
            auto allErrors = normalized.value(QStringLiteral("validationErrors")).toList();
            auto allResults = normalized.value(QStringLiteral("validationResults")).toList();
            allErrors.append(errors.toVariantList()); allResults.append(results.toVariantList());
            normalized.insert(QStringLiteral("isValid"), normalized.value(QStringLiteral("isValid"), true).toBool() && valid);
            normalized.insert(QStringLiteral("validationErrors"), allErrors);
            normalized.insert(QStringLiteral("validationResults"), allResults);
            return literal(payload);
        }
        for (const auto &alternative : plan.alternatives) if (catalog->api().matches(alternative.schema, payload)) return walk(alternative, payload, path, depth + 1);
        if (payload.isObject() && (!plan.properties.isEmpty() || plan.additionalProperties)) {
            QVariantMap map; const auto object = payload.toObject();
            for (auto it = object.begin(); it != object.end(); ++it) {
                const auto p = plan.properties.constFind(it.key());
                map.insert(it.key(), p != plan.properties.cend() ? walk(p.value(), it.value(), JsonPointer::parse(path).child(it.key()).toString(), depth + 1)
                    : plan.additionalProperties ? walk(*plan.additionalProperties, it.value(), JsonPointer::parse(path).child(it.key()).toString(), depth + 1) : literal(it.value()));
            }
            return map;
        }
        if (payload.isArray() && plan.items) {
            QVariantList values; const auto array = payload.toArray();
            for (qsizetype i = 0; i < array.size(); ++i) values.append(walk(*plan.items, array[i], path + QLatin1Char('/') + QString::number(i), depth + 1));
            return values;
        }
        return literal(payload);
    };
    QVariantMap props;
    const auto properties = data->definition->properties;
    for (auto it = properties.begin(); it != properties.end(); ++it) {
        // Envelope accessibility is catalog-independent. A closed component
        // schema may contain only the empty envelope allowance, so it cannot
        // supply the DynamicString/Boolean plans for these reserved attributes.
        if (it.key() == QLatin1String("@accessibility")) {
            QVariantMap attributes;
            const auto values = it.value().toObject();
            for (auto a = values.begin(); a != values.end(); ++a) {
                const auto kind = a.key() == QLatin1String("hidden") ? PropertyKind::DynamicBoolean : PropertyKind::DynamicString;
                if (a.key() == QLatin1String("live")) attributes.insert(a.key(), literal(a.value()));
                else attributes.insert(a.key(), QVariant::fromValue(ResolvedBinding{binding(QStringLiteral("/@accessibility/") + a.key(), a.value(), kind, EvaluationUse::Binding)->value.value}));
            }
            props.insert(it.key(), attributes);
            continue;
        }
        const auto plan = api.properties.constFind(it.key());
        props.insert(it.key(), plan == api.properties.cend() ? literal(it.value()) : walk(plan.value(), it.value(), JsonPointer{}.child(it.key()).toString(), 0));
    }
    if (api.checkable && normalized.isEmpty()) normalized = {{QStringLiteral("isValid"), true}, {QStringLiteral("validationErrors"), QVariantList{}}, {QStringLiteral("validationResults"), QVariantList{}}};
    for (auto it = normalized.begin(); it != normalized.end(); ++it) props.insert(it.key(), it.value());
    if (resolver->disposed || data->disposed) return {};
    for (const auto &[path, b] : std::as_const(data->bindings).asKeyValueRange()) if (!usedBindings.contains(path) && b->endpoint) resolver->deactivate.push_back(b->endpoint);
    pruneEntries(data->bindings, usedBindings);
    for (const auto &[path, e] : std::as_const(data->actions).asKeyValueRange()) if (!usedActions.contains(path)) resolver->deactivate.push_back(e);
    pruneEntries(data->actions, usedActions);
    pruneEntries(data->templates, usedTemplates);
    data->checks = checkRules;
    if (resolver->disposed || data->disposed) return {};
    const auto oldSlots = std::exchange(data->childSlots, childSlots);
    for (auto it = oldSlots.begin(); it != oldSlots.end(); ++it) if (!childSlots.contains(it.key())) { it.value()->d->retiring = true; resolver->retired.push_back(it.value()); }
    // Models outlive removal of their property so borrowed adapter pointers stay
    // valid; an unused list becomes empty without reset.
    for (auto it = data->lists.begin(); it != data->lists.end(); ++it) {
        resolver->listUpdates.push_back({it.value(), lists.value(it.key())});
        if (resolver->disposed || data->disposed) return {};
    }
    return props;
}
}
