// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "temporalvalue.h"
#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>

namespace a2ui::quick::contract {
namespace {
QString dateFormat(const QLocale &locale)
{
    auto format = locale.dateFormat(QLocale::ShortFormat);
    if (!format.contains(QStringLiteral("yyyy"))) format.replace(QStringLiteral("yy"), QStringLiteral("yyyy"));
    return format;
}
QString timeFormat(const QLocale &locale, bool milliseconds = false)
{
    auto format = locale.timeFormat(QLocale::LongFormat);
    format.remove(QRegularExpression(QStringLiteral("t+")));
    if (milliseconds) format.replace(QStringLiteral("ss"), QStringLiteral("ss.zzz"));
    return format.trimmed();
}
struct Value {
    QDate date;
    QTime time;
    QDateTime instant;
    QString zone;
    bool valid = false;
};
Value parse(const QString &text, bool date, bool time)
{
    Value out;
    static const QRegularExpression datePattern(QStringLiteral("^[0-9]{4}-[0-9]{2}-[0-9]{2}$"));
    static const QRegularExpression timePattern(QStringLiteral("^[0-9]{2}:[0-9]{2}(?::[0-9]{2}(?:\\.[0-9]{1,3})?)?(Z|[+-][0-9]{2}:[0-9]{2})?$"));
    if (!date && !time) return out;
    const auto parts = text.split(QLatin1Char('T'));
    const QString d = date ? parts.value(0) : QString{};
    const QString t = time ? (date ? parts.value(1) : text) : QString{};
    if ((date && !datePattern.match(d).hasMatch()) || (date && parts.size() != (time ? 2 : 1))) return out;
    if (date) { out.date = QDate::fromString(d, Qt::ISODate); if (!out.date.isValid()) return out; }
    if (time) {
        const auto match = timePattern.match(t);
        if (!match.hasMatch()) return out;
        out.zone = match.captured(1);
        if (!out.zone.isEmpty() && out.zone != QLatin1String("Z")) {
            if (out.zone.mid(1,2).toInt() > 23 || out.zone.mid(4,2).toInt() > 59) return out;
        }
        out.instant = QDateTime::fromString((date ? d : QStringLiteral("2000-01-01")) + QLatin1Char('T') + t, Qt::ISODateWithMs);
        if (!out.instant.isValid()) return out;
        const auto requested = QTime::fromString(t.left(t.size() - out.zone.size()), Qt::ISODateWithMs);
        // Qt may normalise a local time in a DST gap; do not silently display
        // or write a different wall time than the agent supplied.
        if (!requested.isValid() || out.instant.time() != requested) return out;
        out.time = requested;
    }
    out.valid = true;
    return out;
}
int compare(const Value &a, const Value &b, bool date, bool time)
{
    if (time && !a.zone.isEmpty() && !b.zone.isEmpty())
        return a.instant < b.instant ? -1 : a.instant > b.instant ? 1 : 0;
    if (date && a.date != b.date) return a.date < b.date ? -1 : 1;
    return time ? (a.time < b.time ? -1 : a.time > b.time ? 1 : 0) : 0;
}
QString errorFor(const Value &value, bool date, bool time, const QString &minimum, const QString &maximum)
{
    const auto min = parse(minimum, date, time), max = parse(maximum, date, time);
    if ((!minimum.isEmpty() && !min.valid) || (!maximum.isEmpty() && !max.valid)
        || (min.valid && max.valid && compare(min, max, date, time) > 0))
        return TemporalValue::tr("Invalid date/time limits");
    if (!value.valid) return TemporalValue::tr("Enter a valid date/time");
    if (min.valid && compare(value, min, date, time) < 0) return TemporalValue::tr("Value is before the minimum");
    if (max.valid && compare(value, max, date, time) > 0) return TemporalValue::tr("Value is after the maximum");
    return {};
}
}
QVariantMap TemporalValue::describe(const QString &text, bool date, bool time, const QString &minimum, const QString &maximum) const
{
    const auto value = parse(text, date, time);
    const QLocale locale;
    QString error;
    if (!date && !time) error = tr("Date and time selection are disabled");
    else if (!text.isEmpty()) error = errorFor(value, date, time, minimum, maximum);
    return {{QStringLiteral("valid"), error.isEmpty()}, {QStringLiteral("message"), error},
        {QStringLiteral("dateText"), value.valid && date ? locale.toString(value.date, dateFormat(locale)) : date ? text : QString{}},
        {QStringLiteral("timeText"), value.valid && time ? locale.toString(value.time, timeFormat(locale, value.time.msec() != 0)) : !date ? text : QString{}},
        {QStringLiteral("year"), value.valid && date ? value.date.year() : QDate::currentDate().year()},
        {QStringLiteral("month"), value.valid && date ? value.date.month() : QDate::currentDate().month()},
        {QStringLiteral("day"), value.valid && date ? value.date.day() : QDate::currentDate().day()},
        {QStringLiteral("hour"), value.valid && time ? value.time.hour() : 0},
        {QStringLiteral("minute"), value.valid && time ? value.time.minute() : 0},
        {QStringLiteral("second"), value.valid && time ? value.time.second() : 0}};
}
QVariantMap TemporalValue::edit(const QString &dateText, const QString &timeText, bool date, bool time,
                              const QString &previous, const QString &minimum, const QString &maximum) const
{
    if ((!date || dateText.isEmpty()) && (!time || timeText.isEmpty()) && (date || time))
        return {{QStringLiteral("valid"), true}, {QStringLiteral("value"), QString{}}};
    const QLocale locale;
    QDate d = locale.toDate(dateText, dateFormat(locale));
    if (!d.isValid()) d = QDate::fromString(dateText, Qt::ISODate);
    QTime t = locale.toTime(timeText, timeFormat(locale));
    if (!t.isValid()) t = locale.toTime(timeText, timeFormat(locale, true));
    if (!t.isValid()) t = locale.toTime(timeText, QLocale::ShortFormat);
    if (!t.isValid()) t = QTime::fromString(timeText, Qt::ISODateWithMs);
    auto old = parse(previous, date, time);
    const QString wire = (date ? d.toString(Qt::ISODate) : QString{}) + (date && time ? QStringLiteral("T") : QString{})
        + (time ? t.toString(t.msec() ? QStringLiteral("HH:mm:ss.zzz") : QStringLiteral("HH:mm:ss")) + old.zone : QString{});
    const auto parsed = parse(wire, date, time);
    const auto error = errorFor(parsed, date, time, minimum, maximum);
    return {{QStringLiteral("valid"), error.isEmpty()}, {QStringLiteral("value"), wire}, {QStringLiteral("message"), error}};
}
QString TemporalValue::timeText(int hour, int minute, int second) const
{
    const QLocale locale;
    return locale.toString(QTime(hour, minute, second), timeFormat(locale));
}
QString TemporalValue::dateText(int year, int month, int day) const
{
    return QLocale().toString(QDate(year, month, day), dateFormat(QLocale()));
}
}
