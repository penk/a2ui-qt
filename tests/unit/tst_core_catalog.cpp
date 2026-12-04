// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/catalog/catalog.h>
#include <core/datamodel/datacontext.h>
#include <core/processing/messageprocessor.h>
#include <core/resolution/node.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

using namespace a2ui;

static QJsonObject object(const char *json)
{
    return QJsonDocument::fromJson(json).object();
}
static QJsonObject call(QJsonValue value)
{
    return {{QStringLiteral("@call"), QStringLiteral("echo")},
            {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), value}}}};
}
static QJsonObject envelope(const QString &name, QJsonObject body)
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {name, body}};
}
static QJsonObject component(QJsonValue value)
{
    return {{QStringLiteral("id"), QStringLiteral("root")},
            {QStringLiteral("component"), QStringLiteral("Probe")},
            {QStringLiteral("value"), value}};
}
static QJsonObject document(QJsonValue valueSchema)
{
    auto doc = object(R"({"catalogId":"urn:test:values","protocolVersion":"1.0",
      "components":{"Probe":{"type":"object","properties":{"component":{"const":"Probe"}},
        "required":["component","value"],"additionalProperties":false}},
      "functions":{"echo":{"type":"object","returnType":"any","properties":{
        "@call":{"const":"echo"},"args":{"type":"object","required":["value"],"additionalProperties":false}},
        "required":["@call","args"]}}})");
    auto components = doc.value(QStringLiteral("components")).toObject();
    auto probe = components.value(QStringLiteral("Probe")).toObject();
    auto props = probe.value(QStringLiteral("properties")).toObject();
    props.insert(QStringLiteral("value"), valueSchema);
    probe.insert(QStringLiteral("properties"), props);
    components.insert(QStringLiteral("Probe"), probe);
    doc.insert(QStringLiteral("components"), components);
    auto functions = doc.value(QStringLiteral("functions")).toObject();
    auto echo = functions.value(QStringLiteral("echo")).toObject();
    props = echo.value(QStringLiteral("properties")).toObject();
    auto args = props.value(QStringLiteral("args")).toObject();
    args.insert(QStringLiteral("properties"), QJsonObject{{QStringLiteral("value"), valueSchema}});
    props.insert(QStringLiteral("args"), args);
    echo.insert(QStringLiteral("properties"), props);
    functions.insert(QStringLiteral("echo"), echo);
    functions.insert(QStringLiteral("formatString"), Catalog::basic().api().functions().value(QStringLiteral("formatString")).schema);
    doc.insert(QStringLiteral("functions"), functions);
    doc.insert(QStringLiteral("$defs"), object(R"({"anyFunction":{"oneOf":[
        {"$ref":"#/functions/echo"},{"$ref":"#/functions/formatString"}]}})"));
    return doc;
}
static QJsonObject unionSchema(bool reverse)
{
    auto alternatives = QJsonArray{
        object(R"({"allOf":[{"$ref":"common_types.json#/$defs/DynamicString"},{"maxLength":3}]})"),
        object(R"({"allOf":[{"$ref":"common_types.json#/$defs/DynamicNumber"},{"maximum":10}]})")};
    if (reverse) { const auto first = alternatives.at(0); alternatives[0] = alternatives.at(1); alternatives[1] = first; }
    return {{QStringLiteral("anyOf"), alternatives}};
}
static QJsonObject create(const QString &catalog, QJsonArray components = {}, QJsonObject data = {})
{
    QJsonObject body{{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("catalogId"), catalog}};
    if (!components.isEmpty()) body.insert(QStringLiteral("components"), components);
    if (!data.isEmpty()) body.insert(QStringLiteral("dataModel"), data);
    return envelope(QStringLiteral("createSurface"), body);
}
static QJsonObject update(QJsonArray components)
{
    return envelope(QStringLiteral("updateComponents"), {
        {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("components"), components}});
}

class CoreCatalogTest : public QObject {
    Q_OBJECT
private slots:
    void dynamicUnion_data();
    void dynamicUnion();
    void inlineDirectives_data();
    void inlineDirectives();
    void protocolEnvelopes();
    void authoredNames_data();
    void authoredNames();
    void missingRoot();
    void fragmentChecks();
    void numericBindingArguments();
};

void CoreCatalogTest::numericBindingArguments()
{
    const auto catalog = Catalog::basic();
    const auto original = catalog.api().document();
    const PayloadValidator validator(catalog);
    const QJsonObject binding{{QStringLiteral("@path"), QStringLiteral("/amount")}};
    MessageProcessor processor({catalog});
    processor.processMessages(create(catalog.api().id()));
    auto *surface = processor.model().surface(u"s");
    QVERIFY(surface);
    DataContext context(surface->dataModel(), {}, *surface);
    const auto evaluate = [&](const QString &name, QJsonObject args) {
        return context.resolveDynamicValue(QJsonObject{{QStringLiteral("@call"), name},
            {QStringLiteral("args"), args}});
    };
    for (const auto &name : {QStringLiteral("numeric"), QStringLiteral("formatNumber"),
                            QStringLiteral("formatCurrency"), QStringLiteral("pluralize")}) {
        QJsonObject args{{QStringLiteral("value"), binding}};
        if (name == QLatin1String("numeric")) args.insert(QStringLiteral("min"), 0);
        if (name == QLatin1String("formatCurrency")) args.insert(QStringLiteral("currency"), QStringLiteral("USD"));
        if (name == QLatin1String("pluralize")) {
            args.insert(QStringLiteral("zero"), QStringLiteral("zero"));
            args.insert(QStringLiteral("one"), QStringLiteral("one"));
            args.insert(QStringLiteral("other"), QStringLiteral("other"));
        }
        auto literal = args;
        literal.insert(QStringLiteral("value"), QStringLiteral("3"));
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.validateFunction(name, literal));
        for (const auto &input : {QJsonValue(QStringLiteral("")), QJsonValue(QStringLiteral("abc")),
                                 QJsonValue(QStringLiteral("0x1p4")), QJsonValue(QJsonValue::Null),
                                 QJsonValue(QJsonValue::Undefined)}) {
            surface->dataModel().set(JsonPointer::parse(u"/amount"), input);
            const auto result = evaluate(name, args);
            QVERIFY2(!result.failure, result.failure ? qPrintable(result.failure->message) : "");
            const QJsonValue expected = name == QLatin1String("numeric")
                ? QJsonValue(QJsonObject{{QStringLiteral("valid"), false}})
                : name == QLatin1String("pluralize") ? QJsonValue(QStringLiteral("other")) : QJsonValue(QString{});
            QCOMPARE(result.value, expected);
        }
    }
    surface->dataModel().set(JsonPointer::parse(u"/amount"), QStringLiteral(" 3 "));
    QCOMPARE(evaluate(QStringLiteral("formatString"), {{QStringLiteral("value"),
        QStringLiteral("${formatNumber(value: /amount, decimals: 2)}")}}).value, QJsonValue(QStringLiteral("3.00")));
    surface->dataModel().set(JsonPointer::parse(u"/amount"), QStringLiteral("bad"));
    QCOMPARE(evaluate(QStringLiteral("formatString"), {{QStringLiteral("value"),
        QStringLiteral("${formatNumber(value: /amount, decimals: 2)}")}}).value, QJsonValue(QString{}));
    QCOMPARE(catalog.api().document(), original);

    // A custom implementation with the same name and schema keeps its declared
    // DynamicNumber coercion, even when it uses the Basic Catalog's id.
    QJsonValue observed;
    const Catalog custom(catalog.api(), {{QStringLiteral("formatNumber"),
        [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult {
            observed = args.value(QStringLiteral("value"));
            return observed;
        }}});
    MessageProcessor customProcessor({custom});
    customProcessor.processMessages(create(custom.api().id()));
    auto *customSurface = customProcessor.model().surface(u"s");
    customSurface->dataModel().set(JsonPointer::parse(u"/amount"), QStringLiteral("bad"));
    DataContext customContext(customSurface->dataModel(), {}, *customSurface);
    const auto result = customContext.resolveDynamicValue(QJsonObject{{QStringLiteral("@call"), QStringLiteral("formatNumber")},
        {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), binding}}}});
    QVERIFY(!result.failure);
    QCOMPARE(observed, QJsonValue(0));
}

