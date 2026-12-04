// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QtQuickTest/quicktest.h>
#include "tst_data_ui.h"
#include "../quick/pipeline.h"
#include <quick/registry/a2uidatacatalog.h>
#include <quick/catalog/data/tablemodel.h>
#include <quick/contract/flexlayout.h>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QPalette>
#include <QFontInfo>
#include <quick/catalog/data/chartgeometry.h>
#include <cmath>
#include <QProcess>
#include <QTemporaryDir>
#include <QFile>
#include <QScopeGuard>
#include <QQmlExpression>
#include <QQmlProperty>
#ifdef A2UI_TEST_GRAPHS
#include <quick/registry/a2uidatagraphs.h>
#endif
using namespace quicktest;

static QList<QQuickItem *> namedItems(QQuickItem *root, const QString &name)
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

static void installData(Pipeline &p)
{
    p.processor->addCatalog(A2uiDataCatalog::createCatalog(&p.engine));
#ifdef A2UI_TEST_GRAPHS
    registerDataGraphs(&p.engine);

#endif
    p.mount(nullptr);
    QObject::connect(p.surface, &A2uiSurface::mountFailed, p.surface, [&p](const QString &message) {
        p.surface->setProperty("testMountError", message);
    });
}
static QJsonObject dataSurface(QJsonArray components, QJsonObject data = {})
{
    auto message = create(components, data);
    auto surface = message.value(QStringLiteral("createSurface")).toObject();
    surface.insert(QStringLiteral("catalogId"), QStringLiteral("urn:a2ui-qt:data:1"));
    message.insert(QStringLiteral("createSurface"), surface);
    return message;
}
void DataUiTest::initTestCase() { QFontInfo(QFont(QStringLiteral("Sans Serif"))).family(); }
void DataUiTest::init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }

void DataUiTest::charts_data()
{
    QTest::addColumn<QString>("type");
    QTest::addColumn<bool>("positive");
    QTest::addColumn<bool>("donut");
    QTest::addColumn<bool>("dates");
    for (const auto *name : {"LineChart", "Sparkline", "BarChart", "PieChart"})
        QTest::newRow(name) << QString::fromLatin1(name) << false << false << false;
    QTest::newRow("BarChartPositive") << QStringLiteral("BarChart") << true << false << false;
    QTest::newRow("Donut") << QStringLiteral("PieChart") << false << true << false;
    QTest::newRow("LineDate") << QStringLiteral("LineChart") << false << false << true;
}

void DataUiTest::charts()
{
    QFETCH(QString, type);
    QFETCH(bool, positive);
    QFETCH(bool, donut);
    QFETCH(bool, dates);
    Pipeline p;
    installData(p);
    auto component = json(R"({"id":"root","component":"LineChart","series":{"@path":"/series"}})");
    component.insert(QStringLiteral("component"), type);
    if (type == QLatin1String("PieChart")) {
        component.remove(QStringLiteral("series"));
        component.insert(QStringLiteral("values"), json(R"({"@path":"/values"})"));
        component.insert(QStringLiteral("donut"), donut);
    } else component.insert(QStringLiteral("axis"), dates ? QStringLiteral("date") : QStringLiteral("number"));
    auto data = json(R"({"series":[{"name":"Power","points":[{"x":0,"y":-3},{"x":1,"y":null},{"x":2,"y":7},{"x":3,"y":5}]}],"values":[{"label":"Heat","value":3},{"label":"Light","value":7}]})");
    if (positive) data = json(R"({"series":[{"name":"Power","points":[{"x":0,"y":3},{"x":1,"y":null},{"x":2,"y":7},{"x":3,"y":5}]}]})");
    if (dates) data = json(R"({"series":[{"name":"Power","points":[{"x":"2026-01-01T00:00:00Z","y":-3},{"x":"2026-01-02T00:00:00Z","y":null},{"x":"2026-01-03T00:00:00Z","y":7},{"x":"2026-01-04T00:00:00Z","y":5}]}]})");
    p.process(dataSurface({component}, data));
    QVERIFY2(p.errors.isEmpty(), qPrintable(QString::fromUtf8(QJsonDocument(p.errors).toJson())));
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY2(root, qPrintable(p.surface->property("testMountError").toString()));
    QCOMPARE(root->property("points").toList().size(), type == QLatin1String("PieChart") ? 2 : 3);
    root->forceActiveFocus();
    QTRY_VERIFY(root->hasActiveFocus());
    QTest::keyClick(&p.window, Qt::Key_Home);
    QCOMPARE(root->property("currentPoint").toInt(), 0);
    QTest::keyClick(&p.window, Qt::Key_Right);
    QCOMPARE(root->property("currentPoint").toInt(), 1);
    QVERIFY(root->property("currentText").toString().contains(type == QLatin1String("PieChart") ? QStringLiteral("Light") : QStringLiteral("Power")));
    if (dates) {
        QQmlExpression expected(QQmlEngine::contextForObject(root), root,
            QStringLiteral("Qt.locale().toString(new Date(Date.UTC(2026, 0, 3)), Locale.ShortFormat)"));
        const auto text = expected.evaluate().toString();
        QVERIFY2(!expected.hasError(), qPrintable(expected.error().toString()));
        QVERIFY(!text.isEmpty());
        QVERIFY(root->property("currentText").toString().contains(text));
        bool described = false;
        for (auto *point : namedItems(root, QStringLiteral("chartPoint"))) {
            auto *accessible = QAccessible::queryAccessibleInterface(point);
            QVERIFY(accessible);
            if (accessible->text(QAccessible::Name).contains(text)) described = true;
        }
        QVERIFY(described);
    }
    auto *plot = root->findChild<QQuickItem *>(QStringLiteral("chartPlot"));
    QVERIFY(plot && plot->width() > 0 && plot->height() > 0);
    auto *renderer = root->findChild<QQuickItem *>(QStringLiteral("chartRenderer"));
    QVERIFY(renderer && renderer->width() > 0 && renderer->height() > 0);
    QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
    const auto image = p.window.grabWindow();
    QVERIFY(!image.isNull());
    const qreal pixelScale = qreal(image.width()) / p.window.width();
    const auto capture = qEnvironmentVariable("A2UI_TEST_CAPTURE");
    if (!capture.isEmpty()) image.save(QDir(capture).filePath(type + QStringLiteral(".png")));
    int colored = 0;
    for (int y = 0; y < image.height(); y += 2) for (int x = 0; x < image.width(); x += 2) {
        const auto color = image.pixelColor(x, y);
        if (qAbs(color.red() - color.blue()) > 30 || qAbs(color.red() - color.green()) > 30) ++colored;
    }
    QVERIFY(colored > 10);
    if (type == QLatin1String("LineChart") || type == QLatin1String("Sparkline")) {
        const auto middle = (renderer->mapToScene(QPointF(renderer->width() * 2.5 / 3, renderer->height() * .1)) * pixelScale).toPoint();
        bool line = false;
        for (int dy = -3; dy <= 3; ++dy) for (int dx = -3; dx <= 3; ++dx) {
            const auto color = image.pixelColor(middle + QPoint(dx, dy));
            if (qAbs(color.red() - color.blue()) > 30) line = true;
        }
        QVERIFY(line);
    }
    if (type == QLatin1String("BarChart") || type == QLatin1String("PieChart")) {
        const qreal radius = qMin(renderer->width(), renderer->height()) * .24;
        const auto body = (renderer->mapToScene(type == QLatin1String("BarChart")
            ? QPointF(renderer->width() * .125, renderer->height() * (positive ? 1 - 1.5 / 7 : .85))
            : QPointF(renderer->width() / 2 + radius, renderer->height() / 2 + radius)) * pixelScale).toPoint();
        const auto fill = image.pixelColor(body);
        QVERIFY(qAbs(fill.red() - fill.blue()) > 30);
    }
    p.process(type == QLatin1String("PieChart")
        ? json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/values/0/value","value":9}})")
        : json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/series/0/points/0/y","value":9}})"));
    QCOMPARE(p.item(QStringLiteral("root")), root);
    QCOMPARE(root->property("points").toList()[0].toMap().value(QStringLiteral("value")).toDouble(), 9.);
}

