// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "value_functions.h"
#include <core/common/errors.h>
#include <QLocale>
#include <cmath>
#include <optional>

namespace a2ui {
static std::optional<double> number(const QJsonObject &args)
{
    auto v = args.value(QStringLiteral("value"));
    bool ok = v.isDouble();
    double n = v.isString() ? v.toString().toDouble(&ok) : v.toDouble();
    if (!ok || !std::isfinite(n)) return std::nullopt;
    return n == 0 ? 0 : n;
}
static int decimals(const QJsonObject &args, int fallback)
{
    if (!args.contains(QStringLiteral("decimals"))) return fallback;
    const auto d = args.value(QStringLiteral("decimals")).toDouble(-1);
    if (d < 0 || d > 100 || d != std::floor(d))
        throw A2uiExpressionError(QStringLiteral("Decimal precision must be an integer between 0 and 100"));
    return int(d);
}
static QLocale withGrouping(QStringView name, const QJsonObject &args)
{
    QLocale locale(name.toString());
    const auto grouping = args.value(QStringLiteral("grouping"));
    const bool enabled = grouping.isUndefined() ? true : grouping.isBool() ? grouping.toBool()
        : grouping.isDouble() ? grouping.toDouble() != 0
        : grouping.isString() ? grouping.toString().compare(QLatin1String("true"), Qt::CaseInsensitive) == 0
        : grouping.isObject() && grouping.toObject().value(QStringLiteral("valid")).toBool();
    if (!enabled)
        locale.setNumberOptions(locale.numberOptions() | QLocale::OmitGroupSeparator);
    else locale.setNumberOptions(locale.numberOptions() & ~QLocale::OmitGroupSeparator);
    return locale;
}
QJsonValue formatNumber(const QJsonObject &args, QStringView name)
{
    const auto value = number(args);
    if (!value) return QString{};
    const auto locale = withGrouping(name, args);
    const bool fixed = args.contains(QStringLiteral("decimals"));
    QString result = locale.toString(*value, 'f', decimals(args, 3));
    if (!fixed && result.contains(locale.decimalPoint())) {
        while (result.endsWith(locale.zeroDigit())) result.chop(locale.zeroDigit().size());
        if (result.endsWith(locale.decimalPoint())) result.chop(locale.decimalPoint().size());
    }
    return result;
}
QJsonValue formatCurrency(const QJsonObject &args, QStringView name)
{
    const auto value = number(args);
    if (!value) return QString{};
    auto locale = withGrouping(name, args);
    const auto code = args.value(QStringLiteral("currency")).toString().toUpper();
    QString symbol = code;
    int precision = 2;
    // Qt's public locale currency data supplies symbols and minor-unit precision.
    auto candidates = QLocale::matchingLocales(QLocale::AnyLanguage, QLocale::AnyScript, QLocale::AnyTerritory);
    candidates.prepend(locale);
    for (const auto &candidate : candidates) {
        if (candidate.currencySymbol(QLocale::CurrencyIsoCode) != code) continue;
        symbol = candidate.currencySymbol(QLocale::CurrencySymbol);
        const auto zero = candidate.toCurrencyString(0.0);
        auto point = zero.indexOf(candidate.decimalPoint());
        precision = 0;
        if (point >= 0) for (auto i = point + candidate.decimalPoint().size(); i < zero.size() && zero[i].isDigit(); ++i) ++precision;
        break;
    }
    if (code.size() != 3) throw A2uiExpressionError(QStringLiteral("Expected ISO 4217 currency code"));
    return locale.toCurrencyString(*value, symbol, decimals(args, precision));
}
}
