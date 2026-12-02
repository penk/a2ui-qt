// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "schema_internal.h"

namespace a2ui::schema {
static bool digit(QChar c)
{
    return c >= QLatin1Char('0') && c <= QLatin1Char('9');
}
static int number(QStringView text, qsizetype start, qsizetype length)
{
    int value = 0;
    for (qsizetype i = start; i < start + length; ++i) {
        if (!digit(text[i]))
            return -1;
        value = value * 10 + text[i].unicode() - '0';
    }
    return value;
}
static bool fullDate(QStringView text)
{
    if (text.size() != 10 || text[4] != QLatin1Char('-') || text[7] != QLatin1Char('-'))
        return false;
    const int year = number(text, 0, 4);
    const int month = number(text, 5, 2);
    const int day = number(text, 8, 2);
    if (year < 0 || month < 1 || month > 12 || day < 1)
        return false;
    static constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return day <= days[month - 1] + int(month == 2 && leap);
}
static bool fullTime(QStringView text)
{
    if (text.size() < 9 || text[2] != QLatin1Char(':') || text[5] != QLatin1Char(':'))
        return false;
    const int hour = number(text, 0, 2);
    const int minute = number(text, 3, 2);
    const int second = number(text, 6, 2);
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 60)
        return false;
    qsizetype position = 8;
    if (text[position] == QLatin1Char('.')) {
        const auto start = ++position;
        while (position < text.size() && digit(text[position]))
            ++position;
        if (position == start)
            return false;
    }
    int offset = 0;
    const auto zone = text.sliced(position);
    if (zone != QLatin1String("Z") && zone != QLatin1String("z")) {
        if (zone.size() != 6 || (zone[0] != QLatin1Char('+') && zone[0] != QLatin1Char('-'))
            || zone[3] != QLatin1Char(':'))
            return false;
        const int offsetHour = number(zone, 1, 2);
        const int offsetMinute = number(zone, 4, 2);
        if (offsetHour < 0 || offsetHour > 23 || offsetMinute < 0 || offsetMinute > 59)
            return false;
        offset = (offsetHour * 60 + offsetMinute) * (zone[0] == QLatin1Char('-') ? -1 : 1);
    }
    // A leap second is the last second of a UTC day, including with an offset.
    return second < 60 || (hour * 60 + minute - offset + 1440) % 1440 == 1439;
}
static bool uri(QStringView text)
{
    const auto letter = [](QChar c) {
        return (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
            || (c >= QLatin1Char('a') && c <= QLatin1Char('z'));
    };
    if (text.isEmpty() || !letter(text[0]))
        return false;
    qsizetype position = 1;
    while (position < text.size() && text[position] != QLatin1Char(':')) {
        const auto c = text[position++];
        if (!letter(c) && !digit(c) && c != QLatin1Char('+') && c != QLatin1Char('-')
            && c != QLatin1Char('.'))
            return false;
    }
    if (position == text.size())
        return false;
    // Match the catalog URI check: an ASCII scheme and no Unicode whitespace.
    for (++position; position < text.size(); ++position)
        if (text[position].isSpace())
            return false;
    return true;
}
bool assertFormat(QStringView format, QStringView text)
{
    if (format == QLatin1String("date"))
        return fullDate(text);
    if (format == QLatin1String("time"))
        return fullTime(text);
    if (format == QLatin1String("date-time")) {
        return text.size() >= 20 && fullDate(text.first(10))
            && (text[10] == QLatin1Char('T') || text[10] == QLatin1Char('t'))
            && fullTime(text.sliced(11));
    }
    if (format == QLatin1String("uri"))
        return uri(text);
    if (format == QLatin1String("regex")) {
        try {
            compilePattern(text);
            return true;
        } catch (const std::exception &) {
            return false;
        }
    }
    throw A2uiValidationError(QStringLiteral("Unsupported format assertion: ") + format.toString());
}
} // namespace a2ui::schema
