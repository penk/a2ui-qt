// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include <QFile>
#include <QFontInfo>
#include <QTextDocument>
#include <QQmlIncubationController>
#include <QQmlProperty>
#include <QTimer>
#include <quick/contract/flexlayout.h>
#include <cmath>

using namespace quicktest;

namespace {
QQuickItem *instance(Pipeline &p, const QString &id, int index)
{
    const auto path = QStringLiteral("/items/%1").arg(index);
    for (auto *view : views(p.surface)) {
        auto *item = view->implementation();
        if (item && item->property("a2uiComponentId").toString() == id
            && item->property("a2uiDataPath").toString() == path)
            return item;
    }
    return nullptr;
}

bool hasGeometry(Pipeline &p, const QString &id, int index)
{
    auto *item = instance(p, id, index);
    return item && std::isfinite(item->width()) && std::isfinite(item->height())
        && item->width() > 0 && item->height() > 0;
}

QString plainText(QQuickItem *item)
{
    QTextDocument document;
    document.setMarkdown(item->property("text").toString());
    return document.toPlainText();
}
}

class ListHeightObserver : public QObject
{
    Q_OBJECT
public:
    QQuickItem *list = nullptr;
    QQuickItem *native = nullptr;
    int populatedMeasurements = 0;
    bool emptyPreferredHeight = false;
public slots:
    void measure()
    {
        if (native->property("contentHeight").toReal() > 0) {
            ++populatedMeasurements;
            emptyPreferredHeight |= list->implicitHeight() <= 0;
        }
    }
};

class ListTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QFontInfo(QFont(QStringLiteral("Sans Serif"))).family();
        QFont font(QStringLiteral("Helvetica Neue"));
        font.setPixelSize(13);
        QGuiApplication::setFont(font);
    }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void restaurantFinder_data();
    void restaurantFinder();
    void numericText();
    void preferredHeight_data() { streamedDelivery_data(); }
    void preferredHeight();
    void streamedDelivery_data();
    void streamedDelivery();
    void incubatedSurface_data();
    void incubatedSurface();
};

void ListTest::restaurantFinder_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<int>("initialWidth");
    for (const auto *name : {"rf-default", "rf-textonly", "rf-k-detail", "rf-k-rating",
                             "rf-k-link", "rf-k-button"})
        for (const int width : {0, 240, 390, 584, 720})
            QTest::newRow(qPrintable(QStringLiteral("%1-%2").arg(QString::fromLatin1(name)).arg(width)))
                << QString::fromLatin1(name) + QStringLiteral(".json") << width;
}

