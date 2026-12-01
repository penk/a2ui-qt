// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "schema_internal.h"
#include <QJsonDocument>

namespace a2ui::schema {
QString uriKey(QUrl uri)
{
    if (!uri.isValid())
        throw A2uiCatalogError(QStringLiteral("Invalid schema URI: ") + uri.toString());
    return uri.adjusted(QUrl::NormalizePathSegments).toString(QUrl::FullyEncoded);
}
QString canonicalUri(QUrl uri)
{
    if (uri.fragment().isEmpty())
        uri.setFragment({});
    return uriKey(uri);
}
QString escaped(QString value)
{
    return value.replace(QLatin1String("~"), QLatin1String("~0"))
        .replace(QLatin1String("/"), QLatin1String("~1"));
}
QString childLocation(const QString &location, const QString &part)
{
    QUrl uri(location);
    uri.setFragment(uri.fragment(QUrl::FullyDecoded) + QLatin1Char('/') + escaped(part));
    return canonicalUri(uri);
}
QString keyword(Single key)
{
    static const QStringList names{QStringLiteral("items"),
                                   QStringLiteral("additionalProperties"),
                                   QStringLiteral("unevaluatedProperties"),
                                   QStringLiteral("unevaluatedItems"),
                                   QStringLiteral("contains"),
                                   QStringLiteral("not"),
                                   QStringLiteral("if"),
                                   QStringLiteral("then"),
                                   QStringLiteral("else"),
                                   QStringLiteral("propertyNames"),
                                   QStringLiteral("contentSchema")};
    return names[int(key)];
}
QString keyword(Array key)
{
    static const QStringList names{QStringLiteral("allOf"), QStringLiteral("anyOf"), QStringLiteral("oneOf"),
                                   QStringLiteral("prefixItems")};
    return names[int(key)];
}
QString keyword(Bound key)
{
    static const QStringList names{QStringLiteral("minimum"),          QStringLiteral("maximum"),
                                   QStringLiteral("exclusiveMinimum"), QStringLiteral("exclusiveMaximum"),
                                   QStringLiteral("multipleOf"),       QStringLiteral("minLength"),
                                   QStringLiteral("maxLength"),        QStringLiteral("minItems"),
                                   QStringLiteral("maxItems"),         QStringLiteral("minProperties"),
                                   QStringLiteral("maxProperties"),    QStringLiteral("minContains"),
                                   QStringLiteral("maxContains")};
    return names[int(key)];
}
Node::Node()
{
    single.fill(-1);
    bounds.fill(std::numeric_limits<double>::quiet_NaN());
}
QList<QJsonValue> schemaChildren(const QJsonObject &object)
{
    // Registries walk many small leaf schemas at startup. Dispatch existing
    // keys rather than probing every possible schema position on every leaf.
    static const QHash<QString, int> positions = [] {
        QHash<QString, int> result;
        for (const auto &key :
             {QStringLiteral("$defs"), QStringLiteral("definitions"), QStringLiteral("properties"),
              QStringLiteral("patternProperties"), QStringLiteral("dependentSchemas"),
              QStringLiteral("components"), QStringLiteral("functions")})
            result.insert(key, 0);
        for (int k = 0; k < count(Single{}); ++k)
            result.insert(keyword(Single(k)), 1);
        for (int k = 0; k < count(Array{}); ++k)
            result.insert(keyword(Array(k)), 2);
        return result;
    }();
    QList<QJsonValue> result;
    for (auto it = object.begin(); it != object.end(); ++it) {
        const auto found = positions.constFind(it.key());
        if (found == positions.cend())
            continue;
        switch (*found) {
        case 0:
            for (const auto &child : it->toObject())
                result.append(child);
            break;
        case 1:
            result.append(it.value());
            break;
        case 2:
            for (const auto &child : it->toArray())
                result.append(child);
            break;
        }
    }
    return result;
}
void boundJson(QJsonValue value, qsizetype maxDepth, const SchemaLimits &limits, Budget *budget)
{
    // The explicit stack avoids native-stack growth on untrusted JSON.
    QList<QPair<QJsonValue, qsizetype>> todo{{value, 0}};
    qsizetype nodes = 0;
    quint64 bytes = 0;
    while (!todo.isEmpty()) {
        const auto [current, depth] = todo.takeLast();
        if (budget)
            budget->charge();
        if (++nodes > limits.maxNodes || depth > maxDepth)
            throw A2uiRecursionError(QStringLiteral("Schema JSON depth/node limit exceeded"));
        if (current.isUndefined())
            throw A2uiValidationError(QStringLiteral("Undefined is not JSON"));
        if (current.isString()) {
            const auto size = quint64(current.toString().size());
            if (budget)
                budget->charge(1 + size / 32);
            bytes += size * 3;
        } else {
            bytes += 8;
        }
        if (current.isObject()) {
            const auto object = current.toObject();
            if (object.size() > limits.maxNodes - nodes - todo.size())
                throw A2uiRecursionError(QStringLiteral("Schema JSON node limit exceeded"));
            for (auto it = object.begin(); it != object.end(); ++it) {
                const auto size = quint64(it.key().size());
                if (budget)
                    budget->charge(1 + size / 32);
                bytes += size * 3;
                todo.append({it.value(), depth + 1});
            }
        } else if (current.isArray()) {
            const auto array = current.toArray();
            if (array.size() > limits.maxNodes - nodes - todo.size())
                throw A2uiRecursionError(QStringLiteral("Schema JSON node limit exceeded"));
            for (const auto &child : array)
                todo.append({child, depth + 1});
        }
        if (bytes > quint64(limits.maxBytes))
            throw A2uiValidationError(QStringLiteral("Schema JSON byte limit exceeded"));
    }
}
std::shared_ptr<const SchemaProgram> compileProgram(QJsonValue, const SchemaRegistry &, const SchemaLimits &,
                                                    SchemaResolver);
} // namespace a2ui::schema
namespace a2ui {
SchemaValidator::SchemaValidator(SchemaLimits limits) : m_limits(limits)
{
    if (limits.instanceDepth < 0 || limits.schemaDepth < 0 || limits.maxNodes < 1 || limits.maxBytes < 1 ||
        limits.maxIssues < 1 || !limits.work)
        throw A2uiValidationError(QStringLiteral("Invalid schema limits"));
}
SchemaValidator::~SchemaValidator() = default;
CompiledSchema SchemaValidator::compile(Schema value, const SchemaRegistry &registry) const
{
    try {
        schema::boundJson(value, m_limits.schemaDepth, m_limits);
        auto context = registry;
        const QUrl retrieval(QStringLiteral("https://a2ui.invalid/schema-root"));
        for (auto it = registry.m_documents.begin(); it != registry.m_documents.end(); ++it) {
            const QUrl uri(it.key());
            if (uri.isRelative()) {
                const auto alias = schema::canonicalUri(retrieval.resolved(uri));
                if (!context.m_documents.contains(alias))
                    context.m_documents.insert(alias, it.value());
            }
        }
        context.add(retrieval, value);
        schema::SchemaResolver resolve =
            [context, retrieval](QUrl uri, schema::Budget *budget) -> std::optional<schema::ResolvedSchema> {
            const auto fragment = uri.fragment(QUrl::FullyDecoded);
            uri.setFragment({});
            const auto found = context.m_documents.constFind(schema::canonicalUri(uri));
            if (found == context.m_documents.cend())
                return std::nullopt;
            const auto &document = *found.value();
            auto base = document.base;
            if (base.isRelative())
                base = retrieval.resolved(base);
            return schema::resolveInDocument(document.schema, base, fragment, budget);
        };
        return {schema::compileProgram(value, context, m_limits, std::move(resolve))};
    } catch (const A2uiCatalogError &) {
        throw;
    } catch (const A2uiError &error) {
        throw A2uiCatalogError(QStringLiteral("Schema compilation: ") + error.info().message);
    } catch (const std::exception &error) {
        throw A2uiCatalogError(QStringLiteral("Schema compilation: ") + QString::fromUtf8(error.what()));
    }
}
bool SchemaValidator::isValid(const CompiledSchema &compiled, QJsonValue value, bool formats,
                              quint64 *visits) const
{
    if (visits)
        *visits = 0;
    if (!compiled.program)
        throw A2uiValidationError(QStringLiteral("Empty compiled schema"));
    bool valid = false;
    schema::evaluate(*compiled.program, value, m_limits, formats, false, visits, &valid);
    return valid;
}
QList<SchemaIssue> SchemaValidator::validate(const CompiledSchema &compiled, QJsonValue value,
                                             bool formats) const
{
    if (!compiled.program)
        throw A2uiValidationError(QStringLiteral("Empty compiled schema"));
    bool valid = false;
    return schema::evaluate(*compiled.program, value, m_limits, formats, true, nullptr, &valid);
}
} // namespace a2ui
