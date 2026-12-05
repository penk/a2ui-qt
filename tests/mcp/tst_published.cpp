// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "bindinghelpers.h"

namespace {
const QString publishedId = QStringLiteral("https://a2ui.org/specification/v1_0/catalogs/mcp/catalog.json");
QJsonObject call(QString name, QJsonObject args)
{
    return { { QStringLiteral("@call"), name }, { QStringLiteral("catalogId"), publishedId },
        { QStringLiteral("args"), args } };
}
void install(BindingFixture &f)
{
    f.processor.addCatalog(f.binding->createPublishedCatalog());
    f.remove();
    f.processor.processMessages(uiCreate(QStringLiteral("s")));
    f.errorLease
        = f.surface()->errors().subscribe([&f](const A2uiErrorInfo &error) { f.errors.append(error); });
}
}
class PublishedTest : public QObject {
    Q_OBJECT
private slots:
    void signatures()
    {
        BindingFixture f;
        const auto catalog = f.binding->createPublishedCatalog();
        QCOMPARE(catalog.api().id(), publishedId);
        QCOMPARE(catalog.api().protocolVersion(), QStringLiteral("1.0"));
        QCOMPARE(catalog.api().functions().keys(), f.binding->createCatalog().api().functions().keys());
        QCOMPARE(catalog.api().functions().size(), 5);
        QCOMPARE(catalog.api().components().keys(), QStringList { QStringLiteral("McpApp") });
        QFile file(QStringLiteral(A2UI_MCP_PUBLISHED_CATALOG));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto original = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(catalog.api().document().value(QStringLiteral("functions")),
            original.value(QStringLiteral("functions")));
        auto expected = original.value(QStringLiteral("components"))
                            .toObject()
                            .value(QStringLiteral("McpApp"))
                            .toObject();
        auto actual = catalog.api()
                          .document()
                          .value(QStringLiteral("components"))
                          .toObject()
                          .value(QStringLiteral("McpApp"))
                          .toObject();
        expected.remove(QStringLiteral("description"));
        actual.remove(QStringLiteral("description"));
        QCOMPARE(actual, expected);
        for (const auto &name : catalog.api().functions().keys()) {
            QVERIFY(catalog.implementation(name));
            QVERIFY(*catalog.implementation(name));
            QCOMPARE(catalog.api().functions().value(name).allowedCallers, AllowedCallers::RendererOnly);
        }
        QCOMPARE(f.binding->createCatalog().api().id(), McpUiBinding::catalogId());
        QVERIFY(f.binding->createCatalog().api().components().isEmpty());
    }
    void explicitOptIn()
    {
        BindingFixture f;
        const auto query = call(QStringLiteral("transformData"),
            { { QStringLiteral("jmespath"), QStringLiteral("length(@)") },
                { QStringLiteral("data"), QJsonArray { 1, 2 } } });
        QVERIFY(f.data().resolveDynamicValue(query).failure);
        install(f);
        const auto result = f.data().resolveDynamicValue(query);
        QVERIFY(!result.failure);
        QCOMPARE(result.value, QJsonValue(2));
        QCOMPARE(f.wire->calls.size(), 0);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void allFiveFunctions()
    {
        BindingFixture f;
        install(f);
        f.allow();
        const auto tool = call(QStringLiteral("callMcpTool"),
            { { QStringLiteral("name"), QStringLiteral("echo") },
                { QStringLiteral("arguments"), QJsonObject {} },
                { QStringLiteral("targetDataPath"), QStringLiteral("/payload") } });
        const auto text = call(QStringLiteral("transformData"),
            { { QStringLiteral("jmespath"), QStringLiteral("text") }, { QStringLiteral("data"), tool } });
        const auto lines = call(QStringLiteral("split"),
            { { QStringLiteral("separator"), QStringLiteral("\n") }, { QStringLiteral("value"), text } });
        const auto captures = call(QStringLiteral("regexCapture"),
            { { QStringLiteral("pattern"), QStringLiteral("([a-z]+)") },
                { QStringLiteral("value"), lines } });
        const auto updates = call(QStringLiteral("transformData"),
            { { QStringLiteral("jmespath"), QStringLiteral("{\"/answer\": rows[0][0]}") },
                { QStringLiteral("data"), QJsonObject { { QStringLiteral("rows"), captures } } } });
        const auto expression
            = call(QStringLiteral("updateDataModel"), { { QStringLiteral("updates"), updates } });
        QVERIFY(f.data().resolveDynamicValue(expression).failure); // Writing during binding is refused.
        QCOMPARE(f.wire->calls.size(), 0);
        QVERIFY(f.surface()->dispatchAction({ { QStringLiteral("functionCall"), expression } },
            QStringLiteral("button"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture));
        QCOMPARE(f.wire->calls.size(), 1);
        f.wire->answerCall(0, toolReply(QStringLiteral("hello\nworld")));
        QTRY_COMPARE(f.data().get(u"/answer"), QJsonValue(QStringLiteral("hello")));
        QCOMPARE(f.data().get(u"/payload/text"), QJsonValue(QStringLiteral("hello\nworld")));
        QCOMPARE(f.binding->pendingOperations(), 0);
        QCOMPARE(f.client->pendingRequests(), 0);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void grantsAndActivation()
    {
        BindingFixture f;
        install(f);
        const auto expression
            = call(QStringLiteral("callMcpTool"), { { QStringLiteral("name"), QStringLiteral("echo") } });
        QVERIFY(f.data().resolveDynamicValue(expression).failure);
        QCOMPARE(f.wire->calls.size(), 0);
        f.allow();
        f.surface()->dispatchAction(
            { { QStringLiteral("functionCall"), expression } }, QStringLiteral("button"));
        QCOMPARE(f.wire->calls.size(), 0);
        QVERIFY(f.surface()->dispatchAction({ { QStringLiteral("functionCall"), expression } },
            QStringLiteral("button"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture));
        QCOMPARE(f.wire->calls.size(), 1);
        f.binding->close();
        QCOMPARE(f.client->pendingRequests(), 0);
        f.wire->answerCall(0);
        QCOMPARE(f.binding->pendingOperations(), 0);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void componentValidation()
    {
        BindingFixture f;
        PayloadValidator validator(f.binding->createPublishedCatalog());
        auto app = QJsonObject { { QStringLiteral("id"), QStringLiteral("root") },
            { QStringLiteral("component"), QStringLiteral("McpApp") },
            { QStringLiteral("htmlContent"), QStringLiteral("<script>unused</script>") },
            { QStringLiteral("title"),
                QJsonObject { { QStringLiteral("@path"), QStringLiteral("/title") } } },
            { QStringLiteral("allowedFunctions"),
                QJsonObject { { QStringLiteral("anything"), QJsonObject {} } } } };
        validator.validateComponent(app);
        app.remove(QStringLiteral("htmlContent"));
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.validateComponent(app));
    }
};
QTEST_GUILESS_MAIN(PublishedTest)
#include "tst_published.moc"
