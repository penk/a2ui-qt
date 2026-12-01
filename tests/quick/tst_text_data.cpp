// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include "mocksource.h"
#include "textaudit.h"
#include <catalogsample.h>
#include <QAtomicInteger>
#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QQmlNetworkAccessManagerFactory>
#include <QTemporaryDir>
#include <QTimer>

using namespace quicktest;
namespace {
class DeniedTextReply final : public QNetworkReply {
public:
    DeniedTextReply(const QNetworkRequest &request, QObject *parent) : QNetworkReply(parent) {
        setRequest(request);
        setUrl(request.url());
        open(QIODevice::ReadOnly);
        setError(ContentAccessDenied, QStringLiteral("Test denies text resources"));
        setFinished(true);
        QTimer::singleShot(0, this, [this] { emit finished(); });
    }
    void abort() override {}
    qint64 readData(char *, qint64) override { return -1; }
};
class TextNetworkFactory final : public QQmlNetworkAccessManagerFactory {
public:
    QAtomicInteger<int> requests = 0;
    class Manager final : public QNetworkAccessManager {
    public:
        Manager(QAtomicInteger<int> *requests, QObject *parent) : QNetworkAccessManager(parent), m_requests(requests) {}
    protected:
        QNetworkReply *createRequest(Operation operation, const QNetworkRequest &request, QIODevice *data) override {
            if (request.url().scheme() == QLatin1String("qrc"))
                return QNetworkAccessManager::createRequest(operation, request, data);
            m_requests->fetchAndAddRelaxed(1);
            return new DeniedTextReply(request, this);
        }
    private:
        QAtomicInteger<int> *m_requests;
    };
    QNetworkAccessManager *create(QObject *parent) override { return new Manager(&requests, parent); }
};
}

class TextDataTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"), 13)); }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void allComponents_data() {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("variant");
        QTest::addColumn<QString>("display");
        const auto types = Catalog::basic().api().components().keys();
        QCOMPARE(types.size(), 18);
        for (const auto &type : types) {
            // modalContent() covers Modal: MockView resizes wrapping text inside
            // its own implicit-size notification, which the real view does not.
            if (type == QLatin1String("Modal")) continue;
            if (type == QLatin1String("ChoicePicker")) {
                for (const auto &variant : {QStringLiteral("multipleSelection"), QStringLiteral("mutuallyExclusive")})
                    for (const auto &display : {QStringLiteral("checkbox"), QStringLiteral("chips")})
                        QTest::newRow(qPrintable(type + variant + display)) << type << variant << display;
            } else if (type == QLatin1String("TextField")) {
                for (const auto &variant : {QStringLiteral("shortText"), QStringLiteral("longText"), QStringLiteral("obscured"), QStringLiteral("number")})
                    QTest::newRow(qPrintable(type + variant)) << type << variant << QString{};
            } else {
                QTest::newRow(qPrintable(type)) << type << QString{} << QString{};
            }
        }
        QTest::newRow("sample-Climate") << QStringLiteral("Climate") << QString{} << QString{};
        QTest::newRow("sample-Energy") << QStringLiteral("Energy") << QString{} << QString{};
    }
    void allComponents() {
        // Guards every agent-facing text sink, including invisible placeholders,
        // validation messages, choice variants and popup content. Removing a
        // PlainText/contentItem override must fail this tree walk (or survival).
        QFETCH(QString, type);
        QFETCH(QString, variant);
        QFETCH(QString, display);
        QTemporaryDir directory;
        const auto imagePath = directory.filePath(QStringLiteral("HOSTILEMARKER.png"));
        QImage pixel(12, 12, QImage::Format_ARGB32);
        pixel.fill(Qt::green);
        QVERIFY(pixel.save(imagePath));
        const auto payload = QStringLiteral("HOSTILEMARKER <b>bold</b> &raw <img src=\"%1\"><img src=\"https://agent.invalid/HOSTILEMARKER.png\">")
            .arg(QUrl::fromLocalFile(imagePath).toString());
        MockSource source(type), child(QStringLiteral("Text"), QStringLiteral("child"));
        child.values = {{QStringLiteral("text"), payload}, {QStringLiteral("label"), payload}};
        source.list.entries.append({QStringLiteral("child"), &child});
        const auto childValue = QVariant::fromValue<NodeSource *>(&child);
        // All free-text string slots are hostile, even on implementations that
        // do not consume a given slot. Closed enum selectors stay valid so their
        // real display branches are constructed rather than skipped.
        source.values = {{QStringLiteral("text"), payload}, {QStringLiteral("label"), payload},
            {QStringLiteral("placeholder"), payload}, {QStringLiteral("title"), payload},
            {QStringLiteral("description"), payload}, {QStringLiteral("url"), payload},
            {QStringLiteral("posterUrl"), payload}, {QStringLiteral("name"), payload},
            {QStringLiteral("child"), childValue}, {QStringLiteral("trigger"), childValue},
            {QStringLiteral("content"), childValue}, {QStringLiteral("min"), 0}, {QStringLiteral("max"), 10},
            {QStringLiteral("setpoint"), 21.5}, {QStringLiteral("level"), 76}, {QStringLiteral("status"), QStringLiteral("ready")},
            {QStringLiteral("action"), true}, {QStringLiteral("confirm"), true},
            {QStringLiteral("enableDate"), true}, {QStringLiteral("enableTime"), true},
            {QStringLiteral("children"), QVariant::fromValue<QAbstractItemModel *>(&source.list)},
            {QStringLiteral("tabs"), QVariantList{QVariantMap{{QStringLiteral("title"), payload}, {QStringLiteral("child"), childValue}}}},
            {QStringLiteral("options"), QVariantList{QVariantMap{{QStringLiteral("label"), payload}, {QStringLiteral("value"), payload}}}},
            {QStringLiteral("validationErrors"), QStringList{payload}},
            {QStringLiteral("validationResults"), QVariantList{QVariantMap{{QStringLiteral("valid"), false},
                {QStringLiteral("severity"), QStringLiteral("warning")}, {QStringLiteral("message"), payload}}}}};
        if (!variant.isEmpty()) source.values.insert(QStringLiteral("variant"), variant);
        if (!display.isEmpty()) source.values.insert(QStringLiteral("displayStyle"), display);
        source.values.insert(QStringLiteral("value"), type == QLatin1String("CheckBox") ? QVariant(true)
            : type == QLatin1String("ChoicePicker") ? QVariant(QStringList{})
            : type == QLatin1String("TextField") || type == QLatin1String("DateTimeInput") ? QVariant(payload) : QVariant(5));
        if (type == QLatin1String("DateTimeInput")) {
            source.values.insert(QStringLiteral("min"), payload);
            source.values.insert(QStringLiteral("max"), payload);
        }
        Node node(&source);
        TextNetworkFactory network;
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(A2UI_QML_DIR));
        engine.setNetworkAccessManagerFactory(&network);
        catalogsample::install(&engine);
        QQmlComponent component(&engine);
        if (type == QLatin1String("Climate") || type == QLatin1String("Energy"))
            component.loadUrl(QUrl(QStringLiteral("qrc:/hmi/adapters/%1Adapter.qml").arg(type)));
        else component.loadUrl(QUrl(QStringLiteral("qrc:/qt/qml/A2UI/Basic/%1.qml").arg(type)));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        MockFactory factory(&engine);
        QQuickWindow window;
        window.resize(640, 600);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{QStringLiteral("node"), QVariant::fromValue(&node)}}));
        auto *root = qobject_cast<QQuickItem *>(object.get());
        QVERIFY2(root, qPrintable(component.errorString()));
        root->setParentItem(window.contentItem());
        ViewContext::get(root)->setFactory(&factory);
        root->setSize({500, 400});
        window.show();
        settle();
        QVERIFY(!window.grabWindow().isNull());
        auto failures = auditAgentText(payload, QStringLiteral("HOSTILEMARKER"));
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
        QCOMPARE(network.requests.loadRelaxed(), 0);
        if (type == QLatin1String("TextField")) {
            source.set(QStringLiteral("value"), QString{});
            settle();
            const auto placeholders = root->findChildren<QQuickItem *>(QStringLiteral("plainPlaceholder"));
            QVERIFY(!placeholders.isEmpty());
            QCOMPARE(placeholders.first()->property("text").toString(), payload);
            failures = auditAgentText(payload, QStringLiteral("HOSTILEMARKER"));
            QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
        }
    }
    void modalContent() {
        const auto payload = QStringLiteral("HOSTILEMARKER <b>bold</b> &raw <img src=\"https://agent.invalid/HOSTILEMARKER.png\"> ")
            + QStringLiteral("wrapping words ").repeated(40);
        Pipeline p;
        p.process(create(QJsonArray{
            QJsonObject{{"id", "root"}, {"component", "Modal"}, {"trigger", "open"}, {"content", "body"}},
            QJsonObject{{"id", "open"}, {"component", "Text"}, {"text", payload}},
            QJsonObject{{"id", "body"}, {"component", "Text"}, {"text", payload}}}));
        auto *popup = p.item(QStringLiteral("root"))->property("popup").value<QObject *>();
        QVERIFY(popup && QMetaObject::invokeMethod(popup, "open"));
        settle();
        QTRY_VERIFY(popup->property("opened").toBool());
        int matched = 0;
        const auto failures = auditAgentText(payload, QStringLiteral("HOSTILEMARKER"), &matched);
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
        QVERIFY(matched >= 2);
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join(QLatin1Char('\n'))));
    }
    void checkboxNativeStateAndAccessibility() {
        // Replacing text presentation must leave the native indicator, focus,
        // checked state, user write path and full accessible name intact.
        const auto label = QStringLiteral("A <b> &raw");
        Pipeline p;
        p.process(create(QJsonArray{QJsonObject{{"id", "root"}, {"component", "CheckBox"},
            {"label", label}, {"value", QJsonObject{{"@path", "/checked"}}}}}, QJsonObject{{"checked", false}}));
        auto *control = p.item(QStringLiteral("root"))->property("control").value<QQuickItem *>();
        QVERIFY(control);
        auto *indicator = control->property("indicator").value<QQuickItem *>();
        QVERIFY(indicator && indicator->width() > 0 && indicator->height() > 0);
        auto *accessible = QAccessible::queryAccessibleInterface(control);
        QVERIFY(accessible);
        QCOMPARE(accessible->text(QAccessible::Name), label);
        control->forceActiveFocus();
        QTest::keyClick(&p.window, Qt::Key_Space);
        QVERIFY(control->hasActiveFocus());
        QVERIFY(control->property("checked").toBool());
        QCOMPARE(control->property("indicator").value<QQuickItem *>(), indicator);
        QVERIFY(p.model()->dataModel().jsonSnapshot().toObject().value(QStringLiteral("checked")).toBool());
        auto *text = control->property("contentItem").value<QQuickItem *>();
        QVERIFY(text);
        QCOMPARE(text->property("text").toString(), label);
        QCOMPARE(text->property("textFormat").toInt(), 0);
    }
    void tabsSurviveMarkup() {
        // Exact crash path: native IconLabel previously parsed this with no QML
        // context. No escaping or mnemonic rewriting is allowed in the fix.
        Pipeline p;
        const auto text = QStringLiteral("<img src=\"file:///x.png\"> &raw <b>");
        p.process(create(QJsonArray{
            QJsonObject{{"id", "root"}, {"component", "Tabs"}, {"tabs", QJsonArray{QJsonObject{{"title", text}, {"child", "body"}}}}},
            QJsonObject{{"id", "body"}, {"component", "Text"}, {"text", "Body"}}}));
        QVERIFY(p.item(QStringLiteral("root")));
        QVERIFY(!p.window.grabWindow().isNull());
        bool found = false;
        // Repeater delegates are visual, not QObject, descendants.
        QList<QQuickItem *> pending{p.item(QStringLiteral("root"))};
        while (!pending.isEmpty()) {
            auto *item = pending.takeLast();
            pending.append(item->childItems());
            if (item->property("text").toString() != text || item->metaObject()->indexOfProperty("textFormat") < 0) continue;
            QCOMPARE(item->property("textFormat").toInt(), 0);
            found = true;
        }
        QVERIFY(found);
    }
};
QTEST_MAIN(TextDataTest)
#include "tst_text_data.moc"
