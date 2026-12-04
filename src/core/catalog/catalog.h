// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicore_export.h>
#include <core/validation/schema.h>
#include <core/common/reactive.h>
#include "deferredfunctionresult.h"
#include <QJsonObject>
#include <QVariant>
#include <optional>
#include <variant>

namespace a2ui {
class DataContext;
struct FunctionInvocationContext;
using FunctionResult = std::variant<QJsonValue, std::shared_ptr<StateSource<QJsonValue>>, std::shared_ptr<DeferredFunctionResult>>;
/// Called synchronously on the owning thread. Context is borrowed only until return.
/// Copy JSON or QString snapshots for deferred work. Return a StateSource for live results, or a fresh DeferredFunctionResult for one settlement.
/// Host exceptions are contained by evaluation and reported as execution errors.
using FunctionImplementation = std::function<FunctionResult(const QJsonObject &, FunctionInvocationContext &)>;
enum class PropertyKind { Literal, DynamicString, DynamicNumber, DynamicBoolean, DynamicStringList,
                          DynamicValue, Action, ComponentId, ChildList, CheckRules };
struct PropertyPlan {
    PropertyKind kind = PropertyKind::Literal;
    Schema schema = QJsonObject{};
    QMap<QString, PropertyPlan> properties;
    std::shared_ptr<const PropertyPlan> items, additionalProperties;
    QList<PropertyPlan> alternatives;
    QString canonicalTypeRef;
    bool dynamicUnion = false;
};
struct ComponentApi {
    QString name;
    Schema schema;
    QVariant metadata;
    std::optional<QStringList> allowedParents, allowedChildren;
    QMap<QString, PropertyPlan> properties;
    bool checkable = false;
};
enum class AllowedCallers { RendererOnly, AgentOnly, RendererOrAgent };
struct FunctionApi {
    QString name, returnType;
    Schema schema, argsSchema;
    PropertyPlan arguments;
    AllowedCallers allowedCallers = AllowedCallers::RendererOnly;
    bool requiresUserActivation = false;
};
// Immutable after construction. Copies may be published to multiple threads;
// concurrent const access, including matches(), is supported. The compiled
// program cache is synchronized; each validation uses local evaluation state.
class A2UICORE_EXPORT CatalogApi {
public:
    /// Copies share immutable data. Moving also copies and leaves the source usable.
    CatalogApi(const CatalogApi &) = default;
    /// Shares immutable data and leaves the source usable, including for self-assignment.
    CatalogApi &operator=(const CatalogApi &) = default;
    // A missing authored version is refused unless the caller supplies one explicitly.
    static CatalogApi fromJson(QJsonObject, std::optional<QString> protocolVersion = std::nullopt);
    QString id() const;
    QString protocolVersion() const;
    QVariant metadata() const;
    const QMap<QString, ComponentApi> &components() const;
    const QMap<QString, FunctionApi> &functions() const;
    QJsonObject document() const;
    // Localized common references, retaining cycles as references rather than expanding them.
    QJsonObject resolvedDocument() const;
    const SchemaRegistry &registry() const;
    bool matches(Schema, QJsonValue) const;
private:
    CatalogApi() = default;
    struct Data;
    std::shared_ptr<Data> d;
};
// Catalog values may be shared for const access. basic() caches per thread.
// Host function implementations must provide their own synchronization when a
// catalog is shared. Processors, models and resolvers remain owner-thread-only.
class A2UICORE_EXPORT Catalog {
public:
    /// Copies own their callbacks. Moving also copies and leaves the source usable.
    Catalog(const Catalog &) = default;
    /// Copies callbacks and shared schemas. Callback copies may throw.
    Catalog &operator=(const Catalog &) = default;
    explicit Catalog(CatalogApi, QMap<QString, FunctionImplementation> = {},
                     QMap<QString, QString> defaultValidationMessages = {});
    const CatalogApi &api() const { return m_api; }
    const FunctionImplementation *implementation(QStringView) const;
    /// Local evaluation plan; authored schemas and wire validation stay unchanged.
    const PropertyPlan &argumentPlan(const FunctionApi &) const;
    QString defaultValidationMessage(QStringView name) const { return m_validationMessages.value(name.toString()); }
    static Catalog basic(QString id = {});
private:
    CatalogApi m_api;
    QMap<QString, FunctionImplementation> m_functions;
    QMap<QString, QString> m_validationMessages;
    QMap<QString, PropertyPlan> m_argumentPlans;
};
class A2UICORE_EXPORT PayloadValidator {
public:
    /// Owns a catalog copy, including from temporaries. Use on the owning thread.
    /// Copying host callbacks may throw. Validation never invokes them.
    explicit PayloadValidator(Catalog);
    void validateComponent(QJsonObject, bool allowUnknown = false) const;
    // Root-only transition aliases; declared bare properties remain properties.
    QJsonObject normalizeComponent(QJsonObject, bool routedByBareCatalogId = false) const;
    // Validates written arguments; defaults are returned, never inserted by JSON Schema.
    QJsonObject validateFunction(QStringView, QJsonObject, bool allowUnknown = false) const;
    QJsonValue coerce(const PropertyPlan &, QJsonValue) const;
private:
    Catalog m_catalog;
};
A2UICORE_EXPORT void validateMetadata(QJsonValue);
A2UICORE_EXPORT void validateCommonType(QStringView definition, QJsonValue);
A2UICORE_EXPORT QString dynamicString(QJsonValue);
A2UICORE_EXPORT bool dynamicBoolean(QJsonValue);
A2UICORE_EXPORT double dynamicNumber(QJsonValue);
// Carries a JSON pointer and stable schema diagnostic to the processor boundary.
[[noreturn]] A2UICORE_EXPORT void validationFailure(QString message, QString path = {}, QString code = QStringLiteral("VALIDATION_FAILED"), QList<SchemaIssue> details = {});
}
