// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "value_functions.h"
#include <QLocale>
#include <QJsonArray>
#include <QJsonDocument>
#include <cmath>

namespace a2ui {
#include "plural_rules.inc"
QJsonValue pluralize(const QJsonObject &args, QStringView localeName)
{
    const auto value = args.value(QStringLiteral("value"));
    bool ok = value.isDouble();
    const double number = value.isString() ? value.toString().toDouble(&ok) : value.toDouble();
    if (!ok || !std::isfinite(number)) return args.value(QStringLiteral("other")).toString();
    QString category;
    if (number == 0 && args.contains(QStringLiteral("zero"))) category = QStringLiteral("zero");
    else if (number == 1 && args.contains(QStringLiteral("one"))) category = QStringLiteral("one");
    else if (number == 2 && args.contains(QStringLiteral("two"))) category = QStringLiteral("two");
    else {
        // Binary64 has no visible trailing zeroes. Use its shortest decimal representation.
        auto decimal = QString::fromLatin1(QJsonDocument(QJsonArray{std::abs(number)}).toJson(QJsonDocument::Compact));
        decimal = decimal.mid(1, decimal.size() - 2);
        auto exponentAt = decimal.indexOf(QLatin1Char('e'));
        if (exponentAt < 0) exponentAt = decimal.indexOf(QLatin1Char('E'));
        int exponent = 0;
        if (exponentAt >= 0) { exponent = decimal.mid(exponentAt + 1).toInt(); decimal.truncate(exponentAt); }
        const auto dot = decimal.indexOf(QLatin1Char('.'));
        int fractionDigits = dot < 0 ? 0 : int(decimal.size() - dot - 1);
        decimal.remove(QLatin1Char('.'));
        fractionDigits = qMax(0, fractionDigits - exponent);
        QString fraction;
        if (fractionDigits) fraction = decimal.rightJustified(fractionDigits, QLatin1Char('0')).right(fractionDigits);
        while (fraction.endsWith(QLatin1Char('0'))) fraction.chop(1);
        const double v = fractionDigits;
        const double f = fraction.isEmpty() ? 0 : fraction.toDouble();
        // t ignores trailing zeroes; shortest serialization means f == t here.
        const auto locale = QLocale(localeName.toString()).bcp47Name();
        auto language = locale.section(QLatin1Char('-'), 0, 0);
        if (locale.startsWith(QLatin1String("pt-PT"))) language = QStringLiteral("pt-PT");
        category = cardinalCategory(language, std::abs(number), std::floor(std::abs(number)), v, f, f);
    }
    return args.contains(category) ? args.value(category).toString() : args.value(QStringLiteral("other")).toString();
}
}
