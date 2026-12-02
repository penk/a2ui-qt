// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "chartgeometry.h"
#include <QDateTime>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace a2ui::quick::data {
namespace {
struct Range {
    long double low = 0, high = 1;
    double at(long double value) const {
        const auto span = high - low;
        if (std::isfinite(span) && span > 0) return double((value - low) / span);
        const auto scale = std::max(std::abs(low), std::abs(high));
        return double((value / scale - low / scale) / (high / scale - low / scale));
    }
};
Range range(long double low, long double high)
{
    if (low == high) {
        const long double padding = low == 0 ? 1 : std::max(std::abs(low) / 10, static_cast<long double>(std::numeric_limits<double>::denorm_min()));
        low -= padding;
        high += padding;
    }
    const auto bound = static_cast<long double>(std::numeric_limits<double>::max());
    return {std::max(-bound, low), std::min(bound, high)};
}
QVariantMap failure(const QString &message)
{
    return {{QStringLiteral("error"), message}, {QStringLiteral("points"), QVariantList{}},
            {QStringLiteral("segments"), QVariantList{}}, {QStringLiteral("ticks"), QVariantList{}},
            {QStringLiteral("xTicks"), QVariantList{}}, {QStringLiteral("names"), QStringList{}}};
}
bool number(const QVariant &v, double &out)
{
    if (v.metaType().id() == QMetaType::Bool || v.metaType().id() == QMetaType::QString || !v.isValid() || v.isNull())
        return false;
    bool ok = false;
    out = v.toDouble(&ok);
    return ok && std::isfinite(out);
}
QVariantList ticks(const Range &r)
{
    QVariantList result;
    const long double raw = r.high / 4 - r.low / 4;
    if (raw <= 0) return {QVariantMap{{QStringLiteral("value"), double(r.low)}, {QStringLiteral("at"), 0.}},
                          QVariantMap{{QStringLiteral("value"), double(r.high)}, {QStringLiteral("at"), 1.}}};
    const long double power = std::pow(10.L, std::floor(std::log10(raw)));
    if (power == 0) return {QVariantMap{{QStringLiteral("value"), double(r.low)}, {QStringLiteral("at"), 0.}},
                            QVariantMap{{QStringLiteral("value"), double(r.high)}, {QStringLiteral("at"), 1.}}};
    const long double fraction = raw / power;
    const long double step = (fraction <= 1 ? 1 : fraction <= 2 ? 2 : fraction <= 5 ? 5 : 10) * power;
    for (long double v = std::ceil(r.low / step) * step; v <= r.high && result.size() < 8; v += step)
        result << QVariantMap{{QStringLiteral("value"), double(v)}, {QStringLiteral("at"), r.at(v)}};
    if (result.size() < 2) {
        result = {QVariantMap{{QStringLiteral("value"), double(r.low)}, {QStringLiteral("at"), 0.}},
                  QVariantMap{{QStringLiteral("value"), double(r.high)}, {QStringLiteral("at"), 1.}}};
    }
    return result;
}
QVariantList dateTicks(const Range &r)
{
    QVariantList result;
    const auto append = [&](long double value) {
        result << QVariantMap{{QStringLiteral("value"), double(value)}, {QStringLiteral("at"), r.at(value)}};
    };
    const long double span = r.high - r.low;
    if (span <= 28.L * 86400000) {
        static constexpr qint64 intervals[]{1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000,
            10000, 15000, 30000, 60000, 120000, 300000, 600000, 900000, 1800000, 3600000,
            7200000, 10800000, 21600000, 43200000, 86400000, 172800000, 604800000};
        qint64 step = intervals[0];
        for (const auto candidate : intervals) {
            step = candidate;
            if (candidate >= span / 4) break;
        }
        for (long double value = std::ceil(r.low / step) * step; value <= r.high && result.size() < 8; value += step)
            append(value);
    } else {
        if (r.low <= static_cast<long double>(std::numeric_limits<qint64>::min())
            || r.high >= static_cast<long double>(std::numeric_limits<qint64>::max())) return ticks(r);
        const auto first = QDateTime::fromMSecsSinceEpoch(qint64(r.low)).toUTC().date();
        if (!first.isValid() || first.year() < 1 || first.year() > 9999) return ticks(r);
        static constexpr int intervals[]{1, 2, 3, 6, 12, 24, 36, 60, 120, 240, 600, 1200, 2400,
            6000, 12000, 24000, 60000, 120000};
        int step = intervals[0];
        for (const auto candidate : intervals) {
            step = candidate;
            if (candidate >= span / (30.L * 86400000 * 4)) break;
        }
        const int index = first.year() * 12 + first.month() - 1;
        const int aligned = ((index + step - 1) / step) * step;
        QDate date(aligned / 12, aligned % 12 + 1, 1);
        const auto milliseconds = [](QDate value) { return QDate(1970, 1, 1).daysTo(value) * qint64(86400000); };
        if (milliseconds(date) < r.low) date = date.addMonths(step);
        for (; date.isValid() && milliseconds(date) <= r.high && result.size() < 8; date = date.addMonths(step))
            append(milliseconds(date));
    }
    if (result.size() < 2) {
        result.clear();
        append(r.low);
        append(r.high);
    }
    return result;
}
}
QVariantMap ChartGeometry::build(const QVariant &inputValue, const QString &axis, bool bars, bool stacked) const
{
    if (inputValue.metaType().id() != QMetaType::QVariantList) return failure(tr("Series must be an array."));
    const auto input = inputValue.toList();
    if (input.size() > 8) return failure(tr("At most 8 series are supported."));
    struct Point { double x, y; QVariant label; int series, slot; bool missing; long double base = 0, end = 0; };
    QList<Point> points;
    QStringList names;
    QList<QVariant> categories;
    QHash<QString, int> categorySlots;
    QSet<QString> seenNames;
    int count = 0;
    for (qsizetype s = 0; s < input.size(); ++s) {
        const auto data = input[s].toMap();
        const auto name = data.value(QStringLiteral("name")).toString();
        if (seenNames.contains(name)) return failure(tr("Series names must be unique."));
        seenNames.insert(name);
        names << name;
        const auto values = data.value(QStringLiteral("points")).toList();
        if (values.size() > 4096 - count) return failure(tr("At most 4096 points are supported."));
        count += int(values.size());
        QSet<double> seen;
        for (const auto &value : values) {
            const auto p = value.toMap();
            const auto label = p.value(QStringLiteral("x"));
            double x = 0, y = 0;
            if (axis == QLatin1String("category")) {
                if (label.metaType().id() != QMetaType::QString) return failure(tr("Category labels must be text."));
                const auto category = label.toString();
                auto slotIt = categorySlots.constFind(category);
                int slot;
                if (slotIt == categorySlots.cend()) {
                    slot = int(categories.size());
                    categorySlots.insert(category, slot);
                    categories << label;
                } else slot = slotIt.value();
                x = slot;
            } else if (axis == QLatin1String("date")) {
                auto date = QDateTime::fromString(label.toString(), Qt::ISODateWithMs);
                if (!date.isValid()) date = QDateTime::fromString(label.toString(), Qt::ISODate);
                if (!date.isValid()) return failure(tr("Dates must use ISO 8601."));
                x = double(date.toMSecsSinceEpoch());
            } else if (!number(label, x)) {
                return failure(tr("Axis values must be finite numbers."));
            }
            if (seen.contains(x)) return failure(tr("Axis values must be unique within a series."));
            seen.insert(x);
            const auto ordinate = p.value(QStringLiteral("y"));
            const bool missing = !ordinate.isValid() || ordinate.isNull();
            if (!missing && !number(ordinate, y)) return failure(tr("Values must be finite numbers or null."));
            points << Point{x, y, label, int(s), 0, missing, 0, y};
        }
    }
    QSet<double> uniqueXs;
    uniqueXs.reserve(points.size());
    for (const auto &p : points) uniqueXs.insert(p.x);
    auto xs = uniqueXs.values();
    std::sort(xs.begin(), xs.end());
    QHash<double, int> xSlots;
    xSlots.reserve(xs.size());
    for (int i = 0; i < xs.size(); ++i) xSlots.insert(xs[i], i);
    if (xs.isEmpty()) return failure(tr("No data."));
    long double low = bars ? 0 : std::numeric_limits<long double>::infinity();
    long double high = bars ? 0 : -std::numeric_limits<long double>::infinity();
    QHash<double, long double> positive, negative;
    for (auto &p : points) {
        p.slot = xSlots.value(p.x);
        if (p.missing) continue;
        if (bars && stacked) {
            auto &sum = p.y < 0 ? negative[p.x] : positive[p.x];
            p.base = sum;
            sum += p.y;
            p.end = sum;
        }
        low = std::min(low, p.end);
        high = std::max(high, p.end);
    }
    if (!std::isfinite(low) || !std::isfinite(high)) return failure(tr("No data."));
    const auto bound = static_cast<long double>(std::numeric_limits<double>::max());
    if (low < -bound || high > bound) return failure(tr("Stacked values exceed the numeric range."));
    const auto yr = range(low, high);
    const auto xr = axis == QLatin1String("date") && xs.size() == 1
        ? range(xs.first() - 43200000., xs.first() + 43200000.) : range(xs.first(), xs.last());
    QVariantList output, segments, xt;
    QHash<int, QVariantMap> previous;
    for (const auto &p : points) {
        if (p.missing) { previous.remove(p.series); continue; }
        const double nx = bars ? (p.slot + 0.5) / xs.size() : xr.at(p.x);
        QVariantMap item{{QStringLiteral("nx"), nx}, {QStringLiteral("ny"), 1 - yr.at(p.end)},
                         {QStringLiteral("base"), 1 - yr.at(p.base)}, {QStringLiteral("value"), p.y},
                         {QStringLiteral("x"), p.x}, {QStringLiteral("label"), p.label},
                         {QStringLiteral("series"), p.series}, {QStringLiteral("slot"), p.slot}};
        if (previous.contains(p.series)) {
            const auto last = previous[p.series];
            segments << QVariantMap{{QStringLiteral("x1"), last.value(QStringLiteral("nx"))},
                                    {QStringLiteral("y1"), last.value(QStringLiteral("ny"))},
                                    {QStringLiteral("x2"), nx}, {QStringLiteral("y2"), item.value(QStringLiteral("ny"))},
                                    {QStringLiteral("series"), p.series}};
        }
        previous[p.series] = item;
        output << item;
    }
    const auto xValues = axis == QLatin1String("category") || bars ? QVariantList{}
        : axis == QLatin1String("date") ? dateTicks(xr) : ticks(xr);
    if (axis == QLatin1String("category") || bars) {
        const int stride = qMax(1, int(std::ceil(xs.size() / 6.)));
        for (int i = 0; i < xs.size(); i += stride)
            xt << QVariantMap{{QStringLiteral("at"), bars ? (i + 0.5) / xs.size() : xr.at(xs[i])},
                              {QStringLiteral("value"), xs[i]},
                              {QStringLiteral("label"), axis == QLatin1String("category") ? categories[int(xs[i])] : QVariant(xs[i])}};
    } else xt = xValues;
    return {{QStringLiteral("error"), QString{}}, {QStringLiteral("points"), output},
            {QStringLiteral("segments"), segments}, {QStringLiteral("ticks"), ticks(yr)},
            {QStringLiteral("xTicks"), xt}, {QStringLiteral("names"), names},
            {QStringLiteral("slots"), xs.size()}, {QStringLiteral("minimum"), double(yr.low)},
            {QStringLiteral("maximum"), double(yr.high)},
            {QStringLiteral("xMinimum"), double(xr.low)}, {QStringLiteral("xMaximum"), double(xr.high)}};
}
QVariantMap ChartGeometry::pie(const QVariant &inputValue) const
{
    if (inputValue.metaType().id() != QMetaType::QVariantList) return failure(tr("Slices must be an array."));
    const auto values = inputValue.toList();
    if (values.size() > 256) return failure(tr("At most 256 slices are supported."));
    long double total = 0;
    double largest = 0;
    QSet<QString> names;
    QVariantList output;
    for (const auto &v : values) {
        const auto item = v.toMap();
        double value = 0;
        const auto label = item.value(QStringLiteral("label")).toString();
        if (!number(item.value(QStringLiteral("value")), value) || value < 0)
            return failure(tr("Slices must have finite nonnegative values."));
        if (names.contains(label)) return failure(tr("Slice labels must be unique."));
        names.insert(label);
        largest = qMax(largest, value);
    }
    if (largest == 0) return failure(tr("No data."));
    for (const auto &v : values) total += v.toMap().value(QStringLiteral("value")).toDouble() / largest;
    long double start = -90;
    QStringList labels;
    for (const auto &v : values) {
        auto item = v.toMap();
        const long double sweep = item.value(QStringLiteral("value")).toDouble() / largest / total * 360;
        item.insert(QStringLiteral("start"), double(start));
        item.insert(QStringLiteral("sweep"), double(sweep));
        item.insert(QStringLiteral("series"), output.size());
        item.insert(QStringLiteral("label"), item.value(QStringLiteral("label")).toString());
        start += sweep;
        labels << item.value(QStringLiteral("label")).toString();
        output << item;
    }
    return {{QStringLiteral("error"), QString{}}, {QStringLiteral("points"), output},
            {QStringLiteral("names"), labels}};
}
QColor ChartGeometry::color(int index, const QColor &background) const
{
    const auto luminance = [](const QColor &c) {
        const auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return .2126 * linear(c.redF()) + .7152 * linear(c.greenF()) + .0722 * linear(c.blueF());
    };
    const double base = luminance(background);
    const bool dark = base < 0.18;
    double lightness = dark ? .70 : .30;
    QColor result;
    for (int attempt = 0; attempt < 30; ++attempt) {
        result = QColor::fromHslF(std::fmod(0.58 + qMax(0, index) * 0.381966, 1.), .72, lightness);
        const auto light = luminance(result);
        if ((qMax(light, base) + .05) / (qMin(light, base) + .05) >= 4.5) break;
        lightness = qBound(0., lightness + (dark ? .01 : -.01), 1.);
    }
    return result;
}
}
