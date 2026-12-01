// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "schema_internal.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace a2ui::schema {
namespace {
struct MemoSlot {
    quint64 key;
    int entry;
};
struct Member {
    QString name;
    int value;
    int nameValue = -1;
};
struct Instance {
    QJsonValue value;
    int parent = -1;
    int position = -1;
    QVarLengthArray<Member, 4> properties;
    QVarLengthArray<int, 4> items;
    QVarLengthArray<MemoSlot, 4> memo;
};
struct MemoEntry {
    Result result;
    bool active = true;
};
struct MemoKey {
    int instance;
    quint64 state;
    friend bool operator==(const MemoKey &, const MemoKey &) = default;
    friend size_t qHash(const MemoKey &key, size_t seed = 0)
    {
        return qHashMulti(seed, key.instance, key.state);
    }
};
class Evaluation {
public:
    const SchemaProgram &program;
    SchemaLimits limits;
    bool formats;
    bool diagnostics;
    Budget budget;
    std::deque<Instance> values;
    std::deque<MemoEntry> memo;
    QHash<MemoKey, int> largeMemo;
    QList<QList<int>> scopes;
    QHash<quint64, int> entered;

    Evaluation(const SchemaProgram &p, SchemaLimits bounds, bool f, bool d)
        : program(p), limits(bounds), formats(f), diagnostics(d), budget(bounds)
    {
        // Qt 6.8 may materialize UTF-16 strings while reading compact JSON.
        // Reserve scratch space for both instance and schema documents BEFORE
        // any such conversion, even when the compiled program is shared or
        // evaluated later with smaller limits. This is a conservative allowance,
        // not a claim that the caller's JSON itself has been copied.
        for (int copy = 0; copy < 4; ++copy) {
            budget.reserve(quint64(bounds.maxBytes));
            budget.reserve(p.maxDocumentBytes);
        }
        budget.reserve(quint64(p.dynamicNames.size()) * sizeof(int) * 2);
        scopes.append(QList<int>(p.dynamicNames.size(), -1));
    }
    int instance(QJsonValue value, int parent = -1, int position = -1)
    {
        budget.charge();
        budget.reserve(sizeof(Instance) * 2);
        const int id = int(values.size());
        values.emplace_back();
        auto &node = values.back();
        node.value = value;
        node.parent = parent;
        node.position = position;
        if (value.isObject()) {
            const auto object = value.toObject();
            budget.reserve(quint64(object.size()) * sizeof(Member) * 2);
            node.properties.reserve(object.size());
            int index = 0;
            for (auto it = object.begin(); it != object.end(); ++it) {
                const auto key = it.key();
                budget.charge(1 + quint64(key.size()) / 32);
                budget.reserve(quint64(key.size()) * 2);
                const int child = instance(it.value(), id, index++);
                node.properties.append({key, child, -1});
            }
        } else if (value.isArray()) {
            const auto array = value.toArray();
            budget.reserve(quint64(array.size()) * sizeof(int) * 2);
            node.items.reserve(array.size());
            int index = 0;
            for (const auto &child : array)
                node.items.append(instance(child, id, index++));
        }
        return id;
    }
    int property(const Instance &value, QStringView name)
    {
        // QStringView comparisons avoid allocating a QString for each lookup.
        int low = 0, high = int(value.properties.size());
        while (low < high) {
            const int mid = low + (high - low) / 2;
            const auto &key = value.properties[mid].name;
            budget.charge(1 + quint64(std::min(key.size(), name.size())) / 32);
            const int relation = QStringView(key).compare(name);
            if (!relation)
                return mid;
            if (relation < 0)
                low = mid + 1;
            else
                high = mid;
        }
        return -1;
    }
    QString path(int id)
    {
        const auto &value = values[size_t(id)];
        if (value.parent < 0)
            return {};
        const auto &parent = values[size_t(value.parent)];
        const auto part = parent.value.isObject() ? escaped(parent.properties[value.position].name)
                                                  : QString::number(value.position);
        budget.charge(1 + quint64(part.size()) / 32);
        budget.reserve(quint64(part.size() + 1) * 2);
        return path(value.parent) + QLatin1Char('/') + part;
    }
    int enter(int scope, int resource)
    {
        const auto &bindings = program.resources[resource].anchors;
        if (bindings.isEmpty())
            return scope;
        const quint64 key = (quint64(scope) << 32) | quint32(resource);
        const auto cached = entered.constFind(key);
        if (cached != entered.cend())
            return *cached;
        const auto &current = scopes[scope];
        bool changed = false;
        for (const auto &[name, target] : bindings) {
            Q_UNUSED(target);
            budget.charge();
            if (current[name] < 0)
                changed = true;
        }
        if (!changed) {
            budget.reserve(64);
            entered.insert(key, scope);
            return scope;
        }
        budget.charge(quint64(current.size() + 1));
        budget.reserve(quint64(current.size()) * sizeof(int) * 2 + 128);
        auto next = current;
        for (const auto &[name, target] : bindings)
            if (next[name] < 0)
                next[name] = target;
        // Effective bindings, not the traversal stack, define memo identity.
        // The first resource binding in dynamic scope wins (2020-12 §8.2.3.2).
        budget.charge(quint64(scopes.size()) * quint64(next.size() + 1));
        int result = int(scopes.indexOf(next));
        if (result < 0) {
            result = int(scopes.size());
            scopes.append(std::move(next));
        }
        entered.insert(key, result);
        return result;
    }
    bool matchesType(const Node &node, QJsonValue value) const
    {
        return !node.types || (node.types & (1U << value.type())) ||
               ((node.types & (1U << 7)) && value.isDouble() &&
                std::floor(value.toDouble()) == value.toDouble());
    }
    bool possible(int schema, int id, int depth = 0)
    {
        budget.charge();
        const auto &node = program.nodes[size_t(schema)];
        const auto &value = values[size_t(id)];
        if (!matchesType(node, value.value) || node.boolean == 0)
            return false;
        if (value.value.isObject()) {
            for (const auto &guard : node.guards) {
                const int index = property(value, guard.property);
                if (index < 0 ||
                    !equalJson(values[size_t(value.properties[index].value)].value, guard.value, budget))
                    return false;
            }
        }
        // A failed $ref or allOf child necessarily fails this branch. No guard
        // crosses not/if/anyOf or dynamicRef, where that implication is unsafe.
        if (depth < 8) {
            if (node.ref >= 0 && !possible(node.ref, id, depth + 1))
                return false;
            for (int child : node.arrays[int(Array::All)])
                if (!possible(child, id, depth + 1))
                    return false;
        }
        return true;
    }
    const Result &eval(int schema, int id, int scope = 0, bool annotations = false, int depth = 0)
    {
        budget.charge();
        if (depth > 512)
            throw A2uiValidationError(QStringLiteral("Schema evaluation depth limit exceeded"));
        const auto &node = program.nodes[size_t(schema)];
        auto &value = values[size_t(id)];
        scope = enter(scope, node.resource);
        const bool collect = annotations || node.single[int(Single::UnevaluatedProperties)] >= 0 ||
                             node.single[int(Single::UnevaluatedItems)] >= 0;
        const quint64 key =
            (quint64(quint32(schema)) << 32) | (quint64(quint32(scope)) << 1) | quint64(collect);
        int cached = -1;
        if (value.memo.size() < 16) {
            for (const auto &slot : value.memo) {
                budget.charge();
                if (slot.key == key) {
                    cached = slot.entry;
                    break;
                }
            }
        } else {
            const auto found = largeMemo.constFind({id, key});
            if (found != largeMemo.cend())
                cached = *found;
        }
        if (cached >= 0) {
            const auto &entry = memo[size_t(cached)];
            if (entry.active)
                throw A2uiValidationError(QStringLiteral("Non-progressing schema reference cycle"));
            return entry.result;
        }
        budget.reserve(sizeof(MemoEntry) * 2 + 128);
        const int entry = int(memo.size());
        memo.emplace_back();
        if (value.memo.size() < 16) {
            budget.reserve(sizeof(MemoSlot) * 2);
            value.memo.append({key, entry});
            if (value.memo.size() == 16)
                for (const auto &slot : value.memo) {
                    budget.charge();
                    budget.reserve(64);
                    largeMemo.insert({id, slot.key}, slot.entry);
                }
        } else {
            budget.reserve(64);
            largeMemo.insert({id, key}, entry);
        }
        auto &result = memo[size_t(entry)].result;
        auto finish = [&]() -> const Result & {
            if (!result.valid)
                result.evaluated.clear();
            memo[size_t(entry)].active = false;
            return result;
        };
        auto fail = [&](const QString &keyword) {
            result.valid = false;
            if (diagnostics && result.issues.size() < limits.maxIssues) {
                const auto instancePath = path(id);
                const auto schemaPath =
                    keyword == QLatin1String("false") ? node.location : childLocation(node.location, keyword);
                budget.charge(1 + quint64(instancePath.size() + schemaPath.size()) / 32);
                budget.reserve(sizeof(SchemaIssue) * 2 +
                               quint64(instancePath.size() + schemaPath.size()) * 4);
                result.issues.append({instancePath, schemaPath, keyword,
                                      QStringLiteral("Schema assertion failed: ") + keyword});
            }
        };
        auto sub = [&](int child, int instance, bool want = false) -> const Result & {
            return eval(child, instance, scope, want, depth + 1);
        };
        auto apply = [&](int child, int instance, bool sameInstance = true) {
            const auto &childResult = sub(child, instance, sameInstance && collect);
            if (!childResult.valid) {
                result.valid = false;
                if (diagnostics) {
                    for (const auto &issue : childResult.issues) {
                        if (result.issues.size() >= limits.maxIssues)
                            break;
                        budget.charge(1 + quint64(issue.instancePath.size() + issue.schemaPath.size()) / 32);
                        budget.reserve(sizeof(SchemaIssue) * 2);
                        result.issues.append(issue);
                    }
                }
            } else if (sameInstance && collect)
                unite(result, childResult, budget);
            return childResult.valid;
        };
        auto stop = [&] { return !result.valid && !diagnostics; };
        if (node.boolean >= 0) {
            if (!node.boolean)
                fail(QStringLiteral("false"));
            return finish();
        }
        if (!matchesType(node, value.value))
            fail(QStringLiteral("type"));
        if (stop())
            return finish();
        if (node.hasConst && !equalJson(value.value, node.constant, budget))
            fail(QStringLiteral("const"));
        if (stop())
            return finish();
        if (node.hasEnum) {
            bool matched = false;
            for (const auto &candidate : node.enumeration)
                if (equalJson(value.value, candidate, budget)) {
                    matched = true;
                    break;
                }
            if (!matched)
                fail(QStringLiteral("enum"));
        }
        if (stop())
            return finish();
        if (node.ref >= 0)
            apply(node.ref, id);
        if (stop())
            return finish();
        if (node.dynamicRef >= 0) {
            const int target = node.dynamicName >= 0 ? scopes[scope][node.dynamicName] : -1;
            apply(target >= 0 ? target : node.dynamicRef, id);
        }
        if (stop())
            return finish();
        if (value.value.isDouble()) {
            bool haveDecimal = false;
            Decimal number;
            for (int k = 0; k <= int(Bound::Multiple); ++k) {
                if (std::isnan(node.bounds[k]))
                    continue;
                if (!haveDecimal) {
                    number = decimal(value.value);
                    haveDecimal = true;
                }
                budget.charge(1 + quint64(number.digits.size() + node.numbers[k].digits.size()));
                const int relation = compare(number, node.numbers[k]);
                bool valid = true;
                switch (Bound(k)) {
                case Bound::Minimum:
                    valid = relation >= 0;
                    break;
                case Bound::Maximum:
                    valid = relation <= 0;
                    break;
                case Bound::ExclusiveMinimum:
                    valid = relation > 0;
                    break;
                case Bound::ExclusiveMaximum:
                    valid = relation < 0;
                    break;
                case Bound::Multiple:
                    valid = multiple(number, node.numbers[k], [&](quint64 n) { budget.charge(n); });
                    break;
                default:
                    break;
                }
                if (!valid)
                    fail(keyword(Bound(k)));
                if (stop())
                    return finish();
            }
        }
        auto bounds = [&](qsizetype size, Bound min, Bound max) {
            budget.charge();
            if (double(size) < node.bounds[int(min)])
                fail(keyword(min));
            if (double(size) > node.bounds[int(max)])
                fail(keyword(max));
        };
        if (value.value.isString()) {
            const auto text = value.value.toString();
            if (!std::isnan(node.bounds[int(Bound::MinLength)]) ||
                !std::isnan(node.bounds[int(Bound::MaxLength)])) {
                budget.charge(1 + quint64(text.size()));
                qsizetype length = text.size();
                for (qsizetype i = 1; i < text.size(); ++i)
                    if (text[i].isLowSurrogate() && text[i - 1].isHighSurrogate())
                        --length;
                bounds(length, Bound::MinLength, Bound::MaxLength);
            }
            if (node.pattern) {
                budget.charge(1 + quint64(text.size()));
                if (!node.pattern(text))
                    fail(QStringLiteral("pattern"));
            }
            if (formats && !node.format.isEmpty()) {
                budget.charge(1 + quint64(text.size()));
                if (!assertFormat(node.format, text))
                    fail(QStringLiteral("format"));
            }
        }
        if (stop())
            return finish();
        for (int child : node.arrays[int(Array::All)]) {
            apply(child, id);
            if (stop())
                return finish();
        }
        for (const auto kind : {Array::Any, Array::One}) {
            const auto &branches = node.arrays[int(kind)];
            if (branches.isEmpty())
                continue;
            int matches = 0;
            Result accumulated;
            for (int child : branches) {
                budget.charge();
                if (!possible(child, id))
                    continue;
                const auto &childResult = sub(child, id, collect);
                if (childResult.valid) {
                    ++matches;
                    if (collect)
                        unite(accumulated, childResult, budget);
                    if (kind == Array::Any && !collect)
                        break;
                    if (kind == Array::One && matches > 1)
                        break;
                }
            }
            if (!matches || (kind == Array::One && matches != 1))
                fail(keyword(kind));
            else if (collect)
                unite(result, accumulated, budget);
            if (stop())
                return finish();
        }
        if (node.single[int(Single::Not)] >= 0 && sub(node.single[int(Single::Not)], id).valid)
            fail(QStringLiteral("not"));
        if (stop())
            return finish();
        if (node.single[int(Single::If)] >= 0) {
            const auto &condition = sub(node.single[int(Single::If)], id, collect);
            const auto branch = condition.valid ? Single::Then : Single::Else;
            if (condition.valid && collect)
                unite(result, condition, budget);
            if (node.single[int(branch)] >= 0)
                apply(node.single[int(branch)], id);
        }
        if (stop())
            return finish();
        if (value.value.isObject()) {
            bounds(value.properties.size(), Bound::MinProperties, Bound::MaxProperties);
            for (const auto &name : node.required) {
                if (property(value, name) < 0)
                    fail(QStringLiteral("required"));
                if (stop())
                    return finish();
            }
            for (const auto &dependency : node.dependentRequired) {
                if (property(value, dependency.name) >= 0)
                    for (const auto &name : dependency.required) {
                        if (property(value, name) < 0)
                            fail(QStringLiteral("dependentRequired"));
                        if (stop())
                            return finish();
                    }
            }
            for (const auto &dependency : node.dependentSchemas) {
                if (property(value, dependency.name) >= 0)
                    apply(dependency.node, id);
                if (stop())
                    return finish();
            }
            QVarLengthArray<bool, 16> matched;
            const int additional = node.single[int(Single::Additional)];
            if (additional >= 0 || !node.patterns.isEmpty()) {
                budget.charge(quint64(value.properties.size()));
                budget.reserve(quint64(value.properties.size()) * 2);
                matched.resize(value.properties.size());
                std::fill(matched.begin(), matched.end(), false);
            }
            for (const auto &declared : node.properties) {
                const int index = property(value, declared.name);
                if (index < 0)
                    continue;
                if (!matched.isEmpty())
                    matched[index] = true;
                if (apply(declared.node, value.properties[index].value, false) && collect)
                    annotate(result, index, budget);
                if (stop())
                    return finish();
            }
            for (int index = 0; index < value.properties.size(); ++index) {
                auto &member = value.properties[index];
                for (const auto &pattern : node.patterns) {
                    budget.charge(1 + quint64(member.name.size()));
                    if (pattern.pattern(member.name)) {
                        matched[index] = true;
                        if (apply(pattern.node, member.value, false) && collect)
                            annotate(result, index, budget);
                        if (stop())
                            return finish();
                    }
                }
                if (additional >= 0 && !matched[index]) {
                    if (apply(additional, member.value, false) && collect)
                        annotate(result, index, budget);
                    if (stop())
                        return finish();
                }
                const int names = node.single[int(Single::PropertyNames)];
                if (names >= 0) {
                    if (member.nameValue < 0)
                        member.nameValue = instance(member.name, id, index);
                    apply(names, member.nameValue, false);
                    if (stop())
                        return finish();
                }
            }
            const int unevaluated = node.single[int(Single::UnevaluatedProperties)];
            if (unevaluated >= 0) {
                for (int index = 0; index < value.properties.size(); ++index) {
                    budget.charge();
                    budget.charge(quint64(std::bit_width(unsigned(result.evaluated.size()))));
                    if (!std::binary_search(result.evaluated.begin(), result.evaluated.end(), index)) {
                        if (apply(unevaluated, value.properties[index].value, false))
                            annotate(result, index, budget);
                        if (stop())
                            return finish();
                    }
                }
            }
        }
        if (value.value.isArray()) {
            bounds(value.items.size(), Bound::MinItems, Bound::MaxItems);
            if (node.unique) {
                QHash<quint64, QList<int>> seen;
                for (int item : value.items) {
                    const auto v = values[size_t(item)].value;
                    const auto hash = hashJson(v, budget);
                    const auto previous = seen.constFind(hash);
                    if (previous != seen.cend()) {
                        for (int other : *previous) {
                            if (equalJson(v, values[size_t(other)].value, budget)) {
                                fail(QStringLiteral("uniqueItems"));
                                break;
                            }
                        }
                    }
                    if (stop())
                        return finish();
                    budget.reserve(128);
                    budget.charge();
                    seen[hash].append(item);
                }
            }
            const auto &prefix = node.arrays[int(Array::Prefix)];
            for (int index = 0; index < std::min(prefix.size(), value.items.size()); ++index) {
                if (apply(prefix[index], value.items[index], false) && collect)
                    annotate(result, index, budget);
                if (stop())
                    return finish();
            }
            const int items = node.single[int(Single::Items)];
            if (items >= 0)
                for (int index = int(prefix.size()); index < value.items.size(); ++index) {
                    if (apply(items, value.items[index], false) && collect)
                        annotate(result, index, budget);
                    if (stop())
                        return finish();
                }
            const int contains = node.single[int(Single::Contains)];
            if (contains >= 0) {
                Result matched;
                int matches = 0;
                for (int index = 0; index < value.items.size(); ++index) {
                    if (sub(contains, value.items[index]).valid) {
                        ++matches;
                        if (collect)
                            annotate(matched, index, budget);
                    }
                }
                const auto min = node.bounds[int(Bound::MinContains)];
                const auto max = node.bounds[int(Bound::MaxContains)];
                if (matches < (std::isnan(min) ? 1 : min) || matches > max)
                    fail(QStringLiteral("contains"));
                else if (collect)
                    unite(result, matched, budget);
            }
            const int unevaluated = node.single[int(Single::UnevaluatedItems)];
            if (unevaluated >= 0)
                for (int index = 0; index < value.items.size(); ++index) {
                    budget.charge();
                    budget.charge(quint64(std::bit_width(unsigned(result.evaluated.size()))));
                    if (!std::binary_search(result.evaluated.begin(), result.evaluated.end(), index)) {
                        if (apply(unevaluated, value.items[index], false))
                            annotate(result, index, budget);
                        if (stop())
                            return finish();
                    }
                }
        }
        return finish();
    }
};
} // namespace
QList<SchemaIssue> evaluate(const SchemaProgram &program, QJsonValue value, const SchemaLimits &limits,
                            bool formats, bool diagnostics, quint64 *work, bool *valid)
{
    Evaluation evaluation(program, limits, formats, diagnostics);
    try {
        // Instance indexing and diagnostic paths also use native recursion.
        // Keep them bounded even if a host raises the configurable JSON limit.
        boundJson(value, std::min(limits.instanceDepth, qsizetype(256)), limits, &evaluation.budget);
        const int id = evaluation.instance(value);
        const auto &result = evaluation.eval(program.root, id);
        *valid = result.valid;
        if (work)
            *work = evaluation.budget.work;
        evaluation.budget.charge(quint64(result.issues.size()));
        return result.issues;
    } catch (const A2uiError &) {
        if (work)
            *work = evaluation.budget.work;
        throw;
    } catch (const std::exception &error) {
        if (work)
            *work = evaluation.budget.work;
        throw A2uiValidationError(QString::fromUtf8(error.what()));
    }
}
} // namespace a2ui::schema