void DataUiTest::barVariants()
{
    for (const bool horizontal : {false, true}) for (const bool stacked : {false, true}) {
        Pipeline p;
        installData(p);
        auto component = json(R"({"id":"root","component":"BarChart","series":[{"name":"First","points":[{"x":"A","y":3},{"x":"B","y":7},{"x":"C","y":5}]},{"name":"Other","points":[{"x":"A","y":4},{"x":"B","y":2},{"x":"C","y":1}]}]})");
        component.insert(QStringLiteral("horizontal"), horizontal);
        component.insert(QStringLiteral("stacked"), stacked);
        p.process(dataSurface({component}));
        QVERIFY(p.errors.isEmpty());
        auto *root = p.item(QStringLiteral("root"));
        QVERIFY(root);
        auto *plot = root->findChild<QQuickItem *>(QStringLiteral("chartPlot"));
        QVERIFY(plot);
        auto *palette = root->property("palette").value<QObject *>();
        QVERIFY(palette);
        const auto base = palette->property("base").value<QColor>();
        QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
        const auto image = p.window.grabWindow();
        QVERIFY(!image.isNull());
        const qreal pixelScale = qreal(image.width()) / p.window.width();
        const auto sample = [&](double value, double category) {
            const double fraction = value / (stacked ? 9. : 7.);
            const auto position = horizontal ? QPointF(fraction * plot->width(), category * plot->height())
                : QPointF(category * plot->width(), (1 - fraction) * plot->height());
            return image.pixelColor((plot->mapToScene(position) * pixelScale).toPoint());
        };
        const auto close = [](const QColor &a, const QColor &b) {
            return qAbs(a.red() - b.red()) + qAbs(a.green() - b.green()) + qAbs(a.blue() - b.blue()) < 30;
        };
        a2ui::quick::data::ChartGeometry colors;
        const double category = (stacked ? .5 : .3) / 3;
        QVERIFY2(close(sample(stacked ? 4.5 : 1.5, category), colors.color(stacked ? 1 : 0, base)),
                 horizontal ? "Horizontal bar fill differs from its legend" : "Vertical bar fill differs from its legend");
        if (!stacked) QVERIFY(close(sample(4.5, category), base));
    }
}
void DataUiTest::dateTickLabels()
{
    Pipeline p;
    installData(p);
    p.process(dataSurface(components(R"([{"id":"root","component":"LineChart","axis":"date","series":[{"name":"Sensor","points":[{"x":"2026-01-01T00:00:00.001Z","y":1},{"x":"2026-01-01T00:00:00.003Z","y":2}]}]}])")));
    QVERIFY(p.errors.isEmpty());
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY(root);
    const auto ticks = root->property("geometry").toMap().value(QStringLiteral("xTicks")).toList();
    QVERIFY(ticks.size() >= 2);
    QSet<QString> labels;
    for (const auto &tick : ticks) {
        const auto value = tick.toMap().value(QStringLiteral("value")).toDouble();
        QQmlExpression expression(QQmlEngine::contextForObject(root), root,
            QStringLiteral("axisText(%1)").arg(value, 0, 'g', 17));
        const auto text = expression.evaluate().toString();
        QVERIFY2(!expression.hasError(), qPrintable(expression.error().toString()));
        QVERIFY(!text.isEmpty());
        labels.insert(text);
    }
    QCOMPARE(labels.size(), ticks.size());
}
void DataUiTest::invalidChartAndAccessibility()
{
    Pipeline p;
    installData(p);
    p.process(dataSurface(components(R"([{"id":"root","component":"LineChart","series":{"@path":"/series"}}])"),
        json(R"({"series":[{"name":"Power","points":[{"x":0,"y":1},{"x":1,"y":2}]}]})")));
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY2(root, qPrintable(p.surface->property("testMountError").toString()));
    auto *summary = root->findChild<QQuickItem *>(QStringLiteral("chartSummary"));
    QVERIFY(summary);
    auto *accessible = QAccessible::queryAccessibleInterface(summary);
    QVERIFY(accessible);
    QCOMPARE(accessible->role(), QAccessible::Graphic);
    QVERIFY(accessible->text(QAccessible::Name).contains(QStringLiteral("2 values")));
    QJsonArray points;
    for (int i = 0; i < 4097; ++i) points << QJsonObject{{QStringLiteral("x"), i}, {QStringLiteral("y"), i}};
    auto payload = json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/series/0/points"}})");
    auto update = payload.value(QStringLiteral("updateDataModel")).toObject();
    update.insert(QStringLiteral("value"), points);
    payload.insert(QStringLiteral("updateDataModel"), update);
    p.process(payload);
    QCOMPARE(p.item(QStringLiteral("root")), root);
    const auto message = root->property("summary").toString();
    QVERIFY(message.contains(QStringLiteral("4096")));
    bool visible = false;
    QList<QQuickItem *> pending{root};
    while (!pending.isEmpty()) {
        auto *item = pending.takeLast();
        if (item->isVisible() && item->property("text").toString() == message) visible = true;
        pending += item->childItems();
    }
    QVERIFY(visible);
}
void DataUiTest::rightToLeft()
{
    const auto previous = QGuiApplication::layoutDirection();
    const auto restore = qScopeGuard([previous] { QGuiApplication::setLayoutDirection(previous); });
    QGuiApplication::setLayoutDirection(Qt::LeftToRight);
    Pipeline p;
    installData(p);
    p.process(dataSurface(components(R"([{"id":"root","component":"LineChart","series":[{"name":"Power","points":[{"x":0,"y":0},{"x":1,"y":1}]}]}])")));
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY2(root, qPrintable(p.surface->property("testMountError").toString()));
    QQuickItem *first = nullptr;
    for (auto *point : namedItems(root, QStringLiteral("chartPoint")))
        if (point->property("index").toInt() == 0) first = point;
    QVERIFY(first);
    const auto x = first->x();
    QQmlComponent host(&p.engine);
    host.setData("import QtQuick\nimport QtQuick.Controls\nControl { LayoutMirroring.enabled: true; LayoutMirroring.childrenInherit: true }",
                 QUrl(QStringLiteral("qrc:/rtl-host.qml")));
    QScopedPointer<QQuickItem> parent(qobject_cast<QQuickItem *>(host.create()));
    QVERIFY2(parent, qPrintable(host.errorString()));
    parent->setParentItem(p.window.contentItem());
    const auto restoreParent = qScopeGuard([&p] { p.surface->setParentItem(p.window.contentItem()); });
    p.surface->setParentItem(parent.data());
    settle();
    QVERIFY(root->property("mirrored").toBool());
    QVERIFY(first->x() > x + 100);
    root->forceActiveFocus();
    QTest::keyClick(&p.window, Qt::Key_Home);
    QTest::keyClick(&p.window, Qt::Key_Left);
    QCOMPARE(root->property("currentPoint").toInt(), 1);
}
void DataUiTest::table()
{
    Pipeline p;
    installData(p);
    p.process(dataSurface(components(R"([{"id":"root","component":"Table","columns":[{"key":"name","title":"Name"},{"key":"value","title":"Load","type":"number"}],"rows":{"@path":"/rows"},"rowKey":"id","selectable":true,"selected":{"@path":"/selected"},"rowAction":{"event":{"name":"open"}}}])"),
        json(R"({"rows":[{"id":"a","name":"<b>Alpha</b>","value":10},{"id":"b","name":"Beta","value":2}],"selected":"b"})")));
    QVERIFY(p.errors.isEmpty());
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY2(root, qPrintable(p.surface->property("testMountError").toString()));
    auto *model = root->findChild<a2ui::quick::data::TableModel *>();
    QVERIFY(model);
    QCOMPARE(model->rowCount(), 2);
    QCOMPARE(p.model()->dataModel().get(JsonPointer::parse(u"/selected")).toString(), QStringLiteral("b"));
    root->forceActiveFocus();
    QTest::keyClick(&p.window, Qt::Key_Home);
    QCOMPARE(p.model()->dataModel().get(JsonPointer::parse(u"/selected")).toString(), QStringLiteral("a"));
    QTest::keyClick(&p.window, Qt::Key_Return);
    QCOMPARE(p.actions.size(), 1);
    QVERIFY(p.errors.isEmpty());
    auto *cell = namedItems(root, QStringLiteral("tableCell")).value(0);
    QVERIFY(cell);
    auto *label = cell->property("contentItem").value<QQuickItem *>();
    QVERIFY(label);
    QCOMPARE(label->property("textFormat").toInt(), int(Qt::PlainText));
    p.process(json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/rows/0/value","value":11}})"));
    QCOMPARE(p.item(QStringLiteral("root")), root);
    QCOMPARE(model->cellText(0, 1), QStringLiteral("11"));
}