void CoreCatalogTest::dynamicUnion_data()
{
    QTest::addColumn<bool>("reverse");
    QTest::addColumn<bool>("reference");
    QTest::newRow("string-first") << false << false;
    QTest::newRow("number-first") << true << false;
    QTest::newRow("leaf-reference") << false << true;
    QTest::newRow("reversed-leaf-reference") << true << true;
}
void CoreCatalogTest::dynamicUnion()
{
    QFETCH(bool, reverse);
    QFETCH(bool, reference);
    auto doc = document(reference ? QJsonValue(object(R"({"$ref":"#/$defs/Value"})")) : QJsonValue(unionSchema(reverse)));
    if (reference) {
        auto definitions = doc.value(QStringLiteral("$defs")).toObject();
        definitions.insert(QStringLiteral("Value"), unionSchema(reverse));
        doc.insert(QStringLiteral("$defs"), definitions);
    }
    try {
        QJsonValue observed;
        int calls = 0;
        const Catalog catalog(CatalogApi::fromJson(doc), {
            {QStringLiteral("echo"), [&](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult {
                ++calls;
                observed = args.value(QStringLiteral("value"));
                return observed;
            }},
            {QStringLiteral("formatString"), [](const QJsonObject &args, FunctionInvocationContext &context) -> FunctionResult {
                return context.formatString(args.value(QStringLiteral("value")));
            }}});
        QCOMPARE(catalog.api().document(), doc);
        const PayloadValidator validator(catalog);
        for (const auto &bad : {QJsonValue(false), QJsonValue(QJsonArray{1}), QJsonValue(QStringLiteral("long")), QJsonValue(11)}) {
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.validateComponent(component(bad)));
            QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.validateFunction(u"echo", {{QStringLiteral("value"), bad}}));
        }
        QCOMPARE(validator.validateFunction(u"echo", {{QStringLiteral("value"), call(QJsonObject{{QStringLiteral("@path"), QStringLiteral("/value")}})}}),
                 QJsonObject({{QStringLiteral("value"), call(QJsonObject{{QStringLiteral("@path"), QStringLiteral("/value")}})}}));
        MessageProcessor processor({catalog});
        QList<QJsonObject> outbound;
        processor.setOutboundListener([&](QJsonObject message) { validateOutbound(message); outbound.append(message); });
        const QJsonObject binding{{QStringLiteral("@path"), QStringLiteral("/value")}};
        processor.processMessages(create(catalog.api().id(), {component(binding)}));
        auto *surface = processor.model().surface(u"s");
        QVERIFY(surface);
        NodeResolver resolver(*surface);
        QVERIFY(resolver.rootNode());
        QCOMPARE(resolver.rootNode()->props().value(QStringLiteral("value")).value<WritableBinding>().value,
                 QJsonValue(QJsonValue::Undefined));
        QVERIFY(outbound.isEmpty());
        DataContext context(surface->dataModel(), {}, *surface);
        for (const auto &value : {QJsonValue(7), QJsonValue(QStringLiteral("11")), QJsonValue(3.5)}) {
            surface->dataModel().set(JsonPointer::parse(u"/value"), value);
            QCOMPARE(resolver.rootNode()->props().value(QStringLiteral("value")).value<WritableBinding>().value, value);
            for (const auto &written : {value, QJsonValue(binding), QJsonValue(call(binding))}) {
                const auto result = context.resolveDynamicValue(call(written));
                QVERIFY2(!result.failure, qPrintable(result.failure ? result.failure->message + QString::fromUtf8(QJsonDocument(QJsonArray{written}).toJson(QJsonDocument::Compact)) : QString{}));
                QCOMPARE(result.value, value);
                QCOMPARE(observed, value);
            }
            const auto formatted = context.resolveDynamicValue(QJsonObject{
                {QStringLiteral("@call"), QStringLiteral("formatString")},
                {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), QStringLiteral("${echo(value:${/value})}")}}}});
            QVERIFY(!formatted.failure);
            QCOMPARE(observed, value);
        }
        const int before = calls;
        for (const auto &bad : {QJsonValue(false), QJsonValue(11), QJsonValue(QStringLiteral("long")), QJsonValue(binding)}) {
            surface->dataModel().set(JsonPointer::parse(u"/value"), bad);
            const auto result = context.resolveDynamicValue(call(binding));
            QVERIFY(result.failure);
            QCOMPARE(result.failure->code, QStringLiteral("EXPRESSION_ERROR"));
            QCOMPARE(resolver.rootNode()->props().value(QStringLiteral("value")).value<WritableBinding>().value, QJsonValue(QJsonValue::Null));
            QCOMPARE(calls, before);
        }
        QVERIFY(!outbound.isEmpty());
        surface->dataModel().set(JsonPointer::parse(u"/value"), 4);
        QCOMPARE(resolver.rootNode()->props().value(QStringLiteral("value")).value<WritableBinding>().value, QJsonValue(4));
    } catch (const A2uiError &error) {
        QFAIL(qPrintable(error.info().message));
    }
}
void CoreCatalogTest::inlineDirectives_data()
{
    QTest::addColumn<bool>("function");
    QTest::newRow("path") << false;
    QTest::newRow("call") << true;
}
void CoreCatalogTest::inlineDirectives()
{
    QFETCH(bool, function);
    const auto directive = function
        ? object(R"({"type":"object","properties":{"@call":{"const":"echo"},"args":{"type":"object","properties":{"value":{"type":"string"}},"required":["value"],"additionalProperties":false}},"required":["@call","args"],"additionalProperties":false})")
        : object(R"({"type":"object","properties":{"@path":{"type":"string"}},"required":["@path"],"additionalProperties":false})");
    auto doc = document(QJsonObject{{QStringLiteral("oneOf"), QJsonArray{object(R"({"type":"string"})"), directive}}});
    // The function's own argument stays a string so the call alternative is disjoint.
    auto functions = doc.value(QStringLiteral("functions")).toObject();
    auto echo = functions.value(QStringLiteral("echo")).toObject();
    auto props = echo.value(QStringLiteral("properties")).toObject();
    props.insert(QStringLiteral("args"), object(R"({"type":"object","properties":{"value":{"type":"string"}},"required":["value"],"additionalProperties":false})"));
    echo.insert(QStringLiteral("properties"), props);
    functions.insert(QStringLiteral("echo"), echo);
    doc.insert(QStringLiteral("functions"), functions);
    try {
        const Catalog catalog(CatalogApi::fromJson(doc), {{QStringLiteral("echo"), [](const QJsonObject &args, FunctionInvocationContext &) -> FunctionResult { return args.value(QStringLiteral("value")); }}});
        const auto written = function ? call(QStringLiteral("hello")) : QJsonObject{{QStringLiteral("@path"), QStringLiteral("/value")}};
        const PayloadValidator validator(catalog);
        validator.validateComponent(component(written));
        auto malformed = written;
        malformed.insert(QStringLiteral("extra"), true);
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.validateComponent(component(malformed)));
        QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.validateComponent(component(false)));
        MessageProcessor processor({catalog});
        processor.processMessages(create(catalog.api().id(), {component(written)}, {{QStringLiteral("value"), QStringLiteral("hello")}}));
        NodeResolver resolver(*processor.model().surface(u"s"));
        QVERIFY(resolver.rootNode());
        const auto value = resolver.rootNode()->props().value(QStringLiteral("value"));
        QCOMPARE(function ? value.value<ResolvedBinding>().value : value.value<WritableBinding>().value, QJsonValue(QStringLiteral("hello")));
    } catch (const A2uiError &error) {
        QFAIL(qPrintable(error.info().message));
    }
}
void CoreCatalogTest::protocolEnvelopes()
{
    auto doc = document(object(R"({"type":"string"})"));
    auto components = doc.value(QStringLiteral("components")).toObject();
    auto probe = components.value(QStringLiteral("Probe")).toObject();
    auto props = probe.value(QStringLiteral("properties")).toObject();
    for (const auto &name : {QStringLiteral("@checks"), QStringLiteral("@metadata"),
                            QStringLiteral("@accessibility"), QStringLiteral("@catalogId")})
        props.insert(name, QJsonObject{});
    probe.insert(QStringLiteral("properties"), props);
    components.insert(QStringLiteral("Probe"), probe);
    doc.insert(QStringLiteral("components"), components);
    auto definitions = doc.value(QStringLiteral("$defs")).toObject();
    definitions.insert(QStringLiteral("anyComponent"), object(R"({"oneOf":[{"$ref":"#/components/Probe"}]})"));
    doc.insert(QStringLiteral("$defs"), definitions);
    try { QVERIFY(CatalogApi::fromJson(doc).components().contains(QStringLiteral("Probe"))); }
    catch (const A2uiError &error) { QFAIL(qPrintable(error.info().message)); }
}
void CoreCatalogTest::authoredNames_data()
{
    QTest::addColumn<QJsonObject>("doc");
    for (const auto &name : {QStringLiteral("bad-name"), QStringLiteral("@unknown"), QStringLiteral("@path"), QStringLiteral("@call")}) {
        auto componentDoc = document(object(R"({"type":"string"})"));
        auto cs = componentDoc.value(QStringLiteral("components")).toObject();
        auto probe = cs.value(QStringLiteral("Probe")).toObject();
        auto props = probe.value(QStringLiteral("properties")).toObject();
        props.insert(name, object(R"({"type":"string"})")); probe.insert(QStringLiteral("properties"), props);
        cs.insert(QStringLiteral("Probe"), probe); componentDoc.insert(QStringLiteral("components"), cs);
        QTest::newRow(qPrintable(QStringLiteral("property-") + name)) << componentDoc;
        auto argumentDoc = document(QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
            {QStringLiteral("properties"), QJsonObject{{name, object(R"({"type":"string"})")}}}});
        if (name == QLatin1String("bad-name") || name == QLatin1String("@unknown"))
            QTest::newRow(qPrintable(QStringLiteral("nested-") + name)) << argumentDoc;
        auto argumentNameDoc = document(object(R"({"type":"string"})"));
        auto fs = argumentNameDoc.value(QStringLiteral("functions")).toObject();
        auto echo = fs.value(QStringLiteral("echo")).toObject();
        auto fp = echo.value(QStringLiteral("properties")).toObject();
        auto args = fp.value(QStringLiteral("args")).toObject();
        auto ap = args.value(QStringLiteral("properties")).toObject();
        ap.insert(name, object(R"({"type":"string"})"));
        args.insert(QStringLiteral("properties"), ap);
        fp.insert(QStringLiteral("args"), args);
        echo.insert(QStringLiteral("properties"), fp);
        fs.insert(QStringLiteral("echo"), echo);
        argumentNameDoc.insert(QStringLiteral("functions"), fs);
        QTest::newRow(qPrintable(QStringLiteral("argument-") + name)) << argumentNameDoc;
        auto definitions = argumentNameDoc.value(QStringLiteral("$defs")).toObject();
        definitions.insert(QStringLiteral("Arguments"), args);
        argumentNameDoc.insert(QStringLiteral("$defs"), definitions);
        fp.insert(QStringLiteral("args"), object(R"({"$ref":"#/$defs/Arguments"})"));
        echo.insert(QStringLiteral("properties"), fp);
        fs.insert(QStringLiteral("echo"), echo);
        argumentNameDoc.insert(QStringLiteral("functions"), fs);
        QTest::newRow(qPrintable(QStringLiteral("referenced-argument-") + name)) << argumentNameDoc;
    }
}
void CoreCatalogTest::authoredNames()
{
    QFETCH(QJsonObject, doc);
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, CatalogApi::fromJson(doc));
}
void CoreCatalogTest::missingRoot()
{
    const auto catalog = Catalog::basic();
    ProcessorOptions options;
    options.validationConfig->allowMissingRoot = true;
    MessageProcessor processor({catalog}, options);
    try {
        processor.processMessages(create(catalog.api().id()));
        const auto leaf = object(R"({"id":"leaf","component":"Text","text":"hello"})");
        processor.processMessages(update({leaf}));
        auto *surface = processor.model().surface(u"s");
        QVERIFY(surface);
        QVERIFY(surface->componentsModel().get(u"leaf"));
        QVERIFY_THROWS_EXCEPTION(A2uiIntegrityError,
            processor.processMessages(update({object(R"({"id":"root","component":"Text","text":"root"})")})));
        QVERIFY(!surface->componentsModel().get(u"root"));
        processor.processMessages(update({object(R"({"id":"root","component":"Column","children":["leaf"]})")}));
        QVERIFY(surface->componentsModel().get(u"root"));
    } catch (const A2uiError &error) {
        QFAIL(qPrintable(error.info().message));
    }
}
void CoreCatalogTest::fragmentChecks()
{
    const auto catalog = Catalog::basic();
    ProcessorOptions options;
    options.validationConfig->allowMissingRoot = true;
    MessageProcessor processor({catalog}, options);
    processor.processMessages(create(catalog.api().id()));
    QVERIFY_THROWS_EXCEPTION(A2uiIntegrityError,
        processor.processMessages(update({object(R"({"id":"leaf","component":"Column","children":["missing"]})")})));
    QVERIFY_THROWS_EXCEPTION(A2uiRecursionError,
        processor.processMessages(update({object(R"({"id":"leaf","component":"Column","children":["leaf"]})")})));
    QVERIFY_THROWS_EXCEPTION(A2uiRecursionError,
        processor.processMessages(update({object(R"({"id":"a","component":"Column","children":["b"]})"), object(R"({"id":"b","component":"Column","children":["a"]})")})));
    QJsonArray chain;
    for (int i = 0; i < 52; ++i) {
        QJsonObject node{{QStringLiteral("id"), QStringLiteral("n%1").arg(i)}, {QStringLiteral("component"), QStringLiteral("Column")},
            {QStringLiteral("children"), i == 51 ? QJsonArray{} : QJsonArray{QStringLiteral("n%1").arg(i + 1)}}};
        chain.append(node);
    }
    QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, processor.processMessages(update(chain)));
    QVERIFY(processor.model().surface(u"s")->componentsModel().snapshot().isEmpty());
}

QTEST_GUILESS_MAIN(CoreCatalogTest)
#include "tst_core_catalog.moc"
