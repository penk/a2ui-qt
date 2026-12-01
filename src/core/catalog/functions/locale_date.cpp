// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "value_functions.h"
#include <core/common/errors.h>
#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>
#include <QTimeZone>
#include <cmath>

namespace a2ui {
static QDateTime timestamp(QJsonValue value)
{
    bool numeric = value.isDouble();
    double n = value.isString() ? value.toString().toDouble(&numeric) : value.toDouble();
    if (numeric) {
        if (!std::isfinite(n)) return {};
        if (std::abs(n) <= 1e10) n *= 1000;
        if (std::abs(n) > 8.64e15) return {};
        return QDateTime::fromMSecsSinceEpoch(qint64(n), QTimeZone::UTC);
    }
    static const QRegularExpression iso(QStringLiteral(
        "\\A([+-]?[0-9]{4,6})-([0-9]{2})-([0-9]{2})"
        "(?:[Tt ]([0-9]{2}):([0-9]{2})(?::([0-9]{2})(?:[.,]([0-9]+))?)?"
        "(?:[Zz]|([+-])([0-9]{2})(?::?([0-9]{2}))?)?)?\\z"));
    const auto m = iso.match(value.toString());
    if (!m.hasMatch()) return {};
    const QDate date(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt());
    const QTime time(m.captured(4).toInt(), m.captured(5).toInt(), m.captured(6).toInt(),
                     m.captured(7).left(3).leftJustified(3, QLatin1Char('0')).toInt());
    if (!date.isValid() || !time.isValid()) return {};
    const int hours = m.captured(9).toInt(), minutes = m.captured(10).toInt();
    if (hours >= 24 || minutes >= 60) return {};
    int offset = (hours * 60 + minutes) * 60;
    if (m.captured(8) == QLatin1String("-")) offset = -offset;
    return QDateTime(date, time, QTimeZone::fromSecondsAheadOfUtc(offset));
}
static QString pad(int n, qsizetype count) { return QString::number(n).rightJustified(count, QLatin1Char('0')); }
QJsonValue formatDate(const QJsonObject &args, QStringView localeName)
{
    const auto dt = timestamp(args.value(QStringLiteral("value")));
    if (!dt.isValid()) return QString();
    const QString pattern = args.value(QStringLiteral("format")).toString();
    if (pattern == QLatin1String("ISO")) return dt.toUTC().toString(Qt::ISODateWithMs);
    if (pattern.size() > 10000) throw A2uiExpressionError(QStringLiteral("Date format length limit exceeded"));
    const QLocale locale(localeName.toString());
    const auto date = dt.date();
    const auto time = dt.time();
    QString result;
    bool quoted = false;
    for (qsizetype i = 0; i < pattern.size();) {
        auto c = pattern[i++];
        if (c == QLatin1Char('\'')) {
            if (i < pattern.size() && pattern[i] == c) { result += c; ++i; }
            else quoted = !quoted;
            continue;
        }
        const bool token = (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
            || (c >= QLatin1Char('A') && c <= QLatin1Char('Z'));
        if (quoted || !token) { result += c; continue; }
        qsizetype count = 1;
        while (i < pattern.size() && pattern[i] == c) { ++i; ++count; }
        switch (c.unicode()) {
        case 'y': result += pad(count == 2 ? date.year() % 100 : date.year(), count); break;
        case 'Y': { int year; date.weekNumber(&year); result += pad(count == 2 ? year % 100 : year, count); break; }
        case 'M': case 'L':
            if (count <= 2) result += pad(date.month(), count);
            else if (count == 3) result += locale.monthName(date.month(), QLocale::ShortFormat);
            else if (count == 4) result += locale.monthName(date.month(), QLocale::LongFormat);
            else result += locale.monthName(date.month(), QLocale::NarrowFormat);
            break;
        case 'd': result += pad(date.day(), count); break;
        case 'E':
            result += locale.dayName(date.dayOfWeek(), count <= 3 ? QLocale::ShortFormat
                                     : count == 4 ? QLocale::LongFormat : QLocale::NarrowFormat); break;
        case 'h': result += pad((time.hour() + 11) % 12 + 1, count); break;
        case 'H': result += pad(time.hour(), count); break;
        case 'K': result += pad(time.hour() % 12, count); break;
        case 'k': result += pad(time.hour() == 0 ? 24 : time.hour(), count); break;
        case 'm': result += pad(time.minute(), count); break;
        case 's': result += pad(time.second(), count); break;
        case 'S': result += pad(time.msec(), 3).left(count).leftJustified(count, QLatin1Char('0')); break;
        case 'a': result += time.hour() < 12 ? locale.amText() : locale.pmText(); break;
        case 'D': result += pad(date.dayOfYear(), count); break;
        case 'w': result += pad(date.weekNumber(), count); break;
        case 'G': result += date.year() > 0 ? QStringLiteral("AD") : QStringLiteral("BC"); break;
        case 'X': case 'x': case 'Z': {
            const int offset = dt.offsetFromUtc();
            if (offset == 0 && c == QLatin1Char('X')) { result += QLatin1Char('Z'); break; }
            result += offset < 0 ? QLatin1Char('-') : QLatin1Char('+');
            result += pad(std::abs(offset) / 3600, 2);
            if (count >= 3 && c != QLatin1Char('Z')) result += QLatin1Char(':');
            if (count != 1 || c == QLatin1Char('Z') || offset % 3600) result += pad(std::abs(offset) % 3600 / 60, 2);
            break;
        }
        default: throw A2uiExpressionError(QStringLiteral("Unsupported TR35 date token: ") + c);
        }
    }
    if (quoted) throw A2uiExpressionError(QStringLiteral("Unclosed TR35 quoted literal"));
    return result;
}
}