void DataUiTest::surfaceFont()
{
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
    A2uiBasicCatalog::createCatalog(&engine);
    QQmlComponent component(&engine);
    component.setData(R"(
import QtQuick
import QtQuick.Controls
import A2UI
Control {
    font.family: "DejaVu Sans"
    font.pixelSize: 24
    palette.text: "#edf2f7"
    palette.base: "#16202d"
    A2uiSurface { objectName: "surface"; font.bold: true }
})", QUrl(QStringLiteral("qrc:/font-test.qml")));
    QScopedPointer<QObject> object(component.create());
    QVERIFY2(object, qPrintable(component.errorString()));
    auto *surface = object->findChild<A2uiSurface *>();
    QVERIFY(surface);
    const auto font = surface->property("font").value<QFont>();
    QCOMPARE(font.pixelSize(), 24);
    QVERIFY(font.bold());
    object->setProperty("font", QFont(QStringLiteral("DejaVu Serif"), 18));
    QCOMPARE(surface->property("font").value<QFont>().family(), QStringLiteral("DejaVu Serif"));
    QVERIFY(surface->property("font").value<QFont>().bold());
    QVERIFY(!object->property("font").value<QFont>().bold());
}
void DataUiTest::applicationFont()
{
    const auto original = QGuiApplication::font();
    const auto restore = qScopeGuard([&] { QGuiApplication::setFont(original); settle(); });
    Pipeline p;
    installData(p);
    p.process(dataSurface(components(R"([{"id":"root","component":"Stack","children":["stat","text"]},{"id":"stat","component":"Stat","value":42,"label":"Reading"},{"id":"text","component":"Text","text":"Caption","@catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json"}])")));
    auto *stat = p.item(QStringLiteral("stat"));
    auto *text = p.item(QStringLiteral("text"));
    QVERIFY(stat && text);
    QFont font(QStringLiteral("DejaVu Serif"), 19);
    QGuiApplication::setFont(font);
    QTRY_COMPARE(p.surface->font().family(), font.family());
    QTRY_COMPARE(stat->property("font").value<QFont>().pointSize(), 19);
    QTRY_COMPARE(text->property("font").value<QFont>().family(), font.family());
    QQuickWindow other;
    p.surface->setParentItem(other.contentItem());
    font.setPointSize(23);
    QGuiApplication::setFont(font);
    QTRY_COMPARE(p.surface->font().pointSize(), 23);
    QTRY_COMPARE(stat->property("font").value<QFont>().pointSize(), 23);
    QCOMPARE(p.item(QStringLiteral("stat")), stat);
    p.surface->setParentItem(p.window.contentItem());
    for (int i = 0; i < 16; ++i) {
        auto *temporary = new A2uiSurface(p.window.contentItem());
        delete temporary;
        font.setPointSize(24 + i);
        QGuiApplication::setFont(font);
        QTRY_COMPARE(p.surface->font().pointSize(), 24 + i);
    }
}

void DataUiTest::applicationEventFilter()
{
    class ObservedSurface : public A2uiSurface {
    public:
        using A2uiSurface::A2uiSurface;
        QObject unrelated;
        int calls = 0;
    protected:
        bool eventFilter(QObject *object, QEvent *event) override
        {
            if (object == &unrelated) ++calls;
            return A2uiSurface::eventFilter(object, event);
        }
    };
    QQuickWindow window;
    ObservedSurface surface(window.contentItem());
    QEvent event(QEvent::User);
    QCoreApplication::sendEvent(&surface.unrelated, &event);
    QCOMPARE(surface.calls, 0);
}

