// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Private compiled representation. No backend types cross schema.h.
#pragma once
#include "schema.h"
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QVarLengthArray>
#include <array>
#include <deque>
#include <functional>
#include <limits>
#include <optional>

namespace a2ui::schema {
QString uriKey(QUrl uri);
QString canonicalUri(QUrl uri);
QString escaped(QString value);
QString childLocation(const QString &location, const QString &part);
class Budget;
void boundJson(QJsonValue value, qsizetype maxDepth, const SchemaLimits &limits, Budget *budget = nullptr);
QList<QJsonValue> schemaChildren(const QJsonObject &object);
struct ResolvedSchema {
    Schema value;
    QUrl base;
    QString location;
    bool identifierApplied = true;
};
ResolvedSchema resolveInDocument(Schema value, QUrl base, const QString &fragment, Budget *budget = nullptr);
using SchemaResolver = std::function<std::optional<ResolvedSchema>(QUrl, Budget *)>;

// All lookup and keyword decoding happens during compilation.
enum class Single {
    Items,
    Additional,
    UnevaluatedProperties,
    UnevaluatedItems,
    Contains,
    Not,
    If,
    Then,
    Else,
    PropertyNames,
    Content,
    Count
};
enum class Array { All, Any, One, Prefix, Count };
enum class Bound {
    Minimum,
    Maximum,
    ExclusiveMinimum,
    ExclusiveMaximum,
    Multiple,
    MinLength,
    MaxLength,
    MinItems,
    MaxItems,
    MinProperties,
    MaxProperties,
    MinContains,
    MaxContains,
    Count
};
constexpr int count(Single)
{
    return int(Single::Count);
}
constexpr int count(Array)
{
    return int(Array::Count);
}
constexpr int count(Bound)
{
    return int(Bound::Count);
}
QString keyword(Single key);
QString keyword(Array key);
QString keyword(Bound key);

struct Decimal {
    QByteArray digits;
    int exponent = 0;
    bool negative = false;
};
Decimal decimal(QJsonValue value);
int compare(const Decimal &a, const Decimal &b);
bool multiple(Decimal a, Decimal b, const std::function<void(quint64)> &charge);

using Pattern = std::function<bool(QStringView)>;
Pattern compilePattern(QStringView pattern);
bool assertFormat(QStringView format, QStringView text);

struct Property {
    QString name;
    int node;
};
struct PatternProperty {
    Pattern pattern;
    int node;
};
struct Dependency {
    QString name;
    QStringList required;
};
struct Guard {
    QString property;
    QJsonValue value;
};
struct Node {
    QJsonValue source; // Implicitly shared, immutable; no JSON deep copies.
    QString location;
    int resource = -1;
    int dynamicAnchor = -1;
    int ref = -1;
    int dynamicRef = -1;
    int dynamicName = -1;
    int boolean = -1; // -1 = object schema
    unsigned types = 0;
    bool hasConst = false;
    bool unique = false;
    QJsonValue constant;
    QJsonArray enumeration;
    bool hasEnum = false;
    QString format;
    Pattern pattern;
    std::array<int, count(Single{})> single;
    std::array<QList<int>, count(Array{})> arrays;
    std::array<double, count(Bound{})> bounds;
    std::array<Decimal, 5> numbers;
    QList<Property> properties;
    QList<PatternProperty> patterns;
    QStringList required;
    QList<Dependency> dependentRequired;
    QList<Property> dependentSchemas;
    QList<Guard> guards; // Necessary conditions only, used to reject union branches.
    Node();
};
struct Resource {
    QString uri;
    QList<QPair<int, int>> anchors;
};
struct Result {
    bool valid = true;
    // Property positions and array indices belong to THIS instance. Children do
    // not export their annotations to their parents.
    QVarLengthArray<int, 8> evaluated;
    QList<SchemaIssue> issues;
};

// Memory is conservatively reserved before growing evaluator-owned structures.
// Qt JSON storage stays shared with the caller. This cap is independent of the
// work counter; exhaustion is an explicit refusal, never an invalid verdict.
class Budget {
public:
    explicit Budget(const SchemaLimits &limits);
    void charge(quint64 amount = 1);
    void reserve(quint64 bytes);
    quint64 work = 0;
    quint64 reserved() const
    {
        return m_memory;
    }

private:
    quint64 m_limit;
    quint64 m_memoryLimit;
    quint64 m_memory = 0;
};
void annotate(Result &result, int index, Budget &budget);
void unite(Result &result, const Result &other, Budget &budget);
bool equalJson(QJsonValue a, QJsonValue b, Budget &budget);
quint64 hashJson(QJsonValue value, Budget &budget);
QList<SchemaIssue> evaluate(const SchemaProgram &, QJsonValue, const SchemaLimits &, bool formats,
                            bool diagnostics, quint64 *work, bool *valid);
} // namespace a2ui::schema
namespace a2ui {
struct SchemaRegistry::Document {
    const Schema schema;
    const QUrl base;
    Document(Schema value, QUrl resourceBase) : schema(std::move(value)), base(std::move(resourceBase)) {}
};
class SchemaProgram {
public:
    std::deque<schema::Node> nodes; // stable while the compiler recursively appends
    QList<schema::Resource> resources;
    QStringList dynamicNames;
    int root = 0;
    quint64 memory = 0;
    quint64 maxDocumentBytes = 0;
};
} // namespace a2ui
