// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "schema_internal.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <cmath>
#include <mutex>

static void initializeMetaschemas()
{
    static const bool initialized = [] {
        Q_INIT_RESOURCE(a2ui_schema_meta);
        return true;
    }();
    Q_UNUSED(initialized);
}

namespace a2ui::schema {
namespace {
[[noreturn]] void invalid(const QString &key, const QString &location, const QString &reason)
{
    throw A2uiCatalogError(
        QStringLiteral("Schema keyword '%1' at %2: %3").arg(key, childLocation(location, key), reason));
}
const QStringList &mapKeywords()
{
    static const QStringList keys{QStringLiteral("$defs"),
                                  QStringLiteral("definitions"),
                                  QStringLiteral("properties"),
                                  QStringLiteral("patternProperties"),
                                  QStringLiteral("dependentSchemas"),
                                  QStringLiteral("components"),
                                  QStringLiteral("functions")};
    return keys;
}
const QSet<QString> &supportedKeywords()
{
    static const QSet<QString> keys = [] {
        QSet<QString> result{
            QStringLiteral("$id"), QStringLiteral("$schema"), QStringLiteral("$ref"),
            QStringLiteral("$anchor"), QStringLiteral("$dynamicRef"), QStringLiteral("$dynamicAnchor"),
            QStringLiteral("$vocabulary"), QStringLiteral("$comment"), QStringLiteral("type"),
            QStringLiteral("const"), QStringLiteral("enum"), QStringLiteral("required"),
            QStringLiteral("dependentRequired"), QStringLiteral("uniqueItems"), QStringLiteral("pattern"),
            QStringLiteral("format"), QStringLiteral("title"), QStringLiteral("description"),
            QStringLiteral("default"), QStringLiteral("examples"), QStringLiteral("deprecated"),
            QStringLiteral("readOnly"), QStringLiteral("writeOnly"), QStringLiteral("contentEncoding"),
            QStringLiteral("contentMediaType"),
            // Explicit A2UI annotations. These never establish identifiers or refs.
            QStringLiteral("allowedParents"), QStringLiteral("allowedChildren"),
            QStringLiteral("allowedCallers"), QStringLiteral("requiresUserActivation"),
            QStringLiteral("returnType"), QStringLiteral("metadata"), QStringLiteral("discriminator"),
            QStringLiteral("parameters"), QStringLiteral("catalogId"), QStringLiteral("protocolVersion"),
            QStringLiteral("instructions")};
        for (const auto &key : mapKeywords())
            result.insert(key);
        for (int i = 0; i < count(Single{}); ++i)
            result.insert(keyword(Single(i)));
        for (int i = 0; i < count(Array{}); ++i)
            result.insert(keyword(Array(i)));
        for (int i = 0; i < count(Bound{}); ++i)
            result.insert(keyword(Bound(i)));
        return result;
    }();
    return keys;
}
unsigned typeBit(QStringView name)
{
    if (name == QLatin1String("null"))
        return 1U << QJsonValue::Null;
    if (name == QLatin1String("boolean"))
        return 1U << QJsonValue::Bool;
    if (name == QLatin1String("number"))
        return 1U << QJsonValue::Double;
    if (name == QLatin1String("string"))
        return 1U << QJsonValue::String;
    if (name == QLatin1String("array"))
        return 1U << QJsonValue::Array;
    if (name == QLatin1String("object"))
        return 1U << QJsonValue::Object;
    if (name == QLatin1String("integer"))
        return 1U << 7;
    return 0;
}
void addMetaschemas(SchemaRegistry &registry);
class Compiler {
public:
    SchemaRegistry registry;
    SchemaLimits limits;
    SchemaResolver resolver;
    QMap<QString, QString> documentBases;
    std::shared_ptr<SchemaProgram> program = std::make_shared<SchemaProgram>();
    QMap<QString, int> locations;
    QList<QPair<int, QUrl>> refs, dynamicRefs;
    QSet<QString> documents;
    quint64 bytes = 0;
    bool hasMetaschemas = false;
    Budget budget;

    Compiler(SchemaRegistry context, SchemaLimits bounds, SchemaResolver resolve)
        : registry(std::move(context)), limits(bounds), resolver(std::move(resolve)), budget(bounds)
    {
    }