void DataUiTest::layouts()
{
    for (const auto *kind : {"Grid", "Stack"}) {
        Pipeline p;
        installData(p);
        auto definitions = components(R"([{"id":"root","component":"Grid","children":["a","b"],"gap":16},{"id":"a","component":"Stat","value":1,"label":"First"},{"id":"b","component":"Stat","value":2,"label":"Second"}])");
        auto root = definitions[0].toObject();
        for (int i = 1; i < definitions.size(); ++i) {
            auto child = definitions[i].toObject();
            child.insert(QStringLiteral("weight"), i);
            definitions[i] = child;
        }
        root.insert(QStringLiteral("component"), QString::fromLatin1(kind));
        if (QString::fromLatin1(kind) == QLatin1String("Stack")) root.insert(QStringLiteral("direction"), QStringLiteral("row"));
        definitions[0] = root;
        p.process(dataSurface(definitions));
        QVERIFY(p.errors.isEmpty());
        auto *a = p.item(QStringLiteral("a"));
        auto *b = p.item(QStringLiteral("b"));
        QVERIFY(a && b);
        QTRY_VERIFY_WITH_TIMEOUT(b->mapToScene(QPointF()).x() > a->mapToScene(QPointF()).x(), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(b->width() > a->width(), 30000);
        root.insert(QStringLiteral("children"), QJsonArray{QStringLiteral("b"), QStringLiteral("a")});
        p.process(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("updateComponents"),
            QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), QJsonArray{root}}}}});
        QCOMPARE(p.item(QStringLiteral("a")), a);
        QCOMPARE(p.item(QStringLiteral("b")), b);
        QTRY_VERIFY_WITH_TIMEOUT(b->mapToScene(QPointF()).x() < a->mapToScene(QPointF()).x(), 30000);
        p.surface->setWidth(220);
        QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
        QTRY_VERIFY_WITH_TIMEOUT(a->width() >= 0 && b->width() >= 0, 30000);
    }
}
void DataUiTest::wrappedLayout()
{
    for (const bool horizontal : {true, false}) {
        Pipeline p;
        installData(p);
        auto definitions = components(R"([{"id":"root","component":"Stack","direction":"row","wrap":true,"gap":10,"align":"end","justify":"center","children":["a","b","c"]},{"id":"a","component":"Stat","value":1,"label":"Revenue"},{"id":"b","component":"Progress","circular":true,"value":50},{"id":"c","component":"Stat","value":2,"label":"Forecast"}])");
        auto definition = definitions[0].toObject();
        definition.insert(QStringLiteral("direction"), horizontal ? QStringLiteral("row") : QStringLiteral("column"));
        definitions[0] = definition;
        p.process(dataSurface(definitions));
        QVERIFY(p.errors.isEmpty());
        auto *root = p.item(QStringLiteral("root"));
        QVERIFY(root);
        QList<contract::ChildView *> children;
        for (auto *item : root->childItems())
            if (auto *slot = qobject_cast<contract::ChildView *>(item)) children << slot;
        QCOMPARE(children.size(), 3);
        const auto mainSize = [horizontal](contract::ChildView *child) {
            return horizontal ? child->implicitWidth() : child->implicitHeight();
        };
        const auto crossSize = [horizontal](contract::ChildView *child) {
            return horizontal ? child->implicitHeight() : child->implicitWidth();
        };
        const qreal size = mainSize(children[0]) + 2 * children[0]->margin()
            + mainSize(children[1]) + 2 * children[1]->margin() + 50;
        QVERIFY(mainSize(children[2]) + 2 * children[2]->margin() > 40);
        if (horizontal) p.surface->setWidth(size);
        else p.surface->setHeight(size);
        QTRY_COMPARE_WITH_TIMEOUT(horizontal ? root->width() : root->height(), size, 30000);
        QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
        const qreal firstCross = qMax(crossSize(children[0]) + 2 * children[0]->margin(),
                                     crossSize(children[1]) + 2 * children[1]->margin());
        const qreal firstMain = horizontal ? children[0]->x() : children[0]->y();
        const qreal firstAt = horizontal ? children[0]->y() : children[0]->x();
        const qreal lastMain = horizontal ? children[2]->x() : children[2]->y();
        const qreal lastAt = horizontal ? children[2]->y() : children[2]->x();
        QVERIFY(qAbs(firstMain - children[0]->margin() - 20) < 1);
        QVERIFY(qAbs(firstAt - (firstCross - children[0]->margin() - crossSize(children[0]))) < 1);
        QVERIFY(qAbs(lastMain - (size - mainSize(children[2])) / 2) < 1);
        QVERIFY(qAbs(lastAt - firstCross - 10 - children[2]->margin()) < 1);
    }
}
void DataUiTest::statusDisplays()
{
    Pipeline p;
    installData(p);
    p.process(dataSurface(components(R"([{"id":"root","component":"Stack","children":["progress","stat"]},{"id":"progress","component":"Progress","circular":true,"value":{"@path":"/done"},"maximum":100,"label":"Complete"},{"id":"stat","component":"Stat","value":{"@path":"/done"},"label":"Units","trend":-2}])"),
        json(R"({"done":25})")));
    QVERIFY(p.errors.isEmpty());
    auto *progress = p.item(QStringLiteral("progress"));
    auto *stat = p.item(QStringLiteral("stat"));
    QVERIFY(progress && stat);
    QCOMPARE(progress->property("fraction").toReal(), .25);
    QVERIFY(progress->property("circular").toBool());
    auto *content = stat->property("contentItem").value<QQuickItem *>();
    QVERIFY(content);
    const auto labels = content->childItems();
    QCOMPARE(labels.size(), 3);
    QCOMPARE(labels[0]->property("text").toString(), QStringLiteral("Units"));
    QCOMPARE(labels[1]->property("text").toString(), QLocale().toString(25., 'g', 8));
    QCOMPARE(labels[2]->property("amount").toDouble(), -2.);
    auto *arrow = stat->findChild<QQuickItem *>(QStringLiteral("statTrendArrow"));
    QVERIFY(arrow);
    QCOMPARE(arrow->rotation(), 180.);
    auto *accessible = QAccessible::queryAccessibleInterface(labels[2]);
    QVERIFY(accessible);
    QVERIFY(accessible->text(QAccessible::Name).contains(QStringLiteral("Decrease")));
    p.process(json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/done","value":75}})"));
    QCOMPARE(p.item(QStringLiteral("progress")), progress);
    QCOMPARE(p.item(QStringLiteral("stat")), stat);
    QCOMPARE(progress->property("fraction").toReal(), .75);
    QCOMPARE(labels[1]->property("text").toString(), QLocale().toString(75., 'g', 8));
}
void DataUiTest::tableLarge()
{
    Pipeline p;
    installData(p);
    QJsonArray rows;
    for (int i = 0; i < 10000; ++i) rows << QJsonObject{{QStringLiteral("id"), QString::number(i)}, {QStringLiteral("value"), i}};
    QElapsedTimer timer;
    timer.start();
    p.process(dataSurface(components(R"([{"id":"root","component":"Table","columns":[{"key":"value","title":"Reading","type":"number"}],"rows":{"@path":"/rows"},"selected":{"@path":"/selected"},"selectable":true}])"),
        QJsonObject{{QStringLiteral("rows"), rows}, {QStringLiteral("selected"), QStringLiteral("123")}}));
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY2(root, qPrintable(p.surface->property("testMountError").toString()));
    QVERIFY(!p.window.grabWindow().isNull());
    qInfo() << "table10000 create and first frame ms" << timer.nsecsElapsed() / 1000000.;
    auto *model = root->findChild<a2ui::quick::data::TableModel *>();
    QVERIFY(model);
    QCOMPARE(model->rowCount(), 10000);
    const auto cells = namedItems(root, QStringLiteral("tableCell"));
    QVERIFY(!cells.isEmpty());
    QVERIFY(cells.size() < 100);
    qInfo() << "table10000 cell delegates" << cells.size();
    auto *table = root->findChild<QQuickItem *>(QStringLiteral("dataTableView"));
    QVERIFY(table);
    const auto rowHeight = root->property("rowHeight").toReal();
    timer.restart();
    table->setProperty("contentY", rowHeight * 500);
    settle();
    QVERIFY(!p.window.grabWindow().isNull());
    qInfo() << "table10000 scroll and frame ms" << timer.nsecsElapsed() / 1000000.;
    const auto before = table->property("contentY").toReal();
    rows.insert(0, QJsonObject{{QStringLiteral("id"), QStringLiteral("new")}, {QStringLiteral("value"), -1}});
    p.process(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("updateDataModel"),
        QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), QStringLiteral("/rows")}, {QStringLiteral("value"), rows}}}});
    QCOMPARE(p.item(QStringLiteral("root")), root);
    QCOMPARE(model->rowCount(), 10001);
    QTRY_VERIFY_WITH_TIMEOUT(qAbs(table->property("contentY").toReal() - before - rowHeight) < 1, 30000);
    QCOMPARE(p.model()->dataModel().get(JsonPointer::parse(u"/selected")).toString(), QStringLiteral("123"));
}
void DataUiTest::tableReorder_data()
{
    QTest::addColumn<int>("count");
    QTest::addColumn<bool>("sort");
    QTest::newRow("sort10000") << 10000 << true;
    QTest::newRow("sort100000") << 100000 << true;
    QTest::newRow("update10000") << 10000 << false;
    QTest::newRow("update100000") << 100000 << false;
}