void ListTest::restaurantFinder()
{
    QFETCH(QString, fileName);
    QFETCH(int, initialWidth);
    QFile file(QStringLiteral(A2UI_SOURCE_DIR "/tests/quick/data/restaurant-finder/") + fileName);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    QCOMPARE(error.error, QJsonParseError::NoError);
    QVERIFY(document.isArray());

    Pipeline p;
    QQmlComponent sizing(&p.engine);
    sizing.setData(R"(
        import QtQuick
        QtObject {
            id: root
            required property Item target
            property real measuredHeight: 0
            property Binding measurement: Binding {
                target: root
                property: "measuredHeight"
                value: root.target.implicitHeight
                delayed: true
            }
            property Binding geometry: Binding {
                target: root.target
                property: "height"
                value: root.measuredHeight
            }
        }
    )", QUrl(QStringLiteral("qrc:/list-sizing.qml")));
    QVERIFY2(sizing.isReady(), qPrintable(sizing.errorString()));
    std::unique_ptr<QObject> sizeBinding;
    QString templateId;
    QSet<QString> textIds;
    for (const auto &message : document.array()) {
        const auto update = message.toObject().value(QStringLiteral("updateComponents")).toObject();
        for (const auto &value : update.value(QStringLiteral("components")).toArray()) {
            const auto component = value.toObject();
            const auto id = component.value(QStringLiteral("id")).toString();
            if (id == QLatin1String("item_list"))
                templateId = component.value(QStringLiteral("children")).toObject()
                                 .value(QStringLiteral("componentId")).toString();
            if (id == QLatin1String("card_details")) {
                textIds.clear();
                for (const auto &child : component.value(QStringLiteral("children")).toArray())
                    textIds.insert(child.toString());
            }
        }
        p.processor->processMessages(message);
        if (!sizeBinding && p.surface) {
            p.surface->setWidth(initialWidth);
            sizeBinding.reset(sizing.createWithInitialProperties({
                {QStringLiteral("target"), QVariant::fromValue(p.surface.data())}}));
            QVERIFY2(sizeBinding, qPrintable(sizing.errorString()));
        }
    }
    QVERIFY(!templateId.isEmpty());
    if (templateId == QLatin1String("template_name"))
        textIds = {templateId};
    const auto rows = p.model()->dataModel().jsonSnapshot().toObject()
                          .value(QStringLiteral("items")).toArray();
    QCOMPARE(rows.size(), 2);
    auto *list = p.item(QStringLiteral("item_list"));
    QVERIFY(list);
    if (initialWidth == 0) {
        QSignalSpy frame(&p.window, &QQuickWindow::frameSwapped);
        p.window.requestUpdate();
        QTRY_VERIFY_WITH_TIMEOUT(!frame.isEmpty(), 30000);
        p.surface->setWidth(584);
    }
    auto *view = list->property("view").value<QQuickItem *>();
    QVERIFY(view);
    QTRY_VERIFY2_WITH_TIMEOUT(list->height() > 0 && list->implicitHeight() > 0,
        qPrintable(QStringLiteral("List %1x%2, implicit %3x%4, contentHeight %5, count %6")
            .arg(list->width()).arg(list->height()).arg(list->implicitWidth())
            .arg(list->implicitHeight()).arg(view->property("contentHeight").toDouble())
            .arg(view->property("count").toInt())), 30000);
    QCOMPARE(view->property("count").toInt(), rows.size());
    const QMap<QString, QString> fields{
        {QStringLiteral("template_name"), QStringLiteral("name")},
        {QStringLiteral("template_detail"), QStringLiteral("detail")},
        {QStringLiteral("template_rating"), QStringLiteral("rating")},
        {QStringLiteral("template_link"), QStringLiteral("infoLink")},
        {QStringLiteral("book_now_text"), QString{}}
    };
    for (const int width : {720, 320, 900}) {
        p.window.resize(width, 600);
        p.surface->setWidth(width);
        for (int i = 0; i < rows.size(); ++i) {
            QVERIFY(QMetaObject::invokeMethod(view, "positionViewAtIndex", Q_ARG(int, i), Q_ARG(int, 0)));
            QTRY_VERIFY_WITH_TIMEOUT(hasGeometry(p, templateId, i), 2000);
            for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
                if (!textIds.contains(it.key())
                    && !(it.key() == QLatin1String("book_now_text")
                         && textIds.contains(QStringLiteral("template_book_button"))))
                    continue;
                QTRY_VERIFY_WITH_TIMEOUT(hasGeometry(p, it.key(), i), 2000);
                const auto expected = it.value().isEmpty() ? QStringLiteral("Book Now")
                    : rows[i].toObject().value(it.value()).toVariant().toString();
                QCOMPARE(plainText(instance(p, it.key(), i)), expected);
            }
        }
    }
    QVERIFY(p.errors.isEmpty());
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}

void ListTest::numericText()
{
    Pipeline p(false, {}, true);
    p.process(create(components(R"([
        {"id":"root","component":"Text","text":{"@path":"/rating"}}
    ])"), {{QStringLiteral("rating"), 4.8}}));
    auto *text = p.item(QStringLiteral("root"));
    QVERIFY(text);
    QCOMPARE(p.node(QStringLiteral("root"))->facade()->props().value(QStringLiteral("text")),
             QVariant(QStringLiteral("4.8")));
    QCOMPARE(plainText(text), QStringLiteral("4.8"));
    QTRY_VERIFY(text->width() > 0 && text->height() > 0);
    p.process(json(R"({"version":"1.0","updateDataModel":{
        "surfaceId":"s","path":"/rating","value":4.2}})"));
    QCOMPARE(plainText(text), QStringLiteral("4.2"));
    QVERIFY(p.errors.isEmpty());
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}

