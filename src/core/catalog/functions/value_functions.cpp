// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "value_functions.h"
#include "regex.h"
#include <core/common/errors.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <cmath>

namespace a2ui {
static QString asString(QJsonValue v)
{
    if (v.isNull() || v.isUndefined()) return {};
    if (v.isString()) return v.toString();
    auto bytes = QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(bytes.mid(1, bytes.size() - 2));
}
static bool asBoolean(QJsonValue v)
{
    if (v.isBool()) return v.toBool();
    if (v.isDouble()) return v.toDouble() != 0;
    if (v.isString()) return v.toString().compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
    if (v.isObject()) return v.toObject().value(QStringLiteral("valid")).toBool();
    return false;
}
static QJsonValue validation(bool valid) { return QJsonObject{{QStringLiteral("valid"), valid}}; }
QJsonValue evaluateValueFunction(QStringView name, const QJsonObject &args, QStringView locale)
{
    auto value = args.value(QStringLiteral("value"));
    if (name == QLatin1String("formatNumber")) return formatNumber(args, locale);
    if (name == QLatin1String("formatCurrency")) return formatCurrency(args, locale);
    if (name == QLatin1String("formatDate")) return formatDate(args, locale);
    if (name == QLatin1String("pluralize")) return pluralize(args, locale);
    if (name == QLatin1String("required"))
        return validation(!value.isNull() && !value.isUndefined()
                          && (!value.isString() || !value.toString().isEmpty())
                          && (!value.isArray() || !value.toArray().isEmpty()));
    if (name == QLatin1String("regex"))
        return validation(regexMatches(args.value(QStringLiteral("pattern")).toString(), asString(value)));
    if (name == QLatin1String("length")) {
        const qsizetype size = value.isArray() ? value.toArray().size() : asString(value).toUcs4().size();
        return validation((!args.contains(QStringLiteral("min")) || size >= args.value(QStringLiteral("min")).toDouble())
                       && (!args.contains(QStringLiteral("max")) || size <= args.value(QStringLiteral("max")).toDouble()));
    }
    if (name == QLatin1String("numeric")) {
        bool ok = value.isDouble();
        const double number = value.isString() ? value.toString().toDouble(&ok) : value.toDouble();
        return validation(ok && std::isfinite(number)
            && (!args.contains(QStringLiteral("min")) || number >= args.value(QStringLiteral("min")).toDouble())
            && (!args.contains(QStringLiteral("max")) || number <= args.value(QStringLiteral("max")).toDouble()));
    }
    if (name == QLatin1String("email")) {
        // The corpus requires at least two characters in the final domain label.
        static const QRegularExpression email(QStringLiteral("\\A[^\\s@]+@[^\\s@.]+(?:\\.[^\\s@.]+)*\\.[^\\s@.]{2,}\\z"),
                                               QRegularExpression::UseUnicodePropertiesOption);
        return validation(email.match(asString(value)).hasMatch());
    }
    if (name == QLatin1String("not")) return !asBoolean(value);
    if (name == QLatin1String("and") || name == QLatin1String("or")) {
        const auto values = args.value(QStringLiteral("values")).toArray();
        if (values.size() < 2) throw A2uiExpressionError(QStringLiteral("Logical function requires at least two values"));
        const bool conjunction = name == QLatin1String("and");
        for (const auto &v : values) if (asBoolean(v) != conjunction) return !conjunction;
        return conjunction;
    }
    throw A2uiExpressionError(QStringLiteral("Unknown pure value function: ") + name.toString());
}
}
