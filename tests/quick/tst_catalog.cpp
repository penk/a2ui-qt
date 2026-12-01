// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QJsonDocument>
#include "pipeline.h"
#include <catalogsample.h>
#include <quick/registry/a2uicatalog.h>
#include <QFile>
#include <QQmlContext>
using namespace quicktest;
using a2ui::quick::contract::Node;
#include "tst_catalog.h"

void CatalogTest::initTestCase() { QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"), 13)); }

void CatalogTest::init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }

void CatalogTest::generatedCatalog() {
        A2uiCatalog catalog; catalogsample::registerComponents(catalog);
        const auto document = catalog.generatedDocument();
        QCOMPARE(QJsonDocument(document).toJson(), QJsonDocument(catalogsample::document()).toJson());
        SchemaValidator validator; const auto registry = SchemaRegistry::bundled();
        const auto schema = QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"catalog_definition.json")).object();
        const auto issues = validator.validate(validator.compile(schema, registry), document);
        QVERIFY2(issues.isEmpty(), issues.isEmpty() ? "" : qPrintable(issues.first().message));
        QCOMPARE(catalog.build().api().components().size(), 2);
        QVERIFY(!catalog.addComponent(QStringLiteral("Climate"), {}, QUrl(QStringLiteral("qrc:/duplicate.qml"))));
        QVERIFY(catalog.lastError().contains(QStringLiteral("Duplicate")));
        QVERIFY(!catalog.addComponent(QStringLiteral("Surface"), {}, QUrl(QStringLiteral("qrc:/reserved.qml"))));
        QVERIFY(!catalog.addComponent(QStringLiteral("Remote"), {}, QUrl(QStringLiteral("https://example.test/control.qml"))));
        QVERIFY(!catalog.addComponent(QStringLiteral("Relative"), {}, QUrl(QStringLiteral("control.qml"))));
        QVERIFY(!catalog.addComponent(QStringLiteral("Invalid"), json(R"({"type":"bogus"})"), QUrl(QStringLiteral("qrc:/a.qml"))));
    }

void CatalogTest::mixedCatalogAndNativeEdit() {
        Pipeline p(false, {}, true);
        catalogsample::install(*p.processor, &p.engine);
        p.process(create(components(R"([{"id":"root","component":"Column","children":["climate","energy"]},{"id":"climate","component":"Climate","@catalogId":"urn:a2ui-qt:sample:hmi:1","setpoint":{"@path":"/temperature"},"confirm":{"event":{"name":"comfort"}}},{"id":"energy","component":"Energy","@catalogId":"urn:a2ui-qt:sample:hmi:1","level":76}])"), {{"temperature",21.5}}));
        QVERIFY(p.item(QStringLiteral("climate"))); QVERIFY(p.item(QStringLiteral("energy"))); QVERIFY(p.errors.isEmpty());
        auto *plus = p.item(QStringLiteral("climate"))->findChild<QQuickItem *>(QStringLiteral("climatePlus")); QVERIFY(plus);
        QTest::mouseClick(&p.window, Qt::LeftButton, {}, plus->mapToScene(QPointF(plus->width()/2,plus->height()/2)).toPoint()); settle();
        QCOMPARE(p.model()->dataModel().jsonSnapshot().toObject().value(QStringLiteral("temperature")).toDouble(),22.);
        auto *confirm = p.item(QStringLiteral("climate"))->findChild<QQuickItem *>(QStringLiteral("climateConfirm")); QVERIFY(confirm);
        QTest::mouseClick(&p.window, Qt::LeftButton, {}, confirm->mapToScene(QPointF(40,18)).toPoint()); settle();
        QCOMPARE(p.actions.size(),1); QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }

void CatalogTest::localSchemaAndClosedProps() {
    A2uiCatalog catalog; catalog.setCatalogId(QStringLiteral("urn:test:closed"));
    QVERIFY(catalog.addComponent(QStringLiteral("Tile"), json(R"({"type":"object","properties":{"label":{"$ref":"#/$defs/Label"}},"$defs":{"Label":{"type":"string"}},"required":["label"],"additionalProperties":false})"), QUrl(QStringLiteral("qrc:/unused.qml"))));
    const auto built=catalog.build();
    PayloadValidator validator(built);
    const auto component=json(R"({"id":"root","component":"Tile","label":"hello","@catalogId":"urn:test:closed"})");
    validator.validateComponent(component);
    auto invalid=component; invalid.insert(QStringLiteral("label"),42);
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError,validator.validateComponent(invalid));
    invalid=component; invalid.insert(QStringLiteral("unexpected"),true);
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError,validator.validateComponent(invalid));
}

void CatalogTest::qmlCatalogRegistration() {
    Pipeline p;
    QQmlComponent component(&p.engine);
    component.setData(R"(import QtQml
import A2UI
A2uiCatalog {
    catalogId: "urn:test:qml"
    Component.onCompleted: {
        if (!addComponent("QmlTile", {type: "object", properties: {level: {$ref: "common_types.json#/$defs/DynamicNumber"}}, required: ["level"]}, "qrc:/hmi/adapters/EnergyAdapter.qml"))
            throw new Error(lastError)
    }
})",QUrl(QStringLiteral("qrc:/qml-registration.qml")));
    QVERIFY2(component.isReady(),qPrintable(component.errorString()));
    std::unique_ptr<QObject> object(component.create());
    auto *catalog=qobject_cast<A2uiCatalog *>(object.get()); QVERIFY(catalog);
    QVERIFY2(catalog->install(*p.processor, ImplementationRegistry::forEngine(&p.engine)), qPrintable(catalog->lastError()));
    p.process(create(components(R"([{"id":"root","component":"QmlTile","@catalogId":"urn:test:qml","level":65}])")));
    QVERIFY(p.item(QStringLiteral("root"))); QCOMPARE(p.item(QStringLiteral("root"))->property("value").toDouble(),65.);
    QVERIFY(p.errors.isEmpty()); QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
}
void CatalogTest::popupAndTabs() {
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Modal","trigger":"open","content":"tabs"},{"id":"open","component":"Button","child":"label","action":{"event":{"name":"open"}}},{"id":"label","component":"Text","text":"Open"},{"id":"tabs","component":"Tabs","tabs":[{"title":"Edit","child":"field"},{"title":"Watch","child":"video"}]},{"id":"field","component":"TextField","label":"Inside","value":{"@path":"/value"}},{"id":"video","component":"Video","url":"https://example.test/movie.mp4"}])"),{{"value","initial"}}));
    QVERIFY(p.click(QStringLiteral("open"))); settle();
    auto *dialog=p.item(QStringLiteral("root"))->property("popup").value<QObject *>(); QVERIFY(dialog);
    QTRY_VERIFY(dialog->property("opened").toBool());
    QVERIFY(p.input(QStringLiteral("field"),QStringLiteral("edited")));
    p.item(QStringLiteral("tabs"))->setProperty("selectedIndex",1); settle();
    QVERIFY(p.node(QStringLiteral("video"))->hasContents());
    QVERIFY(dialog->property("opened").toBool());
    p.item(QStringLiteral("tabs"))->setProperty("selectedIndex",0); settle();
    QVERIFY(p.item(QStringLiteral("field")));
    QCOMPARE(p.item(QStringLiteral("field"))->property("input").value<QQuickItem *>()->property("text").toString(),QStringLiteral("edited"));
    QVERIFY(p.errors.isEmpty()); QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
}
QTEST_MAIN(CatalogTest)