void ListTest::preferredHeight()
{
    QFETCH(QString, fileName);
    QFile file(QStringLiteral(A2UI_SOURCE_DIR "/tests/quick/data/restaurant-finder/") + fileName);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto messages = QJsonDocument::fromJson(file.readAll()).array();
    bool ok = false;
    const int requested = qEnvironmentVariableIntValue("A2UI_LIST_TRIALS", &ok);
    const int trials = ok ? requested : 1;
    QVERIFY(trials > 0);
    int failures = 0;
    for (int trial = 0; trial < trials; ++trial) {
        Pipeline p;
        ListHeightObserver observer;
        QString templateId;
        for (const auto &message : messages) {
            for (const auto &value : message.toObject().value(QStringLiteral("updateComponents"))
                                         .toObject().value(QStringLiteral("components")).toArray()) {
                const auto component = value.toObject();
                if (component.value(QStringLiteral("id")) == QLatin1String("item_list"))
                    templateId = component.value(QStringLiteral("children")).toObject()
                                     .value(QStringLiteral("componentId")).toString();
            }
            if (message.toObject().contains(QStringLiteral("updateDataModel"))) {
                observer.list = p.item(QStringLiteral("item_list"));
                QVERIFY(observer.list);
                observer.native = observer.list->property("view").value<QQuickItem *>();
                QVERIFY(observer.native);
                QCOMPARE(observer.native->property("count").toInt(), 0);
                QVERIFY(QQmlProperty(observer.native, QStringLiteral("contentHeight"))
                            .connectNotifySignal(&observer, SLOT(measure())));
            }
            p.process(message);
        }
        QTRY_VERIFY(observer.populatedMeasurements > 0);
        QVERIFY(!templateId.isEmpty());
        const auto rows = p.model()->dataModel().jsonSnapshot().toObject()
                              .value(QStringLiteral("items")).toArray();
        QCOMPARE(rows.size(), 2);
        for (int i = 0; i < rows.size(); ++i) {
            QVERIFY(QMetaObject::invokeMethod(observer.native, "positionViewAtIndex",
                                             Q_ARG(int, i), Q_ARG(int, 0)));
            QTRY_VERIFY(hasGeometry(p, templateId, i));
            QTRY_VERIFY(hasGeometry(p, QStringLiteral("template_name"), i));
            QCOMPARE(plainText(instance(p, QStringLiteral("template_name"), i)),
                     rows[i].toObject().value(QStringLiteral("name")).toString());
        }
        failures += observer.emptyPreferredHeight;
        QVERIFY(p.errors.isEmpty());
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    }
    qInfo().noquote() << QStringLiteral("%1: stale preferred height=%2/%3")
                            .arg(fileName).arg(failures).arg(trials);
    QCOMPARE(failures, 0);
}

void ListTest::streamedDelivery_data()
{
    QTest::addColumn<QString>("fileName");
    for (const auto *name : {"rf-default", "rf-textonly", "rf-k-detail", "rf-k-rating",
                             "rf-k-link", "rf-k-button"})
        QTest::newRow(name) << QString::fromLatin1(name) + QStringLiteral(".json");
}

void ListTest::streamedDelivery()
{
    QFETCH(QString, fileName);
    QFile file(QStringLiteral(A2UI_SOURCE_DIR "/tests/quick/data/restaurant-finder/") + fileName);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto messages = QJsonDocument::fromJson(file.readAll()).array();
    QVERIFY(!messages.isEmpty());
    QString templateId;
    for (const auto &message : messages) {
        for (const auto &value : message.toObject().value(QStringLiteral("updateComponents"))
                                     .toObject().value(QStringLiteral("components")).toArray()) {
            const auto component = value.toObject();
            if (component.value(QStringLiteral("id")) == QLatin1String("item_list"))
                templateId = component.value(QStringLiteral("children")).toObject()
                                 .value(QStringLiteral("componentId")).toString();
        }
    }
    QVERIFY(!templateId.isEmpty());
    bool ok = false;
    const int requested = qEnvironmentVariableIntValue("A2UI_LIST_TRIALS", &ok);
    const int trials = ok ? requested : 1;
    QVERIFY(trials > 0);
    int failures = 0;
    int late = 0;
    for (int trial = 0; trial < trials; ++trial) {
        int frames = 0;
        Pipeline p;
        p.engine.setIncubationController(p.window.incubationController());
        connect(&p.window, &QQuickWindow::afterAnimating, &p.engine, [&frames] { ++frames; });
        for (const auto &message : messages) {
            QEventLoop turn;
            QTimer::singleShot(5, &turn, [&p, &turn, &message] {
                p.processor->processMessages(message);
                if (p.surface) p.surface->setWidth(584);
                turn.quit();
            });
            turn.exec();
        }
        const auto ready = [&] {
            auto *list = p.item(QStringLiteral("item_list"));
            return list && list->height() > 0 && list->implicitHeight() > 0
                && hasGeometry(p, templateId, 0);
        };
        QElapsedTimer elapsed;
        elapsed.start();
        if (QTest::qWaitFor(ready, 30000)) {
            if (elapsed.elapsed() > 500) {
                ++late;
            }
        } else {
            ++failures;
            auto *list = p.item(QStringLiteral("item_list"));
            auto *view = list ? list->property("view").value<QQuickItem *>() : nullptr;
            qInfo() << "trial" << trial << "frames" << frames
                    << "incubating" << p.engine.incubationController()->incubatingObjectCount()
                    << "height" << (list ? list->height() : -1)
                    << "implicitHeight" << (list ? list->implicitHeight() : -1)
                    << "contentHeight" << (view ? view->property("contentHeight") : QVariant{})
                    << "contentY" << (view ? view->property("contentY") : QVariant{});
        }
        QVERIFY(p.errors.isEmpty());
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    }
    qInfo().noquote() << QStringLiteral("%1: failures=%2/%3 late=%4")
                            .arg(fileName).arg(failures).arg(trials).arg(late);
    QCOMPARE(failures, 0);
}

