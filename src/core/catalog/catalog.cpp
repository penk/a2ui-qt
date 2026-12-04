// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "catalog.h"
#include "functions/value_functions.h"
#include <core/datamodel/datacontext.h>
#include <core/common/identifier.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <cmath>
#include <mutex>

namespace a2ui {
static QString escaped(QString text) { return text.replace(QLatin1Char('~'), QStringLiteral("~0")).replace(QLatin1Char('/'), QStringLiteral("~1")); }
void validationFailure(QString message, QString path, QString code, QList<SchemaIssue> details)
{
    if (details.isEmpty()) details.append({path, {}, code, message});
    A2uiErrorInfo info{QStringLiteral("ValidationError"), std::move(code), std::move(message), {}, {}, std::move(path), std::move(details)};
    throw A2uiValidationError(std::move(info));
}
void validateMetadata(QJsonValue value)
{
    if (value.isUndefined()) return;
    if (!value.isObject()) validationFailure(QStringLiteral("metadata must be an object"));
    const auto object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it)
        if (it.key() != QLatin1String("extensions")) validationFailure(QStringLiteral("Unknown metadata field: ") + it.key());
    if (!object.contains(QStringLiteral("extensions"))) return;
    if (!object.value(QStringLiteral("extensions")).isObject()) validationFailure(QStringLiteral("extensions must be an object"));
    const auto extensions = object.value(QStringLiteral("extensions")).toObject();
    for (auto it = extensions.begin(); it != extensions.end(); ++it)
        if (!isIdentifier(it.key())) validationFailure(QStringLiteral("Invalid UAX #31 extension identifier: ") + it.key());
}
void validateCommonType(QStringView definition, QJsonValue value)
{
    // Without a selected catalog, FunctionCall validates its protocol envelope.
    // Function-specific signatures are checked by PayloadValidator after routing.
    static const auto registry = [] {
        SchemaRegistry r;
        const auto common = QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"common_types.json")).object();
        r.add(QUrl(QStringLiteral("common_types.json")), common);
        const QJsonObject anyFunction{{QStringLiteral("type"), QStringLiteral("object")},
            {QStringLiteral("properties"), QJsonObject{{QStringLiteral("args"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}}}};
        const QJsonObject catalog{{QStringLiteral("$defs"), QJsonObject{{QStringLiteral("anyFunction"), anyFunction}}}};
        r.add(QUrl(QStringLiteral("catalog.json")), catalog);
        r.add(QUrl(QStringLiteral("https://a2ui.org/specification/v1_0/catalog.json")), catalog);
        return r;
    }();
    static const SchemaValidator validator;
    static thread_local QMap<QString, CompiledSchema> programs;
    const auto name = definition.toString();
    if (!programs.contains(name)) programs.insert(name, validator.compile(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("https://a2ui.org/specification/v1_0/common_types.json#/$defs/") + name}}, registry));
    const auto issues = validator.validate(programs.value(name), value);
    if (!issues.isEmpty()) validationFailure(QStringLiteral("Common type validation failed: ") + name, issues.first().instancePath, QStringLiteral("VALIDATION_FAILED"), issues);
}
QString dynamicString(QJsonValue value)
{
    if (value.isNull() || value.isUndefined()) return {};
    if (value.isString()) return value.toString();
    const auto encoded = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(encoded.mid(1, encoded.size() - 2));
}
bool dynamicBoolean(QJsonValue value)
{
    if (value.isBool()) return value.toBool();
    if (value.isObject() && value.toObject().value(QStringLiteral("valid")).isBool()) return value.toObject().value(QStringLiteral("valid")).toBool();
    if (value.isString()) return value.toString().compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
    return value.isDouble() && value.toDouble() != 0;
}
double dynamicNumber(QJsonValue value)
{
    if (value.isDouble()) return value.toDouble();
    if (value.isBool()) return value.toBool() ? 1 : 0;
    if (value.isString()) { bool ok = false; const double n = value.toString().toDouble(&ok); if (ok && std::isfinite(n)) return n == 0 ? 0 : n; }
    return 0;
}
struct CatalogApi::Data {
    QJsonObject document, localized;
    SchemaRegistry registry;
    QMap<QString, ComponentApi> components;
    QMap<QString, FunctionApi> functions;
    mutable std::mutex programsMutex;
    mutable QMap<QByteArray, CompiledSchema> programs;
};
static const QString commonBase = QStringLiteral("https://a2ui.org/specification/v1_0/common_types.json");
static QString commonType(const QString &ref)
{
    const auto hash = ref.indexOf(QLatin1Char('#'));
    if (hash < 0) return {};
    const auto file = ref.left(hash);
    if (file != QLatin1String("common_types.json") && file != commonBase
        && file != QLatin1String("https://a2ui.org/specification/v1_0/json/common_types.json")) return {};
    const auto fragment = ref.mid(hash + 1);
    if (!fragment.startsWith(QLatin1String("/$defs/")) || fragment.mid(7).contains(QLatin1Char('/'))) return {};
    return fragment.mid(7);
}
static QJsonValue lookup(QJsonObject document, const QString &ref)
{
    QJsonValue value(document);
    if (!ref.startsWith(QLatin1String("#/"))) throw A2uiCatalogError(QStringLiteral("Unsupported local $ref: ") + ref);
    for (auto part : ref.mid(2).split(QLatin1Char('/'))) {
        part.replace(QLatin1String("~1"), QLatin1String("/")); part.replace(QLatin1String("~0"), QLatin1String("~"));
        value = value.toObject().value(part);
        if (value.isUndefined()) throw A2uiCatalogError(QStringLiteral("Unresolved $ref: ") + ref);
    }
    return value;
}
// Schema traversals exclude annotation/data keywords. In particular a default
// object with a key named $ref is data and never resolved as a schema.
static const QStringList maps{QStringLiteral("properties"), QStringLiteral("$defs"), QStringLiteral("patternProperties"), QStringLiteral("dependentSchemas"), QStringLiteral("components"), QStringLiteral("functions")};
static const QStringList singles{QStringLiteral("items"), QStringLiteral("additionalProperties"), QStringLiteral("unevaluatedProperties"), QStringLiteral("contains"), QStringLiteral("not"), QStringLiteral("if"), QStringLiteral("then"), QStringLiteral("else"), QStringLiteral("propertyNames"), QStringLiteral("unevaluatedItems"), QStringLiteral("parameters")};
static const QStringList lists{QStringLiteral("allOf"), QStringLiteral("anyOf"), QStringLiteral("oneOf"), QStringLiteral("prefixItems")};
static QJsonValue walkSchema(QJsonValue value, const std::function<QJsonObject(QJsonObject)> &fn, int depth = 0, qsizetype *budget = nullptr)
{
    qsizetype local = 20000; if (!budget) budget = &local;
    if (--*budget < 0 || depth > 100) throw A2uiCatalogError(QStringLiteral("Catalog schema work/depth limit exceeded"));
    if (!value.isObject()) return value;
    auto object = value.toObject();
    for (const auto &key : maps) if (object.value(key).isObject()) {
        auto m = object.value(key).toObject();
        for (auto it = m.begin(); it != m.end(); ++it) it.value() = walkSchema(it.value(), fn, depth + 1, budget);
        object.insert(key, m);
    }
    for (const auto &key : singles) if (object.contains(key)) object.insert(key, walkSchema(object.value(key), fn, depth + 1, budget));
    for (const auto &key : lists) if (object.value(key).isArray()) {
        auto array = object.value(key).toArray();
        for (qsizetype i = 0; i < array.size(); ++i) array[i] = walkSchema(array[i], fn, depth + 1, budget);
        object.insert(key, array);
    }
    return fn(object);
}
static QJsonObject properties(QJsonValue schema, const QJsonObject &document, QSet<QString> seen = {}, qsizetype *work = nullptr)
{
    qsizetype budget = 20000; if (!work) work = &budget;
    if (--*work < 0) throw A2uiCatalogError(QStringLiteral("Catalog reference work limit exceeded"));
    auto object = schema.toObject(); QJsonObject result;
    const auto ref = object.value(QStringLiteral("$ref")).toString();
    if (!ref.isEmpty() && !seen.contains(ref)) {
        seen.insert(ref);
        if (ref.startsWith(QLatin1Char('#'))) result = properties(lookup(document, ref), document, seen, work);
        else if (!commonType(ref).isEmpty()) {
            const auto common = QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"common_types.json")).object();
            result = properties(lookup(common, QStringLiteral("#/$defs/") + commonType(ref)), common, seen, work);
            QJsonObject envelope{{QStringLiteral("properties"), result}};
            envelope = walkSchema(envelope, [](QJsonObject s) {
                const auto r = s.value(QStringLiteral("$ref")).toString();
                if (r.startsWith(QLatin1Char('#'))) s.insert(QStringLiteral("$ref"), commonBase + r);
                return s;
            }).toObject();
            result = envelope.value(QStringLiteral("properties")).toObject();
        }
    }
    for (const auto &combiner : {QStringLiteral("allOf"), QStringLiteral("anyOf"), QStringLiteral("oneOf")})
      for (const auto &part : object.value(combiner).toArray()) {
        const auto p = properties(part, document, seen, work); for (auto it = p.begin(); it != p.end(); ++it) result.insert(it.key(), it.value());
    }
    const auto own = object.value(QStringLiteral("properties")).toObject();
    for (auto it = own.begin(); it != own.end(); ++it) result.insert(it.key(), it.value());
    return result;
}
static PropertyPlan plan(Schema schema, const QJsonObject &document, QSet<QString> seen = {}, int depth = 0, qsizetype *work = nullptr)
{
    qsizetype budget = 20000; if (!work) work = &budget;
    if (--*work < 0) throw A2uiCatalogError(QStringLiteral("Catalog plan work limit exceeded"));
    if (depth > 100) throw A2uiCatalogError(QStringLiteral("Catalog property plan depth exceeded"));
    PropertyPlan p; p.schema = schema;
    const auto object = schema.toObject(); const auto ref = object.value(QStringLiteral("$ref")).toString();
    const auto type = commonType(ref);
    static const QMap<QString, PropertyKind> kinds{
        {QStringLiteral("DynamicString"), PropertyKind::DynamicString}, {QStringLiteral("DynamicNumber"), PropertyKind::DynamicNumber},
        {QStringLiteral("DynamicBoolean"), PropertyKind::DynamicBoolean}, {QStringLiteral("DynamicStringList"), PropertyKind::DynamicStringList},
        {QStringLiteral("DynamicValue"), PropertyKind::DynamicValue}, {QStringLiteral("DataBinding"), PropertyKind::DynamicValue},
        {QStringLiteral("FunctionCall"), PropertyKind::DynamicValue}, {QStringLiteral("Action"), PropertyKind::Action},
        {QStringLiteral("ComponentId"), PropertyKind::ComponentId}, {QStringLiteral("Child"), PropertyKind::ComponentId},
        {QStringLiteral("ChildList"), PropertyKind::ChildList}, {QStringLiteral("CheckRule"), PropertyKind::CheckRules}};
    if (kinds.contains(type)) { p.kind = kinds.value(type); p.canonicalTypeRef = commonBase + QStringLiteral("#/$defs/") + type; return p; }
    if (ref.startsWith(QLatin1Char('#')) && !seen.contains(ref)) {
        seen.insert(ref); p = plan(lookup(document, ref), document, seen, depth + 1, work); p.schema = schema;
    }
    const auto direct = object.value(QStringLiteral("properties")).toObject();
    const auto required = object.value(QStringLiteral("required")).toArray();
    for (const auto &name : {QStringLiteral("@path"), QStringLiteral("@call")}) {
        if (direct.contains(name) && required.contains(name)) {
            p.kind = PropertyKind::DynamicValue;
            p.canonicalTypeRef = commonBase + QStringLiteral("#/$defs/")
                + (name == QLatin1String("@path") ? QStringLiteral("DataBinding") : QStringLiteral("FunctionCall"));
            return p;
        }
    }
    const auto props = properties(schema, document, {}, work);
    for (auto it = props.begin(); it != props.end(); ++it) p.properties.insert(it.key(), plan(it.value(), document, seen, depth + 1, work));
    if (object.value(QStringLiteral("additionalProperties")).isObject()) p.additionalProperties = std::make_shared<PropertyPlan>(plan(object.value(QStringLiteral("additionalProperties")), document, seen, depth + 1, work));
    if (object.contains(QStringLiteral("items"))) p.items = std::make_shared<PropertyPlan>(plan(object.value(QStringLiteral("items")), document, seen, depth + 1, work));
    for (const auto &combiner : {QStringLiteral("oneOf"), QStringLiteral("anyOf"), QStringLiteral("allOf")}) {
        for (const auto &branch : object.value(combiner).toArray()) {
            auto b = plan(branch, document, seen, depth + 1, work);
            if (combiner == QLatin1String("allOf")) {
                if (b.kind != PropertyKind::Literal) { p.kind = b.kind; p.canonicalTypeRef = b.canonicalTypeRef; }
                if (b.items) p.items = b.items;
                if (b.dynamicUnion) { p.dynamicUnion = true; p.alternatives = b.alternatives; }
            } else p.alternatives.append(std::move(b));
        }
    }
    // A literal primitive union with binding/call alternatives retains its
    // coercion type; mixed object unions retain branch plans for nested values.
    QSet<PropertyKind> valueKinds;
    bool bindingBranch = false;
    for (const auto &branch : p.alternatives) {
        p.dynamicUnion |= branch.dynamicUnion;
        if (branch.kind >= PropertyKind::DynamicString && branch.kind <= PropertyKind::DynamicValue) {
            bindingBranch = true;
            const auto type = commonType(branch.canonicalTypeRef);
            if (type != QLatin1String("DataBinding") && type != QLatin1String("FunctionCall"))
                valueKinds.insert(branch.kind);
        } else {
            const auto type = branch.schema.toObject().value(QStringLiteral("type")).toString();
            valueKinds.insert(type == QLatin1String("string") ? PropertyKind::DynamicString
                : type == QLatin1String("number") || type == QLatin1String("integer") ? PropertyKind::DynamicNumber
                : type == QLatin1String("boolean") ? PropertyKind::DynamicBoolean : PropertyKind::Literal);
        }
    }
    p.dynamicUnion |= bindingBranch && valueKinds.size() > 1;
    bool stringBranch = false, numberBranch = false, booleanBranch = false, dynamicBranch = false, otherBranch = false;
    for (const auto &b : p.alternatives) {
        if (b.kind == PropertyKind::DynamicValue) dynamicBranch = true;
        else if (b.kind == PropertyKind::Literal && b.schema.toObject().value(QStringLiteral("type")) == QLatin1String("string")) stringBranch = true;
        else if (b.kind == PropertyKind::Literal && (b.schema.toObject().value(QStringLiteral("type")) == QLatin1String("number") || b.schema.toObject().value(QStringLiteral("type")) == QLatin1String("integer"))) numberBranch = true;
        else if (b.kind == PropertyKind::Literal && b.schema.toObject().value(QStringLiteral("type")) == QLatin1String("boolean")) booleanBranch = true;
        else otherBranch = true;
    }
    if (dynamicBranch && (stringBranch || numberBranch || booleanBranch)) {
        if (otherBranch || int(stringBranch) + int(numberBranch) + int(booleanBranch) != 1) p.kind = PropertyKind::DynamicValue;
        else p.kind = stringBranch ? PropertyKind::DynamicString : booleanBranch ? PropertyKind::DynamicBoolean : PropertyKind::DynamicNumber;
    }
    if (p.dynamicUnion) p.kind = PropertyKind::DynamicValue;
    return p;
}
static QStringList strings(QJsonValue v) { QStringList out; for (const auto &s : v.toArray()) out.append(s.toString()); return out; }
static QJsonObject componentSchema(QJsonObject schema, const QJsonObject &document,
                                   QSet<QString> seen = {}, qsizetype *work = nullptr)
{
    qsizetype budget = 20000; if (!work) work = &budget;
    if (--*work < 0 || seen.size() > 100) throw A2uiCatalogError(QStringLiteral("Component schema reference work limit exceeded"));
    const auto ref = schema.value(QStringLiteral("$ref")).toString();
    if (ref.startsWith(QLatin1Char('#')) && !seen.contains(ref)) {
        seen.insert(ref);
        const auto target = lookup(document, ref);
        schema.remove(QStringLiteral("$ref"));
        auto members = schema.value(QStringLiteral("allOf")).toArray(); members.prepend(target);
        schema.insert(QStringLiteral("allOf"), members);
    }
    // Schema-derived transition classification, including properties in
    // combiners. See Python catalog.py:958-1004,1184-1265. Only schemas for
    // this component instance are visited; nested data objects are untouched.
    auto props = schema.value(QStringLiteral("properties")).toObject();
    const bool inlineId = props.contains(QStringLiteral("id"));
    for (const auto &bare : {QStringLiteral("catalogId"), QStringLiteral("metadata"), QStringLiteral("accessibility"), QStringLiteral("checks")}) {
        const auto p = props.value(bare).toObject(); const auto ref = p.value(QStringLiteral("$ref")).toString();
        bool standard = (bare == QLatin1String("catalogId") && inlineId && p.value(QStringLiteral("type")) == QLatin1String("string"))
            || (bare == QLatin1String("metadata") && (ref.endsWith(QLatin1String("/ComponentCommonMetadata"))
                || (inlineId && p.value(QStringLiteral("type")) == QLatin1String("object") && p.value(QStringLiteral("properties")).toObject().keys() == QStringList{QStringLiteral("extensions")})))
            || (bare == QLatin1String("accessibility") && ref.endsWith(QLatin1String("/AccessibilityAttributes")))
            || (bare == QLatin1String("checks") && (ref.endsWith(QLatin1String("/Checkable")) || p.value(QStringLiteral("items")).toObject().value(QStringLiteral("$ref")).toString().endsWith(QLatin1String("/CheckRule"))));
        if (standard) {
            const auto at = QLatin1Char('@') + bare; props.insert(at, props.take(bare));
            auto required = schema.value(QStringLiteral("required")).toArray();
            for (qsizetype i = 0; i < required.size(); ++i) if (required[i] == bare) required[i] = at;
            if (schema.contains(QStringLiteral("required"))) schema.insert(QStringLiteral("required"), required);
        }
    }
    // Envelope keys are allowed independently of a closed property schema.
    for (const auto &key : {QStringLiteral("id"), QStringLiteral("component"), QStringLiteral("@catalogId"), QStringLiteral("@metadata"), QStringLiteral("@accessibility")})
        if (!props.contains(key)) props.insert(key, QJsonObject{});
    schema.insert(QStringLiteral("properties"), props);
    for (const auto &key : {QStringLiteral("allOf"), QStringLiteral("anyOf"), QStringLiteral("oneOf")}) if (schema.contains(key)) {
        auto branches = schema.value(key).toArray();
        for (qsizetype i = 0; i < branches.size(); ++i) if (branches[i].isObject()) branches[i] = componentSchema(branches[i].toObject(), document, seen, work);
        schema.insert(key, branches);
    }
    return schema;
}
enum class IdentifierScope { Component, Function, Arguments, Value };
static void schemaIdentifiers(QJsonValue value, IdentifierScope scope, const QJsonObject &document,
                              int depth, qsizetype &work, QSet<QString> seen = {})
{
    if (--work < 0 || depth > 100)
        throw A2uiCatalogError(QStringLiteral("Catalog identifier work/depth limit exceeded"));
    if (!value.isObject()) return;
    const auto schema = value.toObject();
    auto ref = schema.value(QStringLiteral("$ref")).toString();
    if (ref.startsWith(QLatin1String("catalog.json#"))) ref = ref.mid(12);
    const auto targetScope = ref.startsWith(QLatin1String("#/components/")) ? IdentifierScope::Component
        : ref.startsWith(QLatin1String("#/functions/")) ? IdentifierScope::Function : scope;
    const auto referenceScope = QString::number(int(targetScope)) + ref;
    if (ref.startsWith(QLatin1Char('#')) && !seen.contains(referenceScope)) {
        seen.insert(referenceScope);
        schemaIdentifiers(lookup(document, ref), targetScope, document, depth + 1, work, seen);
    }
    const auto props = schema.value(QStringLiteral("properties")).toObject();
    const bool function = scope == IdentifierScope::Function
        || (scope == IdentifierScope::Value && props.contains(QStringLiteral("@call")));
    for (auto it = props.begin(); it != props.end(); ++it) {
        const auto &name = it.key();
        const bool directive = (scope == IdentifierScope::Value && name == QLatin1String("@path"))
            || (function && name == QLatin1String("@call"))
            || (scope == IdentifierScope::Component && (name == QLatin1String("@catalogId")
                || name == QLatin1String("@accessibility") || name == QLatin1String("@metadata")
                || name == QLatin1String("@checks")));
        if (!directive && !isIdentifier(name))
            throw A2uiCatalogError(QStringLiteral("Invalid UAX #31 property/argument identifier: ") + name);
        const auto childScope = function && name == QLatin1String("args")
            ? IdentifierScope::Arguments : IdentifierScope::Value;
        schemaIdentifiers(it.value(), childScope, document, depth + 1, work, seen);
    }
    for (const auto &key : maps) {
        if (key == QLatin1String("properties")) continue;
        const auto entries = schema.value(key).toObject();
        for (const auto &entry : entries)
            schemaIdentifiers(entry, key == QLatin1String("dependentSchemas") ? scope : IdentifierScope::Value, document, depth + 1, work, seen);
    }
    for (const auto &key : lists)
        for (const auto &entry : schema.value(key).toArray())
            schemaIdentifiers(entry, scope, document, depth + 1, work, seen);
    for (const auto &key : singles) {
        if (!schema.contains(key)) continue;
        if (scope == IdentifierScope::Function && key == QLatin1String("parameters")) {
            const auto parameters = schema.value(key).toObject();
            if (!parameters.contains(QStringLiteral("type")) && !parameters.contains(QStringLiteral("properties"))) {
                for (auto it = parameters.begin(); it != parameters.end(); ++it) {
                    if (!isIdentifier(it.key()))
                        throw A2uiCatalogError(QStringLiteral("Invalid UAX #31 argument identifier: ") + it.key());
                    schemaIdentifiers(it.value(), IdentifierScope::Value, document, depth + 1, work, seen);
                }
            } else schemaIdentifiers(parameters, IdentifierScope::Arguments, document, depth + 1, work, seen);
        } else {
            const bool sameValue = key == QLatin1String("if") || key == QLatin1String("then")
                || key == QLatin1String("else") || key == QLatin1String("not");
            schemaIdentifiers(schema.value(key), sameValue ? scope : IdentifierScope::Value, document, depth + 1, work, seen);
        }
    }
}
static void catalogIdentifiers(const QJsonObject &doc)
{
    for (const auto &section : {QStringLiteral("components"), QStringLiteral("functions")}) {
        if (doc.contains(section) && !doc.value(section).isObject()) throw A2uiCatalogError(section + QStringLiteral(" must be an object"));
        const auto entries = doc.value(section).toObject();
        for (auto it = entries.begin(); it != entries.end(); ++it) {
            if (!it.value().isObject()) throw A2uiCatalogError(QStringLiteral("Declaration must be a JSON Schema object: ") + it.key());
            if (!isIdentifier(it.key())) throw A2uiCatalogError(QStringLiteral("Invalid UAX #31 %1 identifier: %2").arg(section == QLatin1String("components") ? QStringLiteral("component") : QStringLiteral("function"), it.key()));
            if (section == QLatin1String("components") && it.key() == QLatin1String("Surface")) throw A2uiCatalogError(QStringLiteral("Surface is reserved"));
            qsizetype work = 20000;
            schemaIdentifiers(it.value(), section == QLatin1String("components") ? IdentifierScope::Component : IdentifierScope::Function, doc, 0, work);
        }
    }
    qsizetype work = 20000;
    for (const auto &definition : doc.value(QStringLiteral("$defs")).toObject())
        schemaIdentifiers(definition, IdentifierScope::Value, doc, 0, work);
}
CatalogApi CatalogApi::fromJson(QJsonObject document, std::optional<QString> protocolVersion)
{
    if (protocolVersion) document.insert(QStringLiteral("protocolVersion"), *protocolVersion);
    if (!document.value(QStringLiteral("catalogId")).isString() || document.value(QStringLiteral("catalogId")).toString().isEmpty())
        throw A2uiCatalogError(QStringLiteral("catalog_id must be provided or exist in catalog schema"));
    if (!document.value(QStringLiteral("protocolVersion")).isString() || !QRegularExpression(QStringLiteral("\\A1\\.0(?:\\.[0-9]+)?(?:[-+].*)?\\z")).match(document.value(QStringLiteral("protocolVersion")).toString()).hasMatch())
        throw A2uiCatalogError(QStringLiteral("Catalog must declare protocolVersion 1.0"));
    catalogIdentifiers(document);
    static const auto allowedRefs = QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"common_types.json")).object().value(QStringLiteral("$defs")).toObject().keys();
    SchemaValidator patternValidator;
    QSet<QString> checkedPatterns;
    const auto checkPattern = [&](QJsonValue pattern) {
        if (!pattern.isString()) throw A2uiCatalogError(QStringLiteral("Schema pattern must be a string"));
        const auto text = pattern.toString();
        if (checkedPatterns.contains(text)) return;
        patternValidator.compile(QJsonObject{{QStringLiteral("pattern"), text}}, {});
        checkedPatterns.insert(text);
    };
    walkSchema(document, [&](QJsonObject s) {
        if (s.contains(QStringLiteral("pattern"))) checkPattern(s.value(QStringLiteral("pattern")));
        const auto patterns = s.value(QStringLiteral("patternProperties")).toObject();
        for (auto it = patterns.begin(); it != patterns.end(); ++it) checkPattern(it.key());
        const auto ref = s.value(QStringLiteral("$ref")).toString();
        if (!ref.isEmpty()) {
            if (ref.startsWith(QLatin1Char('#'))) lookup(document, ref);
            else if (!allowedRefs.contains(commonType(ref))) throw A2uiCatalogError(QStringLiteral("Unsupported external $ref: ") + ref);
        }
        return s;
    });
    // Validate all declarations, including entries a union intentionally leaves out.
    const auto components = document.value(QStringLiteral("components")).toObject();
    for (auto it = components.begin(); it != components.end(); ++it) {
        const auto s = it.value().toObject(); validateMetadata(s.value(QStringLiteral("metadata")));
        for (const auto &key : {QStringLiteral("allowedParents"), QStringLiteral("allowedChildren")}) if (s.contains(key)) {
            if (!s.value(key).isArray()) throw A2uiCatalogError(key + QStringLiteral(" must be an array"));
            QSet<QString> names;
            for (const auto &name : s.value(key).toArray()) {
                if (!name.isString() || names.contains(name.toString())) throw A2uiCatalogError(key + QStringLiteral(" must contain unique strings"));
                names.insert(name.toString());
            }
        }
    }
    const auto functions = document.value(QStringLiteral("functions")).toObject();
    for (auto it = functions.begin(); it != functions.end(); ++it) {
        const auto s = it.value().toObject();
        static const QStringList returns{QStringLiteral("string"), QStringLiteral("number"), QStringLiteral("boolean"), QStringLiteral("array"), QStringLiteral("object"), QStringLiteral("validationResult"), QStringLiteral("any"), QStringLiteral("void")};
        if (!s.value(QStringLiteral("returnType")).isString() || !returns.contains(s.value(QStringLiteral("returnType")).toString())) throw A2uiCatalogError(QStringLiteral("Invalid function returnType: ") + it.key());
        if (s.contains(QStringLiteral("requiresUserActivation")) && !s.value(QStringLiteral("requiresUserActivation")).isBool()) throw A2uiCatalogError(QStringLiteral("requiresUserActivation must be boolean: ") + it.key());
        const auto callers = s.value(QStringLiteral("allowedCallers")).toString(QStringLiteral("rendererOnly"));
        if ((s.contains(QStringLiteral("allowedCallers")) && !s.value(QStringLiteral("allowedCallers")).isString())
            || (callers != QLatin1String("rendererOnly") && callers != QLatin1String("agentOnly") && callers != QLatin1String("rendererOrAgent"))) throw A2uiCatalogError(QStringLiteral("Invalid allowedCallers: ") + it.key());
        if (s.value(QStringLiteral("requiresUserActivation")).toBool() && callers != QLatin1String("rendererOnly"))
            throw A2uiCatalogError(QStringLiteral("requiresUserActivation requires rendererOnly: ") + it.key());
    }
    // Load authored APIs, as Python CatalogApi.from_json (catalog.py:3206-3439)
    // and Dart Catalog.fromJson do: declaration schemas are retained, not
    // confused with an instance of the wire catalog-definition metaschema.
    // In particular cases define signature summaries and open catalog metadata.
    // Runtime payload schemas are compiled by SchemaValidator on first use.
    CatalogApi result; result.d = std::make_shared<Data>(); auto &d = *result.d;
    d.document = document;
    // Use a private retrieval URI so arbitrary catalog identifiers never alter ref bases.
    auto runtimeCommon = QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"common_types.json")).object();
    auto definitions = runtimeCommon.value(QStringLiteral("$defs")).toObject();
    // Function-specific validation is a separate pass after per-call routing.
    definitions.insert(QStringLiteral("FunctionCall"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), QJsonObject{{QStringLiteral("@call"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}, {QStringLiteral("catalogId"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}}},
        {QStringLiteral("required"), QJsonArray{QStringLiteral("@call")}}, {QStringLiteral("additionalProperties"), false}});
    runtimeCommon.insert(QStringLiteral("$defs"), definitions);
    d.registry.add(QUrl(QStringLiteral("common_types.json")), runtimeCommon);
    d.registry.add(QUrl(QStringLiteral("https://a2ui.org/specification/v1_0/json/common_types.json")), runtimeCommon);
    auto runtime = document; runtime.remove(QStringLiteral("$id"));
    auto runtimeComponents = runtime.value(QStringLiteral("components")).toObject();
    for (auto it = runtimeComponents.begin(); it != runtimeComponents.end(); ++it) it.value() = componentSchema(it.value().toObject(), document);
    runtime.insert(QStringLiteral("components"), runtimeComponents);
    runtime = walkSchema(runtime, [](QJsonObject s) {
        const auto t = commonType(s.value(QStringLiteral("$ref")).toString());
        if (!t.isEmpty()) s.insert(QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/") + t);
        return s;
    }).toObject();
    d.registry.add(QUrl(QStringLiteral("catalog.json")), runtime);
    d.registry.add(QUrl(QStringLiteral("https://a2ui.org/specification/v1_0/catalog.json")), runtime);
    auto selected = [&](QString section, QString unionName) {
        const auto entries = document.value(section).toObject();
        const auto defs = document.value(QStringLiteral("$defs")).toObject();
        if (!defs.contains(unionName)) return entries;
        QJsonObject out; const auto u = defs.value(unionName).toObject();
        QList<QJsonValue> refs; for (const auto &v : u.value(QStringLiteral("oneOf")).toArray()) refs.append(v);
        if (u.contains(QStringLiteral("$ref"))) refs.append(u);
        for (const auto &v : refs) {
            const auto ref = v.toObject().value(QStringLiteral("$ref")).toString();
            const auto prefix = QStringLiteral("#/") + section + QLatin1Char('/');
            if (!ref.startsWith(prefix)) throw A2uiCatalogError(QStringLiteral("Invalid catalog union reference: ") + ref);
            const auto name = ref.mid(prefix.size()).replace(QLatin1String("~1"), QLatin1String("/")).replace(QLatin1String("~0"), QLatin1String("~"));
            if (!entries.contains(name)) throw A2uiCatalogError(QStringLiteral("Unresolved catalog union: ") + ref);
            out.insert(name, entries.value(name));
        }
        return out;
    };
    const auto selectedComponents = selected(QStringLiteral("components"), QStringLiteral("anyComponent"));
    for (auto it = selectedComponents.begin(); it != selectedComponents.end(); ++it) {
        const auto s = componentSchema(it.value().toObject(), document); ComponentApi api; api.name = it.key(); api.schema = s; api.metadata = s.value(QStringLiteral("metadata")).toVariant();
        if (s.contains(QStringLiteral("allowedParents"))) api.allowedParents = strings(s.value(QStringLiteral("allowedParents")));
        if (s.contains(QStringLiteral("allowedChildren"))) api.allowedChildren = strings(s.value(QStringLiteral("allowedChildren")));
        api.properties = plan(s, document).properties;
        api.checkable = api.properties.contains(QStringLiteral("@checks"));
        if (api.checkable) api.properties[QStringLiteral("@checks")].kind = PropertyKind::CheckRules;
        d.components.insert(api.name, std::move(api));
    }
    const auto selectedFunctions = selected(QStringLiteral("functions"), QStringLiteral("anyFunction"));
    for (auto it = selectedFunctions.begin(); it != selectedFunctions.end(); ++it) {
        const auto s = it.value().toObject(); FunctionApi api; api.name = it.key(); api.schema = s; api.returnType = s.value(QStringLiteral("returnType")).toString();
        api.argsSchema = properties(s, document).value(QStringLiteral("args"));
        if (api.argsSchema.isUndefined()) api.argsSchema = s.value(QStringLiteral("parameters"));
        if (api.argsSchema.isObject() && !api.argsSchema.toObject().contains(QStringLiteral("type")) && !api.argsSchema.toObject().contains(QStringLiteral("properties")))
            api.argsSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), api.argsSchema}, {QStringLiteral("additionalProperties"), false}};
        if (api.argsSchema.isUndefined()) api.argsSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("additionalProperties"), false}};
        api.arguments = plan(api.argsSchema, document);
        const auto callers = s.value(QStringLiteral("allowedCallers")).toString();
        if (callers == QLatin1String("agentOnly")) api.allowedCallers = AllowedCallers::AgentOnly;
        if (callers == QLatin1String("rendererOrAgent")) api.allowedCallers = AllowedCallers::RendererOrAgent;
        api.requiresUserActivation = s.value(QStringLiteral("requiresUserActivation")).toBool();
        d.functions.insert(api.name, std::move(api));
    }
    // Localize references with a collision-free private definition name.
    QString commonKey = QStringLiteral("_a2ui_common");
    auto localDefs = document.value(QStringLiteral("$defs")).toObject();
    while (localDefs.contains(commonKey)) commonKey += QLatin1Char('_');
    auto localize = [&](QJsonValue value, bool common) {
        return walkSchema(value, [&](QJsonObject s) {
            const auto ref = s.value(QStringLiteral("$ref")).toString();
            if (ref.startsWith(QLatin1String("catalog.json#"))) s.insert(QStringLiteral("$ref"), ref.mid(12));
            else if (!commonType(ref).isEmpty()) s.insert(QStringLiteral("$ref"), QStringLiteral("#/$defs/") + commonKey + QStringLiteral("/$defs/") + commonType(ref));
            else if (common && ref.startsWith(QLatin1String("#/"))) s.insert(QStringLiteral("$ref"), QStringLiteral("#/$defs/") + commonKey + ref.mid(1));
            return s;
        });
    };
    d.localized = localize(document, false).toObject();
    if (!d.localized.contains(QStringLiteral("$id"))) d.localized.insert(QStringLiteral("$id"), QStringLiteral("https://a2ui.org/specification/v1_0/catalog.json"));
    localDefs = d.localized.value(QStringLiteral("$defs")).toObject();
    if (!localDefs.contains(QStringLiteral("anyFunction"))) localDefs.insert(QStringLiteral("anyFunction"), false);
    auto rawCommon = QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"common_types.json")).object(); rawCommon.remove(QStringLiteral("$id"));
    localDefs.insert(commonKey, localize(rawCommon, true)); d.localized.insert(QStringLiteral("$defs"), localDefs);
    return result;
}
QString CatalogApi::id() const { return d->document.value(QStringLiteral("catalogId")).toString(); }
QString CatalogApi::protocolVersion() const { return d->document.value(QStringLiteral("protocolVersion")).toString(); }
QVariant CatalogApi::metadata() const { return d->document.value(QStringLiteral("metadata")).toVariant(); }
const QMap<QString, ComponentApi> &CatalogApi::components() const { return d->components; }
const QMap<QString, FunctionApi> &CatalogApi::functions() const { return d->functions; }
QJsonObject CatalogApi::document() const { return d->document; }
QJsonObject CatalogApi::resolvedDocument() const { return d->localized; }
const SchemaRegistry &CatalogApi::registry() const { return d->registry; }
bool CatalogApi::matches(Schema schema, QJsonValue value) const
{
    // Root local references resolve inside the catalog document, not this wrapper.
    const auto local = walkSchema(schema, [](QJsonObject s) {
        auto ref = s.value(QStringLiteral("$ref")).toString();
        if (ref.startsWith(QLatin1Char('#'))) ref = QStringLiteral("https://a2ui.org/specification/v1_0/catalog.json") + ref;
        const auto t = commonType(ref); if (!t.isEmpty()) ref = commonBase + QStringLiteral("#/$defs/") + t;
        if (!ref.isEmpty()) s.insert(QStringLiteral("$ref"), ref);
        return s;
    });
    auto key = QJsonDocument(QJsonArray{local}).toJson(QJsonDocument::Compact);
    SchemaValidator validator;
    CompiledSchema program;
    {
        std::lock_guard lock(d->programsMutex);
        auto found = d->programs.constFind(key);
        if (found == d->programs.cend())
            found = d->programs.insert(key, validator.compile(local, d->registry));
        program = found.value();
    }
    return validator.isValid(program, value, true);
}
Catalog::Catalog(CatalogApi api, QMap<QString, FunctionImplementation> functions, QMap<QString, QString> defaultValidationMessages)
    : m_api(std::move(api)), m_functions(std::move(functions)), m_validationMessages(std::move(defaultValidationMessages))
{
    for (auto it = m_functions.begin(); it != m_functions.end(); ++it)
        if (!m_api.functions().contains(it.key()) || !it.value()) throw A2uiCatalogError(QStringLiteral("Implementation has no declaration: ") + it.key());
}
const FunctionImplementation *Catalog::implementation(QStringView name) const
{
    auto it = m_functions.constFind(name.toString()); return it == m_functions.cend() ? nullptr : &it.value();
}
const PropertyPlan &Catalog::argumentPlan(const FunctionApi &api) const
{
    const auto it = m_argumentPlans.constFind(api.name);
    return it == m_argumentPlans.cend() ? api.arguments : it.value();
}
Catalog Catalog::basic(QString id)
{
    static thread_local QMap<QString, std::shared_ptr<const Catalog>> cached;
    const auto found = cached.constFind(id);
    if (found != cached.cend()) return *found.value();
    auto doc = QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"catalog.json")).object();
    if (!id.isEmpty()) { doc.insert(QStringLiteral("catalogId"), id); doc.insert(QStringLiteral("$id"), id); }
    const auto api = CatalogApi::fromJson(doc);
    QMap<QString, FunctionImplementation> implementations;
    for (auto it = api.functions().begin(); it != api.functions().end(); ++it) {
        const auto name = it.key();
        implementations.insert(name, [name](const QJsonObject &args, FunctionInvocationContext &context) -> FunctionResult {
            if (name == QLatin1String("formatString")) return context.formatString(args.value(QStringLiteral("value")));
            if (name == QLatin1String("openUrl")) { context.openUrl(args.value(QStringLiteral("url")).toString()); return QJsonValue(QJsonValue::Null); }
            auto value = evaluateValueFunction(name, args, context.localeName());
            if (name == QLatin1String("email") && !value.toObject().value(QStringLiteral("valid")).toBool()) {
                auto result = value.toObject();
                result.insert(QStringLiteral("code"), QStringLiteral("INVALID_EMAIL"));
                result.insert(QStringLiteral("severity"), QStringLiteral("error"));
                value = result;
            }
            return value;
        });
    }
    auto result = std::make_shared<Catalog>(api, std::move(implementations),
        QMap<QString, QString>{{QStringLiteral("email"), QStringLiteral("Please enter a valid email address (e.g. user@example.com).")}});
    // Number fields write strings. These implementations must see the resolved
    // value before DynamicNumber turns an invalid or absent value into zero.
    // Keep this on the local catalog, so custom and schema-only functions keep
    // their declared coercion, and written arguments still validate as authored.
    for (const auto &name : {QStringLiteral("numeric"), QStringLiteral("pluralize"),
                            QStringLiteral("formatNumber"), QStringLiteral("formatCurrency")}) {
        auto arguments = api.functions().value(name).arguments;
        arguments.properties[QStringLiteral("value")].kind = PropertyKind::DynamicValue;
        result->m_argumentPlans.insert(name, std::move(arguments));
    }
    cached.insert(id, result); return *result;
}
PayloadValidator::PayloadValidator(Catalog catalog) : m_catalog(std::move(catalog)) {}
QJsonObject PayloadValidator::normalizeComponent(QJsonObject component, bool routedByBareCatalogId) const
{
    const auto found = m_catalog.api().components().constFind(component.value(QStringLiteral("component")).toString());
    for (const auto &bare : {QStringLiteral("catalogId"), QStringLiteral("metadata"), QStringLiteral("accessibility"), QStringLiteral("checks")}) {
        if (!component.contains(bare)) continue;
        if (!(routedByBareCatalogId && bare == QLatin1String("catalogId"))
            && found != m_catalog.api().components().cend() && found->properties.contains(bare)) continue;
        const auto at = QLatin1Char('@') + bare;
        if (component.contains(at)) validationFailure(QStringLiteral("Component cannot specify both '%1' and legacy '%2'").arg(at, bare), QLatin1Char('/') + at);
        component.insert(at, component.take(bare));
    }
    return component;
}
static QJsonValue defaults(const PropertyPlan &plan, QJsonValue value, const CatalogApi &api)
{
    if (plan.dynamicUnion) {
        if (value.isUndefined()) return plan.schema.toObject().value(QStringLiteral("default"));
        return value;
    }
    for (const auto &branch : plan.alternatives) if (api.matches(branch.schema, value)) return defaults(branch, value, api);
    if (value.isUndefined() && plan.schema.toObject().contains(QStringLiteral("default"))) value = plan.schema.toObject().value(QStringLiteral("default"));
    if (value.isObject()) {
        auto o = value.toObject();
        for (auto it = plan.properties.begin(); it != plan.properties.end(); ++it) {
            const auto v = defaults(it.value(), o.value(it.key()), api); if (!v.isUndefined()) o.insert(it.key(), v);
        }
        value = o;
    } else if (value.isArray() && plan.items) {
        auto a = value.toArray(); for (qsizetype i = 0; i < a.size(); ++i) a[i] = defaults(*plan.items, a[i], api); value = a;
    }
    return value;
}
static bool matchesResolved(const PropertyPlan &plan, QJsonValue value, const CatalogApi &api, int depth = 0)
{
    if (depth > 100) throw A2uiRecursionError(QStringLiteral("Dynamic union depth limit exceeded"));
    if (!api.matches(plan.schema, value)) return false;
    if (plan.dynamicUnion) {
        for (const auto &branch : plan.alternatives)
            if (matchesResolved(branch, value, api, depth + 1)) return true;
        return false;
    }
    switch (plan.kind) {
    case PropertyKind::DynamicString: return value.isString();
    case PropertyKind::DynamicNumber: return value.isDouble();
    case PropertyKind::DynamicBoolean: return value.isBool();
    case PropertyKind::DynamicStringList: return value.isArray();
    case PropertyKind::DynamicValue: {
        const auto type = commonType(plan.canonicalTypeRef);
        return type != QLatin1String("DataBinding") && type != QLatin1String("FunctionCall");
    }
    default: return true;
    }
}
QJsonValue PayloadValidator::coerce(const PropertyPlan &p, QJsonValue value) const
{
    if (p.dynamicUnion) {
        if (!matchesResolved(p, value, m_catalog.api()))
            validationFailure(QStringLiteral("Resolved value does not match the dynamic union"));
        return value;
    }
    if (p.kind == PropertyKind::DynamicString) return dynamicString(value);
    if (p.kind == PropertyKind::DynamicBoolean) return dynamicBoolean(value);
    if (p.kind == PropertyKind::DynamicNumber) return dynamicNumber(value);
    if (p.kind == PropertyKind::DynamicStringList) { QJsonArray result; for (const auto &v : value.toArray()) result.append(dynamicString(v)); return result; }
    if (value.isObject()) { auto o = value.toObject(); for (auto it = p.properties.begin(); it != p.properties.end(); ++it) if (o.contains(it.key())) o.insert(it.key(), coerce(it.value(), o.value(it.key()))); return o; }
    if (value.isArray() && p.items) { auto a = value.toArray(); for (qsizetype i = 0; i < a.size(); ++i) a[i] = coerce(*p.items, a[i]); return a; }
    return value;
}
QJsonObject PayloadValidator::validateFunction(QStringView name, QJsonObject args, bool allowUnknown) const
{
    const auto found = m_catalog.api().functions().constFind(name.toString());
    if (found == m_catalog.api().functions().cend()) { if (allowUnknown) return args; validationFailure(QStringLiteral("Unrecognized function '%1'").arg(name)); }
    const auto schema = found->argsSchema;
    if (!m_catalog.api().matches(schema, args)) {
        const auto props = found->arguments.properties;
        for (auto it = props.begin(); it != props.end(); ++it) if (args.contains(it.key()) && !m_catalog.api().matches(it->schema, args.value(it.key())))
            validationFailure(QStringLiteral("Invalid argument: ") + it.key(), QStringLiteral("/args/") + escaped(it.key()));
        const auto required = schema.toObject().value(QStringLiteral("required")).toArray();
        for (const auto &v : required) if (!args.contains(v.toString())) validationFailure(QStringLiteral("Missing argument: ") + v.toString(), QStringLiteral("/args/") + escaped(v.toString()));
        validationFailure(QStringLiteral("Invalid arguments for '%1'").arg(name), QStringLiteral("/args"));
    }
    return defaults(found->arguments, args, m_catalog.api()).toObject();
}
void PayloadValidator::validateComponent(QJsonObject component, bool allowUnknown) const
{
    component = normalizeComponent(component);
    const auto name = component.value(QStringLiteral("component")).toString();
    if (!isIdentifier(component.value(QStringLiteral("id")).toString())) validationFailure(QStringLiteral("Component id must be a valid UAX #31 identifier"), QStringLiteral("/id"));
    if (!isIdentifier(name) || name == QLatin1String("Surface")) validationFailure(QStringLiteral("Invalid component type: ") + name, QStringLiteral("/component"));
    if (!m_catalog.api().matches(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/ComponentCommon")}}, component)) validationFailure(QStringLiteral("Invalid component envelope"));
    const auto found = m_catalog.api().components().constFind(name);
    if (found == m_catalog.api().components().cend()) { if (allowUnknown) return;
        const auto message = QStringLiteral("Unrecognized component '%1'").arg(name);
        validationFailure(message, QStringLiteral("/component"), QStringLiteral("VALIDATION_FAILED"), {{QStringLiteral("/component"), {}, QStringLiteral("invalid_value"), message}});
    }
    QJsonObject schema{{QStringLiteral("allOf"), QJsonArray{QJsonObject{{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/ComponentCommon")}}, found->schema,
        QJsonObject{{QStringLiteral("properties"), QJsonObject{{QStringLiteral("component"), QJsonObject{{QStringLiteral("const"), name}}}}}}}}, {QStringLiteral("unevaluatedProperties"), false}};
    if (!m_catalog.api().matches(schema, component)) {
        QStringList missing;
        walkSchema(found->schema, [&](QJsonObject part) {
            for (const auto &v : part.value(QStringLiteral("required")).toArray()) if (!component.contains(v.toString()) && !missing.contains(v.toString())) missing.append(v.toString());
            return part;
        });
        if (!missing.isEmpty()) {
            const auto path = missing.size() == 1 ? QLatin1Char('/') + escaped(missing.first()) : QString{};
            const auto message = QStringLiteral("Invalid %1 component: missing required %2").arg(name, missing.join(QStringLiteral(", ")));
            validationFailure(message, path, QStringLiteral("VALIDATION_FAILED"), {{path, {}, QStringLiteral("missing_field"), message}});
        }
        for (auto it = found->properties.begin(); it != found->properties.end(); ++it) if (component.contains(it.key()) && !m_catalog.api().matches(it->schema, component.value(it.key())))
        {
            const auto path = QLatin1Char('/') + escaped(it.key());
            const auto message = QStringLiteral("Invalid %1 property: %2").arg(name, it.key());
            const auto keyword = it->schema.toObject().contains(QStringLiteral("enum")) || it->schema.toObject().contains(QStringLiteral("const")) ? QStringLiteral("invalid_value") : QStringLiteral("type_mismatch");
            validationFailure(message, path, QStringLiteral("VALIDATION_FAILED"), {{path, {}, keyword, message}});
        }
        const auto props = found->properties;
        for (auto it = component.begin(); it != component.end(); ++it)
            if (it.key() != QLatin1String("id") && it.key() != QLatin1String("@metadata") && it.key() != QLatin1String("@catalogId") && it.key() != QLatin1String("@accessibility") && !props.contains(it.key()))
                validationFailure(QStringLiteral("Unknown %1 property: %2").arg(name, it.key()), QLatin1Char('/') + escaped(it.key()));
        // Use the backend diagnostic rather than silently accepting a failed union.
        validationFailure(QStringLiteral("Invalid %1 component (required properties or schema constraints)").arg(name));
    }
    std::function<void(QJsonValue, QString)> calls = [&](QJsonValue value, QString path) {
        if (value.isArray()) { auto a = value.toArray(); for (qsizetype i = 0; i < a.size(); ++i) calls(a[i], path + QLatin1Char('/') + QString::number(i)); }
        if (!value.isObject()) return;
        const auto o = value.toObject();
        if (o.contains(QStringLiteral("@call"))) {
            const auto f = o.value(QStringLiteral("@call")).toString();
            if (f.startsWith(QLatin1Char('@'))) {
                if (f != QLatin1String("@index") || o.contains(QStringLiteral("catalogId")) || !m_catalog.api().matches(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/IndexSystemFunction")}}, o)) validationFailure(QStringLiteral("Invalid system function: ") + f, path);
            } else {
                if (!isIdentifier(f)) validationFailure(QStringLiteral("Function must be a valid UAX #31 identifier: ") + f, path);
                const auto args = o.value(QStringLiteral("args")).toObject();
                for (auto it = args.begin(); it != args.end(); ++it) if (!isIdentifier(it.key())) validationFailure(QStringLiteral("Invalid function argument identifier: ") + it.key(), path);
                const bool own = (!o.contains(QStringLiteral("catalogId")) && !component.contains(QStringLiteral("@catalogId"))) || o.value(QStringLiteral("catalogId")) == m_catalog.api().id();
                if (own) { try { validateFunction(f, args, allowUnknown); } catch (const A2uiError &e) { validationFailure(e.info().message, path + e.info().path.value_or(QString{})); } }
            }
        }
        for (auto it = o.begin(); it != o.end(); ++it) calls(it.value(), path + QLatin1Char('/') + escaped(it.key()));
    };
    calls(component, {});
}
}
