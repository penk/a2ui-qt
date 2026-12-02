// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "tst_data_ui.h"
#include "../quick/pipeline.h"
#include <quick/registry/a2uidatacatalog.h>
#include <QFile>
#include <QFontMetricsF>
#include <QPalette>
#include <QQmlProperty>
#include <QScopeGuard>
#ifdef A2UI_TEST_GRAPHS
#include <quick/registry/a2uidatagraphs.h>
#endif
using namespace quicktest;

static QList<QQuickItem *> descendants(QQuickItem *root, const QString &name = {})
{
    QList<QQuickItem *> result;
    QList<QQuickItem *> pending{root};
    while (!pending.isEmpty()) {
        auto *item = pending.takeLast();
        if (name.isEmpty() || item->objectName() == name) result << item;
        pending += item->childItems();
    }
    return result;
}

static void mountData(Pipeline &p, const QString &example, const QJsonObject &overrides = {})
{
    p.processor->addCatalog(A2uiDataCatalog::createCatalog(&p.engine));
#ifdef A2UI_TEST_GRAPHS
    registerDataGraphs(&p.engine);
#endif
    p.mount(nullptr);
    QFile file(QStringLiteral(A2UI_SOURCE_DIR "/examples/data/") + example + QStringLiteral(".json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto document = QJsonDocument::fromJson(file.readAll()).object();
    auto messages = document.value(QStringLiteral("messages")).toArray();
    if (!overrides.isEmpty()) {
        auto message = messages[0].toObject();
        auto surface = message.value(QStringLiteral("createSurface")).toObject();
        auto components = surface.value(QStringLiteral("components")).toArray();
        auto component = components[0].toObject();
        for (auto it = overrides.begin(); it != overrides.end(); ++it) component.insert(it.key(), it.value());
        components[0] = component;
        surface.insert(QStringLiteral("components"), components);
        message.insert(QStringLiteral("createSurface"), surface);
        messages[0] = message;
    }
    p.process(messages);
    QVERIFY(p.errors.isEmpty());
}

static QQuickItem *chartIn(Pipeline &p)
{
    for (auto *item : descendants(p.surface))
        if (item->property("kind").isValid() && item->property("geometry").isValid()) return item;
    return nullptr;
}

static QRectF itemRect(QQuickItem *item, QQuickItem *relative)
{
    return item->mapRectToItem(relative, item->boundingRect());
}

void DataUiTest::plotAlignment_data()
{
    QTest::addColumn<bool>("horizontal");
    QTest::addColumn<bool>("stacked");
    QTest::addColumn<QSize>("size");
    for (bool horizontal : {false, true})
        for (bool stacked : {false, true})
            for (const auto &size : {QSize(248, 300), QSize(358, 300), QSize(640, 300), QSize(760, 700)})
                QTest::newRow(qPrintable(QStringLiteral("%1-%2-%3x%4").arg(horizontal).arg(stacked).arg(size.width()).arg(size.height())))
                    << horizontal << stacked << size;
}

void DataUiTest::plotAlignment()
{
    QFETCH(bool, horizontal);
    QFETCH(bool, stacked);
    QFETCH(QSize, size);
    Pipeline p;
    mountData(p, QStringLiteral("fleet"), {{QStringLiteral("horizontal"), horizontal}, {QStringLiteral("stacked"), stacked}});
    auto *chart = chartIn(p);
    QVERIFY(chart);
    p.window.resize(size);
    p.surface->setSize(size);
    QTest::qWait(150);
    auto *renderer = descendants(chart, QStringLiteral("chartRenderer")).value(0);
    QVERIFY(renderer);
    const auto rect = itemRect(renderer, chart);
    auto ticks = descendants(chart, QStringLiteral("chartValueTick"));
    if (ticks.isEmpty()) {
        for (auto *item : descendants(chart)) {
            bool number = false;
            item->property("text").toString().toDouble(&number);
            if (number) ticks << item;
        }
    }
    QVERIFY(!ticks.isEmpty());
    for (auto *tick : ticks) {
        if (!tick->isVisible()) continue;
        const auto at = tick->property("at").isValid() ? tick->property("at").toReal()
            : tick->property("modelData").toMap().value(QStringLiteral("at")).toReal();
        const auto center = itemRect(tick, chart).center();
        if (horizontal) {
            QCOMPARE(tick->property("horizontalAlignment").toInt(), int(Qt::AlignHCenter));
            QVERIFY(qAbs(center.x() - (rect.left() + at * rect.width())) < 1);
        } else {
            QVERIFY(qAbs(center.y() - (rect.bottom() - at * rect.height())) < 1);
        }
    }
    for (auto *tick : descendants(chart, QStringLiteral("chartCategoryTick"))) {
        if (!tick->isVisible()) continue;
        qreal sum = 0;
        int count = 0;
        for (auto *marker : descendants(chart, QStringLiteral("chartPoint"))) {
            if (marker->property("point").toMap().value(QStringLiteral("label")).toString() != tick->property("text").toString()) continue;
            const auto center = itemRect(marker, chart).center();
            sum += horizontal ? center.y() : center.x();
            ++count;
        }
        QVERIFY(count > 0);
        const auto center = itemRect(tick, chart).center();
        QVERIFY(qAbs((horizontal ? center.y() : center.x()) - sum / count) < 1);
    }
    for (auto *line : descendants(chart, QStringLiteral("chartGridLine"))) {
        const qreal at = line->property("at").toReal();
        const auto box = itemRect(line, chart);
        QVERIFY(qAbs(horizontal ? box.left() - rect.left() - at * rect.width()
                               : box.top() - rect.bottom() + at * rect.height()) < .1);
    }
    const QImage image = p.window.grabWindow();
    QVERIFY(!image.isNull());
    const qreal scale = image.width() / qreal(p.window.width());
    for (auto *marker : descendants(chart, QStringLiteral("chartPoint"))) {
        const auto point = marker->property("point").toMap();
        const auto center = marker->mapToScene(marker->boundingRect().center());
        const qreal end = horizontal ? center.x() : center.y();
        const qreal thickness = (horizontal ? rect.height() : rect.width()) / 3 * .8 / (stacked ? 1 : 2);
        const qreal perpendicular = (horizontal ? center.y() : center.x()) + qMin(thickness / 4, qreal(6));
        const QColor color = marker->property("color").value<QColor>();
        const qreal base = point.value(QStringLiteral("base")).toReal();
        const auto sceneRect = renderer->mapRectToScene(renderer->boundingRect());
        const qreal start = horizontal ? sceneRect.left() + (1 - base) * rect.width()
                                       : sceneRect.top() + base * rect.height();
        const qreal direction = start > end ? 1 : -1;
        for (qreal sample : {end + direction * 6, start - direction * 6}) {
            const QPoint pixel = horizontal ? QPoint(qRound(sample * scale), qRound(perpendicular * scale))
                                            : QPoint(qRound(perpendicular * scale), qRound(sample * scale));
            const auto actual = image.pixelColor(pixel);
            const int distance = qAbs(actual.red() - color.red()) + qAbs(actual.green() - color.green()) + qAbs(actual.blue() - color.blue());
            QVERIFY2(distance < 100, qPrintable(QStringLiteral("bar %1: %2, expected %3 at %4,%5")
                .arg(point.value(QStringLiteral("value")).toReal()).arg(actual.name(), color.name()).arg(pixel.x()).arg(pixel.y())));
        }
        for (qreal sample : {end - direction * 4, start + direction * 4}) {
            const QPoint pixel = horizontal ? QPoint(qRound(sample * scale), qRound(perpendicular * scale))
                                            : QPoint(qRound(perpendicular * scale), qRound(sample * scale));
            const auto actual = image.pixelColor(pixel);
            const int distance = qAbs(actual.red() - color.red()) + qAbs(actual.green() - color.green()) + qAbs(actual.blue() - color.blue());
            QVERIFY2(distance >= 100, "Bar extends beyond its marker or baseline");
        }
    }
}

void DataUiTest::lineAlignment()
{
    Pipeline p;
    mountData(p, QStringLiteral("energy"));
    p.surface->setWidth(358);
    p.surface->setHeight(p.surface->implicitHeight());
    QTest::qWait(100);
    auto *chart = chartIn(p);
    QVERIFY(chart);
    auto *renderer = descendants(chart, QStringLiteral("chartRenderer")).value(0);
    QVERIFY(renderer);
    const auto rect = itemRect(renderer, chart);
    const auto geometry = chart->property("geometry").toMap();
    const qreal minimum = geometry.value(QStringLiteral("minimum")).toReal();
    const qreal maximum = geometry.value(QStringLiteral("maximum")).toReal();
    const qreal xMinimum = geometry.value(QStringLiteral("xMinimum")).toReal();
    const qreal xMaximum = geometry.value(QStringLiteral("xMaximum")).toReal();
    for (auto *marker : descendants(chart, QStringLiteral("chartPoint"))) {
        const auto point = marker->property("point").toMap();
        const auto center = itemRect(marker, chart).center();
        const qreal nx = (point.value(QStringLiteral("x")).toReal() - xMinimum) / (xMaximum - xMinimum);
        const qreal ny = (point.value(QStringLiteral("value")).toReal() - minimum) / (maximum - minimum);
        QVERIFY(qAbs(center.x() - rect.left() - nx * rect.width()) < .1);
        QVERIFY(qAbs(center.y() - rect.bottom() + ny * rect.height()) < .1);
    }
    for (auto *line : descendants(chart, QStringLiteral("chartGridLine"))) {
        const qreal at = line->property("at").toReal();
        const auto box = itemRect(line, chart);
        QVERIFY(qAbs(box.top() - rect.bottom() + at * rect.height()) < .1);
        QCOMPARE(box.left(), rect.left());
        QCOMPARE(box.width(), rect.width());
    }
}

void DataUiTest::tickSpacing()
{
    Pipeline p;
    mountData(p, QStringLiteral("energy"));
    p.window.resize(248, 800);
    p.surface->setSize(QSizeF(248, 800));
    QTest::qWait(100);
    auto *chart = chartIn(p);
    QVERIFY(chart);
    QList<QRectF> boxes;
    for (auto *label : descendants(chart)) {
        const auto text = label->property("text").toString();
        if (!label->isVisible() || !text.contains(QStringLiteral("Nov"))) continue;
        const auto font = label->property("font").value<QFont>();
        const auto box = itemRect(label, chart);
        const qreal width = QFontMetricsF(font).horizontalAdvance(text);
        QRectF ink(box.left(), box.top(), width, box.height());
        if (label->property("horizontalAlignment").toInt() == int(Qt::AlignHCenter))
            ink.moveCenter(box.center());
        for (const auto &other : boxes) QVERIFY2(!ink.intersects(other), qPrintable(text));
        boxes << ink;
    }
    QVERIFY(boxes.size() >= 2);
}

void DataUiTest::pieRadius_data()
{
    QTest::addColumn<int>("width");
    for (int width : {248, 358, 640}) QTest::newRow(qPrintable(QString::number(width))) << width;
}

void DataUiTest::pieRadius()
{
    QFETCH(int, width);
    Pipeline p;
    mountData(p, QStringLiteral("capacity"));
    p.window.resize(width, 700);
    p.surface->setSize(QSizeF(width, 700));
    QTest::qWait(200);
    auto *chart = chartIn(p);
    QVERIFY(chart);
    auto *renderer = descendants(chart, QStringLiteral("chartRenderer")).value(0);
    QVERIFY(renderer);
    const qreal radius = qMin(renderer->width(), renderer->height()) / 2 - 2;
    const auto center = renderer->mapToScene(renderer->boundingRect().center());
    const auto image = p.window.grabWindow();
    QVERIFY(!image.isNull());
    const qreal scale = image.width() / qreal(p.window.width());
    const QColor base = QQmlProperty(chart, QStringLiteral("palette.base")).read().value<QColor>();
    int last = 0;
    for (int r = 1; r < qCeil(radius + 5); ++r) {
        const auto color = image.pixelColor(qRound((center.x() + r * .7071) * scale), qRound((center.y() + r * .7071) * scale));
        if (qAbs(color.red() - base.red()) + qAbs(color.green() - base.green()) + qAbs(color.blue() - base.blue()) > 60) last = r;
    }
    QVERIFY2(qAbs(last - radius) < 3, qPrintable(QStringLiteral("radius %1, expected %2").arg(last).arg(radius)));
}

void DataUiTest::exampleLayout_data()
{
    QTest::addColumn<QString>("example");
    QTest::addColumn<int>("width");
    QTest::addColumn<bool>("dark");
    QTest::addColumn<int>("fontSize");
    for (const auto *name : {"capacity", "cash-flow", "energy", "fleet", "operations", "inventory"})
        for (int width : {248, 358, 640})
            for (bool dark : {false, true})
                for (int fontSize : {13, 22})
                    QTest::newRow(qPrintable(QStringLiteral("%1-%2-%3-%4").arg(QString::fromLatin1(name)).arg(width).arg(dark).arg(fontSize)))
                        << QString::fromLatin1(name) << width << dark << fontSize;
}

void DataUiTest::exampleLayout()
{
    QFETCH(QString, example);
    QFETCH(int, width);
    QFETCH(bool, dark);
    QFETCH(int, fontSize);
    Pipeline p;
    mountData(p, example);
    p.window.resize(width, 1200);
    auto *palette = p.surface->property("palette").value<QObject *>();
    QVERIFY(palette);
    palette->setProperty("base", QColor(dark ? Qt::black : Qt::white));
    palette->setProperty("text", QColor(dark ? Qt::white : Qt::black));
    QFont font;
    font.setPixelSize(fontSize);
    p.surface->setProperty("font", font);
    p.surface->setWidth(width);
    settle();
    p.surface->setHeight(p.surface->implicitHeight());
    QTest::qWait(100);
    for (auto *node : views(p.surface)) {
        auto *item = node->implementation();
        if (!item) continue;
        const QString type = item->property("a2uiType").toString();
        if (type == QLatin1String("Stat") || type == QLatin1String("Progress")) {
            QList<QRectF> labels;
            for (auto *label : descendants(item)) {
                if (!label->isVisible() || label->property("text").toString().isEmpty()) continue;
                const auto box = itemRect(label, item);
                QVERIFY(item->boundingRect().contains(box));
                for (const auto &other : labels) QVERIFY(!box.intersects(other));
                labels << box;
            }
        }
        if (type == QLatin1String("Grid") || type == QLatin1String("Stack")) {
            QList<QRectF> children;
            for (auto *child : item->childItems()) {
                if (!qobject_cast<NodeView *>(child)) continue;
                const auto box = itemRect(child, item);
                QVERIFY(item->boundingRect().adjusted(-.1, -.1, .1, .1).contains(box));
                for (const auto &other : children) QVERIFY(!box.intersects(other));
                children << box;
            }
        }
    }
    QList<QQuickItem *> charts;
    for (auto *item : descendants(p.surface))
        if (item->property("kind").isValid()) charts << item;
    for (auto *chart : charts) {
        const auto plotBefore = chart->property("plotRect");
        chart->forceActiveFocus();
        QTest::keyClick(&p.window, Qt::Key_Home);
        settle();
        p.surface->setHeight(p.surface->implicitHeight());
        settle();
        QCOMPARE(chart->property("plotRect"), plotBefore);
        QList<QRectF> textBoxes;
        for (const auto *name : {"chartTitle", "chartValueReadout", "chartLegendEntry", "chartValueTick", "chartCategoryTick"}) {
            const auto items = descendants(chart, QString::fromLatin1(name));
            for (auto *item : items) {
                if (!item->isVisible()) continue;
                const auto box = itemRect(item, chart);
                QVERIFY2(chart->boundingRect().adjusted(-.1, -.1, .1, .1).contains(box), qPrintable(example + ' ' + item->objectName()));
                for (const auto &other : textBoxes)
                    QVERIFY2(!box.intersects(other), qPrintable(example + ' ' + item->objectName()));
                textBoxes << box;
            }
        }
        if (!chart->property("compact").toBool()) QVERIFY(!textBoxes.isEmpty());
        for (auto *marker : descendants(chart, QStringLiteral("chartPoint"))) {
            const auto box = itemRect(marker, chart);
            QVERIFY(chart->boundingRect().contains(box));
            for (const auto &text : textBoxes) QVERIFY(!box.intersects(text));
        }
    }
}

#ifdef A2UI_TEST_GRAPHS
static QtMessageHandler previousGraphsMessageHandler = nullptr;

static void graphsMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (type == QtCriticalMsg) QTest::qFail(qPrintable(message), context.file, context.line);
    previousGraphsMessageHandler(type, context, message);
}

void DataUiTest::graphsWarnings_data()
{
    QTest::addColumn<QString>("example");
    QTest::addColumn<QString>("type");
    QTest::addColumn<QJsonObject>("overrides");
    QTest::addColumn<bool>("dark");
    for (bool dark : {false, true}) {
        const auto add = [dark](const char *name, const char *example, const char *type, const QJsonObject &overrides = {}) {
            QTest::newRow(qPrintable(QString::fromLatin1(name) + (dark ? QStringLiteral("-dark") : QStringLiteral("-light"))))
                << QString::fromLatin1(example) << QString::fromLatin1(type) << overrides << dark;
        };
        add("donut", "capacity", "PieChart");
        add("pie", "capacity", "PieChart", {{QStringLiteral("donut"), false}});
        add("line", "energy", "LineChart");
        add("horizontal-bars", "fleet", "BarChart");
        add("grouped-bars", "fleet", "BarChart", {{QStringLiteral("horizontal"), false}});
        add("stacked-bars", "fleet", "BarChart", {{QStringLiteral("horizontal"), false}, {QStringLiteral("stacked"), true}});
        add("signed-bars", "cash-flow", "BarChart");
        add("sparkline", "operations", "Sparkline");
    }
}

void DataUiTest::graphsWarnings()
{
    QFETCH(QString, example);
    QFETCH(QString, type);
    QFETCH(QJsonObject, overrides);
    QFETCH(bool, dark);
    QTest::failOnWarning();
    previousGraphsMessageHandler = qInstallMessageHandler(graphsMessageHandler);
    const auto restore = qScopeGuard([] { qInstallMessageHandler(previousGraphsMessageHandler); });
    QVERIFY(previousGraphsMessageHandler);
    Pipeline p;
    mountData(p, example, overrides);
    bool loaded = false;
    for (auto *item : descendants(p.surface))
        loaded |= item->property("a2uiType").toString() == type;
    QVERIFY(loaded);
    auto *palette = p.surface->property("palette").value<QObject *>();
    QVERIFY(palette);
    palette->setProperty("base", QColor(dark ? Qt::black : Qt::white));
    palette->setProperty("text", QColor(dark ? Qt::white : Qt::black));
    for (int width : {640, 358, 760}) {
        p.window.resize(width, 1200);
        p.surface->setWidth(width);
        settle();
        p.surface->setHeight(p.surface->implicitHeight());
        QVERIFY(!p.window.grabWindow().isNull());
        const auto graphs = descendants(p.surface, QStringLiteral("dataGraphsView"));
        QVERIFY(!graphs.isEmpty());
        for (auto *graph : graphs) {
            auto *axisX = graph->property("axisX").value<QObject *>();
            auto *axisY = graph->property("axisY").value<QObject *>();
            QVERIFY(axisX);
            QVERIFY(axisY);
            if (example != QLatin1String("capacity")) continue;
            QVERIFY(!axisX->property("visible").toBool());
            QVERIFY(!axisY->property("visible").toBool());
            if (graph->metaObject()->indexOfProperty("plotArea") >= 0) {
                QCOMPARE(graph->property("marginLeft").toReal(), 0.);
                QCOMPARE(graph->property("marginRight").toReal(), 0.);
                QCOMPARE(graph->property("plotArea").toRectF(), QRectF(0, 0, graph->width(), graph->height()));
            }
        }
    }
    QVERIFY(p.errors.isEmpty());
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}
#endif