void ListTest::incubatedSurface_data()
{
    streamedDelivery_data();
}

void ListTest::incubatedSurface()
{
    QFETCH(QString, fileName);
    QFile file(QStringLiteral(A2UI_SOURCE_DIR "/tests/quick/data/restaurant-finder/") + fileName);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QQmlIncubationController controller;
    Pipeline p;
    p.engine.setIncubationController(&controller);
    disconnect(&p.processor->model(), &SurfaceGroupModel::surfaceAdded, &p.engine, nullptr);
    p.processor->processMessages(QJsonDocument::fromJson(file.readAll()).array());
    QVERIFY(p.model());
    p.listeners.push_back(p.model()->errors().subscribe([&p](const A2uiErrorInfo &error) {
        p.errors.append(serializeError(error));
    }));
    QQmlComponent component(&p.engine);
    component.setData(R"(
        import QtQuick
        import A2UI
        Item {
            id: root
            required property var model
            width: 584
            property real measuredHeight: 0
            height: measuredHeight
            Binding {
                target: root
                property: "measuredHeight"
                value: content.implicitHeight
                delayed: true
            }
            A2uiSurface {
                id: content
                anchors.fill: parent
                surface: root.model
            }
        }
    )", QUrl(QStringLiteral("qrc:/incubated-list.qml")));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    class Incubator : public QQmlIncubator {
    public:
        explicit Incubator(QQuickItem *parent) : QQmlIncubator(Asynchronous), parent(parent) {}
        QQuickItem *parent;
        QPointer<QQuickItem> root;
        void setInitialState(QObject *object) override {
            root = qobject_cast<QQuickItem *>(object);
            root->setParentItem(parent);
        }
    } incubator(p.window.contentItem());
    incubator.setInitialProperties({{QStringLiteral("model"), QVariant::fromValue(p.model())}});
    component.create(incubator);
    QElapsedTimer timer;
    timer.start();
    int slices = 0;
    int maximumPending = controller.incubatingObjectCount();
    while (controller.incubatingObjectCount() && timer.elapsed() < 5000) {
        controller.incubateFor(1);
        ++slices;
        maximumPending = qMax(maximumPending, controller.incubatingObjectCount());
        if (incubator.root) {
            for (auto *view : views(incubator.root)) {
                if (auto *item = view->implementation()) {
                    if (qobject_cast<a2ui::quick::contract::FlexLayout *>(item))
                        item->ensurePolished();
                    if (auto *list = item->property("view").value<QQuickItem *>())
                        list->ensurePolished();
                }
                view->ensurePolished();
            }
        }
        QCoreApplication::processEvents();
    }
    QCOMPARE(controller.incubatingObjectCount(), 0);
    QVERIFY2(incubator.isReady(), qPrintable(component.errorString()));
    std::unique_ptr<QObject> root(incubator.object());
    p.surface = root->findChild<A2uiSurface *>();
    QVERIFY(p.surface);
    QTRY_VERIFY_WITH_TIMEOUT(p.item(QStringLiteral("item_list")), 30000);
    auto *list = p.item(QStringLiteral("item_list"));
    QVERIFY(list);
    qInfo() << fileName << "slices" << slices << "maximumPending" << maximumPending
            << "height" << list->height() << "implicitHeight" << list->implicitHeight();
    QTRY_VERIFY_WITH_TIMEOUT(list->height() > 0, 30000);
    QTRY_VERIFY_WITH_TIMEOUT(list->implicitHeight() > 0, 30000);
    QVERIFY(p.item(QStringLiteral("template_name")));
    QCOMPARE(plainText(p.item(QStringLiteral("template_name"))), QStringLiteral("The Fancy Place"));
    QVERIFY(p.errors.isEmpty());
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}

QTEST_MAIN(ListTest)
#include "tst_list.moc"