void DataUiTest::tableReorder()
{
    QFETCH(int, count);
    QFETCH(bool, sort);
    Pipeline p;
    ProcessorOptions options;
    options.host = p.host.hostFunctions();
    options.limits.maxNodes = 1000000;
    options.limits.maxBytes = 32 * 1024 * 1024;
    options.limits.maxDataModelBytes = 64 * 1024 * 1024;
    p.processor = std::make_unique<MessageProcessor>(QList<Catalog>{A2uiBasicCatalog::createCatalog(&p.engine)}, options);
    connect(&p.processor->model(), &SurfaceGroupModel::surfaceAdded, &p.engine, [&p](SurfaceModel *s) {
        p.listeners.push_back(s->actions().subscribe([&p](const QJsonObject &action) { p.actions << action; }));
        p.mount(s);
    });
    installData(p);
    QJsonArray rows, reversed;
    for (int i = 0; i < count; ++i) {
        rows << QJsonObject{{QStringLiteral("id"), QString::number(i)}, {QStringLiteral("value"), i}};
        reversed << QJsonObject{{QStringLiteral("id"), QString::number(count - i - 1)}, {QStringLiteral("value"), count - i - 1}};
    }
    p.process(dataSurface(components(R"([{"id":"root","component":"Table","columns":[{"key":"value","title":"Reading","type":"number"}],"rows":{"@path":"/rows"},"selected":{"@path":"/selected"},"selectable":true}])"),
        QJsonObject{{QStringLiteral("rows"), rows}, {QStringLiteral("selected"), QStringLiteral("123")}}));
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY2(root, qPrintable(p.surface->property("testMountError").toString()));
    QVERIFY(!p.window.grabWindow().isNull());
    auto *model = root->findChild<a2ui::quick::data::TableModel *>();
    QVERIFY(model);
    QCOMPARE(model->rowCount(), count);
    const QPersistentModelIndex selected(model->index(123, 0));
    QSignalSpy reset(model, &QAbstractItemModel::modelReset);
    QSignalSpy moves(model, &QAbstractItemModel::rowsMoved);
    QSignalSpy layouts(model, &QAbstractItemModel::layoutChanged);
    QSignalSpy inserts(model, &QAbstractItemModel::rowsInserted);
    QSignalSpy removes(model, &QAbstractItemModel::rowsRemoved);
    QElapsedTimer timer;
    timer.start();
    if (sort) model->sort(0, Qt::DescendingOrder);
    else p.process(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("updateDataModel"),
        QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), QStringLiteral("/rows")}, {QStringLiteral("value"), reversed}}}});
    const double synchronousMs = timer.nsecsElapsed() / 1000000.;
    settle();
    QVERIFY(!p.window.grabWindow().isNull());
    qInfo() << "table reverse" << count << (sort ? "sort" : "update") << "synchronous ms" << synchronousMs
            << "with frame ms" << timer.nsecsElapsed() / 1000000.;
#if !A2UI_TEST_SANITIZE
    QVERIFY2(synchronousMs < 15000, "Reordering exceeded 15 seconds");
#endif
    QCOMPARE(layouts.size(), 1);
    QCOMPARE(model->keyAt(0).toString(), QString::number(count - 1));
    QCOMPARE(p.item(QStringLiteral("root")), root);
    QVERIFY(selected.isValid());
    QCOMPARE(model->keyAt(selected.row()).toString(), QStringLiteral("123"));
    auto *table = root->findChild<QQuickItem *>(QStringLiteral("dataTableView"));
    QVERIFY(table);
    const auto height = root->property("rowHeight").toReal();
    table->setProperty("contentY", height * 500 + height / 4);
    settle();
    const auto anchor = model->keyAt(500);
    const auto offset = table->property("contentY").toReal() - height * 500;
    if (sort) model->sort(0, Qt::AscendingOrder);
    else p.process(QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("updateDataModel"),
        QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), QStringLiteral("/rows")}, {QStringLiteral("value"), rows}}}});
    settle();
    QVERIFY(!p.window.grabWindow().isNull());
    QVERIFY(qAbs(table->property("contentY").toReal() - model->indexOf(anchor) * height - offset) < 1);
    QCOMPARE(model->keyAt(selected.row()).toString(), QStringLiteral("123"));
    QCOMPARE(root->property("currentRow").toInt(), model->indexOf(QStringLiteral("123")));
    QCOMPARE(p.model()->dataModel().get(JsonPointer::parse(u"/selected")).toString(), QStringLiteral("123"));
    QCOMPARE(reset.size(), 0);
    QCOMPARE(moves.size(), 0);
    QCOMPARE(layouts.size(), 2);
    QCOMPARE(inserts.size(), 0);
    QCOMPARE(removes.size(), 0);
    QVERIFY(namedItems(root, QStringLiteral("tableCell")).size() < 100);
    QVERIFY(p.actions.isEmpty());
}

