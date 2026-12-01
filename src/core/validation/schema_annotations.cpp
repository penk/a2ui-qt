// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "schema_internal.h"
#include <algorithm>

namespace a2ui::schema {
Budget::Budget(const SchemaLimits &limits)
    : m_limit(limits.work), m_memoryLimit(std::min(quint64(limits.maxBytes), quint64(4 * 1024 * 1024)) * 32)
{
}
void Budget::charge(quint64 amount)
{
    if (amount > m_limit - work) {
        work = m_limit;
        throw A2uiValidationError(QStringLiteral("Schema work limit exceeded"));
    }
    work += amount;
}
void Budget::reserve(quint64 bytes)
{
    if (bytes > m_memoryLimit - m_memory)
        throw A2uiValidationError(QStringLiteral("Schema memory limit exceeded"));
    m_memory += bytes;
}
void annotate(Result &result, int index, Budget &budget)
{
    budget.charge();
    // This is a set, kept sorted. Charge the worst-case comparisons and moves
    // before insertion, including the Qt implicit-sharing copy on a detach.
    budget.charge(quint64(result.evaluated.size()));
    const auto it = std::lower_bound(result.evaluated.begin(), result.evaluated.end(), index);
    if (it == result.evaluated.end() || *it != index) {
        budget.reserve(sizeof(int) * 2);
        result.evaluated.insert(it, index);
    }
}
void unite(Result &result, const Result &other, Budget &budget)
{
    if (other.evaluated.isEmpty())
        return;
    // Linear merge, avoiding quadratic repeated insertion for wide annotations.
    budget.charge(quint64(result.evaluated.size() + other.evaluated.size()));
    budget.reserve(quint64(result.evaluated.size() + other.evaluated.size()) * sizeof(int) * 2);
    QVarLengthArray<int, 8> merged;
    merged.reserve(result.evaluated.size() + other.evaluated.size());
    std::set_union(result.evaluated.begin(), result.evaluated.end(), other.evaluated.begin(),
                   other.evaluated.end(), std::back_inserter(merged));
    // Qt 6.8's QVarLengthArray move assignment overwrites an existing heap
    // buffer without freeing it. Copy assignment reuses/releases that storage.
    result.evaluated = merged;
}
bool equalJson(QJsonValue a, QJsonValue b, Budget &budget)
{
    budget.charge();
    if (a.type() != b.type())
        return false;
    if (a.isString()) {
        const auto left = a.toString();
        const auto right = b.toString();
        budget.charge(1 + quint64(left.size() + right.size() + std::min(left.size(), right.size())) / 32);
        return left == right;
    }
    if (a.isArray()) {
        const auto left = a.toArray();
        const auto right = b.toArray();
        if (left.size() != right.size())
            return false;
        for (qsizetype i = 0; i < left.size(); ++i)
            if (!equalJson(left[i], right[i], budget))
                return false;
        return true;
    }
    if (a.isObject()) {
        const auto left = a.toObject();
        const auto right = b.toObject();
        if (left.size() != right.size())
            return false;
        auto r = right.begin();
        for (auto l = left.begin(); l != left.end(); ++l, ++r) {
            const auto lk = l.key();
            const auto rk = r.key();
            budget.charge(1 + quint64(lk.size() + rk.size() + std::min(lk.size(), rk.size())) / 32);
            if (lk != rk || !equalJson(l.value(), r.value(), budget))
                return false;
        }
        return true;
    }
    return a == b;
}
quint64 hashJson(QJsonValue value, Budget &budget)
{
    budget.charge();
    quint64 hash = quint64(value.type()) + 1;
    auto mix = [&](quint64 part) { hash ^= part + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2); };
    if (value.isString()) {
        const auto text = value.toString();
        budget.charge(quint64(text.size()));
        mix(qHash(text));
    } else if (value.isDouble()) {
        // Preserve int64 precision while making mathematically equal integer
        // and floating representations (including signed zero) hash alike.
        // Hashing every number as double makes adjacent large int64 values
        // collide and turns ordinary wide uniqueItems checks quadratic.
        budget.charge(2);
        const auto integer = value.toInteger();
        if (value == QJsonValue(integer)) mix(qHash(integer));
        else mix(qHash(value.toDouble()));
    } else if (value.isBool()) {
        mix(value.toBool());
    } else if (value.isArray()) {
        for (const auto &child : value.toArray())
            mix(hashJson(child, budget));
    } else if (value.isObject()) {
        const auto object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            const auto key = it.key();
            budget.charge(quint64(key.size()) + 1);
            mix(qHash(key));
            mix(hashJson(it.value(), budget));
        }
    }
    return hash;
}
} // namespace a2ui::schema
