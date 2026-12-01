// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "data_handlers.h"
#include <core/datamodel/datacontext.h>
#include <core/expressions/expression.h>
#include <QtCore/QJsonDocument>
#include <stdexcept>

namespace conformance {
namespace {
using namespace a2ui;
[[noreturn]] void fail(const QString &message) { throw std::runtime_error(message.toStdString()); }
void require(bool condition, const QString &message) { if (!condition) fail(message); }
void keys(const QJsonObject &object, const QStringList &allowed)
{
    for (auto it = object.begin(); it != object.end(); ++it)
        require(allowed.contains(it.key()), QStringLiteral("Unknown key: %1").arg(it.key()));
}
QString string(const QJsonObject &object, const QString &key)
{
    const auto value = object.value(key);
    require(value.isString(), QStringLiteral("Expected string: %1").arg(key)); return value.toString();
}
void equal(const QJsonValue &actual, const QJsonValue &expected, const QString &where)
{
    require(actual == expected, QStringLiteral("%1: JSON differs. Actual %2; expected %3").arg(where,
        QString::fromUtf8(QJsonDocument(QJsonArray{actual}).toJson(QJsonDocument::Compact)),
        QString::fromUtf8(QJsonDocument(QJsonArray{expected}).toJson(QJsonDocument::Compact))));
}
void errorMatches(const A2uiError &error, const QJsonObject &expected, bool parser = false)
{
    keys(expected, {QStringLiteral("category"), QStringLiteral("message")});
    const auto category = string(expected, QStringLiteral("category"));
    require(category == error.info().category || (parser && category == QLatin1String("ParseError") && dynamic_cast<const A2uiExpressionError *>(&error)),
            QStringLiteral("Wrong error category: %1, expected %2").arg(error.info().category, category));
    if (expected.contains(QStringLiteral("message")))
        require(error.info().message.contains(string(expected, QStringLiteral("message"))), QStringLiteral("Wrong error message: %1").arg(error.info().message));
}
QJsonValue expressionJson(const Expr &expr)
{
    if (auto literal = std::get_if<LiteralExpr>(&expr.ast)) return literal->value;
    if (auto path = std::get_if<PathExpr>(&expr.ast)) return QJsonObject{{QStringLiteral("path"), path->path}};
    const auto &call = *std::get<std::shared_ptr<const CallExpr>>(expr.ast);
    QJsonObject args;
    for (const auto &[name, value] : call.args) args.insert(name, expressionJson(value));
    return QJsonObject{{QStringLiteral("call"), call.name}, {QStringLiteral("args"), args}, {QStringLiteral("returnType"), QStringLiteral("any")}};
}
Outcome parserCase(const Case &test)
{
    keys(test.data, {QStringLiteral("name"), QStringLiteral("features"), QStringLiteral("description"), QStringLiteral("protocolVersion"), QStringLiteral("action"), QStringLiteral("input"), QStringLiteral("expect"), QStringLiteral("expect_error")});
    bool caught = false;
    QJsonArray result;
    try {
        const auto parsed = parseExpressionTemplate(string(test.data, QStringLiteral("input")));
        for (const auto &part : parsed.parts) {
            if (const auto text = std::get_if<QString>(&part)) result.append(*text);
            else result.append(expressionJson(std::get<Expr>(part)));
        }
    } catch (const A2uiError &error) {
        if (!test.data.value(QStringLiteral("expect_error")).isObject()) throw;
        errorMatches(error, test.data.value(QStringLiteral("expect_error")).toObject(), true); caught = true;
    }
    if (test.data.contains(QStringLiteral("expect_error"))) require(caught, QStringLiteral("Expected parser error"));
    else {
        require(test.data.value(QStringLiteral("expect")).isArray(), QStringLiteral("Missing expression expectation"));
        equal(result, test.data.value(QStringLiteral("expect")), QStringLiteral("AST"));
    }
    return {QStringLiteral("passed"), {}};
}
Outcome contextCase(const Case &test)
{
    keys(test.data, {QStringLiteral("name"), QStringLiteral("features"), QStringLiteral("description"), QStringLiteral("protocolVersion"), QStringLiteral("catalog"), QStringLiteral("action"), QStringLiteral("args"), QStringLiteral("expect")});
    require(test.data.value(QStringLiteral("args")).isObject(), QStringLiteral("Expected args object"));
    const auto args = test.data.value(QStringLiteral("args")).toObject();
    keys(args, {QStringLiteral("path"), QStringLiteral("contextPath")});
    DataModel model;
    const auto scope = args.contains(QStringLiteral("contextPath")) ? string(args, QStringLiteral("contextPath")) : QStringLiteral("/");
    DataContext context(model, JsonPointer::parse(scope));
    equal(context.resolvePath(string(args, QStringLiteral("path"))).toString(), test.data.value(QStringLiteral("expect")), QStringLiteral("Resolved path"));
    return {QStringLiteral("passed"), {}};
}
// This mutates only the harness-owned input snapshot, exercising Qt's detach
// semantics after the exact QJsonValue was passed to the public set() API.
QJsonValue mutateInput(QJsonValue input, const QStringList &segments, qsizetype offset, QJsonValue value)
{
    if (offset == segments.size()) return value;
    require(input.isObject(), QStringLiteral("mutate_input target must be object"));
    auto object = input.toObject();
    object.insert(segments[offset], mutateInput(object.value(segments[offset]), segments, offset + 1, value));
    return object;
}
Outcome modelCase(const Case &test)
{
    keys(test.data, {QStringLiteral("name"), QStringLiteral("features"), QStringLiteral("description"), QStringLiteral("protocolVersion"), QStringLiteral("catalog"), QStringLiteral("action"), QStringLiteral("initial"), QStringLiteral("watch"), QStringLiteral("steps")});
    DataModel model(test.data.contains(QStringLiteral("initial")) ? test.data.value(QStringLiteral("initial")) : QJsonValue(QJsonObject{}));
    if (test.data.contains(QStringLiteral("watch"))) require(test.data.value(QStringLiteral("watch")).isArray(), QStringLiteral("watch must be array"));
    QJsonArray notified;
    std::vector<StateSubscription<QJsonValue>> subscriptions;
    const auto watch = test.data.value(QStringLiteral("watch")).toArray();
    for (const auto &entry : watch) {
        require(entry.isString(), QStringLiteral("Watch path must be string"));
        subscriptions.push_back(model.subscribe(JsonPointer::parse(entry.toString()), [&, path = entry.toString()](QJsonValue) { notified.append(path); }));
    }
    require(test.data.value(QStringLiteral("steps")).isArray(), QStringLiteral("steps must be array"));
    QJsonValue callerInput(QJsonValue::Undefined);
    for (const auto &stepValue : test.data.value(QStringLiteral("steps")).toArray()) {
        require(stepValue.isObject(), QStringLiteral("step must be object"));
        const auto step = stepValue.toObject();
        keys(step, {QStringLiteral("op"), QStringLiteral("path"), QStringLiteral("value"), QStringLiteral("expect"), QStringLiteral("expect_absent"), QStringLiteral("expect_type"), QStringLiteral("expect_notified"), QStringLiteral("expect_values"), QStringLiteral("expect_error")});
        const auto op = string(step, QStringLiteral("op"));
        require(op == QLatin1String("get") || op == QLatin1String("set") || op == QLatin1String("delete") || op == QLatin1String("dispose") || op == QLatin1String("mutate_input"), QStringLiteral("Unknown op: %1").arg(op));
        if (op != QLatin1String("dispose")) string(step, QStringLiteral("path"));
        if (op == QLatin1String("set") || op == QLatin1String("mutate_input")) require(step.contains(QStringLiteral("value")), QStringLiteral("Missing value"));
        notified = {};
        QJsonValue actual(QJsonValue::Undefined);
        bool caught = false;
        try {
            if (op == QLatin1String("dispose")) model.dispose();
            else {
                const auto path = JsonPointer::parse(step.value(QStringLiteral("path")).toString());
                if (op == QLatin1String("get")) actual = model.get(path);
                else if (op == QLatin1String("set")) { callerInput = step.value(QStringLiteral("value")); model.set(path, callerInput); }
                else if (op == QLatin1String("delete")) model.remove(path);
                else callerInput = mutateInput(callerInput, path.segments(), 0, step.value(QStringLiteral("value")));
            }
        } catch (const A2uiError &error) {
            if (!step.value(QStringLiteral("expect_error")).isObject()) throw;
            errorMatches(error, step.value(QStringLiteral("expect_error")).toObject()); caught = true;
        }
        if (step.contains(QStringLiteral("expect_error"))) require(caught, QStringLiteral("Expected data error"));
        if (step.contains(QStringLiteral("expect"))) {
            require(op == QLatin1String("get"), QStringLiteral("expect requires get")); equal(actual, step.value(QStringLiteral("expect")), QStringLiteral("get"));
        }
        if (step.contains(QStringLiteral("expect_absent"))) {
            require(op == QLatin1String("get") && step.value(QStringLiteral("expect_absent")).isBool(), QStringLiteral("expect_absent requires get/bool"));
            require(actual.isUndefined() == step.value(QStringLiteral("expect_absent")).toBool(), QStringLiteral("Absence differs (null is present)"));
        }
        if (step.contains(QStringLiteral("expect_type"))) {
            const auto type = string(step, QStringLiteral("expect_type"));
            require(op == QLatin1String("get") && (type == QLatin1String("list") || type == QLatin1String("object")), QStringLiteral("Unknown type expectation"));
            require(type == QLatin1String("list") ? actual.isArray() : actual.isObject(), QStringLiteral("Wrong container type"));
        }
        if (step.contains(QStringLiteral("expect_notified"))) {
            require(step.value(QStringLiteral("expect_notified")).isArray(), QStringLiteral("expect_notified must be array"));
            equal(notified, step.value(QStringLiteral("expect_notified")), QStringLiteral("Notifications"));
        }
        if (step.contains(QStringLiteral("expect_values"))) {
            require(step.value(QStringLiteral("expect_values")).isObject(), QStringLiteral("expect_values must be object"));
            const auto values = step.value(QStringLiteral("expect_values")).toObject();
            for (auto it = values.begin(); it != values.end(); ++it) {
                require(watch.contains(it.key()), QStringLiteral("expect_values path not watched"));
                for (qsizetype i = 0; i < watch.size(); ++i) if (watch[i].toString() == it.key()) equal(subscriptions[size_t(i)].value(), it.value(), QStringLiteral("Watched snapshot"));
            }
        }
    }
    return {QStringLiteral("passed"), {}};
}
}
void registerDataHandlers(Registry &registry)
{
    for (const auto &suite : {QStringLiteral("core/data_model.yaml"), QStringLiteral("core/data_model_pointers.yaml"), QStringLiteral("core/data_deletion.yaml")})
        registry.registerHandler(suite, QStringLiteral("data_model"), modelCase);
    registry.registerHandler(QStringLiteral("core/data_context.yaml"), QStringLiteral("resolve_path"), contextCase);
    registry.registerHandler(QStringLiteral("core/expressions.yaml"), QStringLiteral("parse_expression_template"), parserCase);
}
}
