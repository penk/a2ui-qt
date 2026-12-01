// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/validation/schema.h>
#include <core/catalog/catalog.h>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using namespace a2ui;
static QJsonValue json(const QByteArray &bytes) { return QJsonDocument::fromJson(bytes).array().at(0); }
static QJsonValue load(const QString &name)
{
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("missing test data");
    return QJsonDocument::fromJson(file.readAll()).object();
}
static SchemaRegistry registryFor(const QJsonObject &documents, const QJsonValue &catalog)
{
    SchemaRegistry registry;
    for (auto it = documents.begin(); it != documents.end(); ++it) {
        if (it.key().contains(QLatin1Char('/'))) continue;
        const auto schema = it.key() == QLatin1String("catalog.json") ? catalog : it.value();
        registry.add(QUrl(it.key()), schema);
        for (const auto &base : {QStringLiteral("https://a2ui.org/specification/v1_0/"),
                                QStringLiteral("https://a2ui.org/specification/v1_0/json/"),
                                QStringLiteral("https://a2ui.org/specification/v1_0/catalogs/basic/"),
                                QStringLiteral("https://spike.invalid/")}) registry.add(QUrl(base + it.key()), schema);
    }
    return registry;
}
class SchemaTest : public QObject {
    Q_OBJECT
private slots:
    void regexClosedProfile_data();
    void regexClosedProfile();
    void regexEcmaSemantics_data();
    void regexEcmaSemantics();
    void regexAnnotationsAreData();
    void resourcesAndRegistry();
    void resourceBases();
    void basics();
    void closedProfile();
    void stressGrid();
    void differentialRegressions();
    void malformed();
    void agreement();
    void boundedEvaluation();
    void adversarial();
    void sharedProgramsAndRegistryIsolation();
};
static QJsonObject regexCatalog(const QString &pattern, bool patternProperties)
{
    QJsonObject component{{QStringLiteral("type"), QStringLiteral("object")}};
    if (patternProperties)
        component.insert(QStringLiteral("patternProperties"), QJsonObject{{pattern, QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}});
    else
        component.insert(QStringLiteral("properties"), QJsonObject{{QStringLiteral("value"),
            QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}, {QStringLiteral("pattern"), pattern}}}});
    return {{QStringLiteral("catalogId"), QStringLiteral("regex-profile")},
        {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
        {QStringLiteral("components"), QJsonObject{{QStringLiteral("Probe"), component}}}};
}
void SchemaTest::regexClosedProfile_data()
{
    QTest::addColumn<QString>("pattern");
    for (const auto &pattern : QList<QByteArray>{
        R"(\u{})", R"(\u{G})", R"(\u{41Z})", R"(\u{110000})", R"(\u{d800})", R"(\u0G00)",
        R"(\uD800)", R"(\uDD00)", R"(\uD800\u0041)", R"(\x{41})", R"(\x4G)",
        R"(\h)", R"(\H)", R"(\N)", R"(\N{U+41})", R"(\G)", R"(\Qabc\E)",
        R"(\E)", R"(\A)", R"(\C)", R"(\Z)", R"(\z)", R"(\Zabc)", R"(\K)",
        R"(\R)", R"(\X)", R"(\a)", R"(\g{1})", R"(\g<name>)", R"(\g'name')",
        R"(\k'name')", R"(\k{name})", R"((?P<name>a))", R"((?'name'a))", R"((?P=name))",
        R"((?i)a)", R"((?i:a))", R"((?m)a)", R"((?>a))", R"((?#comment)a)", R"((?|a|b))",
        R"((?R))", R"((?0))", R"((?1))", R"((?&name))", R"((?(1)a|b))", R"((?C0))", R"((*ACCEPT))",
        R"(a++)", R"(a*+)", R"(a?+)", R"(a{2}+)", R"(a{1,3}+)", R"(a{1,}+)", R"((?:a)++)",
        R"(\pL)", R"(\p{Xan})", R"(\p{^L})", R"(\p{L&})", R"([[:alpha:]])", R"([])", R"([^])", R"([]*)",
        R"([\d-a])", R"([a-\w])", R"(\01)", R"(\c1)"
    }) {
        QTest::newRow(pattern.constData()) << QString::fromLatin1(pattern);
    }
}
void SchemaTest::regexClosedProfile()
{
    QFETCH(QString, pattern);
    SchemaValidator validator;
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError,
        validator.compile(QJsonObject{{QStringLiteral("pattern"), pattern}}, {}));
    // Neither a component schema nor a patternProperties key may defer the
    // refusal until a surface or a matching instance arrives.
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, CatalogApi::fromJson(regexCatalog(pattern, false)));
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, CatalogApi::fromJson(regexCatalog(pattern, true)));
}
void SchemaTest::regexEcmaSemantics_data()
{
    QTest::addColumn<QString>("pattern");
    QTest::addColumn<QString>("value");
    QTest::addColumn<bool>("expected");
    const auto row = [](const char *name, const char *pattern, QString value, bool expected) {
        QTest::newRow(name) << QString::fromLatin1(pattern) << value << expected;
    };
    row("braced-hex", R"(^\u{41}$)", QStringLiteral("A"), true);
    row("fixed-hex", R"(^\u0041$)", QStringLiteral("A"), true);
    row("hex-byte", R"(^\x41$)", QStringLiteral("A"), true);
    row("astral-hex", R"(^\u{1F600}$)", QStringLiteral("😀"), true);
    row("surrogate-pair", R"(^\uD83D\uDE00$)", QStringLiteral("😀"), true);
    row("upper-control", R"(^\cC$)", QString(QChar(3)), true);
    row("lower-control", R"(^\cc$)", QString(QChar(3)), true);
    row("vertical-tab", R"(^\v$)", QString(QChar(11)), true);
    row("vertical-tab-not-nel", R"(^\v$)", QString(QChar(0x85)), false);
    row("ascii-digit", R"(^\d$)", QStringLiteral("7"), true);
    row("digit-not-unicode", R"(^\d$)", QString(QChar(0x7c0)), false);
    row("inverse-digit-unicode", R"(^\D$)", QString(QChar(0x7c0)), true);
    row("word-not-unicode", R"(^\w$)", QStringLiteral("é"), false);
    row("inverse-word", R"(^\W$)", QStringLiteral("é"), true);
    row("space-bom", R"(^\s$)", QString(QChar(0xfeff)), true);
    row("space-tab", R"(^\s$)", QStringLiteral("\t"), true);
    row("space-not-zero-width", R"(^\s$)", QString(QChar(0x200b)), false);
    row("dot-not-line", R"(^.$)", QStringLiteral("\n"), false);
    row("dollar-strict", R"(^a$)", QStringLiteral("a\n"), false);
    row("lookahead", R"(^(?=a)a$)", QStringLiteral("a"), true);
    row("negative-lookahead", R"(^(?!b)a$)", QStringLiteral("a"), true);
    row("lookbehind", R"((?<=a)b$)", QStringLiteral("ab"), true);
    row("noncapture-lazy", R"(^(?:a|b)+?$)", QStringLiteral("abba"), true);
    row("class-dash", R"(^[-a-z]$)", QStringLiteral("-"), true);
    row("class-astral-range", R"(^[\u{1F600}-\u{1F64F}]$)", QStringLiteral("😀"), true);
    row("class-backspace", R"(^[\b]$)", QString(QChar(8)), true);
    row("escaped-slash", R"(^\/$)", QStringLiteral("/"), true);
    row("escaped-pcre-is-data", R"(^\\A$)", QStringLiteral("\\A"), true);
    row("ascii-word-boundary", R"(\bword$)", QStringLiteral("éword"), true);
    row("xid-properties", R"(^[\p{XID_Start}_][\p{XID_Continue}]*$)", QStringLiteral("𝑥Label"), true);
    row("letter-property", R"(^\p{Letter}+$)", QStringLiteral("école"), true);
    row("digit-suite-alias", R"(^\p{digit}+$)", QStringLiteral("৪২"), true);
}
void SchemaTest::regexEcmaSemantics()
{
    QFETCH(QString, pattern);
    QFETCH(QString, value);
    QFETCH(bool, expected);
    const QJsonObject schema{{QStringLiteral("pattern"), pattern}};
    SchemaValidator validator;
    const auto program = validator.compile(schema, {});
    QCOMPARE(validator.isValid(program, value), expected);
    QCOMPARE(validator.validate(program, value).isEmpty(), expected);
    const auto catalog = CatalogApi::fromJson(regexCatalog(pattern, false));
    QCOMPARE(catalog.matches(schema, value), expected);
}
void SchemaTest::regexAnnotationsAreData()
{
    auto document = regexCatalog(QStringLiteral("a"), false);
    document.insert(QStringLiteral("metadata"), QJsonObject{{QStringLiteral("pattern"), QStringLiteral("\\h")}});
    auto components = document.value(QStringLiteral("components")).toObject();
    auto component = components.value(QStringLiteral("Probe")).toObject();
    component.insert(QStringLiteral("default"), QJsonObject{{QStringLiteral("pattern"), QStringLiteral("\\h")}});
    components.insert(QStringLiteral("Probe"), component);
    document.insert(QStringLiteral("components"), components);
    const auto catalog = CatalogApi::fromJson(document);
    QCOMPARE(catalog.id(), QStringLiteral("regex-profile"));
}
void SchemaTest::resourceBases()
{
    SchemaValidator validator;
    SchemaRegistry registry;
    registry.add(QUrl(QStringLiteral("alias.json")), json(R"([{"$id":"https://scope.invalid/base/root","$ref":"child.json"}])"));
    registry.add(QUrl(QStringLiteral("https://scope.invalid/base/child.json")), json(R"([{"type":"integer"}])"));
    registry.add(QUrl(QStringLiteral("child.json")), json(R"([{"type":"string"}])"));
    auto compileRef = [&](const QString &ref) {
        return validator.compile(QJsonObject{{QStringLiteral("$ref"), ref}}, registry);
    };
    const auto alias = compileRef(QStringLiteral("alias.json"));
    QVERIFY(validator.isValid(alias, 1));
    QVERIFY(!validator.isValid(alias, QStringLiteral("wrong base")));
    QVERIFY(validator.validate(alias, QStringLiteral("wrong base")).first().schemaPath.startsWith(QLatin1String("https://scope.invalid/base/child.json")));
    // A pointer can cross an embedded resource boundary. Its descendants use
    // that resource's base; retrieving the resource by ID must not reapply it.
    registry.add(QUrl(QStringLiteral("root.json")), json(R"([{"$id":"dir/","$defs":{"inner":{"$id":"sub/","$anchor":"item","type":"object","properties":{"value":{"$ref":"child.json"}}}}}])"));
    registry.add(QUrl(QStringLiteral("dir/sub/child.json")), json(R"([{"type":"integer"}])"));
    const auto pointer = compileRef(QStringLiteral("root.json#/$defs/inner/properties/value"));
    QVERIFY(validator.isValid(pointer, 1));
    QVERIFY(!validator.isValid(pointer, QStringLiteral("wrong base")));
    const auto anchored = compileRef(QStringLiteral("dir/sub/#item"));
    QVERIFY(validator.isValid(anchored, QJsonObject{{QStringLiteral("value"), 1}}));
    QVERIFY(!validator.isValid(anchored, QJsonObject{{QStringLiteral("value"), QStringLiteral("wrong")}}));
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, registry.resolve(QUrl(QStringLiteral("root.json#item"))));
    // Empty URI fragments name the document, including when registered by ID.
    registry.add(QUrl(QStringLiteral("retrieval.json")), json(R"([{"$id":"https://scope.invalid/empty#","type":"integer"}])"));
    QVERIFY(validator.isValid(compileRef(QStringLiteral("https://scope.invalid/empty")), 1));
    // Explicitly referring to schema-shaped annotation data must not shadow an
    // already registered resource with a different schema and the same ID.
    const auto shadow = json(R"([{"$ref":"#/default","default":{"$id":"https://scope.invalid/base/child.json","type":"string"}}])");
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, validator.compile(shadow, registry));
    const auto metaschemaShadow = json(R"([{"$ref":"#/default","default":{"$id":"https://json-schema.org/draft/2020-12/schema"}}])");
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, validator.compile(metaschemaShadow, registry));
}
void SchemaTest::differentialRegressions()
{
    const auto inputs = load(QStringLiteral(A2UI_AGREEMENT_INPUTS)).toObject();
    const auto documents = inputs.value(QStringLiteral("documents")).toObject();
    const auto registry = registryFor(documents, documents.value(QStringLiteral("catalog.json")));
    const auto regressions = load(QStringLiteral(A2UI_DIFFERENTIAL_REGRESSIONS)).toObject();
    QCOMPARE(regressions.value(QStringLiteral("seed")).toInt(), 20261130);
    const auto cases = regressions.value(QStringLiteral("cases")).toArray();
    QCOMPARE(cases.size(), 43);
    SchemaValidator validator;
    for (const auto &entry : cases) {
        const auto test = entry.toObject();
        const auto compiled = validator.compile(test.value(QStringLiteral("schema")), registry);
        const auto instance = test.value(QStringLiteral("instance"));
        const bool expected = test.value(QStringLiteral("exactDecimalOracle")).toBool();
        QVERIFY2(validator.isValid(compiled, instance) == expected,
                 qPrintable(QStringLiteral("Differential pair %1").arg(test.value(QStringLiteral("i")).toInt())));
        QCOMPARE(validator.validate(compiled, instance).isEmpty(), expected);
    }
}
void SchemaTest::closedProfile()
{
    SchemaValidator validator;
    for (const auto &entry : QList<QPair<QByteArray, QString>>{
             {R"([{"properties":{"x":{"typoType":"string"}}}])", QStringLiteral("typoType")},
             {R"([{"$schema":"https://json-schema.org/draft/2019-09/schema"}])", QStringLiteral("$schema")},
             {R"([{"$vocabulary":{"https://example.invalid/required":true}}])", QStringLiteral("$vocabulary")},
             {R"([{"dependencies":{}}])", QStringLiteral("dependencies")},
             {R"([{"$recursiveRef":"#"}])", QStringLiteral("$recursiveRef")}}) {
        try {
            validator.compile(json(entry.first), {});
            QFAIL("Expected closed-profile compilation refusal");
        } catch (const A2uiCatalogError &error) {
            QVERIFY2(error.info().message.contains(entry.second), qPrintable(error.info().message));
            QVERIFY2(error.info().message.contains(QLatin1String("#/")), qPrintable(error.info().message));
        }
    }
    const auto annotation = validator.compile(json(R"([{"$comment":"annotation","default":{"typoType":"data"}}])"), {});
    QVERIFY(validator.isValid(annotation, 1));
    const auto optional = validator.compile(json(R"([{"$vocabulary":{"https://example.invalid/optional":false}}])"), {});
    QVERIFY(validator.isValid(optional, 1));
    SchemaRegistry malformedResource;
    malformedResource.add(QUrl(QStringLiteral("remote.json")), json(R"([{"$id":"bad#fragment","type":"number"}])"));
    const QJsonObject remoteRef{{QStringLiteral("$ref"), QStringLiteral("remote.json")}};
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, validator.compile(remoteRef, malformedResource));
    const auto unknownFormat = validator.compile(json(R"([{"format":"unsupported"}])"), {});
    QVERIFY(validator.isValid(unknownFormat, QStringLiteral("annotation")));
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, validator.isValid(unknownFormat, QStringLiteral("assertion"), true));
}
void SchemaTest::stressGrid()
{
    SchemaLimits limits;
    limits.instanceDepth = 100;
    SchemaValidator validator(limits);
    QElapsedTimer timer;
    timer.start();
    for (int width : {100, 1000, 10000}) {
        QJsonArray branches;
        for (int i = 0; i < width; ++i) branches.append(QJsonObject{{QStringLiteral("const"), i}});
        const auto program = validator.compile(QJsonObject{{QStringLiteral("anyOf"), branches}}, {});
        quint64 work = 0;
        QVERIFY(validator.isValid(program, width - 1, false, &work));
        QVERIFY(work <= limits.work);
        QVERIFY(!validator.isValid(program, width));
        qInfo("Union %d: %llu work units", width, qulonglong(work));
    }
    const auto unique = validator.compile(json(R"([{"type":"array","uniqueItems":true}])"), {});
    QJsonArray values;
    for (int i = 0; i < 1000; ++i) values.append(i);
    quint64 work = 0;
    QVERIFY(validator.isValid(unique, values, false, &work));
    QVERIFY(work < 10000);
    values.append(999);
    QVERIFY(!validator.isValid(unique, values));
    // Hash collisions must compare JSON values, including bool/number and
    // integer/double distinctions. Full suite const/uniqueItems covers nesting.
    QVERIFY(validator.isValid(unique, QJsonArray{true, 1}));
    QVERIFY(!validator.isValid(unique, QJsonArray{1, 1.0}));
    QJsonArray largeIntegers;
    for (qint64 i = 0; i < 1000; ++i)
        largeIntegers.append(QJsonValue(std::numeric_limits<qint64>::max() - i));
    QVERIFY(validator.isValid(unique, largeIntegers, false, &work));
    QVERIFY(work < 10000);
    largeIntegers.append(largeIntegers.first());
    QVERIFY(!validator.isValid(unique, largeIntegers));
    SchemaLimits tiny;
    tiny.maxBytes = 64;
    SchemaValidator memoryLimited(tiny);
    const auto accept = validator.compile(true, {});
    try {
        memoryLimited.isValid(accept, QJsonArray{1, 2, 3, 4});
        QFAIL("Expected evaluator memory cap");
    } catch (const A2uiValidationError &error) {
        QVERIFY2(error.info().message.contains(QLatin1String("memory limit")), qPrintable(error.info().message));
    }
    QVERIFY(memoryLimited.isValid(accept, 1));
    // A large constant compiled under generous limits must not allocate a
    // conversion scratch buffer past a later evaluator's smaller memory cap.
    const auto largeConstant = validator.compile(QJsonObject{{QStringLiteral("const"), QString(10000, QLatin1Char('x'))}}, {});
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, memoryLimited.isValid(largeConstant, QStringLiteral("x")));
    QVERIFY2(timer.elapsed() < 5000, "Stress grid exceeded generous 5s regression bound");
}
void SchemaTest::sharedProgramsAndRegistryIsolation()
{
    SchemaValidator validator;
    auto registry = SchemaRegistry::bundled();
    const QJsonObject schema{{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/ComponentId")}};
    auto first = validator.compile(schema, registry);
    // A registered but unreachable asset must not be evaluated/compiled, nor
    // invalidate a contextual shared program for the same reachable documents.
    registry.add(QUrl(QStringLiteral("unused.json")), QJsonObject{{QStringLiteral("type"), QStringLiteral("not-a-type")}, {QStringLiteral("pattern"), QStringLiteral("[")}});
    auto second = validator.compile(schema, registry);
    QCOMPARE(first.program, second.program);
    QVERIFY(validator.isValid(first, QStringLiteral("root")));
    QVERIFY(validator.isValid(second, QStringLiteral("root"), true));
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, validator.compile(QJsonObject{{QStringLiteral("$ref"), QStringLiteral("unused.json")}}, registry));
    // A conflicting context cannot reuse that program.
    SchemaRegistry different; different.add(QUrl(QStringLiteral("common_types.json")), QJsonObject{{QStringLiteral("$defs"), QJsonObject{{QStringLiteral("ComponentId"), QJsonObject{{QStringLiteral("type"), QStringLiteral("number")}}}}}});
    auto third = validator.compile(schema, different);
    QVERIFY(first.program != third.program);
    QVERIFY(!validator.isValid(third, QStringLiteral("root")));
}
void SchemaTest::resourcesAndRegistry()
{
    const auto registry = SchemaRegistry::bundled();
    QVERIFY(registry.resolve(QUrl(QStringLiteral("common_types.json#/$defs/DynamicString"))).isObject());
    const auto inputs = load(QStringLiteral(A2UI_AGREEMENT_INPUTS)).toObject();
    for (const auto &key : inputs.value(QStringLiteral("documents")).toObject().keys()) {
        if (key.contains(QLatin1Char('/'))) continue;
        const auto relative = key == QLatin1String("catalog.json")
            ? QStringLiteral("third_party/a2ui/catalogs/basic/v1/catalog.json")
            : QStringLiteral("third_party/a2ui/specification/v1_0/json/") + key;
        QFile original(QStringLiteral(A2UI_REPO) + QLatin1Char('/') + relative);
        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(SchemaRegistry::bundledBytes(key), original.readAll());
    }
    SchemaRegistry r;
    auto nested = json(R"([{"$id":"https://example.invalid/root","$defs":{"child":{"$id":"child","$anchor":"test","type":"number"},"a/b":{"type":"string"}}}])");
    r.add(QUrl(QStringLiteral("https://example.invalid/retrieval")), nested);
    QCOMPARE(r.resolve(QUrl(QStringLiteral("https://example.invalid/child#test"))), nested.toObject().value(QStringLiteral("$defs")).toObject().value(QStringLiteral("child")));
    QCOMPARE(r.resolve(QUrl(QStringLiteral("https://example.invalid/root#/$defs/a~1b"))).toObject().value(QStringLiteral("type")).toString(), QStringLiteral("string"));
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, r.add(QUrl(QStringLiteral("https://example.invalid/root")), false));
    QCOMPARE(r.resolve(QUrl(QStringLiteral("https://example.invalid/root"))), nested);
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, r.resolve(QUrl(QStringLiteral("https://else.invalid/root"))));
    QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, r.resolve(QUrl(QStringLiteral("https://example.invalid/root#/~3"))));
}
void SchemaTest::basics()
{
    SchemaValidator validator;
    const auto schema = validator.compile(json(R"([{"type":"object","properties":{"n":{"type":"integer"}},"required":["n"],"unevaluatedProperties":false}])"), {});
    QVERIFY(validator.isValid(schema, QJsonObject{{QStringLiteral("n"), 1.0}}));
    QVERIFY(!validator.isValid(schema, QJsonObject{{QStringLiteral("n"), true}}));
    const auto issues = validator.validate(schema, QJsonObject{{QStringLiteral("n"), "bad"}});
    QVERIFY(!issues.isEmpty());
    QVERIFY(std::any_of(issues.begin(), issues.end(), [](const auto &i) {
        return i.instancePath == QLatin1String("/n") && i.keyword == QLatin1String("type") && i.schemaPath.contains(QLatin1String("properties/n/type"));
    }));
    const auto formats = validator.compile(json(R"([{"type":"string","format":"date-time"}])"), {});
    QVERIFY(validator.isValid(formats, QStringLiteral("not-a-date")));
    QVERIFY(!validator.isValid(formats, QStringLiteral("not-a-date"), true));
    QVERIFY(validator.isValid(validator.compile(true, {}), 1));
    QVERIFY(!validator.isValid(validator.compile(false, {}), 1));
    const auto unicode = validator.compile(json(R"([{"pattern":"^[\\p{XID_Start}_][\\p{XID_Continue}]*$"}])"), {});
    QVERIFY(validator.isValid(unicode, QString::fromUtf8("𝑥Label")));
    const auto bom = validator.compile(json(R"([{"pattern":"^\\s$"}])"), {});
    QVERIFY(validator.isValid(bom, QString(QChar(0xfeff))));
    // Error envelopes must remain strict enough to validate renderer output later.
    const auto bundled = SchemaRegistry::bundled();
    const auto errorSchema = validator.compile(bundled.resolve(QUrl(QStringLiteral("renderer_to_agent.json"))), bundled);
    QVERIFY(!validator.isValid(errorSchema, QJsonObject{}));
}
void SchemaTest::malformed()
{
    SchemaValidator v;
    for (auto bytes : {R"([{"type":"nonsense"}])", R"([{"anyOf":[]}])", R"([{"pattern":"["}])",
                       R"([{"required":4}])", R"([{"minimum":"wrong"}])", R"([{"properties":{"x":42}}])"}) {
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, v.compile(json(bytes), {}));
    }
    for (auto ref : {QStringLiteral("https://unregistered.invalid/schema"), QStringLiteral("file:///private/secret"), QStringLiteral("missing.json")}) {
        QVERIFY_THROWS_EXCEPTION(A2uiCatalogError, v.compile(QJsonObject{{QStringLiteral("$ref"), ref}}, {}));
    }
    auto recursive = v.compile(json(R"([{"$ref":"#"}])"), {});
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, v.isValid(recursive, 1));
    QVERIFY(v.isValid(v.compile(true, {}), 1));
    SchemaLimits raisedDepth;
    raisedDepth.instanceDepth = 1000;
    SchemaValidator raised(raisedDepth);
    QJsonValue tall = 1;
    for (int i = 0; i < 250; ++i) tall = QJsonArray{tall};
    const auto accept = v.compile(true, {});
    QVERIFY(raised.isValid(accept, tall));
    for (int i = 0; i < 50; ++i) tall = QJsonArray{tall};
    QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, raised.isValid(accept, tall));

    QJsonValue depth = 1;
    for (int i = 0; i < 51; ++i) depth = QJsonArray{depth};
    QVERIFY_THROWS_EXCEPTION(A2uiRecursionError, v.isValid(v.compile(true, {}), depth));
    QVERIFY_THROWS_EXCEPTION(A2uiValidationError, v.validate({}, 1));
}
void SchemaTest::agreement()
{
    const auto data = load(QStringLiteral(A2UI_AGREEMENT_INPUTS)).toObject();
    const auto reference = load(QStringLiteral(A2UI_AGREEMENT)).toObject();
    QMap<QString, QJsonObject> expectedRows;
    for (auto row : reference.value(QStringLiteral("queries")).toArray())
        expectedRows.insert(row.toObject().value(QStringLiteral("name")).toString(), row.toObject());
    const auto sources = reference.value(QStringLiteral("provenance")).toObject().value(QStringLiteral("sources")).toObject();
    for (auto it = sources.begin(); it != sources.end(); ++it) {
        QFile file(QStringLiteral(A2UI_REPO) + QLatin1Char('/') + it.key());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex()), it.value().toString());
    }
    const auto documents = data.value(QStringLiteral("documents")).toObject();
    const auto catalogs = data.value(QStringLiteral("catalogs")).toObject();
    QMap<QString, CompiledSchema> cache;
    SchemaLimits rawLimits; rawLimits.instanceDepth = 100;
    SchemaValidator validator(rawLimits); // Raw schema comparison; protocol preflight is checked independently below.
    SchemaValidator protocolValidator;
    int compared = 0, unknown = 0, rejectedDepth = 0;
    for (auto row : data.value(QStringLiteral("queries")).toArray()) {
        const auto q = row.toObject();
        const auto key = q.value(QStringLiteral("catalog")).toString();
        const auto expectedRow = expectedRows.value(q.value(QStringLiteral("name")).toString());
        QVERIFY(!expectedRow.isEmpty());
        QCOMPARE(q.value(QStringLiteral("instanceSha256")), expectedRow.value(QStringLiteral("instanceSha256")));
        QCOMPARE(q.value(QStringLiteral("catalog")), expectedRow.value(QStringLiteral("catalog")));
        const auto expected = expectedRow.value(QStringLiteral("python")).toObject();
        if (!cache.contains(key)) {
            const auto registry = registryFor(documents, catalogs.value(key));
            cache.insert(key, validator.compile(documents.value(QStringLiteral("agent_to_renderer.json")), registry));
        }
        quint64 visits = 0;
        try { protocolValidator.isValid(cache.value(key), q.value(QStringLiteral("instance"))); }
        catch (const A2uiRecursionError &) { ++rejectedDepth; }
        if (expected.contains(QStringLiteral("valid"))) {
            bool verdict = validator.isValid(cache.value(key), q.value(QStringLiteral("instance")), false, &visits);
            QVERIFY2(verdict == expected.value(QStringLiteral("valid")).toBool(), q.value(QStringLiteral("name")).toString().toUtf8());
            ++compared;
        } else {
            ++unknown;
            // Execute all 247 rows. A timeout is never promoted to a Python verdict.
            validator.isValid(cache.value(key), q.value(QStringLiteral("instance")), false, &visits);
        }
        QVERIFY(visits <= 200000);
    }
    QCOMPARE(compared, 244); QCOMPARE(unknown, 3); QCOMPARE(rejectedDepth, 2);
    qInfo("247 rows replayed: 244 Python agreements, 3 reference timeouts; 2 protocol depth refusals tested separately");
}
void SchemaTest::boundedEvaluation()
{
    const auto data = load(QStringLiteral(A2UI_AGREEMENT_INPUTS)).toObject();
    QJsonObject base;
    for (auto v : data.value(QStringLiteral("queries")).toArray()) {
        const auto q = v.toObject();
        if (q.value(QStringLiteral("name")).toString() == QLatin1String("test_v10_nested_function_calls_within_global_depth/step0/message1")) base = q;
    }
    QVERIFY(!base.isEmpty());
    const auto documents = data.value(QStringLiteral("documents")).toObject();
    const auto r = registryFor(documents, data.value(QStringLiteral("catalogs")).toObject().value(base.value(QStringLiteral("catalog")).toString()));
    SchemaValidator validator;
    const auto compiled = validator.compile(documents.value(QStringLiteral("agent_to_renderer.json")), r);
    QElapsedTimer timer; timer.start();
    quint64 maxVisits = 0;
    for (int calls = 1; calls <= 23; ++calls) {
        QJsonValue call(QStringLiteral("x"));
        for (int n = 0; n < calls; ++n) call = QJsonObject{{QStringLiteral("@call"), "formatString"}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), call}}}};
        auto message = base.value(QStringLiteral("instance")).toObject();
        auto update = message.value(QStringLiteral("updateComponents")).toObject();
        auto components = update.value(QStringLiteral("components")).toArray();
        auto text = components.at(0).toObject(); text.insert(QStringLiteral("text"), call); components[0] = text;
        update.insert(QStringLiteral("components"), components); message.insert(QStringLiteral("updateComponents"), update);
        quint64 visits = 0;
        QVERIFY(validator.isValid(compiled, message, false, &visits));
        maxVisits = qMax(maxVisits, visits);
        QVERIFY2(visits < quint64(1000 + calls * 500), qPrintable(QStringLiteral("calls=%1 visits=%2").arg(calls).arg(visits)));
    }
    QVERIFY2(timer.elapsed() < 5000, "Nested calls exceeded generous 5s regression bound");
    qInfo("Calls 1..23 validated in %lld ms, maximum %llu visits", qint64(timer.elapsed()), qulonglong(maxVisits));
    SchemaLimits limits; limits.work = 10;
    SchemaValidator limited(limits);
    try {
        limited.isValid(compiled, base.value(QStringLiteral("instance")));
        QFAIL("Expected work limit refusal");
    } catch (const A2uiValidationError &e) {
        QVERIFY(e.info().message.contains(QLatin1String("work limit")));
    }
    QVERIFY(limited.isValid(validator.compile(true, {}), 1));
    QVERIFY(validator.isValid(compiled, base.value(QStringLiteral("instance"))));
}
void SchemaTest::adversarial()
{
    SchemaValidator v;
    // Wide argument maps and arrays of nested calls consume work across siblings.
    const auto call = json(R"([{"type":"object","properties":{"@call":{"const":"f"},"args":{"type":"object","additionalProperties":{"$ref":"#"}}},"required":["@call","args"],"unevaluatedProperties":false}])");
    const auto compiled = v.compile(call, {});
    QJsonObject args;
    for (int i = 0; i < 400; ++i) args.insert(QString::number(i), QJsonObject{{QStringLiteral("@call"), "f"}, {QStringLiteral("args"), QJsonObject{}}});
    QJsonObject wide{{QStringLiteral("args"), args}, {QStringLiteral("@call"), "f"}};
    quint64 visits;
    QVERIFY(v.isValid(compiled, wide, false, &visits)); QVERIFY(visits < 20000);
    auto arrayCallBytes = QJsonDocument(QJsonArray{call}).toJson(QJsonDocument::Compact);
    arrayCallBytes.replace("\"#\"", "\"#/$defs/call\"");
    const auto arraySchema = v.compile(QJsonObject{{QStringLiteral("type"), "array"},
        {QStringLiteral("$defs"), QJsonObject{{QStringLiteral("call"), json(arrayCallBytes)}}},
        {QStringLiteral("items"), QJsonObject{{QStringLiteral("$ref"), "#/$defs/call"}}}}, {});
    QJsonArray calls; for (int i = 0; i < 100; ++i) calls.append(wide);
    try {
        v.isValid(arraySchema, calls);
        QFAIL("Expected aggregate work limit refusal across the array");
    } catch (const A2uiValidationError &e) {
        QVERIFY(e.info().message.contains(QLatin1String("work limit")));
    }
    QVERIFY(v.isValid(compiled, wide));
    // Both discriminator orders must complete with a linear bound. Memoization
    // and necessary-condition pruning remove jsoncons's late-key explosion.
    for (const auto &key : {QStringLiteral("!call"), QStringLiteral("zCall")}) {
        QJsonArray alternatives{QJsonObject{{QStringLiteral("type"), "string"}}};
        for (const auto &name : {QStringLiteral("f"), QStringLiteral("g")}) {
            alternatives.append(QJsonObject{
                {QStringLiteral("type"), "object"},
                {QStringLiteral("properties"), QJsonObject{
                    {key, QJsonObject{{QStringLiteral("const"), name}}},
                    {QStringLiteral("args"), QJsonObject{
                        {QStringLiteral("type"), "object"},
                        {QStringLiteral("properties"), QJsonObject{
                            {QStringLiteral("value"), QJsonObject{{QStringLiteral("$ref"), "#"}}}}},
                        {QStringLiteral("required"), QJsonArray{QStringLiteral("value")}}}}}},
                {QStringLiteral("required"), QJsonArray{key, QStringLiteral("args")}}});
        }
        const auto reordered = v.compile(QJsonObject{{QStringLiteral("oneOf"), alternatives}}, {});
        QJsonValue nested(QStringLiteral("x"));
        for (int i = 0; i < 16; ++i)
            nested = QJsonObject{{key, "f"}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), nested}}}};
        QVERIFY(v.isValid(reordered, nested, false, &visits));
        QVERIFY2(visits < 5000, qPrintable(QStringLiteral("%1 used %2 work units").arg(key).arg(visits)));
        QVERIFY(v.isValid(compiled, wide));
    }
    QJsonArray branches; for (int i = 0; i < 1000; ++i) branches.append(QJsonObject{{QStringLiteral("const"), i}});
    const auto unionSchema = v.compile(QJsonObject{{QStringLiteral("anyOf"), branches}}, {});
    QVERIFY(v.isValid(unionSchema, 999, false, &visits)); QVERIFY(visits < 10000);
    QVERIFY(!v.isValid(unionSchema, 1001));
}
QTEST_GUILESS_MAIN(SchemaTest)
#include "tst_schema.moc"