static double luminance(const QColor &color)
{
    const auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return .2126 * linear(color.redF()) + .7152 * linear(color.greenF()) + .0722 * linear(color.blueF());
}
static double contrast(const QColor &a, const QColor &b)
{
    const double al = luminance(a), bl = luminance(b);
    return (qMax(al, bl) + .05) / (qMin(al, bl) + .05);
}
void DataUiTest::paletteContrast()
{
    for (const auto &pair : {qMakePair("#e7edf7", "#191f2b"), qMakePair("#e7edf7", "#141a24"),
                            qMakePair("#e7edf7", "#263246"), qMakePair("#11151d", "#9bbcff"),
                            qMakePair("#202d42", "#ffffff"), qMakePair("#202d42", "#f7f9fc"),
                            qMakePair("#202d42", "#edf1f8"), qMakePair("#ffffff", "#315ee7"), qMakePair("#586980", "#f7f9fc"),
                            qMakePair("#586980", "#edf1f8"), qMakePair("#94a3bb", "#191f2b")})
        QVERIFY2(contrast(QColor(QString::fromLatin1(pair.first)), QColor(QString::fromLatin1(pair.second))) >= 4.5, pair.first);
    QVERIFY(contrast(QColor(QStringLiteral("#e7edf7")), QColor(QStringLiteral("#1e293b"))) >= 4.5);
    QVERIFY(contrast(QColor(QStringLiteral("#202d42")), QColor(QStringLiteral("#d9e1ef"))) >= 4.5);
    a2ui::quick::data::ChartGeometry colors;
    for (const auto *base : {"#141a24", "#f7f9fc"}) for (int i = 0; i < 8; ++i)
        QVERIFY(contrast(colors.color(i, QColor(QString::fromLatin1(base))), QColor(QString::fromLatin1(base))) >= 4.5);
}
void DataUiTest::themedComponents()
{
    Pipeline p;
    installData(p);
    p.process(dataSurface(components(R"([{"id":"root","component":"Stack","children":["stat","progress","chart","table","text","modal","date"]},{"id":"stat","component":"Stat","value":12,"label":"Output"},{"id":"progress","component":"Progress","value":50},{"id":"chart","component":"LineChart","series":[{"name":"Power","points":[{"x":0,"y":1}]}]},{"id":"table","component":"Table","columns":[{"key":"v"}],"rows":[{"id":"a","v":"First"}]},{"id":"text","component":"Text","@catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json","text":"Body"},{"id":"modal","component":"Modal","@catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json","trigger":"trigger","content":"body"},{"id":"trigger","component":"Text","@catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json","text":"Open"},{"id":"body","component":"Text","@catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json","text":"Dialog"},{"id":"date","component":"DateTimeInput","@catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json","value":"2026-11-28","enableDate":true}])")));
    QVERIFY(p.errors.isEmpty());
    A2uiSurface sibling(p.window.contentItem());
    sibling.setEngine(&p.engine);
    sibling.setSize(QSizeF(100, 100));
    sibling.setSurface(p.model());
    const auto siblingFont = sibling.font();
    auto *siblingPalette = sibling.property("palette").value<QObject *>();
    QVERIFY(siblingPalette);
    const auto siblingText = siblingPalette->property("text");
    QFont font = QGuiApplication::font();
    font.setPixelSize(22);
    p.surface->setProperty("font", font);
    auto *surfacePalette = p.surface->property("palette").value<QObject *>();
    QVERIFY(surfacePalette);
    surfacePalette->setProperty("text", QColor(QStringLiteral("#e7edf7")));
    surfacePalette->setProperty("windowText", QColor(QStringLiteral("#e7edf7")));
    surfacePalette->setProperty("base", QColor(QStringLiteral("#141a24")));
    for (const auto *id : {"stat", "progress", "chart", "table", "text", "modal", "date"}) {
        auto *item = p.item(QString::fromLatin1(id));
        QVERIFY(item);
        QCOMPARE(item->property("font").value<QFont>().pixelSize(), 22);
        QCOMPARE(item->property("palette").value<QObject *>()->property("text").value<QColor>(), QColor(QStringLiteral("#e7edf7")));
    }
    auto *modal = p.item(QStringLiteral("modal"));
    auto *popup = modal->property("popup").value<QObject *>();
    QVERIFY(popup);
    QMetaObject::invokeMethod(popup, "open", Qt::DirectConnection);
    QTRY_COMPARE_WITH_TIMEOUT(popup->property("font").value<QFont>().pixelSize(), 22, 30000);
    font.setPixelSize(26);
    p.surface->setProperty("font", font);
    QCOMPARE(popup->property("font").value<QFont>().pixelSize(), 26);
    auto *body = p.item(QStringLiteral("body"));
    QVERIFY(body);
    QCOMPARE(body->property("font").value<QFont>().pixelSize(), 26);
    surfacePalette->setProperty("text", QColor(QStringLiteral("#f0e2d0")));
    auto *popupPalette = popup->property("palette").value<QObject *>();
    QVERIFY(popupPalette);
    QCOMPARE(popupPalette->property("text").value<QColor>(), QColor(QStringLiteral("#f0e2d0")));
    auto *date = p.item(QStringLiteral("date"));
    QVERIFY(date);
    for (const auto *name : {"datePopup", "timePopup"}) {
        auto *picker = date->findChild<QObject *>(QString::fromLatin1(name));
        QVERIFY(picker);
        QMetaObject::invokeMethod(picker, "open", Qt::DirectConnection);
        QTRY_COMPARE_WITH_TIMEOUT(picker->property("font").value<QFont>().pixelSize(), 26, 30000);
        QCOMPARE(picker->property("palette").value<QObject *>()->property("text").value<QColor>(), QColor(QStringLiteral("#f0e2d0")));
        QMetaObject::invokeMethod(picker, "close", Qt::DirectConnection);
    }
    QVERIFY(p.surface->font().pixelSize() != QGuiApplication::font().pixelSize());
    QCOMPARE(sibling.font(), siblingFont);
    QCOMPARE(siblingPalette->property("text"), siblingText);
}
void DataUiTest::chartLarge()
{
    Pipeline p;
    installData(p);
    QJsonArray points;
    for (int i = 0; i < 1000; ++i) points << QJsonObject{{QStringLiteral("x"), i}, {QStringLiteral("y"), std::sin(i / 30.)}};
    QElapsedTimer timer;
    timer.start();
    p.process(dataSurface(components(R"([{"id":"root","component":"LineChart","series":{"@path":"/series"}}])"),
        QJsonObject{{QStringLiteral("series"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Load")}, {QStringLiteral("points"), points}}}}}));
    QVERIFY(!p.window.grabWindow().isNull());
    qInfo() << "line1000 create and first frame ms" << timer.nsecsElapsed() / 1000000.;
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY2(root, qPrintable(p.surface->property("testMountError").toString()));
    timer.restart();
    p.process(json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/series/0/points/500/y","value":0.75}})"));
    QVERIFY(!p.window.grabWindow().isNull());
    qInfo() << "line1000 update and frame ms" << timer.nsecsElapsed() / 1000000.;
    QCOMPARE(p.item(QStringLiteral("root")), root);
    QCOMPARE(root->property("points").toList().size(), 1000);
}
void DataUiTest::customStyle()
{
    if (!qEnvironmentVariableIsSet("A2UI_STYLE_PROBE")) {
        QTemporaryDir directory;
        QFile configuration(directory.filePath(QStringLiteral("controls.conf")));
        QVERIFY(configuration.open(QIODevice::WriteOnly));
        configuration.write("[Controls]\nStyle=Brand\nFallbackStyle=Basic\n");
        configuration.close();
        QProcess child;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("A2UI_STYLE_PROBE"), QStringLiteral("1"));
        environment.insert(QStringLiteral("QML_IMPORT_PATH"), QStringLiteral(A2UI_SOURCE_DIR "/tests/data/style"));
        environment.insert(QStringLiteral("QT_QUICK_CONTROLS_CONF"), configuration.fileName());
        environment.insert(QStringLiteral("QT_QUICK_CONTROLS_STYLE"), QStringLiteral("Brand"));
        child.setProcessEnvironment(environment);
        child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("customStyle")});
        QVERIFY(child.waitForFinished(30000));
        const auto output = child.readAll();
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QVERIFY2(child.exitCode() == 0, output.constData());
        return;
    }
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Card","child":"button"},{"id":"button","component":"Button","child":"label","action":{"event":{"name":"go"}}},{"id":"label","component":"Text","text":"Run"}])")));
    QVERIFY(p.item(QStringLiteral("root")));
    const auto cardBackground = p.item(QStringLiteral("root"))->property("background").value<QObject *>();
    QVERIFY(cardBackground);
    QCOMPARE(cardBackground->property("radius").toReal(), 10.);
    const auto button = p.item(QStringLiteral("button"))->property("control").value<QObject *>();
    QVERIFY(button);
    QVERIFY(button->property("brandStyle").toBool());
    for (const auto *type : {"Video", "AudioPlayer"}) {
        for (const bool enabled : {false, true}) {
            Pipeline media;
            media.host.setMediaEnabled(enabled);
            auto definition = json(R"({"id":"root","component":"Video","url":""})");
            definition.insert(QStringLiteral("component"), QString::fromLatin1(type));
            media.process(create({definition}));
            auto *item = media.item(QStringLiteral("root"));
            QVERIFY(item);
            if (!item->property("playbackEnabled").toBool()) {
                const auto placeholders = namedItems(item, QString());
                for (auto *candidate : placeholders) {
                    if (candidate->property("playbackEnabled").isValid() && candidate->isVisible())
                        item = candidate;
                }
            }
            const auto background = item->property("background").value<QObject *>();
            QVERIFY(background);
            QCOMPARE(background->property("radius").toReal(), 6.);
            QCOMPARE(background->property("color"), item->property("palette").value<QObject *>()->property("alternateBase"));
        }
    }
}
void DataUiTest::imagePlaceholderFont()
{
    for (const bool avatar : {false, true}) {
        Pipeline p;
        auto definition = json(R"({"id":"root","component":"Image","url":"","description":"Missing preview","variant":"mediumFeature"})");
        if (avatar) definition.insert(QStringLiteral("variant"), QStringLiteral("avatar"));
        p.process(create({definition}));
        auto *root = p.item(QStringLiteral("root"));
        QVERIFY(root);
        QQuickItem *label = nullptr;
        for (auto *candidate : namedItems(root, QString()))
            if (candidate->property("maximumLineCount").isValid()) label = candidate;
        QVERIFY(label);
        for (const int size : {19, 31}) {
            QFont font = QGuiApplication::font();
            font.setPixelSize(size);
            p.surface->setProperty("font", font);
            QCOMPARE(label->property("font").value<QFont>().pixelSize(), avatar ? 20 : 14);
            QCOMPARE(label->property("maximumLineCount").toInt(), qMax(1, int((label->parentItem()->height() - 8) / 18)));
            QCOMPARE(p.item(QStringLiteral("root")), root);
        }
    }
}
void DataUiTest::pieCoverage()
{
    Pipeline p;
    installData(p);
    p.process(dataSurface(components(R"([{"id":"root","component":"PieChart","donut":true,"values":[{"label":"Documents","value":12},{"label":"Media","value":28},{"label":"Backups","value":36},{"label":"Free","value":24}]}])")));
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY(root);
    auto *plot = root->findChild<QQuickItem *>(QStringLiteral("chartPlot"));
    QVERIFY(plot);
    const auto points = root->property("points").toList();
    QCOMPARE(points.size(), 4);
    const auto image = p.window.grabWindow();
    QVERIFY(!image.isNull());
    const qreal pixelScale = qreal(image.width()) / p.window.width();
    const auto center = plot->mapToScene(QPointF(plot->width() / 2, plot->height() / 2));
    const auto radius = qMin(plot->width(), plot->height()) * .36;
    a2ui::quick::data::ChartGeometry colors;
    const auto base = root->property("palette").value<QObject *>()->property("base").value<QColor>();
    for (int i = 0; i < points.size(); ++i) {
        const auto point = points[i].toMap();
        for (const double fraction : {.15, .5, .85}) {
            const auto angle = (point.value(QStringLiteral("start")).toDouble() + point.value(QStringLiteral("sweep")).toDouble() * fraction) * std::acos(-1.) / 180;
            const auto sample = (center + QPointF(std::cos(angle), std::sin(angle)) * radius) * pixelScale;
            const auto pixel = image.pixelColor(qRound(sample.x()), qRound(sample.y()));
            const auto expected = colors.color(i, base);
            QVERIFY2(qAbs(pixel.red() - expected.red()) + qAbs(pixel.green() - expected.green()) + qAbs(pixel.blue() - expected.blue()) < 12,
                     qPrintable(QStringLiteral("Slice %1 missing at %2 degrees: %3 expected %4").arg(i).arg(angle * 180 / std::acos(-1.)).arg(pixel.name(), expected.name())));
        }
    }
}
void DataUiTest::progressGeometry()
{
    Pipeline p;
    installData(p);
    p.process(dataSurface(components(R"([{"id":"root","component":"Stack","direction":"column","children":["linear","circle"]},{"id":"linear","component":"Progress","value":72,"label":"Complete"},{"id":"circle","component":"Progress","circular":true,"value":72,"label":"Inspecting"}])")));
    auto *linear = p.item(QStringLiteral("linear"));
    auto *circle = p.item(QStringLiteral("circle"));
    QVERIFY(linear && circle);
    auto *fill = linear->findChild<QQuickItem *>(QStringLiteral("progressFill"));
    auto *track = linear->findChild<QQuickItem *>(QStringLiteral("progressTrack"));
    auto *ring = circle->findChild<QQuickItem *>(QStringLiteral("progressRing"));
    auto *label = circle->findChild<QQuickItem *>(QStringLiteral("progressLabel"));
    QVERIFY(fill && track && ring && label);
    QVERIFY(!p.window.grabWindow().isNull());
    QVERIFY(qAbs(fill->width() / track->width() - .72) < .001);
    QCOMPARE(fill->x(), 0.);
    QVERIFY(label->mapToScene(QPointF()).y() >= ring->mapToScene(QPointF(0, ring->height())).y() + 3);
    const auto image = p.window.grabWindow();
    const qreal pixelScale = qreal(image.width()) / p.window.width();
    const auto at = track->mapToScene(QPointF(track->width() * .25, track->height() / 2)) * pixelScale;
    const auto remaining = track->mapToScene(QPointF(track->width() * .9, track->height() / 2)) * pixelScale;
    const auto palette = linear->property("palette").value<QObject *>();
    QCOMPARE(image.pixelColor(qRound(at.x()), qRound(at.y())), palette->property("highlight").value<QColor>());
    QVERIFY(image.pixelColor(qRound(remaining.x()), qRound(remaining.y())) != palette->property("highlight").value<QColor>());
}
void DataUiTest::progressPolish()
{
    Pipeline p;
    installData(p);
    p.window.resize(240, 200);
    p.process(dataSurface(components(R"([{"id":"root","component":"Progress","circular":true,"indeterminate":true,"label":"Inspecting"}])")));
    p.surface->setSize(QSizeF(240, 200));
    auto *root = p.item(QStringLiteral("root"));
    QVERIFY(root);
    auto *ring = root->findChild<QQuickItem *>(QStringLiteral("progressRing"));
    QVERIFY(ring);
    QSignalSpy rendered(&p.window, &QQuickWindow::frameSwapped);
    QTRY_VERIFY_WITH_TIMEOUT(rendered.size() >= 3, 30000);
    QSignalSpy angles(root, SIGNAL(angleChanged()));
    QSignalSpy rotations(ring, &QQuickItem::rotationChanged);
    QVERIFY(angles.isValid());
    QVERIFY(rotations.isValid());
    int frames = 0;
    int scheduled = 0;
    const auto connection = connect(&p.window, &QQuickWindow::afterAnimating, &p.engine, [&] {
        ++frames;
    });
    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < 1000) {
        QTest::qWait(10);
        if (QQuickTest::qIsPolishScheduled(ring)) ++scheduled;
    }
    disconnect(connection);
    qInfo() << "progress frames" << frames << "pending polish samples" << scheduled;
    QVERIFY(frames >= 2);
    QVERIFY(angles.size() >= 2);
    QCOMPARE(scheduled, 0);
    QVERIFY(rotations.size() >= 2);
    QCOMPARE(ring->rotation(), root->property("angle").toReal());
}
void DataUiTest::chartStartupUpdate()
{
    Pipeline p;
    installData(p);
    p.processor->processMessages(dataSurface(components(R"([{"id":"root","component":"LineChart","series":{"@path":"/series"}}])"),
        json(R"({"series":[{"name":"North","points":[{"x":0,"y":420},{"x":1,"y":390},{"x":2,"y":null},{"x":3,"y":470},{"x":4,"y":410}]}]})")));
    p.surface->setWidth(390);
    settle();
    QVERIFY(!p.window.grabWindow().isNull());
    p.processor->processMessages(json(R"({"version":"1.0","updateDataModel":{"surfaceId":"s","path":"/series/0/points/2/y","value":405}})"));
    for (const int width : {720, 390, 950, 420}) {
        p.window.resize(width, 600);
        p.surface->setWidth(width);
        settle();
        auto *root = p.item(QStringLiteral("root"));
        QVERIFY(root);
        auto *renderer = root->findChild<QQuickItem *>(QStringLiteral("chartRenderer"));
        QVERIFY(renderer);
        const auto geometry = root->property("geometry").toMap();
        const auto segments = geometry.value(QStringLiteral("segments")).toList();
        QCOMPARE(segments.size(), 4);
        a2ui::quick::data::ChartGeometry colors;
        const auto base = root->property("palette").value<QObject *>()->property("base").value<QColor>();
        const auto expected = colors.color(0, base);
        const auto segmentsDrawn = [&] {
            const auto image = p.window.grabWindow();
            if (image.isNull()) return false;
            if (image.size() != p.window.size() * p.window.devicePixelRatio()) return false;
            const qreal pixelScale = qreal(image.width()) / p.window.width();
            for (const auto &value : segments) {
                const auto segment = value.toMap();
                const auto middle = renderer->mapToScene(QPointF(
                    (segment.value(QStringLiteral("x1")).toDouble() + segment.value(QStringLiteral("x2")).toDouble()) / 2 * renderer->width(),
                    (segment.value(QStringLiteral("y1")).toDouble() + segment.value(QStringLiteral("y2")).toDouble()) / 2 * renderer->height())) * pixelScale;
                const QPoint center(qRound(middle.x()), qRound(middle.y()));
                if (!image.rect().contains(QRect(center - QPoint(3, 3), QSize(7, 7)))) return false;
                bool drawn = false;
                for (int dy = -3; dy <= 3; ++dy) for (int dx = -3; dx <= 3; ++dx) {
                    const auto pixel = image.pixelColor(center + QPoint(dx, dy));
                    drawn |= qAbs(pixel.red() - expected.red()) + qAbs(pixel.green() - expected.green()) + qAbs(pixel.blue() - expected.blue()) < 30;
                }
                if (!drawn) return false;
            }
            return true;
        };
        QTRY_VERIFY2_WITH_TIMEOUT(segmentsDrawn(), "Line segment missing after a resize and data update", 30000);
    }
}

