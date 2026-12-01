// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "schema_internal.h"
#include <QJsonDocument>
#include <algorithm>

namespace a2ui::schema {
// JSON Schema numbers are decimal mathematical values. Qt retains int64 and
// serializes binary64 using its shortest round-trip decimal. Do not convert an
// int64 through double, or apply a floating-point multipleOf tolerance.
Decimal decimal(QJsonValue value)
{
    auto raw = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    raw = raw.mid(1, raw.size() - 2);
    Decimal result;
    if (raw.startsWith('-')) {
        result.negative = true;
        raw.remove(0, 1);
    }
    auto exponent = raw.indexOf('e');
    if (exponent < 0)
        exponent = raw.indexOf('E');
    if (exponent >= 0) {
        result.exponent = raw.mid(exponent + 1).toInt();
        raw.truncate(exponent);
    }
    const auto dot = raw.indexOf('.');
    if (dot >= 0) {
        result.exponent -= int(raw.size() - dot - 1);
        raw.remove(dot, 1);
    }
    while (raw.size() > 1 && raw.startsWith('0'))
        raw.remove(0, 1);
    while (raw.size() > 1 && raw.endsWith('0')) {
        raw.chop(1);
        ++result.exponent;
    }
    result.digits = raw;
    if (raw == "0") {
        result.negative = false;
        result.exponent = 0;
    }
    return result;
}
static int magnitude(const Decimal &a, const Decimal &b)
{
    if (a.digits == "0" || b.digits == "0")
        return a.digits == b.digits ? 0 : (a.digits == "0" ? -1 : 1);
    const int left = int(a.digits.size()) + a.exponent;
    const int right = int(b.digits.size()) + b.exponent;
    if (left != right)
        return left < right ? -1 : 1;
    const auto size = std::max(a.digits.size(), b.digits.size());
    for (qsizetype i = 0; i < size; ++i) {
        const char x = i < a.digits.size() ? a.digits[i] : '0';
        const char y = i < b.digits.size() ? b.digits[i] : '0';
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}
int compare(const Decimal &a, const Decimal &b)
{
    if (a.negative != b.negative)
        return a.negative ? -1 : 1;
    return magnitude(a, b) * (a.negative ? -1 : 1);
}
bool multiple(Decimal a, Decimal b, const std::function<void(quint64)> &charge)
{
    if (a.digits == "0")
        return true;
    if (b.digits == "0")
        return false;
    // Binary64 needs at most about 650 aligned decimal digits. Copies,
    // comparisons, shifts and long-division subtraction are all charged.
    const int shift = a.exponent - b.exponent;
    charge(quint64(a.digits.size() + b.digits.size() + std::abs(shift)));
    if (shift >= 0)
        a.digits += QByteArray(shift, '0');
    else
        b.digits += QByteArray(-shift, '0');
    QByteArray remainder = "0";
    for (char digit : a.digits) {
        charge(quint64(remainder.size()) + 1);
        if (remainder == "0")
            remainder.clear();
        remainder += digit;
        auto greaterEqual = [&] {
            charge(quint64(std::min(remainder.size(), b.digits.size())) + 1);
            return remainder.size() != b.digits.size() ? remainder.size() > b.digits.size()
                                                       : remainder >= b.digits;
        };
        while (greaterEqual()) {
            int borrow = 0;
            for (qsizetype k = 0; k < remainder.size(); ++k) {
                charge(1);
                const qsizetype j = remainder.size() - 1 - k;
                const qsizetype l = b.digits.size() - 1 - k;
                const int number = remainder[j] - '0' - borrow - (l >= 0 ? b.digits[l] - '0' : 0);
                borrow = number < 0;
                remainder[j] = char('0' + (number < 0 ? number + 10 : number));
            }
            while (remainder.size() > 1 && remainder.startsWith('0')) {
                charge(quint64(remainder.size()));
                remainder.remove(0, 1);
            }
        }
    }
    return remainder == "0";
}
} // namespace a2ui::schema
