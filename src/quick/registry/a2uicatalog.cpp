// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "a2uicatalog.h"
#include <core/common/identifier.h>
#include <core/processing/messageprocessor.h>
#include <QJsonArray>
#include <QJsonDocument>

namespace a2ui::quick {
static QJsonValue relocate(QJsonValue value, const QString &prefix, int depth = 0)
{
    if (depth > 100) throw A2uiCatalogError(QStringLiteral("Component schema depth exceeded"));
    if (!value.isObject()) return value;
    auto schema = value.toObject();
    if (schema.contains(QStringLiteral("$id")))
        throw A2uiCatalogError(QStringLiteral("Per-component schemas must be relocatable; omit $id"));
    const auto ref = schema.value(QStringLiteral("$ref")).toString();
    if (ref == QLatin1String("#") || ref.startsWith(QLatin1String("#/")))
        schema.insert(QStringLiteral("$ref"), prefix + ref.mid(1));
    for (const auto &key : {QStringLiteral("properties"), QStringLiteral("$defs"), QStringLiteral("patternProperties"), QStringLiteral("dependentSchemas")}) {
        if (!schema.value(key).isObject()) continue;
        auto map = schema.value(key).toObject();
        for (auto it = map.begin(); it != map.end(); ++it) it.value() = relocate(it.value(), prefix, depth + 1);
        schema.insert(key, map);
    }
    for (const auto &key : {QStringLiteral("allOf"), QStringLiteral("anyOf"), QStringLiteral("oneOf"), QStringLiteral("prefixItems")}) {
        if (!schema.value(key).isArray()) continue;
        auto list = schema.value(key).toArray();
        for (qsizetype i = 0; i < list.size(); ++i) list[i] = relocate(list[i], prefix, depth + 1);
        schema.insert(key, list);
    }
    for (const auto &key : {QStringLiteral("items"), QStringLiteral("contains"), QStringLiteral("additionalProperties"), QStringLiteral("unevaluatedProperties"), QStringLiteral("not"), QStringLiteral("if"), QStringLiteral("then"), QStringLiteral("else"), QStringLiteral("propertyNames"), QStringLiteral("unevaluatedItems")})
        if (schema.contains(key)) schema.insert(key, relocate(schema.value(key), prefix, depth + 1));
    return schema;
}
void A2uiCatalog::setCatalogId(QString id) noexcept
{
    if (m_id == id) return;
    m_id = std::move(id);
    QPointer<A2uiCatalog> alive(this);
    try {
        emit catalogIdChanged();
        if (alive) emit changed();
    } catch (...) {
        if (alive) fail(QStringLiteral("Catalog ID notification failed"));
    }
}
void A2uiCatalog::clearError()
{
    if (m_error.isEmpty()) return;
    m_error.clear();
    emit lastErrorChanged();
}
bool A2uiCatalog::fail(QString message) noexcept
{
    QPointer<A2uiCatalog> alive(this);
    try {
        if (m_error != message) {
            m_error = message;
            emit lastErrorChanged();
        }
        if (alive) emit registrationFailed(message);
    } catch (...) {
        // A host callback must not unwind through a QML call.
    }
    return false;
}
bool A2uiCatalog::addComponent(QString name, QJsonObject schema, QUrl url, QString accessibilityTarget) noexcept
{
    QPointer<A2uiCatalog> alive(this);
    try {
        if (!isIdentifier(name) || name == QLatin1String("Surface"))
            throw A2uiCatalogError(QStringLiteral("Invalid component identifier: ") + name);
        if (m_schemas.contains(name)) throw A2uiCatalogError(QStringLiteral("Duplicate component: ") + name);
        if (!ImplementationRegistry::isLocalQmlUrl(url))
            throw A2uiCatalogError(QStringLiteral("Component %1 requires an absolute host-owned qrc or file QML URL").arg(name));
        // The schema describes props. Wire envelopes and discriminators are generated.
        const auto props = schema.value(QStringLiteral("properties")).toObject();
        for (const auto &key : {QStringLiteral("id"), QStringLiteral("component"), QStringLiteral("@catalogId"), QStringLiteral("@metadata"), QStringLiteral("@accessibility")})
            if (props.contains(key)) throw A2uiCatalogError(QStringLiteral("Component %1 declares reserved property %2").arg(name, key));
        auto candidate = schema;
        relocate(candidate, QStringLiteral("#/components/") + name);
        // Validate before mutating the registration. Full schema compilation also
        // rejects unresolved refs; no network resolver is installed.
        const SchemaValidator validator;
        validator.compile(candidate, SchemaRegistry::bundled());
        m_schemas.insert(name, schema);
        m_urls.insert(name, url);
        m_targets.insert(name, std::move(accessibilityTarget));
        clearError();
        if (!alive) return true;
        emit changed();
        return true;
    } catch (const std::exception &error) {
        if (!alive) return false;
        return fail(QStringLiteral("Catalog registration: ") + QString::fromUtf8(error.what()));
    } catch (...) {
        if (!alive) return false;
        return fail(QStringLiteral("Unknown component registration failure"));
    }
}
bool A2uiCatalog::addFunction(QString name, QJsonObject schema, FunctionImplementation implementation) noexcept
{
    QPointer<A2uiCatalog> alive(this);
    try {
        if (!isIdentifier(name)) throw A2uiCatalogError(QStringLiteral("Invalid function identifier: ") + name);
        if (m_functionSchemas.contains(name)) throw A2uiCatalogError(QStringLiteral("Duplicate function: ") + name);
        relocate(schema, QStringLiteral("#/functions/") + name);
        const SchemaValidator validator;
        validator.compile(schema, SchemaRegistry::bundled());
        m_functionSchemas.insert(name, std::move(schema));
        if (implementation) m_functions.insert(name, std::move(implementation));
        clearError();
        if (alive) emit changed();
        return true;
    } catch (const std::exception &error) {
        if (!alive) return false;
        return fail(QStringLiteral("Function registration: ") + QString::fromUtf8(error.what()));
    } catch (...) {
        if (!alive) return false;
        return fail(QStringLiteral("Unknown function registration failure"));
    }
}
QJsonObject A2uiCatalog::generatedDocument() const
{
    if (m_id.isEmpty()) throw A2uiCatalogError(QStringLiteral("Catalog registration requires catalogId"));
    QJsonObject components;
    QJsonArray alternatives;
    for (auto it = m_schemas.cbegin(); it != m_schemas.cend(); ++it) {
        auto definition = relocate(it.value(), QStringLiteral("#/components/") + it.key()).toObject();
        auto properties = definition.value(QStringLiteral("properties")).toObject();
        properties.insert(QStringLiteral("component"), QJsonObject{{QStringLiteral("const"), it.key()}});
        definition.insert(QStringLiteral("properties"), properties);
        auto traits = definition.value(QStringLiteral("allOf")).toArray();
        traits.append(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/ComponentCommon")}});
        definition.insert(QStringLiteral("allOf"), traits);
        // The wire catalog forbids a top-level component union; an authored
        // props union remains an equivalent conjunct of the generated envelope.
        for (const auto &key : {QStringLiteral("anyOf"), QStringLiteral("oneOf")}) {
            if (!definition.contains(key)) continue;
            traits.append(QJsonObject{{key, definition.take(key)}});
        }
        definition.insert(QStringLiteral("allOf"), traits);
        // Close over the authored props plus the generated envelope together.
        if (definition.value(QStringLiteral("additionalProperties")) == QJsonValue(false)) {
            definition.remove(QStringLiteral("additionalProperties"));
            definition.insert(QStringLiteral("unevaluatedProperties"), false);
        }
        auto required = definition.value(QStringLiteral("required")).toArray();
        required.append(QStringLiteral("component"));
        definition.insert(QStringLiteral("required"), required);
        components.insert(it.key(), definition);
        alternatives.append(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/components/") + it.key()}});
    }
    QJsonObject functions;
    QJsonArray functionAlternatives;
    for (auto it = m_functionSchemas.cbegin(); it != m_functionSchemas.cend(); ++it) {
        auto definition = relocate(it.value(), QStringLiteral("#/functions/") + it.key()).toObject();
        auto properties = definition.value(QStringLiteral("properties")).toObject();
        properties.insert(QStringLiteral("@call"), QJsonObject{{QStringLiteral("const"), it.key()}});
        definition.insert(QStringLiteral("properties"), properties);
        auto required = definition.value(QStringLiteral("required")).toArray();
        if (!required.contains(QStringLiteral("@call"))) required.append(QStringLiteral("@call"));
        definition.insert(QStringLiteral("required"), required);
        functions.insert(it.key(), definition);
        functionAlternatives.append(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/functions/") + it.key()}});
    }
    const QJsonValue anyFunction = functionAlternatives.isEmpty() ? QJsonValue(false)
        : QJsonValue(QJsonObject{{QStringLiteral("oneOf"), functionAlternatives}});
    const QJsonValue any = alternatives.isEmpty() ? QJsonValue(false) : QJsonValue(QJsonObject{{QStringLiteral("oneOf"), alternatives}});
    return {{QStringLiteral("$schema"), QStringLiteral("https://json-schema.org/draft/2020-12/schema")},
        {QStringLiteral("catalogId"), m_id}, {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
        {QStringLiteral("components"), components}, {QStringLiteral("functions"), functions},
        {QStringLiteral("$defs"), QJsonObject{{QStringLiteral("anyComponent"), any}, {QStringLiteral("anyFunction"), anyFunction}}}};
}
Catalog A2uiCatalog::build() const
{
    const auto document = generatedDocument();
    const SchemaValidator validator;
    const auto registry = SchemaRegistry::bundled();
    const auto schema = QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"catalog_definition.json")).object();
    const auto issues = validator.validate(validator.compile(schema, registry), document);
    if (!issues.isEmpty()) throw A2uiCatalogError(QStringLiteral("Generated catalog: ") + issues.first().message);
    return Catalog(CatalogApi::fromJson(document), m_functions);
}
QMap<QPair<QString, QString>, ComponentImplementation> A2uiCatalog::prepare(ImplementationRegistry &registry, const Catalog &catalog) const
{
    auto entries = registry.m_implementations;
    for (auto it = m_urls.cbegin(); it != m_urls.cend(); ++it) {
        const QPair<QString, QString> key{m_id, it.key()};
        if (entries.contains(key)) throw A2uiCatalogError(QStringLiteral("Implementation already registered: %1/%2").arg(m_id, it.key()));
        auto *component = registry.component(it.value());
        if (!component || !component->isReady())
            throw A2uiCatalogError(QStringLiteral("Catalog %1 component %2 (%3): %4").arg(m_id, it.key(), it.value().toString(),
                component ? component->errorString() : QStringLiteral("QML engine unavailable")));
        entries.insert(key, {catalog.api().components().value(it.key()), it.value(), m_targets.value(it.key())});
    }
    return entries;
}
Catalog A2uiCatalog::install(ImplementationRegistry &registry) const
{
    auto catalog = build();
    auto entries = prepare(registry, catalog);
    registry.m_implementations.swap(entries);
    return catalog;
}
bool A2uiCatalog::install(MessageProcessor &processor, ImplementationRegistry &registry) noexcept
{
    QPointer<A2uiCatalog> alive(this);
    try {
        auto catalog = build();
        const auto ids = processor.getRendererCapabilities().value(QStringLiteral("1.0")).toObject()
            .value(QStringLiteral("supportedCatalogIds")).toArray();
        if (ids.contains(m_id)) throw A2uiCatalogError(QStringLiteral("Catalog already registered: ") + m_id);
        auto entries = prepare(registry, catalog);
        processor.addCatalog(std::move(catalog));
        registry.m_implementations.swap(entries);
        clearError();
        return true;
    } catch (const std::exception &error) {
        if (!alive) return false;
        return fail(QString::fromUtf8(error.what()));
    } catch (...) {
        if (!alive) return false;
        return fail(QStringLiteral("Unknown catalog installation failure"));
    }
}
bool A2uiCatalog::registerWithEngine() noexcept
{
    QPointer<A2uiCatalog> alive(this);
    try {
        auto *engine = qmlEngine(this);
        if (!engine) throw A2uiCatalogError(QStringLiteral("Registration has no QML engine; use install(processor, registry) from C++"));
        install(ImplementationRegistry::forEngine(engine));
        clearError();
        return true;
    } catch (const std::exception &error) {
        if (!alive) return false;
        return fail(QString::fromUtf8(error.what()));
    } catch (...) {
        if (!alive) return false;
        return fail(QStringLiteral("Unknown engine registration failure"));
    }
}
}