    int resource(const QString &uri)
    {
        for (int i = 0; i < program->resources.size(); ++i)
            if (program->resources[i].uri == uri)
                return i;
        budget.reserve(sizeof(Resource) + quint64(uri.size()) * 2);
        program->resources.append({uri, {}});
        return int(program->resources.size()) - 1;
    }
    int name(const QString &anchor)
    {
        const auto found = program->dynamicNames.indexOf(anchor);
        if (found >= 0)
            return int(found);
        program->dynamicNames.append(anchor);
        return int(program->dynamicNames.size()) - 1;
    }
    QStringList strings(QJsonValue value, const QString &key, const QString &location)
    {
        if (!value.isArray())
            invalid(key, location, QStringLiteral("expected a string array"));
        QStringList result;
        QSet<QString> seen;
        for (const auto &item : value.toArray()) {
            if (!item.isString())
                invalid(key, location, QStringLiteral("expected distinct strings"));
            const auto text = item.toString();
            budget.charge(2 + quint64(text.size()) / 16);
            budget.reserve(quint64(text.size()) * 2 + sizeof(QString) * 2 + 64);
            if (seen.contains(text))
                invalid(key, location, QStringLiteral("expected distinct strings"));
            seen.insert(text);
            result.append(text);
        }
        return result;
    }
    int build(QJsonValue value, QUrl base, QString location, int depth = 0, bool applyId = true)
    {
        budget.charge(1 + quint64(location.size()) / 16);
        if (depth > std::min(limits.schemaDepth, qsizetype(256)) ||
            program->nodes.size() >= size_t(limits.maxNodes))
            invalid(QStringLiteral("$ref"), location,
                    QStringLiteral("schema graph depth/node limit exceeded"));
        const auto found = locations.constFind(location);
        if (found != locations.cend())
            return *found;
        if (!value.isBool() && !value.isObject())
            invalid(QStringLiteral("schema"), location, QStringLiteral("expected object or boolean"));
        budget.reserve(sizeof(Node) + quint64(location.size()) * 4);
        const int id = int(program->nodes.size());
        program->nodes.emplace_back();
        auto &node = program->nodes.back();
        locations.insert(location, id);
        node.source = value;
        node.location = location;
        const auto object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            budget.charge();
            if (!supportedKeywords().contains(it.key()))
                invalid(it.key(), location, QStringLiteral("unsupported in the A2UI 2020-12 profile"));
        }
        if (object.contains(QStringLiteral("$id"))) {
            const auto v = object.value(QStringLiteral("$id"));
            const QUrl uri(v.toString());
            if (!v.isString() || !uri.isValid() || !uri.fragment().isEmpty())
                invalid(QStringLiteral("$id"), location,
                        QStringLiteral("expected a URI without a nonempty fragment"));
            // Registry metadata already applies the ID of a retrieved
            // resource. Both retrieval aliases and canonical IDs name this node.
            if (applyId)
                base = base.resolved(uri);
            location = canonicalUri(base);
            static const QSet<QString> reserved = [] {
                QSet<QString> result;
                for (const auto &name :
                     {QStringLiteral("schema"), QStringLiteral("meta/core"),
                      QStringLiteral("meta/applicator"), QStringLiteral("meta/validation"),
                      QStringLiteral("meta/unevaluated"), QStringLiteral("meta/meta-data"),
                      QStringLiteral("meta/content"), QStringLiteral("meta/format-annotation"),
                      QStringLiteral("meta/format-assertion")})
                    result.insert(QStringLiteral("https://json-schema.org/draft/2020-12/") + name);
                return result;
            }();
            if (reserved.contains(location)) {
                try {
                    if (!hasMetaschemas) {
                        addMetaschemas(registry);
                        hasMetaschemas = true;
                    }
                    if (!equalJson(value, registry.resolve(base), budget))
                        invalid(QStringLiteral("$id"), location, QStringLiteral("reserved metaschema URI"));
                } catch (const A2uiCatalogError &error) {
                    invalid(QStringLiteral("$id"), location,
                            QStringLiteral("reserved metaschema URI: ") + error.info().message);
                }
            }
            if (auto known = resolver(base, &budget); known && !equalJson(value, known->value, budget))
                invalid(QStringLiteral("$id"), location,
                        QStringLiteral("conflicts with a registered resource"));
            if (locations.contains(location) && locations.value(location) != id)
                invalid(QStringLiteral("$id"), location, QStringLiteral("duplicate identifier"));
            locations.insert(location, id);
            node.location = location;
        }
        auto resourceUri = base;
        resourceUri.setFragment({});
        node.resource = resource(canonicalUri(resourceUri));
        for (const auto &key : {QStringLiteral("$anchor"), QStringLiteral("$dynamicAnchor")}) {
            if (!object.contains(key))
                continue;
            const auto v = object.value(key);
            const auto anchor = v.toString();
            static const QRegularExpression syntax(QStringLiteral("^[A-Za-z_][-A-Za-z0-9._]*$"));
            if (!v.isString() || !syntax.match(anchor).hasMatch())
                invalid(key, location, QStringLiteral("invalid anchor"));
            auto uri = resourceUri;
            uri.setFragment(anchor);
            const auto target = canonicalUri(uri);
            if (locations.contains(target) && locations.value(target) != id)
                invalid(key, location, QStringLiteral("duplicate anchor"));
            locations.insert(target, id);
            if (key == QLatin1String("$dynamicAnchor")) {
                node.dynamicAnchor = name(anchor);
                program->resources[node.resource].anchors.append({node.dynamicAnchor, id});
            }
        }
        if (object.contains(QStringLiteral("$schema"))) {
            const auto dialect = object.value(QStringLiteral("$schema")).toString();
            if (dialect != QLatin1String("https://json-schema.org/draft/2020-12/schema"))
                invalid(QStringLiteral("$schema"), location,
                        QStringLiteral("unsupported dialect: ") + dialect);
        }
        if (object.contains(QStringLiteral("$vocabulary"))) {
            const auto v = object.value(QStringLiteral("$vocabulary"));
            if (!v.isObject())
                invalid(QStringLiteral("$vocabulary"), location, QStringLiteral("expected an object"));
            const auto vocabularies = v.toObject();
            static const QSet<QString> supported{
                QStringLiteral("core"),       QStringLiteral("applicator"),
                QStringLiteral("validation"), QStringLiteral("unevaluated"),
                QStringLiteral("meta-data"),  QStringLiteral("format-annotation"),
                QStringLiteral("content")};
            for (auto it = vocabularies.begin(); it != vocabularies.end(); ++it) {
                if (!it->isBool())
                    invalid(QStringLiteral("$vocabulary"), location,
                            QStringLiteral("expected boolean flags"));
                if (it->toBool() &&
                    (!it.key().startsWith(QLatin1String("https://json-schema.org/draft/2020-12/vocab/")) ||
                     !supported.contains(it.key().section(QLatin1Char('/'), -1))))
                    invalid(QStringLiteral("$vocabulary"), location,
                            QStringLiteral("unsupported required vocabulary: ") + it.key());
            }
        }
        // The profile has a closed keyword set, so syntax can be checked
        // directly once. Evaluating the metaschema for every subschema would
        // allocate a second instance/memo graph during catalog compilation.
        for (const auto &key : {QStringLiteral("$id"), QStringLiteral("$comment"), QStringLiteral("title"),
                                QStringLiteral("description")}) {
            if (object.contains(key) && !object.value(key).isString())
                invalid(key, location, QStringLiteral("expected a string"));
        }
        for (const auto &key :
             {QStringLiteral("deprecated"), QStringLiteral("readOnly"), QStringLiteral("writeOnly")}) {
            if (object.contains(key) && !object.value(key).isBool())
                invalid(key, location, QStringLiteral("expected a boolean"));
        }
        if (object.contains(QStringLiteral("examples")) &&
            !object.value(QStringLiteral("examples")).isArray())
            invalid(QStringLiteral("examples"), location, QStringLiteral("expected an array"));
        for (const auto &key : {QStringLiteral("$ref"), QStringLiteral("$dynamicRef"),
                                QStringLiteral("pattern"), QStringLiteral("format"),
                                QStringLiteral("contentEncoding"), QStringLiteral("contentMediaType")}) {
            if (object.contains(key) && !object.value(key).isString())
                invalid(key, location, QStringLiteral("expected a string"));
        }
        if (value.isBool())
            node.boolean = value.toBool() ? 1 : 0;
        if (object.contains(QStringLiteral("type"))) {
            const auto v = object.value(QStringLiteral("type"));
            const auto types = v.isArray() ? v.toArray() : QJsonArray{v};
            if (types.isEmpty())
                invalid(QStringLiteral("type"), location, QStringLiteral("empty type array"));
            for (const auto &type : types) {
                const auto bit = typeBit(type.toString());
                if (!type.isString() || !bit || (node.types & bit))
                    invalid(QStringLiteral("type"), location, QStringLiteral("invalid or duplicate type"));
                node.types |= bit;
            }
        }
        for (int k = 0; k < count(Bound{}); ++k) {
            const auto key = keyword(Bound(k));
            if (!object.contains(key))
                continue;
            const auto v = object.value(key);
            const double number = v.toDouble();
            if (!v.isDouble() || (k == int(Bound::Multiple) && number <= 0) ||
                (k > int(Bound::Multiple) && (number < 0 || std::floor(number) != number)))
                invalid(key, location, QStringLiteral("invalid numeric bound"));
            node.bounds[k] = number;
            if (k <= int(Bound::Multiple))
                node.numbers[k] = decimal(v);
        }
        if (object.contains(QStringLiteral("required")))
            node.required =
                strings(object.value(QStringLiteral("required")), QStringLiteral("required"), location);
        if (object.contains(QStringLiteral("dependentRequired"))) {
            const auto v = object.value(QStringLiteral("dependentRequired"));
            if (!v.isObject())
                invalid(QStringLiteral("dependentRequired"), location, QStringLiteral("expected an object"));
            const auto dependencies = v.toObject();
            for (auto it = dependencies.begin(); it != dependencies.end(); ++it)
                node.dependentRequired.append(
                    {it.key(), strings(it.value(), QStringLiteral("dependentRequired"), location)});
        }
        if (object.contains(QStringLiteral("uniqueItems")) &&
            !object.value(QStringLiteral("uniqueItems")).isBool())
            invalid(QStringLiteral("uniqueItems"), location, QStringLiteral("expected a boolean"));
        node.unique = object.value(QStringLiteral("uniqueItems")).toBool();
        node.hasConst = object.contains(QStringLiteral("const"));
        node.constant = object.value(QStringLiteral("const"));
        node.hasEnum = object.contains(QStringLiteral("enum"));
        if (node.hasEnum && !object.value(QStringLiteral("enum")).isArray())
            invalid(QStringLiteral("enum"), location, QStringLiteral("expected an array"));
        node.enumeration = object.value(QStringLiteral("enum")).toArray();
        for (const auto &key : mapKeywords()) {
            if (!object.contains(key))
                continue;
            const auto v = object.value(key);
            if (!v.isObject())
                invalid(key, location, QStringLiteral("expected a schema map"));
            const auto children = v.toObject();
            for (auto it = children.begin(); it != children.end(); ++it) {
                budget.reserve(sizeof(Property) * 2 + quint64(it.key().size()) * 2);
                const int child =
                    build(it.value(), base, childLocation(childLocation(location, key), it.key()), depth + 1);
                if (key == QLatin1String("properties"))
                    node.properties.append({it.key(), child});
                if (key == QLatin1String("dependentSchemas"))
                    node.dependentSchemas.append({it.key(), child});
                if (key == QLatin1String("patternProperties")) {
                    try {
                        node.patterns.append({compilePattern(it.key()), child});
                    } catch (const std::exception &error) {
                        invalid(key, location, QString::fromUtf8(error.what()));
                    }
                }
            }
        }
        for (int k = 0; k < count(Single{}); ++k) {
            const auto key = keyword(Single(k));
            if (object.contains(key))
                node.single[k] = build(object.value(key), base, childLocation(location, key), depth + 1);
        }
        for (int k = 0; k < count(Array{}); ++k) {
            const auto key = keyword(Array(k));
            if (!object.contains(key))
                continue;
            const auto v = object.value(key);
            if (!v.isArray() || v.toArray().isEmpty())
                invalid(key, location, QStringLiteral("expected a nonempty schema array"));
            int i = 0;
            for (const auto &child : v.toArray()) {
                budget.reserve(sizeof(int) * 2);
                node.arrays[k].append(build(child, base,
                                            childLocation(childLocation(location, key), QString::number(i++)),
                                            depth + 1));
            }
        }
        if (object.contains(QStringLiteral("pattern"))) {
            try {
                node.pattern = compilePattern(object.value(QStringLiteral("pattern")).toString());
            } catch (const std::exception &error) {
                invalid(QStringLiteral("pattern"), location, QString::fromUtf8(error.what()));
            }
        }
        node.format = object.value(QStringLiteral("format")).toString();
        if (object.contains(QStringLiteral("$ref")))
            refs.append({id, base.resolved(QUrl(object.value(QStringLiteral("$ref")).toString()))});
        if (object.contains(QStringLiteral("$dynamicRef")))
            dynamicRefs.append(
                {id, base.resolved(QUrl(object.value(QStringLiteral("$dynamicRef")).toString()))});
        return id;
    }
    ResolvedSchema resolved(QUrl uri)
    {
        if (auto supplied = resolver(uri, &budget))
            return *supplied;
        // Only built-in metaschemas are added after taking the host registry
        // snapshot. Their IDs are absolute and fixed by the bundled resources.
        auto document = uri;
        document.setFragment({});
        const auto source = registry.resolve(document);
        auto base = document;
        const auto id = source.toObject().value(QStringLiteral("$id"));
        if (id.isString())
            base = document.resolved(QUrl(id.toString()));
        return resolveInDocument(source, base, uri.fragment(QUrl::FullyDecoded), &budget);
    }
    void alias(const QString &key, int node)
    {
        if (locations.contains(key))
            return;
        budget.charge(1 + quint64(key.size()) / 32);
        budget.reserve(64 + quint64(key.size()) * 2);
        locations.insert(key, node);
    }
    int target(QUrl uri)
    {
        const auto key = canonicalUri(uri);
        budget.charge(1 + quint64(key.size()) / 32);
        if (locations.contains(key))
            return locations.value(key);
        auto document = uri;
        document.setFragment({});
        const auto documentKey = canonicalUri(document);
        if (!hasMetaschemas &&
            documentKey.startsWith(QLatin1String("https://json-schema.org/draft/2020-12/"))) {
            addMetaschemas(registry);
            hasMetaschemas = true;
        }
        if (!documents.contains(documentKey)) {
            if (documents.size() >= 256)
                invalid(QStringLiteral("$ref"), key, QStringLiteral("resource limit exceeded"));
            documents.insert(documentKey);
            const auto resource = resolved(document);
            const auto source = resource.value;
            documentBases.insert(documentKey, resource.location);
            boundJson(source, limits.schemaDepth, limits);
            const auto encoded = QJsonDocument(QJsonArray{source}).toJson(QJsonDocument::Compact);
            budget.charge(1 + quint64(encoded.size()) / 32);
            bytes += quint64(encoded.size());
            program->maxDocumentBytes = std::max(program->maxDocumentBytes, quint64(encoded.size()));
            if (bytes > quint64(limits.maxBytes) * 32)
                invalid(QStringLiteral("$ref"), key, QStringLiteral("registry memory limit exceeded"));
            if (locations.contains(resource.location))
                alias(documentKey, locations.value(resource.location));
            else
                build(source, resource.base, documentKey, 0, false);
        }
        if (locations.contains(key))
            return locations.value(key);
        const auto resource = resolved(uri);
        int node;
        if (locations.contains(resource.location))
            node = locations.value(resource.location);
        else
            node = build(resource.value, resource.base, resource.location, 0, !resource.identifierApplied);
        alias(key, node);
        return node;
    }
    void finish()
    {
        int r = 0, d = 0;
        while (r < refs.size() || d < dynamicRefs.size()) {
            if (r < refs.size()) {
                const auto [id, uri] = refs[r++];
                const int resolved = target(uri);
                program->nodes[size_t(id)].ref = resolved;
            } else {
                const auto [id, uri] = dynamicRefs[d++];
                const int resolved = target(uri);
                auto &node = program->nodes[size_t(id)];
                node.dynamicRef = resolved;
                const auto anchor = uri.fragment();
                if (!anchor.isEmpty() && !anchor.startsWith(QLatin1Char('/')) &&
                    program->nodes[size_t(resolved)].dynamicAnchor == name(anchor))
                    node.dynamicName = name(anchor);
            }
        }
        // Only adjacent const assertions on required properties imply these
        // guards. Annotation 'discriminator' is never trusted as an assertion.
        for (auto &node : program->nodes) {
            for (const auto &property : node.properties) {
                const auto &child = program->nodes[size_t(property.node)];
                if (!child.hasConst)
                    continue;
                for (const auto &required : node.required) {
                    // Guard inference must obey the compiler budget too: a
                    // wide required list must not hide quadratic string work.
                    budget.charge(1 + quint64(std::min(required.size(), property.name.size())) / 32);
                    if (required == property.name) {
                        budget.reserve(sizeof(Guard) * 2);
                        node.guards.append({property.name, child.constant});
                        break;
                    }
                }
            }
        }
        program->memory = budget.reserved() + bytes;
    }
};
void addMetaschemas(SchemaRegistry &registry)
{
    initializeMetaschemas();
    static const QList<QPair<QUrl, QJsonObject>> documents = [] {
        QList<QPair<QUrl, QJsonObject>> result;
        for (const auto &name :
             {QStringLiteral("schema"), QStringLiteral("core"), QStringLiteral("applicator"),
              QStringLiteral("validation"), QStringLiteral("unevaluated"), QStringLiteral("meta-data"),
              QStringLiteral("content"), QStringLiteral("format-annotation"),
              QStringLiteral("format-assertion")}) {
            QFile file(QStringLiteral(":/a2ui/meta/") + name + QStringLiteral(".json"));
            if (!file.open(QIODevice::ReadOnly))
                throw A2uiCatalogError(QStringLiteral("Missing built-in metaschema: ") + name);
            const auto document = QJsonDocument::fromJson(file.readAll()).object();
            result.append({QUrl(document.value(QStringLiteral("$id")).toString()), document});
        }
        return result;
    }();
    for (const auto &[uri, document] : documents)
        registry.add(uri, document);
}
} // namespace
std::shared_ptr<const SchemaProgram> compileProgram(QJsonValue value, const SchemaRegistry &registry,
                                                    const SchemaLimits &limits, SchemaResolver resolver)
{
    Compiler compiler(registry, limits, std::move(resolver));
    const QUrl retrieval(QStringLiteral("https://a2ui.invalid/schema-root"));
    compiler.program->root = compiler.build(value, retrieval, canonicalUri(retrieval));
    compiler.finish();
    QCryptographicHash fingerprint(QCryptographicHash::Sha256);
    auto addFingerprint = [&](const QByteArray &bytes) {
        compiler.budget.charge(1 + quint64(bytes.size()) / 32);
        // Length framing separates resource identifiers and JSON documents;
        // registry aliases cannot manufacture an ambiguous concatenation.
        fingerprint.addData(QByteArray::number(bytes.size()));
        fingerprint.addData(QByteArrayView(":", 1));
        fingerprint.addData(bytes);
    };
    const auto rootEncoding = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    compiler.budget.charge(1 + quint64(rootEncoding.size()) / 32);
    addFingerprint(rootEncoding);
    for (const auto &document : compiler.documents) {
        addFingerprint(document.toUtf8());
        addFingerprint(compiler.documentBases.value(document).toUtf8());
        const auto encoded = QJsonDocument(QJsonArray{compiler.registry.resolve(QUrl(document))})
                                 .toJson(QJsonDocument::Compact);
        compiler.budget.charge(1 + quint64(encoded.size() + document.size()) / 32);
        addFingerprint(encoded);
    }
    const auto rootBytes = quint64(rootEncoding.size());
    compiler.program->memory += rootBytes;
    compiler.program->maxDocumentBytes = std::max(compiler.program->maxDocumentBytes, rootBytes);
    const auto key = fingerprint.result();
    static std::mutex mutex;
    static QMap<QByteArray, std::shared_ptr<const SchemaProgram>> cache;
    static quint64 cacheBytes = 0;
    std::lock_guard lock(mutex);
    if (const auto found = cache.constFind(key); found != cache.cend())
        return *found;
    constexpr quint64 maxCacheBytes = 32 * 1024 * 1024;
    while (!cache.isEmpty() &&
           (cache.size() >= 128 || cacheBytes + compiler.program->memory > maxCacheBytes)) {
        cacheBytes -= cache.begin().value()->memory;
        cache.erase(cache.begin());
    }
    if (compiler.program->memory <= maxCacheBytes) {
        cache.insert(key, compiler.program);
        cacheBytes += compiler.program->memory;
    }
    return compiler.program;
}
} // namespace a2ui::schema
