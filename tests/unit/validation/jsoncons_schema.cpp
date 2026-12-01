// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Test-only frozen previous backend, for differential checks.
#include "jsoncons_schema.h"
#include <core/validation/schema.h>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QCryptographicHash>
#include <jsoncons/json.hpp>
#include <jsoncons_ext/jsonschema/jsonschema.hpp>
#include <functional>
#include <string>
#include <mutex>
#include <optional>

namespace a2ui::crosscheck {
using Json = jsoncons::json;
namespace js = jsoncons::jsonschema;
std::function<bool(const std::string &)> compileSchemaPattern(const std::string &);
class SchemaProgram {
public:
    std::function<js::json_schema<Json>(bool)> build;
    mutable std::once_flag annotationOnce, assertionOnce;
    mutable std::optional<js::json_schema<Json>> annotation, assertion;
    const js::json_schema<Json> &get(bool formats) const {
        auto &program = formats ? assertion : annotation;
        std::call_once(formats ? assertionOnce : annotationOnce, [&] { program.emplace(build(formats)); });
        return *program;
    }
};
struct SchemaRegistry::Document {
    Schema schema;
    mutable std::mutex mutex;
    mutable std::optional<Json> converted;
    explicit Document(Schema value) : schema(std::move(value)) {}
};
static QString uriKey(QUrl uri)
{
    if (!uri.isValid()) throw A2uiCatalogError(QStringLiteral("Invalid schema URI"));
    return uri.adjusted(QUrl::NormalizePathSegments).toString(QUrl::FullyEncoded);
}
static void bound(QJsonValue value, qsizetype maxDepth, const SchemaLimits &limits)
{
    QList<QPair<QJsonValue, qsizetype>> todo{{value, 0}};
    qsizetype nodes = 0, bytes = 0;
    while (!todo.isEmpty()) {
        auto [v, depth] = todo.takeLast();
        if (++nodes > limits.maxNodes || depth > maxDepth)
            throw A2uiRecursionError(QStringLiteral("Schema JSON depth/node limit exceeded"));
        if (v.isUndefined()) throw A2uiValidationError(QStringLiteral("Undefined is not JSON"));
        bytes += v.isString() ? v.toString().size() * 3 : 8;
        if (v.isObject()) {
            const auto o = v.toObject();
            if (o.size() > limits.maxNodes - nodes - todo.size())
                throw A2uiRecursionError(QStringLiteral("Schema JSON node limit exceeded"));
            for (auto it = o.begin(); it != o.end(); ++it) {
                bytes += it.key().size() * 3;
                todo.append({it.value(), depth + 1});
            }
        } else if (v.isArray()) {
            const auto a = v.toArray();
            if (a.size() > limits.maxNodes - nodes - todo.size())
                throw A2uiRecursionError(QStringLiteral("Schema JSON node limit exceeded"));
            for (const auto &child : a) todo.append({child, depth + 1});
        }
        if (bytes > limits.maxBytes)
            throw A2uiValidationError(QStringLiteral("Schema JSON byte limit exceeded"));
    }
}
static Json backendJson(QJsonValue v)
{
    auto bytes = QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact);
    return Json::parse(std::string(bytes.constData() + 1, size_t(bytes.size() - 2)));
}
static QString text(const std::string &s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
void SchemaRegistry::add(QUrl uri, Schema schema)
{
    bound(schema, 100, {});
    if (!schema.isObject() && !schema.isBool())
        throw A2uiCatalogError(QStringLiteral("A schema must be an object or boolean"));
    auto documents = m_documents; // atomic on duplicate IDs
    auto insert = [&](QUrl key, QJsonValue v) {
        const auto k = uriKey(key);
        if (documents.contains(k) && documents.value(k)->schema != v)
            throw A2uiCatalogError(QStringLiteral("Conflicting schema URI: ") + k);
        if (documents.contains(k)) return;
        // Retrieval aliases share a single immutable document/conversion.
        for (const auto &document : std::as_const(documents)) if (document->schema == v) { auto shared = document; documents.insert(k, std::move(shared)); return; }
        documents.insert(k, std::make_shared<Document>(std::move(v)));
    };
    insert(uri, schema);
    // Nested IDs are resources too. Annotation values are not subschemas.
    QList<QPair<QJsonValue, QUrl>> todo{{schema, uri}};
    const QStringList annotations{QStringLiteral("default"), QStringLiteral("examples"),
                                  QStringLiteral("enum"), QStringLiteral("const")};
    while (!todo.isEmpty()) {
        auto [v, base] = todo.takeLast();
        if (v.isObject()) {
            const auto o = v.toObject();
            if (o.value(QStringLiteral("$id")).isString()) {
                base = base.resolved(QUrl(o.value(QStringLiteral("$id")).toString()));
                insert(base, v);
            }
            for (auto it = o.begin(); it != o.end(); ++it)
                if (!annotations.contains(it.key()) && (it->isObject() || it->isArray()))
                    todo.append({it.value(), base});
        } else if (v.isArray()) {
            for (const auto &child : v.toArray()) todo.append({child, base});
        }
    }
    m_documents = std::move(documents);
}
Schema SchemaRegistry::resolve(QUrl ref) const
{
    const QString fragment = ref.fragment(QUrl::FullyDecoded);
    ref.setFragment({});
    auto it = m_documents.constFind(uriKey(ref));
    if (it == m_documents.cend())
        throw A2uiCatalogError(QStringLiteral("Unregistered schema: ") + ref.toString());
    QJsonValue value = it.value()->schema;
    if (fragment.isEmpty()) return value;
    if (!fragment.startsWith(QLatin1Char('/'))) {
        QList<QJsonValue> todo{value};
        while (!todo.isEmpty()) {
            auto v = todo.takeLast();
            if (v.isObject()) {
                auto o = v.toObject();
                if (o.value(QStringLiteral("$anchor")) == fragment
                    || o.value(QStringLiteral("$dynamicAnchor")) == fragment) return v;
                for (const auto &child : o) todo.append(child);
            } else if (v.isArray()) for (const auto &child : v.toArray()) todo.append(child);
        }
    } else {
        for (QString part : fragment.mid(1).split(QLatin1Char('/'))) {
            for (qsizetype i = 0; i < part.size(); ++i)
                if (part[i] == QLatin1Char('~') && (i + 1 == part.size()
                    || (part[++i] != QLatin1Char('0') && part[i] != QLatin1Char('1'))))
                    throw A2uiCatalogError(QStringLiteral("Malformed schema pointer"));
            part.replace(QLatin1String("~1"), QLatin1String("/"));
            part.replace(QLatin1String("~0"), QLatin1String("~"));
            if (value.isObject()) value = value.toObject().value(part);
            else if (value.isArray()) {
                bool ok; auto index = part.toLongLong(&ok);
                if (!ok || index < 0 || QString::number(index) != part || index >= value.toArray().size())
                    value = QJsonValue::Undefined;
                else value = value.toArray().at(index);
            } else value = QJsonValue::Undefined;
            if (value.isUndefined()) break;
        }
        if (!value.isUndefined()) return value;
    }
    throw A2uiCatalogError(QStringLiteral("Unresolved schema fragment: ") + fragment);
}
QByteArray SchemaRegistry::bundledBytes(QStringView name)
{
    return a2ui::SchemaRegistry::bundledBytes(name);
}
SchemaRegistry SchemaRegistry::bundled()
{
    static const SchemaRegistry shared = [] {
    SchemaRegistry registry;
    const QStringList names{
        QStringLiteral("agent_capabilities.json"),
        QStringLiteral("agent_to_renderer.json"),
        QStringLiteral("agent_to_renderer_list.json"),
        QStringLiteral("agent_to_renderer_list_wrapper.json"),
        QStringLiteral("catalog_definition.json"),
        QStringLiteral("common_types.json"),
        QStringLiteral("renderer_capabilities.json"),
        QStringLiteral("renderer_data_model.json"),
        QStringLiteral("renderer_to_agent.json"),
        QStringLiteral("renderer_to_agent_list.json"),
        QStringLiteral("renderer_to_agent_list_wrapper.json"),
        QStringLiteral("sample.json"),
        QStringLiteral("catalog.json")};
    for (const auto &name : names) {
        auto schema = QJsonDocument::fromJson(bundledBytes(name)).object();
        registry.add(QUrl(name), schema);
        for (const auto &base : {QStringLiteral("https://a2ui.org/specification/v1_0/"),
                                QStringLiteral("https://a2ui.org/specification/v1_0/json/"),
                                QStringLiteral("https://a2ui.org/specification/v1_0/catalogs/basic/")})
            registry.add(QUrl(base + name), schema);
    }
    return registry;
    }();
    return shared;
}
SchemaValidator::SchemaValidator(SchemaLimits limits) : m_limits(limits)
{
    if (limits.instanceDepth < 0 || limits.schemaDepth < 0 || limits.maxNodes < 1
        || limits.maxBytes < 1 || limits.maxIssues < 1 || !limits.work)
        throw A2uiValidationError(QStringLiteral("Invalid schema limits"));
}
SchemaValidator::~SchemaValidator() = default;
CompiledSchema SchemaValidator::compile(Schema schema, const SchemaRegistry &registry) const
{
    try {
        bound(schema, m_limits.schemaDepth, m_limits);
        auto root = backendJson(schema);
        // The backend's bundled 2020-12 metaschema needs no external resolver.
        static const auto meta = js::make_json_schema(js::draft202012::schema_draft202012<Json>::get_schema());
        js::evaluation_work work{size_t(m_limits.work), 0, 0, {}};
        js::evaluation_work_scope scope(work);
        if (!meta.is_valid(root)) throw A2uiCatalogError(QStringLiteral("Malformed draft2020-12 schema"));
        // Preflight syntax and reachable refs without constructing either
        // evaluation program. Unreferenced registered documents are untouched.
        auto context = registry;
        const QUrl retrieval(QStringLiteral("https://a2ui.invalid/schema-root"));
        // An unnamed root needs a stable retrieval base in both preflight and
        // jsoncons. Relative registrations resolve under that base, sharing
        // their document rather than converting another copy.
        for (auto it = registry.m_documents.begin(); it != registry.m_documents.end(); ++it) {
            const QUrl uri(it.key());
            if (uri.isRelative()) {
                const auto alias = uriKey(retrieval.resolved(uri));
                if (!context.m_documents.contains(alias)) context.m_documents.insert(alias, it.value());
            }
        }
        context.add(retrieval, schema);
        QSet<QString> checked, resources;
        qsizetype bytes = 0, nodes = 0;
        QCryptographicHash fingerprint(QCryptographicHash::Sha256);
        fingerprint.addData(QJsonDocument(QJsonArray{schema}).toJson(QJsonDocument::Compact));
        auto converted = [](const std::shared_ptr<SchemaRegistry::Document> &document) {
            std::lock_guard lock(document->mutex);
            if (!document->converted) document->converted.emplace(backendJson(document->schema));
            return *document->converted;
        };
        std::function<void(QJsonValue, QUrl, qsizetype, bool)> check = [&](QJsonValue value, QUrl base, qsizetype depth, bool applyId) {
            if (++nodes > m_limits.maxNodes) throw A2uiCatalogError(QStringLiteral("Schema ref work limit exceeded"));
            if (depth > m_limits.schemaDepth) throw A2uiCatalogError(QStringLiteral("Schema ref depth limit exceeded"));
            if (!value.isObject()) return;
            const auto object = value.toObject();
            if (applyId && object.value(QStringLiteral("$id")).isString()) base = base.resolved(QUrl(object.value(QStringLiteral("$id")).toString()));
            if (object.value(QStringLiteral("pattern")).isString()) compileSchemaPattern(object.value(QStringLiteral("pattern")).toString().toStdString());
            const auto patternMap = object.value(QStringLiteral("patternProperties")).toObject();
            for (auto it = patternMap.begin(); it != patternMap.end(); ++it) compileSchemaPattern(it.key().toStdString());
            for (const auto &keyword : {QStringLiteral("$ref"), QStringLiteral("$dynamicRef")}) if (object.value(keyword).isString()) {
                const auto uri = base.resolved(QUrl(object.value(keyword).toString()));
                const auto key = uriKey(uri);
                // jsoncons supplies the official dialect/metavocabularies
                // internally, just as make_json_schema's built-in resolver does.
                static const QSet<QString> builtins{
                    QStringLiteral("https://json-schema.org/draft/2020-12/schema"),
                    QStringLiteral("https://json-schema.org/draft/2020-12/meta/core"),
                    QStringLiteral("https://json-schema.org/draft/2020-12/meta/applicator"),
                    QStringLiteral("https://json-schema.org/draft/2020-12/meta/validation"),
                    QStringLiteral("https://json-schema.org/draft/2020-12/meta/unevaluated"),
                    QStringLiteral("https://json-schema.org/draft/2020-12/meta/format-annotation"),
                    QStringLiteral("https://json-schema.org/draft/2020-12/meta/format-assertion"),
                    QStringLiteral("https://json-schema.org/draft/2020-12/meta/content"),
                    QStringLiteral("https://json-schema.org/draft/2020-12/meta/meta-data")};
                auto baseUri = uri; baseUri.setFragment({});
                if (builtins.contains(uriKey(baseUri))) continue;
                if (!checked.contains(key)) {
                    if (checked.size() >= 256) throw A2uiCatalogError(QStringLiteral("Schema ref graph limit exceeded"));
                    checked.insert(key);
                    // Verify the fragment too, including local refs and anchors.
                    context.resolve(uri);
                    auto documentUri = uri; documentUri.setFragment({});
                    const auto resourceKey = uriKey(documentUri);
                    if (resources.contains(resourceKey)) continue;
                    resources.insert(resourceKey);
                    const auto doc = context.m_documents.value(resourceKey);
                    if (!doc) throw A2uiCatalogError(QStringLiteral("Unregistered schema: ") + key);
                    bound(doc->schema, m_limits.schemaDepth, m_limits);
                    const auto json = converted(doc);
                    if (!meta.is_valid(json)) throw A2uiCatalogError(QStringLiteral("Malformed referenced draft2020-12 schema: ") + key);
                    const auto encoded = QJsonDocument(QJsonArray{doc->schema}).toJson(QJsonDocument::Compact);
                    bytes += encoded.size();
                    if (bytes > 64 * m_limits.maxBytes) throw A2uiCatalogError(QStringLiteral("Schema registry byte limit exceeded"));
                    fingerprint.addData(resourceKey.toUtf8()); fingerprint.addData(encoded);
                    // A retrieved nested resource's URI already includes its
                    // relative $id. Applying it again changes nested/ to
                    // nested/nested/ (draft2020-12 ref-and-id3 regression).
                    check(doc->schema, documentUri, depth + 1, false);
                }
            }
            const QStringList maps{QStringLiteral("$defs"), QStringLiteral("definitions"), QStringLiteral("properties"), QStringLiteral("patternProperties"), QStringLiteral("dependentSchemas")};
            for (const auto &key : maps) for (const auto &child : object.value(key).toObject()) check(child, base, depth + 1, true);
            for (const auto &key : {QStringLiteral("items"), QStringLiteral("additionalProperties"), QStringLiteral("unevaluatedProperties"), QStringLiteral("contains"), QStringLiteral("not"), QStringLiteral("if"), QStringLiteral("then"), QStringLiteral("else"), QStringLiteral("propertyNames"), QStringLiteral("unevaluatedItems")})
                if (object.contains(key)) check(object.value(key), base, depth + 1, true);
            for (const auto &key : {QStringLiteral("allOf"), QStringLiteral("anyOf"), QStringLiteral("oneOf"), QStringLiteral("prefixItems")}) for (const auto &child : object.value(key).toArray()) check(child, base, depth + 1, true);
        };
        check(schema, retrieval, 0, true);
        // Share complete contextual programs too. A common schema depends on
        // catalog.json for FunctionCall, so the cache includes reachable
        // document content rather than assuming one global common program.
        const auto key = fingerprint.result();
        static std::mutex cacheMutex;
        static QMap<QByteArray, std::shared_ptr<SchemaProgram>> cache;
        std::lock_guard cacheLock(cacheMutex);
        if (const auto found = cache.constFind(key); found != cache.cend()) return {*found};
        auto program = std::make_shared<SchemaProgram>();
        program->build = [root = std::move(root), context, converted, retrieval, limits = m_limits](bool formats) {
            js::evaluation_work compilationWork{size_t(limits.work), 0, 0, {}};
            js::evaluation_work_scope compilationScope(compilationWork);
            auto resolve = [&](const jsoncons::uri &uri) -> Json {
                const auto key = uriKey(QUrl(text(uri.base().string())));
                const auto doc = context.m_documents.value(key);
                if (!doc) throw A2uiCatalogError(QStringLiteral("Unregistered schema: ") + key);
                return converted(doc);
            };
            auto options = js::evaluation_options{}.short_circuit_properties(true);
            options.pattern_compilation(compileSchemaPattern);
            options.require_format_validation(formats);
            return js::make_json_schema(root, retrieval.toString().toStdString(), resolve, options);
        };
        if (cache.size() >= 128) cache.erase(cache.begin());
        cache.insert(key, program);
        return {std::move(program)};
    } catch (const A2uiError &) { throw; }
    catch (const std::exception &e) { throw A2uiCatalogError(QStringLiteral("Schema compilation: ") + text(e.what())); }
}
bool SchemaValidator::isValid(const CompiledSchema &schema, QJsonValue value, bool formats, quint64 *visits) const
{
    if (visits) *visits = 0;
    if (!schema.program) throw A2uiValidationError(QStringLiteral("Empty compiled schema"));
    bound(value, m_limits.instanceDepth, m_limits);
    js::evaluation_work work{size_t(m_limits.work), 0, 0, {}};
    js::evaluation_work_scope scope(work);
    try {
        const auto &program = schema.program->get(formats);
        bool valid = program.is_valid(backendJson(value));
        if (visits) *visits = work.visited;
        return valid;
    } catch (const std::exception &e) {
        if (visits) *visits = work.visited;
        throw A2uiValidationError(QStringLiteral("Schema validation: ") + text(e.what()));
    }
}
QList<SchemaIssue> SchemaValidator::validate(const CompiledSchema &schema, QJsonValue value, bool formats) const
{
    if (!schema.program) throw A2uiValidationError(QStringLiteral("Empty compiled schema"));
    bound(value, m_limits.instanceDepth, m_limits);
    js::evaluation_work work{size_t(m_limits.work), 0, 0, {}};
    js::evaluation_work_scope scope(work);
    QList<SchemaIssue> issues;
    std::function<void(const js::validation_message &)> append = [&](const auto &m) {
        if (issues.size() >= m_limits.maxIssues) return;
        QString schemaPath = text(m.schema_location().string());
        const auto keyword = text(m.keyword());
        // These jsoncons factories report the parent schema URI, unlike other keywords.
        if (keyword == QLatin1String("type") || keyword == QLatin1String("properties")
            || keyword == QLatin1String("patternProperties") || keyword == QLatin1String("propertyNames")
            || keyword == QLatin1String("dependentRequired") || keyword == QLatin1String("dependentSchemas")
            || keyword == QLatin1String("unevaluatedProperties") || keyword == QLatin1String("unevaluatedItems")) {
            QUrl uri(schemaPath);
            uri.setFragment(uri.fragment(QUrl::FullyDecoded) + QLatin1Char('/') + keyword);
            schemaPath = uri.toString(QUrl::FullyEncoded);
        }
        issues.append({text(m.instance_location().string()), schemaPath, keyword, text(m.message())});
        for (const auto &detail : m.details()) append(detail);
    };
    try {
        schema.program->get(formats).validate(backendJson(value),
            [&](const js::validation_message &m) {
                append(m);
                return issues.size() >= m_limits.maxIssues ? js::walk_result::abort : js::walk_result::advance;
            });
    } catch (const std::exception &e) {
        throw A2uiValidationError(QStringLiteral("Schema validation: ") + text(e.what()));
    }
    return issues;
}
}
