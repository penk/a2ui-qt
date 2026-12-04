// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <quick/catalog/data/chartgeometry.h>
#include <quick/catalog/data/tablemodel.h>
#include <QtTest>
#include <QAbstractItemModelTester>
#include <QItemSelectionModel>
#include <QElapsedTimer>
#include <algorithm>
#include <cmath>
#include <limits>
#include <time.h>

using namespace a2ui::quick::data;

static QVariantMap point(QVariant x, QVariant y)
{
    return {{QStringLiteral("x"), x}, {QStringLiteral("y"), y}};
}
static QVariantList series(QVariantList points)
{
    return {QVariantMap{{QStringLiteral("name"), QStringLiteral("Load")},
                       {QStringLiteral("points"), points}}};
}
class DataTest : public QObject
{
    Q_OBJECT
private slots:
    void pieAngles()
    {
        ChartGeometry geometry;
        QVariantList values;
        for (const int value : {12, 28, 36, 24})
            values << QVariantMap{{QStringLiteral("label"), QString::number(value)}, {QStringLiteral("value"), value}};
        const auto result = geometry.pie(values);
        QVERIFY(result.value(QStringLiteral("error")).toString().isEmpty());
        const auto slices = result.value(QStringLiteral("points")).toList();
        QCOMPARE(slices.size(), 4);
        double end = -90;
        for (int i = 0; i < slices.size(); ++i) {
            const auto slice = slices[i].toMap();
            QCOMPARE(slice.value(QStringLiteral("series")).toInt(), i);
            QCOMPARE(slice.value(QStringLiteral("start")).toDouble(), end);
            const auto sweep = slice.value(QStringLiteral("sweep")).toDouble();
            QVERIFY(qAbs(sweep - values[i].toMap().value(QStringLiteral("value")).toDouble() * 3.6) < 1e-10);
            end += sweep;
        }
        QVERIFY(qAbs(end - 270) < 1e-10);
    }
    void chartBuildScaling()
    {
        ChartGeometry geometry;
        const auto input = [](int count) {
            QVariantList points;
            for (int i = 0; i < count; ++i) points << point(QString::number(i), i);
            return series(points);
        };
        const QVariantList inputs[]{input(512), input(4096)};
#if defined(CLOCK_THREAD_CPUTIME_ID)
        const auto cpuNsecs = []() -> qint64 {
            timespec value{};
            if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &value) != 0) return -1;
            return qint64(value.tv_sec) * 1000000000 + value.tv_nsec;
        };
        constexpr int builds = 8;
        qint64 elapsed[2]{};
        for (int round = 0; round < builds; ++round) {
            for (int sample = 0; sample < 2; ++sample) {
                const int index = (round + sample) % 2;
                const auto start = cpuNsecs();
                const auto result = geometry.build(inputs[index], QStringLiteral("category"), false, false);
                const auto finish = cpuNsecs();
                QVERIFY2(start >= 0 && finish > start, "Could not read the thread CPU clock");
                QVERIFY(result.value(QStringLiteral("error")).toString().isEmpty());
                elapsed[index] += finish - start;
            }
        }
        const auto small = double(elapsed[0]) / builds, large = double(elapsed[1]) / builds;
        const char *clock = "thread CPU";
