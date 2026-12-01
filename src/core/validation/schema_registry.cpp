// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "schema_internal.h"
#include <QFile>
#include <QJsonDocument>

static void initializeSchemas()
{
    static const bool initialized = [] {
        Q_INIT_RESOURCE(a2ui_schemas);
        return true;
    }();
    Q_UNUSED(initialized);
}
namespace a2ui::schema {
namespace {
enum class Position { Schema, Map, Array, Data };
Position childPosition(Position current, const QString &key)
{
    if (current == Position::Map || current == Position::Array)
        return Position::Schema;
    if (current != Position::Schema)
        return Position::Data;
    static const QHash<QString, Position> positions = [] {
        QHash<QString, Position> result;
        for (const auto &name :
             {QStringLiteral("$defs"), QStringLiteral("definitions"), QStringLiteral("properties"),
              QStringLiteral("patternProperties"), QStringLiteral("dependentSchemas"),
              QStringLiteral("components"), QStringLiteral("functions")})
            result.insert(name, Position::Map);
        for (int i = 0; i < count(Single{}); ++i)
            result.insert(keyword(Single(i)), Position::Schema);
        for (int i = 0; i < count(Array{}); ++i)
            result.insert(keyword(Array(i)), Position::Array);
        return result;
    }();
    return positions.value(key, Position::Data);
}
} // namespace
ResolvedSchema resolveInDocument(Schema value, QUrl base, const QString &fragment, Budget *budget)
{
    QString location = canonicalUri(base);
    if (fragment.isEmpty())
        return {value, base, location, true};
    if (!fragment.startsWith(QLatin1Char('/'))) {
        QList<QPair<QJsonValue, bool>> todo{{value, true}};
        while (!todo.isEmpty()) {
            const auto [current, root] = todo.takeLast();
            if (budget)
                budget->charge();
            if (!current.isObject())
                continue;
            const auto object = current.toObject();
            if (object.value(QStringLiteral("$anchor")) == fragment ||
                object.value(QStringLiteral("$dynamicAnchor")) == fragment) {
                auto anchored = base;
                anchored.setFragment(fragment);
                return {current, base, canonicalUri(anchored), root};
            }
            for (const auto &child : schemaChildren(object)) {
                // Anchors belong to a resource, not to embedded resources or
                // arbitrary annotation data inside its JSON representation.
                if (!child.isObject() || !child.toObject().contains(QStringLiteral("$id"))) {
                    if (budget)
                        budget->reserve(sizeof(QJsonValue) * 4);
                    todo.append({child, false});
                }
            }
        }
    } else {
        Position position = Position::Schema;
        for (QString part : fragment.mid(1).split(QLatin1Char('/'))) {
            for (qsizetype i = 0; i < part.size(); ++i) {
                if (part[i] == QLatin1Char('~') &&
                    (i + 1 == part.size() || (part[++i] != QLatin1Char('0') && part[i] != QLatin1Char('1'))))
                    throw A2uiCatalogError(QStringLiteral("Malformed schema pointer"));
            }
            part.replace(QLatin1String("~1"), QLatin1String("/"));
            part.replace(QLatin1String("~0"), QLatin1String("~"));
            if (budget)
                budget->charge(1 + quint64(part.size() + location.size()) / 32);
            const auto next = childPosition(position, part);
            if (value.isObject())
                value = value.toObject().value(part);
            else if (value.isArray()) {
                bool ok = false;
                const auto index = part.toLongLong(&ok);
                const auto array = value.toArray();
                if (!ok || index < 0 || QString::number(index) != part || index >= array.size())
                    value = QJsonValue::Undefined;
                else
                    value = array.at(index);
            } else
                value = QJsonValue::Undefined;
            if (value.isUndefined())
                break;
            location = childLocation(location, part);
            position = next;
            if (position == Position::Schema && value.isObject()) {
                const auto id = value.toObject().value(QStringLiteral("$id"));
                if (id.isString()) {
                    base = base.resolved(QUrl(id.toString()));
                    location = canonicalUri(base);
                }
            }
        }
        if (!value.isUndefined())
            return {value, base, location, position == Position::Schema};
    }
    throw A2uiCatalogError(QStringLiteral("Unresolved schema fragment: ") + fragment);
}
} // namespace a2ui::schema
namespace a2ui {
using namespace schema;
void SchemaRegistry::add(QUrl uri, Schema schema)
{
    boundJson(schema, 100, {});
    if (!schema.isObject() && !schema.isBool())
        throw A2uiCatalogError(QStringLiteral("A schema must be an object or boolean"));
    auto documents = m_documents; // atomic on duplicate IDs
    auto insert = [&](QUrl key, QJsonValue v, QUrl base) {
        base = base.adjusted(QUrl::NormalizePathSegments);
        if (base.fragment().isEmpty())
            base.setFragment({});
        const auto k = canonicalUri(key);
        if (documents.contains(k) && (documents.value(k)->schema != v || documents.value(k)->base != base))
            throw A2uiCatalogError(QStringLiteral("Conflicting schema URI: ") + k);
        if (documents.contains(k))
            return;
        // Retrieval aliases share immutable JSON and its canonical base.
        // Equal JSON with different relative-ID scopes remains distinct.
        for (const auto &document : std::as_const(documents))
            if (document->schema == v && document->base == base) {
                auto shared = document;
                documents.insert(k, std::move(shared));
                return;
            }
        documents.insert(k, std::make_shared<Document>(std::move(v), std::move(base)));
    };
    const auto identifier = schema.toObject().value(QStringLiteral("$id"));
    const auto rootBase = identifier.isString() ? uri.resolved(QUrl(identifier.toString())) : uri;
    insert(uri, schema, rootBase);
    // Only schema-bearing positions establish identifiers. Unknown annotations
    // (including arbitrary catalog metadata) cannot inject resource identifiers.
    QList<QPair<QJsonValue, QUrl>> todo{{schema, uri}};
    while (!todo.isEmpty()) {
        auto [v, base] = todo.takeLast();
        if (!v.isObject())
            continue;
        const auto o = v.toObject();
        if (o.value(QStringLiteral("$id")).isString()) {
            base = base.resolved(QUrl(o.value(QStringLiteral("$id")).toString()));
            insert(base, v, base);
        }
        for (const auto &child : schemaChildren(o))
            todo.append({child, base});
    }
    m_documents = std::move(documents);
}
Schema SchemaRegistry::resolve(QUrl ref) const
{
    const auto fragment = ref.fragment(QUrl::FullyDecoded);
    ref.setFragment({});
    const auto it = m_documents.constFind(canonicalUri(ref));
    if (it == m_documents.cend())
        throw A2uiCatalogError(QStringLiteral("Unregistered schema: ") + ref.toString());
    return resolveInDocument(it.value()->schema, it.value()->base, fragment).value;
}
QByteArray SchemaRegistry::bundledBytes(QStringView name)
{
    initializeSchemas();
    QString path = QStringLiteral(":/a2ui/schemas/specification/v1_0/json/") + name.toString();
    if (name == QLatin1String("catalog.json"))
        path = QStringLiteral(":/a2ui/schemas/catalogs/basic/v1/catalog.json");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw A2uiCatalogError(QStringLiteral("Unknown bundled schema"));
    return file.readAll();
}
SchemaRegistry SchemaRegistry::bundled()
{
    static const SchemaRegistry shared = [] {
        SchemaRegistry registry;
        const QStringList names{QStringLiteral("agent_capabilities.json"),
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

} // namespace a2ui
