// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "nativefunctions.h"
#include "mcpuibinding.h"
#include "codec.h"
#include "jmespath.h"
#include <core/catalog/functions/regex.h>
#include <core/datamodel/datacontext.h>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QRegularExpression>
#include <QLocale>
#include <cmath>

namespace a2ui::mcp::detail {
namespace {
constexpr qsizetype maxBytes = 1024 * 1024;
struct TextLimits { qsizetype items, points; int milliseconds; };
[[noreturn]] void reject(const char *reason) { throw A2uiExpressionError(QString::fromLatin1(reason)); }
void bounded(const QJsonValue &value)
{
    if (checkValue(value,{},maxBytes)) reject("Native function value budget exceeded");
}
QString numberText(double value)
{
    if (!std::isfinite(value)) reject("Native text conversion requires a finite number");
    if (value == 0) return QStringLiteral("0");
    auto text = QByteArray::number(value,'g',QLocale::FloatingPointShortest);
    const bool negative = text.startsWith('-'); if (negative) text.remove(0,1);
    const auto e = text.indexOf('e');
    const int exponent = e < 0 ? 0 : text.mid(e+1).toInt();
    if (e >= 0) text.truncate(e);
    const auto dot = text.indexOf('.');
    int point = int(dot < 0 ? text.size() : dot)+exponent;
    text.replace(".","");
    while (text.size()>1 && text.startsWith('0')) { text.remove(0,1); --point; }
    while (text.size()>1 && text.endsWith('0')) text.chop(1);
    QByteArray result;
    if (std::abs(value) >= 1e-6 && std::abs(value) < 1e21) {
        if (point <= 0) result = "0."+QByteArray(-point,'0')+text;
        else if (point >= text.size()) result = text+QByteArray(point-text.size(),'0');
        else { result = text; result.insert(point,'.'); }
    } else {
        result = text.left(1);
        if (text.size()>1) result += '.'+text.mid(1);
        result += 'e'; if (point-1 >= 0) result += '+';
        result += QByteArray::number(point-1);
    }
    if (negative) result.prepend('-');
    return QString::fromLatin1(result);
}
QString asText(const QJsonValue &value,qsizetype depth = 0)
{
    if (depth > 50) reject("Native text conversion depth exceeded");
    if (value.isUndefined() || value.isNull()) return {};
    if (value.isString()) return value.toString();
    if (value.isBool()) return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.isDouble()) return numberText(value.toDouble());
    if (value.isObject()) return QStringLiteral("[object Object]");
    QString text; bool first = true;
    for (const auto &item : value.toArray()) {
        if (!first) text += QLatin1Char(',');
        first = false;
        const auto part = asText(item,depth+1);
        if (part.size() > maxBytes/2-text.size()) reject("Native text conversion budget exceeded");
        text += part;
    }
    return text;
}
// Charge every constructed node/string before appending it, including mapped
// children. Host-raised item limits must not postpone the output-size check.
struct TextOutput {
    qsizetype bytes = 0, nodes = 0;
    void add(qsizetype amount) {
        if (++nodes > 200000 || amount > maxBytes - bytes) reject("Native text output budget exceeded");
        bytes += amount;
    }
    void string(QStringView text) {
        qsizetype size = 3;
        for (qsizetype i = 0; i < text.size(); ++i) {
            const auto c = text[i].unicode();
            size += c < 0x20 ? 6 : c == '"' || c == '\\' ? 2 : c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
            if (size > maxBytes - bytes) reject("Native text output budget exceeded");
        }
        add(size);
    }
};
QJsonValue mapText(const QJsonValue &value, TextLimits limits,
    const std::function<QJsonValue(const QString &, TextOutput &)> &apply)
{
    bounded(value);
    QElapsedTimer elapsed; elapsed.start();
    qsizetype points = 0;
    TextOutput output;
    const auto one = [&](const QJsonValue &item) {
        const auto text = asText(item);
        for (qsizetype i=0;i<text.size();++i) {
            if (text[i].isHighSurrogate() && i+1<text.size() && text[i+1].isLowSurrogate()) ++i;
            if (++points > limits.points) reject("Native text subject budget exceeded");
        }
        if (elapsed.elapsed() >= limits.milliseconds) reject("Native text work deadline exceeded");
        auto result = apply(text, output);
        if (elapsed.elapsed() >= limits.milliseconds) reject("Native text work deadline exceeded");
        return result;
    };
    QJsonValue result;
    if (value.isArray()) {
        if (value.toArray().size()>limits.items) reject("Native text item budget exceeded");
        output.add(3); // Array delimiters and its parent separator.
        QJsonArray mapped;
        for (const auto &item : value.toArray()) mapped.append(one(item));
        result = mapped;
    } else result = one(value);
    bounded(result); return result;
}
FunctionResult split(const QJsonObject &args,FunctionInvocationContext &, TextLimits limits)
{
    bounded(args); const auto separator = args.value(QStringLiteral("separator")).toString();
    return mapText(args.value(QStringLiteral("value")),limits,[&](const QString &text, TextOutput &output) -> QJsonValue {
        QJsonArray parts;
        output.add(3); // Array delimiters and its parent separator.
        const auto append = [&](QStringView part) {
            if (parts.size() >= limits.items) reject("Native text item budget exceeded");
            output.string(part);
            parts.append(part.toString());
        };
        if (!separator.isEmpty()) {
            qsizetype start = 0;
            for (;;) {
                const auto end = text.indexOf(separator,start);
                append(QStringView(text).mid(start,end < 0 ? -1 : end-start));
                if (end < 0) break;
                start = end+separator.size();
            }
        } else {
            for (qsizetype i=0;i<text.size();++i) {
                const auto start = i;
                if (text[i].isHighSurrogate() && i+1<text.size() && text[i+1].isLowSurrogate()) ++i;
                append(QStringView(text).mid(start,i-start+1));
            }
        }
        return parts;
    });
}
FunctionResult capture(const QJsonObject &args,FunctionInvocationContext &, TextLimits limits)
{
    bounded(args);
    // The portable parser and native engine limits remain independent of the
    // host's larger subject/item allowance. JIT stays disabled.
    const QRegularExpression expression(QStringLiteral("(*NO_JIT)(*LIMIT_MATCH=10000)(*LIMIT_DEPTH=10000)(*LIMIT_HEAP=4096)")
        + safeRegexPattern(args.value(QStringLiteral("pattern")).toString(),16384));
    if (!expression.isValid()) reject("Unsupported native regex pattern");
    return mapText(args.value(QStringLiteral("value")),limits,[&](const QString &text, TextOutput &output) -> QJsonValue {
        const auto match = expression.match(text);
        if (!match.isValid()) reject("Native regex match work limit exceeded");
        if (!match.hasMatch()) { output.add(5); return QJsonValue(QJsonValue::Null); }
        if (expression.captureCount() > limits.items) reject("Native text item budget exceeded");
        output.add(3); // Array delimiters and its parent separator.
        QJsonArray groups;
        for (int i=1;i<=expression.captureCount();++i) {
            output.string(match.capturedView(i));
            groups.append(match.captured(i));
        }
        return groups;
    });
}
FunctionResult update(const QJsonObject &args,FunctionInvocationContext &context)
{
    if (context.evaluation.use != EvaluationUse::Action) reject("updateDataModel requires action evaluation");
    bounded(args);
    const auto value = args.value(QStringLiteral("updates"));
    if (!value.isObject()) reject("updateDataModel requires an object of paths");
    const auto updates = value.toObject();
    if (updates.size()>1000) reject("updateDataModel path count exceeded");
    QList<QPair<QString,QJsonValue>> writes;
    for (auto it=updates.constBegin();it!=updates.constEnd();++it) writes.append({dataTarget(context.data,it.key()),it.value()});
    // Validate every path before the first write. Core owns data budgets and
    // callback safety; multiple writes do not promise transactional rollback.
    for (const auto &[path,item] : writes) context.data.set(path,item);
    return QJsonValue(QJsonValue::Null);
}
FunctionResult transform(const QJsonObject &args,FunctionInvocationContext &, qsizetype steps)
{
    const auto query=args.value(QStringLiteral("jmespath"));
    if (!query.isString() || !args.contains(QStringLiteral("data")) || args.value(QStringLiteral("data")).isNull())
        reject("transformData requires a string expression and a non-null data document");
    const auto expression=query.toString();
    if (expression.size()>JmespathLimits{}.expressionUnits)
        reject("JMESPath expression length budget exceeded");
    JmespathLimits limits; limits.fuel = steps;
    try { return searchJmespath(expression,args.value(QStringLiteral("data")),limits); }
    catch (const JmespathError &error) {
        const auto message=error.code==JmespathError::Syntax
            ? QStringLiteral("Invalid JMESPath expression: %1 (%2)")
            : QStringLiteral("JMESPath expression %1 failed: %2");
        throw A2uiExpressionError(message.arg(expression,error.info().message));
    }
}
}
QString dataTarget(const DataContext &data,QStringView path)
{
    if (path.isEmpty() || path.toUtf8().size()>4096) reject("Invalid data target path");
    const auto pointer = data.resolvePath(path);
    for (const auto &part : pointer.segments())
        if (part == QLatin1String("__proto__") || part == QLatin1String("constructor") || part == QLatin1String("prototype")) reject("Reserved data target path");
    return pointer.toString();
}
QJsonObject dynamicValueSchema() { return {{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/DynamicValue")}}; }
QJsonObject dynamicStringSchema() { return {{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/DynamicString")}}; }
QJsonObject functionSchema(QJsonObject properties, QStringList required)
{
    return {{QStringLiteral("returnType"),QStringLiteral("any")},
        {QStringLiteral("allowedCallers"),QStringLiteral("rendererOnly")},
        {QStringLiteral("parameters"),QJsonObject{{QStringLiteral("type"),QStringLiteral("object")},
            {QStringLiteral("properties"),properties},{QStringLiteral("required"),QJsonArray::fromStringList(required)},
            {QStringLiteral("additionalProperties"),false}}}};
}
QJsonObject nativeFunctionSchemas()
{
    // The own-ID text profile accepts literal null as well as a dynamic value;
    // both it and a missing path have the documented empty-text coercion.
    const QJsonObject textValue{{QStringLiteral("anyOf"),QJsonArray{dynamicValueSchema(),QJsonObject{{QStringLiteral("type"),QStringLiteral("null")}}}}};
    auto query=dynamicStringSchema();
    query.insert(QStringLiteral("description"),QStringLiteral("A JMESPath expression (https://jmespath.org/specification.html) evaluated against data. Standard JMESPath only, no extensions."));
    auto transformSchema=functionSchema({{QStringLiteral("jmespath"),query},{QStringLiteral("data"),dynamicValueSchema()}},{QStringLiteral("jmespath"),QStringLiteral("data")});
    transformSchema.insert(QStringLiteral("description"),QStringLiteral("Evaluates a JMESPath expression (https://jmespath.org/specification.html) against data. Standard JMESPath only, no extensions."));
    return {{QStringLiteral("transformData"),transformSchema},
        {QStringLiteral("updateDataModel"),functionSchema({{QStringLiteral("updates"),dynamicValueSchema()}},{QStringLiteral("updates")})},
        {QStringLiteral("split"),functionSchema({{QStringLiteral("value"),textValue},{QStringLiteral("separator"),dynamicStringSchema()}},{QStringLiteral("value"),QStringLiteral("separator")})},
        {QStringLiteral("regexCapture"),functionSchema({{QStringLiteral("value"),textValue},{QStringLiteral("pattern"),dynamicStringSchema()}},{QStringLiteral("value"),QStringLiteral("pattern")})}};
}
QMap<QString, FunctionImplementation> nativeFunctionImplementations(const BindingOptions &options)
{
    const TextLimits limits{options.maxTextItems,options.maxTextSubjectPoints,options.textTimeoutMs};
    return {{QStringLiteral("transformData"),[steps=options.maxTransformSteps](const QJsonObject &args, FunctionInvocationContext &context) { return transform(args,context,steps); }},{QStringLiteral("updateDataModel"),update},{QStringLiteral("split"),[limits](const QJsonObject &args, FunctionInvocationContext &context) { return split(args,context,limits); }},
        {QStringLiteral("regexCapture"),[limits](const QJsonObject &args, FunctionInvocationContext &context) { return capture(args,context,limits); }}};
}
}