#else
        const auto measure = [&](const QVariantList &values) {
            double fastest = std::numeric_limits<double>::infinity();
            QElapsedTimer round;
            round.start();
            do {
                QElapsedTimer timer;
                timer.start();
                const auto result = geometry.build(values, QStringLiteral("category"), false, false);
                const auto elapsed = double(timer.nsecsElapsed());
                if (!result.value(QStringLiteral("error")).toString().isEmpty()) return -1.;
                fastest = std::min(fastest, elapsed);
            } while (round.elapsed() < 25);
            return fastest;
        };
        double best[]{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
        // Alternate the order and keep the fastest complete build of each size.
        for (int round = 0; round < 8; ++round) {
            for (int sample = 0; sample < 2; ++sample) {
                const int index = (round + sample) % 2;
                const double elapsed = measure(inputs[index]);
                QVERIFY(elapsed > 0);
                best[index] = std::min(best[index], elapsed);
            }
        }
        const auto small = best[0], large = best[1];
        const char *clock = "wall";
#endif
        QVERIFY(small > 0 && large > 0);
        qInfo() << "chart geometry 512/4096 ns" << small << large << "growth" << large / small << "clock" << clock;
        QVERIFY2(large < small * 20, "Eight times the points exceeded twenty times the build time");
    }
    void chartSlots()
    {
        ChartGeometry geometry;
        for (const bool category : {false, true}) {
            QVariantList forward, backward;
            for (int i = 0; i < 2048; ++i) {
                forward << point(category ? QVariant(QString::number(i)) : QVariant(i), i);
                backward << point(category ? QVariant(QString::number(2047 - i)) : QVariant(2047 - i), -i);
            }
            const auto result = geometry.build(QVariantList{
                QVariantMap{{QStringLiteral("name"), QStringLiteral("First")}, {QStringLiteral("points"), forward}},
                QVariantMap{{QStringLiteral("name"), QStringLiteral("Second")}, {QStringLiteral("points"), backward}}},
                category ? QStringLiteral("category") : QStringLiteral("number"), true, false);
            QVERIFY(result.value(QStringLiteral("error")).toString().isEmpty());
            QCOMPARE(result.value(QStringLiteral("slots")).toInt(), 2048);
            const auto points = result.value(QStringLiteral("points")).toList();
            QCOMPARE(points.size(), 4096);
            for (int i = 0; i < 2048; ++i) {
                QCOMPARE(points[i].toMap().value(QStringLiteral("slot")).toInt(), i);
                QCOMPARE(points[i + 2048].toMap().value(QStringLiteral("slot")).toInt(), 2047 - i);
            }
        }
    }
    void tableBatchedChanges()
    {
        TableModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setColumns({QVariantMap{{QStringLiteral("key"), QStringLiteral("date")}, {QStringLiteral("type"), QStringLiteral("date")}}});
        QVariantList rows;
        for (int i = 0; i < 100; ++i)
            rows << QVariantMap{{QStringLiteral("id"), i}, {QStringLiteral("date"), QDate(2026, 1, 1).addDays(i).toString(Qt::ISODate)}};
        model.setRows(rows);
        QItemSelectionModel selection(&model);
        selection.select(model.index(50, 0), QItemSelectionModel::Select);
        const QPersistentModelIndex retained(model.index(50, 0)), removed(model.index(51, 0));
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        QSignalSpy moves(&model, &QAbstractItemModel::rowsMoved);
        QSignalSpy layouts(&model, &QAbstractItemModel::layoutChanged);
        model.sort(0, Qt::DescendingOrder);
        QCOMPARE(model.keyAt(0).toInt(), 99);
        QCOMPARE(model.keyAt(retained.row()).toInt(), 50);
        QCOMPARE(selection.selectedIndexes().value(0), retained);
        QCOMPARE(moves.size(), 0);
        QCOMPARE(layouts.size(), 1);
        QSignalSpy removals(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy insertions(&model, &QAbstractItemModel::rowsInserted);
        QVariantList changed;
        for (int i = 99; i >= 0; --i) {
            if (i % 2 == 0) changed << rows[i];
            else changed << QVariantMap{{QStringLiteral("id"), i + 100}, {QStringLiteral("date"), QDate(2027, 1, 1).addDays(i).toString(Qt::ISODate)}};
        }
        model.setRows(changed);
        QCOMPARE(model.rowCount(), 100);
        QCOMPARE(reset.size(), 0);
        QCOMPARE(moves.size(), 0);
        QCOMPARE(removals.size(), 1);
        QCOMPARE(insertions.size(), 1);
        QCOMPARE(removals[0][2].toInt() - removals[0][1].toInt() + 1, 50);
        QCOMPARE(insertions[0][2].toInt() - insertions[0][1].toInt() + 1, 50);
        QVERIFY(!removed.isValid());
        QVERIFY(retained.isValid());
        QCOMPARE(model.keyAt(retained.row()).toInt(), 50);
        QCOMPARE(selection.selectedIndexes().value(0), retained);
        QCOMPARE(model.indexOf(50), retained.row());
    }
    void scales()
    {
        ChartGeometry geometry;
        for (const double value : {0., 5., -5., 1e-300, 1e300, std::numeric_limits<double>::denorm_min()}) {
            const auto result = geometry.build(series({point(0, value)}), QStringLiteral("number"), false, false);
            QVERIFY2(result.value(QStringLiteral("error")).toString().isEmpty(), qPrintable(result.value(QStringLiteral("error")).toString()));
            const auto ticks = result.value(QStringLiteral("ticks")).toList();
            QVERIFY(ticks.size() >= 2);
            double previous = -std::numeric_limits<double>::infinity();
            for (const auto &tick : ticks) {
                const auto t = tick.toMap();
                const double v = t.value(QStringLiteral("value")).toDouble();
                QVERIFY(std::isfinite(v));
                QVERIFY(v > previous);
                previous = v;
                QVERIFY(std::isfinite(t.value(QStringLiteral("at")).toDouble()));
            }
        }
        const auto extremes = geometry.build(series({point(0, -1e308), point(1, 1e308)}), QStringLiteral("number"), false, false);
        QVERIFY(extremes.value(QStringLiteral("error")).toString().isEmpty());
        const auto points = extremes.value(QStringLiteral("points")).toList();
        QCOMPARE(points.size(), 2);
        QCOMPARE(points[0].toMap().value(QStringLiteral("ny")).toDouble(), 1.);
        QCOMPARE(points[1].toMap().value(QStringLiteral("ny")).toDouble(), 0.);
    }
    void invalidData()
    {
        ChartGeometry g;
        QVERIFY(!g.build(series({point(0, 1), point(0, 2)}), QStringLiteral("number"), false, false).value(QStringLiteral("error")).toString().isEmpty());
        QVERIFY(!g.build(series({point(0, std::numeric_limits<double>::infinity())}), QStringLiteral("number"), false, false).value(QStringLiteral("error")).toString().isEmpty());
        QVariantList points;
        for (int i = 0; i < 4097; ++i) points << point(i, i);
        QVERIFY(!g.build(series(points), QStringLiteral("number"), false, false).value(QStringLiteral("error")).toString().isEmpty());
        const auto missing = g.build(series({point(0, 1), point(1, QVariant{}), point(2, 2)}), QStringLiteral("number"), false, false);
        QCOMPARE(missing.value(QStringLiteral("segments")).toList().size(), 0);
        QCOMPARE(missing.value(QStringLiteral("points")).toList().size(), 2);
    }
    void seriesAndPie()
    {
        ChartGeometry g;
        const auto first = QVariantMap{{QStringLiteral("name"), QStringLiteral("Income")},
            {QStringLiteral("points"), QVariantList{point(QStringLiteral("A"), 4), point(QStringLiteral("B"), -3)}}};
        const auto second = QVariantMap{{QStringLiteral("name"), QStringLiteral("Other")},
            {QStringLiteral("points"), QVariantList{point(QStringLiteral("A"), 6), point(QStringLiteral("B"), -2)}}};
        const auto result = g.build(QVariantList{first, second}, QStringLiteral("category"), true, true);
        QVERIFY(result.value(QStringLiteral("error")).toString().isEmpty());
        QCOMPARE(result.value(QStringLiteral("minimum")).toDouble(), -5.);
        QCOMPARE(result.value(QStringLiteral("maximum")).toDouble(), 10.);
        QCOMPARE(result.value(QStringLiteral("points")).toList().size(), 4);
        const auto date = g.build(series({point(QStringLiteral("2026-11-28T12:00:00Z"), 3), point(QStringLiteral("2026-11-29T12:00:00Z"), 4)}), QStringLiteral("date"), false, false);
        QVERIFY(date.value(QStringLiteral("error")).toString().isEmpty());
        for (const auto &bounds : {qMakePair("2026-01-01T00:00:00Z", "2026-01-04T00:00:00Z"),
                                   qMakePair("2026-01-15T00:00:00Z", "2026-11-15T00:00:00Z")}) {
            const auto calendar = g.build(series({point(QString::fromLatin1(bounds.first), 1), point(QString::fromLatin1(bounds.second), 2)}),
                QStringLiteral("date"), false, false);
            const auto values = calendar.value(QStringLiteral("xTicks")).toList();
            QVERIFY(values.size() >= 2);
            for (const auto &value : values) {
                const auto instant = QDateTime::fromMSecsSinceEpoch(value.toMap().value(QStringLiteral("value")).toLongLong()).toUTC();
                QCOMPARE(instant.time(), QTime(0, 0));
                if (QString::fromLatin1(bounds.first).contains(QStringLiteral("15"))) QCOMPARE(instant.date().day(), 1);
            }
        }
        QVERIFY(!g.build(QStringLiteral("bad"), QStringLiteral("number"), false, false).value(QStringLiteral("error")).toString().isEmpty());
        const auto pie = g.pie(QVariantList{QVariantMap{{QStringLiteral("label"), QStringLiteral("A")}, {QStringLiteral("value"), 1e308}},
            QVariantMap{{QStringLiteral("label"), QStringLiteral("B")}, {QStringLiteral("value"), 1e308}}});
        QVERIFY(pie.value(QStringLiteral("error")).toString().isEmpty());
        QCOMPARE(pie.value(QStringLiteral("points")).toList()[0].toMap().value(QStringLiteral("sweep")).toDouble(), 180.);
        QVERIFY(!g.pie(QVariantList{QVariantMap{{QStringLiteral("value"), -1}}}).value(QStringLiteral("error")).toString().isEmpty());
        QVariantList tooMany;
        for (int i = 0; i < 9; ++i) {
            auto item = first;
            item[QStringLiteral("name")] = QString::number(i);
            tooMany << item;
        }
        QVERIFY(!g.build(tooMany, QStringLiteral("category"), false, false).value(QStringLiteral("error")).toString().isEmpty());
        QVariantList slices;
        for (int i = 0; i < 257; ++i)
            slices << QVariantMap{{QStringLiteral("label"), QString::number(i)}, {QStringLiteral("value"), 1}};
        QVERIFY(g.pie(slices).value(QStringLiteral("error")).toString().contains(QStringLiteral("256")));
    }
    void tableSortingAndIdentity()
    {
        TableModel model;
        model.setColumns({QVariantMap{{QStringLiteral("key"), QStringLiteral("n")}, {QStringLiteral("type"), QStringLiteral("number")}}});
        model.setRowKey(QStringLiteral("id"));
        model.setRows({QVariantMap{{QStringLiteral("id"), QStringLiteral("a")}, {QStringLiteral("n"), 10}},
                       QVariantMap{{QStringLiteral("id"), QStringLiteral("b")}, {QStringLiteral("n"), 2}}});
        QCOMPARE(model.rowCount(), 2);
        model.sort(0, Qt::AscendingOrder);
        QCOMPARE(model.keyAt(0).toString(), QStringLiteral("b"));
        const QPersistentModelIndex persistent(model.index(1, 0));
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        model.setRows({QVariantMap{{QStringLiteral("id"), QStringLiteral("c")}, {QStringLiteral("n"), 3}},
                       QVariantMap{{QStringLiteral("id"), QStringLiteral("a")}, {QStringLiteral("n"), 11}},
                       QVariantMap{{QStringLiteral("id"), QStringLiteral("b")}, {QStringLiteral("n"), 2}}});
        QCOMPARE(reset.size(), 0);
        QVERIFY(persistent.isValid());
        QCOMPARE(model.keyAt(persistent.row()).toString(), QStringLiteral("a"));
        QCOMPARE(model.indexOf(QStringLiteral("b")), 0);
        model.setFilter(QStringLiteral("11"));
        QCOMPARE(model.rowCount(), 1);
        QCOMPARE(model.keyAt(0).toString(), QStringLiteral("a"));
        model.setRows({QVariantMap{{QStringLiteral("id"), QStringLiteral("a")}}, QVariantMap{{QStringLiteral("id"), QStringLiteral("a")}}});
        QVERIFY(!model.error().isEmpty());
        QCOMPARE(model.rowCount(), 0);
        model.setFilter({});
        model.setRows({QVariantMap{{QStringLiteral("id"), QStringLiteral("a")}, {QStringLiteral("n"), 1}}});
        QVariantList columns;
        for (int i = 0; i < 65; ++i) columns << QVariantMap{{QStringLiteral("key"), QString::number(i)}};
        model.setColumns(columns);
        QVERIFY(model.error().contains(QStringLiteral("64")));
        QCOMPARE(model.rowCount(), 0);
        model.setColumns({QVariantMap{{QStringLiteral("key"), QStringLiteral("n")}}});
        QVariantList rows;
        rows.reserve(100001);
        for (int i = 0; i < 100001; ++i) rows << QVariantMap{{QStringLiteral("id"), i}, {QStringLiteral("n"), i}};
        model.setRows(rows);
        QVERIFY(model.error().contains(QStringLiteral("100000")));
        QCOMPARE(model.rowCount(), 0);
    }
};
QTEST_MAIN(DataTest)
#include "tst_data.moc"