void DataUiTest::chartHeadroom()
{
    for (const bool negative : {false, true}) for (const auto *kind : {"BarChart", "LineChart"}) {
        Pipeline p;
        installData(p);
        auto definition = json(R"({"id":"root","component":"BarChart","stacked":true,"title":"Cash flow","series":[{"name":"First","points":[{"x":0,"y":12},{"x":1,"y":-4}]},{"name":"Second","points":[{"x":0,"y":28},{"x":1,"y":-6}]}]})");
        if (!negative) {
            auto series = definition.value(QStringLiteral("series")).toArray();
            for (int i = 0; i < series.size(); ++i) {
                auto entry = series[i].toObject();
                auto points = entry.value(QStringLiteral("points")).toArray();
                auto last = points[1].toObject();
                last.insert(QStringLiteral("y"), -last.value(QStringLiteral("y")).toDouble());
                points[1] = last;
                entry.insert(QStringLiteral("points"), points);
                series[i] = entry;
            }
            definition.insert(QStringLiteral("series"), series);
        }
        definition.insert(QStringLiteral("component"), QString::fromLatin1(kind));
        if (QString::fromLatin1(kind) == QLatin1String("LineChart")) definition.remove(QStringLiteral("stacked"));
        p.process(dataSurface({definition}));
        auto *root = p.item(QStringLiteral("root"));
        QVERIFY(root);
        auto *plot = root->findChild<QQuickItem *>(QStringLiteral("chartPlot"));
        QVERIFY(plot);
        QVERIFY(!p.window.grabWindow().isNull());
        const auto markers = namedItems(root, QStringLiteral("chartPoint"));
        QCOMPARE(markers.size(), root->property("points").toList().size());
        for (auto *point : markers) {
            const auto rect = point->mapRectToItem(plot, point->boundingRect());
            QVERIFY(rect.top() > 0);
            QVERIFY(rect.bottom() < plot->height());
            QVERIFY(rect.left() > 0);
            QVERIFY(rect.right() < plot->width());
        }
        const auto image = p.window.grabWindow();
        const qreal pixelScale = qreal(image.width()) / p.window.width();
        const auto base = root->property("palette").value<QObject *>()->property("base").value<QColor>();
        for (int x = 1; x < int(plot->width()) - 1; ++x) {
            const auto scene = plot->mapToScene(QPointF(x, 1)) * pixelScale;
            QCOMPARE(image.pixelColor(qRound(scene.x()), qRound(scene.y())), base);
        }
    }
}
void DataUiTest::basicFonts()
{
    const auto files = QDir(QStringLiteral(A2UI_SOURCE_DIR "/third_party/a2ui/catalogs/basic/v1/examples")).entryList({QStringLiteral("*.json")}, QDir::Files);
    QCOMPARE(files.size(), 43);
    QSet<QString> types;
    for (const auto &file : files) {
        Pipeline p;
        QFile input(QStringLiteral(A2UI_SOURCE_DIR "/third_party/a2ui/catalogs/basic/v1/examples/") + file);
        QVERIFY(input.open(QIODevice::ReadOnly));
        p.process(QJsonDocument::fromJson(input.readAll()).object());
        QFont font = QGuiApplication::font();
        font.setPixelSize(23);
        p.surface->setProperty("font", font);
        for (auto *view : views(p.surface)) {
            auto *item = view->implementation();
            if (!item) continue;
            types.insert(item->property("a2uiType").toString());
            const auto effective = item->property("font");
            if (effective.canConvert<QFont>()) QCOMPARE(effective.value<QFont>().pixelSize(), 23);
        }
        QVERIFY(p.errors.isEmpty());
    }
    for (const auto *media : {"Video", "AudioPlayer"}) {
        Pipeline p;
        auto definition = json(R"({"id":"root","component":"Video","url":"https://invalid.example/media"})");
        definition.insert(QStringLiteral("component"), QString::fromLatin1(media));
        p.process(create({definition}));
        auto *item = p.item(QStringLiteral("root"));
        QVERIFY(item);
        QFont font = QGuiApplication::font();
        font.setPixelSize(23);
        p.surface->setProperty("font", font);
        QCOMPARE(item->property("font").value<QFont>().pixelSize(), 23);
        types.insert(QString::fromLatin1(media));
    }
    for (const auto *name : {"Text", "Button", "TextField", "Card", "Icon", "Tabs", "Modal", "Video", "AudioPlayer", "Divider", "Image", "List", "CheckBox", "ChoicePicker", "DateTimeInput", "Slider", "Row", "Column"})
        QVERIFY2(types.contains(QString::fromLatin1(name)), name);
}
QTEST_MAIN(DataUiTest)
