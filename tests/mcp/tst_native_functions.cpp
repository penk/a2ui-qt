// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "bindinghelpers.h"
class NativeFunctionsTest : public QObject {
    Q_OBJECT
    static Evaluation evaluate(BindingFixture &f,QString name,QJsonObject args,QString scope = QStringLiteral("/"),EvaluationUse use = EvaluationUse::OneShot)
    {
        return f.data(scope).resolveDynamicValue(QJsonObject{{QStringLiteral("@call"),name},
            {QStringLiteral("catalogId"),McpUiBinding::catalogId()},{QStringLiteral("args"),args}},{use});
    }
    static Evaluation evaluateAction(BindingFixture &f,QString name,QJsonObject args,QString scope = QStringLiteral("/"))
    {
        return evaluate(f,std::move(name),std::move(args),std::move(scope),EvaluationUse::Action);
    }
    static BindingOptions directoryOptions()
    {
        BindingOptions options;
        options.maxTextItems = 4096;
        options.maxTextSubjectPoints = 262144;
        options.textTimeoutMs = 500;
        options.maxTransformSteps = 4000000;
        return options;
    }
    static QJsonValue toolResult(const QJsonValue &value, const QString &text)
    {
        if (value.isArray()) {
            QJsonArray result;
            for (const auto &item : value.toArray()) result.append(toolResult(item,text));
            return result;
        }
        if (!value.isObject()) return value;
        auto object = value.toObject();
        if (object.value(QStringLiteral("@call")) == QLatin1String("callMcpTool"))
            return QJsonObject{{QStringLiteral("text"),text}};
        for (auto it = object.begin(); it != object.end(); ++it) it.value() = toolResult(it.value(),text);
        return object;
    }
private slots:
    void configuredTextLimits()
    {
        for (int field = 0; field < 4; ++field) for (bool high : {false,true}) {
            auto options = directoryOptions();
            if (field == 0) options.maxTextItems = high ? 16385 : 0;
            if (field == 1) options.maxTextSubjectPoints = high ? 1048577 : 0;
            if (field == 2) options.textTimeoutMs = high ? 1001 : 0;
            if (field == 3) options.maxTransformSteps = high ? 4000001 : 0;
            MessageProcessor processor;
            QVERIFY_THROWS_EXCEPTION(A2uiStateError, McpUiBinding(processor,options));
        }
        BindingFixture f(false,directoryOptions());
        auto emptySplit = evaluate(f,QStringLiteral("split"),{{QStringLiteral("value"),QString(4097,QLatin1Char('a'))},{QStringLiteral("separator"),QString{}}});
        QVERIFY(emptySplit.failure);
        QVERIFY(emptySplit.failure->message.contains(QStringLiteral("item budget")));
        QJsonArray subjects;
        for (int i = 0; i < 1000; ++i) subjects.append(QString(200,QLatin1Char('a')));
        const auto output = evaluate(f,QStringLiteral("regexCapture"),{{QStringLiteral("value"),subjects},
            {QStringLiteral("pattern"),QStringLiteral("^")+QStringLiteral("(?=(.{200}))").repeated(8)}});
        QVERIFY(output.failure);
        QVERIFY2(output.failure->message.contains(QStringLiteral("output budget")),qPrintable(output.failure->message));
    }
    void filesystemTextExpressions_data()
    {
        QTest::addColumn<QString>("operation"); QTest::addColumn<int>("count"); QTest::addColumn<int>("padding"); QTest::addColumn<bool>("raised"); QTest::addColumn<QString>("error");
        for (const auto &operation : {QStringLiteral("list"),QStringLiteral("search")}) {
            QTest::newRow(qPrintable(operation+QStringLiteral("-2000"))) << operation << 2000 << 0 << true << QString{};
            QTest::newRow(qPrintable(operation+QStringLiteral("-work"))) << operation << 2000 << 0 << true << QStringLiteral("fuel exhausted");
            QTest::newRow(qPrintable(operation+QStringLiteral("-default"))) << operation << 2000 << 0 << false << QStringLiteral("subject budget");
            QTest::newRow(qPrintable(operation+QStringLiteral("-items"))) << operation << 4097 << 0 << true << QStringLiteral("item budget");
            QTest::newRow(qPrintable(operation+QStringLiteral("-subject"))) << operation << 2000 << 150 << true << QStringLiteral("subject budget");
        }
    }
    void filesystemTextExpressions()
    {
        QFETCH(QString,operation); QFETCH(int,count); QFETCH(int,padding); QFETCH(bool,raised); QFETCH(QString,error);
        QFile file(QStringLiteral(A2UI_MCP_FILESYSTEM_PAYLOAD)); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto messages = QJsonDocument::fromJson(file.readAll()).array();
        const auto initial = messages.at(1).toObject().value(QStringLiteral("updateDataModel")).toObject().value(QStringLiteral("value")).toObject();
        const auto components = messages.at(2).toObject().value(QStringLiteral("updateComponents")).toObject().value(QStringLiteral("components")).toArray();
        QJsonValue expression;
        for (const auto &entry : components) {
            const auto component = entry.toObject();
            if (component.value(QStringLiteral("id")) == (operation == QLatin1String("list") ? QLatin1String("open_button") : QLatin1String("search_button")))
                expression = component.value(QStringLiteral("action")).toObject().value(QStringLiteral("functionCall")).toObject().value(QStringLiteral("args")).toObject().value(QStringLiteral("updates"));
        }
        QVERIFY(expression.isObject());
        QStringList lines;
        for (int i = 0; i < count; ++i) {
            const auto name = QStringLiteral("entry-%1-").arg(i)+QString(padding,QLatin1Char('a'))+QStringLiteral("notes.md");
            lines.append(operation == QLatin1String("list") ? QStringLiteral("[FILE] ")+name+QStringLiteral("  12 KB") : QStringLiteral("/sandbox/")+name);
        }
        auto options = raised ? directoryOptions() : BindingOptions{};
        if (error == QLatin1String("fuel exhausted")) options.maxTransformSteps = 1000000;
        BindingFixture f(false,options);
        f.processor.addCatalog(f.binding->createPublishedCatalog());
        f.remove(); f.processor.processMessages(uiCreate(QStringLiteral("s")));
        f.data().set(u"/expr",initial.value(QStringLiteral("expr")));
        f.data().set(u"/dir",QStringLiteral("/sandbox")); f.data().set(u"/search_pattern",QStringLiteral("**/*.md"));
        const auto result = f.data().resolveDynamicValue(toolResult(expression,lines.join(QLatin1Char('\n'))));
        if (!error.isEmpty()) {
            QVERIFY(result.failure); QVERIFY2(result.failure->message.contains(error),qPrintable(result.failure->message));
        } else {
            QVERIFY2(!result.failure,result.failure ? qPrintable(result.failure->message) : "");
            const auto entries = result.value.toObject().value(QStringLiteral("/entries")).toArray();
            QCOMPARE(entries.size(),count);
            QVERIFY(entries.first().toObject().value(QStringLiteral("name")).toString().contains(QStringLiteral("entry-0-")));
            QVERIFY(entries.last().toObject().value(QStringLiteral("name")).toString().contains(QStringLiteral("entry-1999-")));
        }
        QCOMPARE(f.wire->calls.size(),0); QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void profileHasExactlyFiveFunctions()
    {
        BindingFixture f; const auto api = f.binding->createCatalog().api();
        QCOMPARE(api.functions().keys(),QStringList({QStringLiteral("callMcpTool"),QStringLiteral("regexCapture"),QStringLiteral("split"),QStringLiteral("transformData"),QStringLiteral("updateDataModel")}));
        QVERIFY(api.components().isEmpty());
        for (const auto &function : api.functions()) QCOMPARE(function.allowedCallers,AllowedCallers::RendererOnly);
    }
    void split_data()
    {
        QTest::addColumn<QJsonValue>("value"); QTest::addColumn<QString>("separator"); QTest::addColumn<QJsonValue>("expected");
        QTest::newRow("literal") << QJsonValue(QStringLiteral("a.*b.*")) << QStringLiteral(".*") << valueJson("[\"a\",\"b\",\"\"]");
        QTest::newRow("empty") << QJsonValue(QString{}) << QStringLiteral(",") << valueJson("[\"\"]");
        QTest::newRow("empty-codepoints") << QJsonValue(QString{}) << QString{} << valueJson("[]");
        QTest::newRow("unicode") << QJsonValue(QStringLiteral("a😀é")) << QString{} << valueJson("[\"a\",\"😀\",\"é\"]");
        QTest::newRow("null") << QJsonValue(QJsonValue::Null) << QStringLiteral(",") << valueJson("[\"\"]");
        QTest::newRow("array") << valueJson("[\"a,b\",null,42,true,{},[1,null,2]]") << QStringLiteral(",") << valueJson("[[\"a\",\"b\"],[\"\"],[\"42\"],[\"true\"],[\"[object Object]\"],[\"1\",\"\",\"2\"]]");
        QTest::newRow("numbers") << QJsonValue(QJsonArray{1e-6,1e-7,1e20,1e21,-0.0,1.2345678901234567}) << QStringLiteral(",")
            << valueJson("[[\"0.000001\"],[\"1e-7\"],[\"100000000000000000000\"],[\"1e+21\"],[\"0\"],[\"1.2345678901234567\"]]");
    }
    void split()
    {
        QFETCH(QJsonValue,value); QFETCH(QString,separator); QFETCH(QJsonValue,expected); BindingFixture f;
        auto result = evaluate(f,QStringLiteral("split"),{{QStringLiteral("value"),value},{QStringLiteral("separator"),separator}});
        QVERIFY2(!result.failure,result.failure ? qPrintable(result.failure->message) : ""); QCOMPARE(result.value,expected);
        QCOMPARE(f.wire->calls.size(),0);
    }
    void capture_data()
    {
        QTest::addColumn<QJsonValue>("value"); QTest::addColumn<QString>("pattern"); QTest::addColumn<QJsonValue>("expected");
        QTest::newRow("groups") << QJsonValue(QStringLiteral("prefix ITEM-42 suffix")) << QStringLiteral("([A-Z]+)-(\\d+)") << valueJson("[\"ITEM\",\"42\"]");
        QTest::newRow("optional") << QJsonValue(QStringLiteral("abc")) << QStringLiteral("([a-z]+)(?:-(\\d+))?") << valueJson("[\"abc\",\"\"]");
        QTest::newRow("unicode-dot") << QJsonValue(QStringLiteral("😀")) << QStringLiteral("^(.)$") << valueJson("[\"😀\"]");
        QTest::newRow("ascii-word") << QJsonValue(QStringLiteral("é")) << QStringLiteral("^(\\w+)$") << QJsonValue(QJsonValue::Null);
        QTest::newRow("whitespace") << QJsonValue(QString(QChar(0xfeff))) << QStringLiteral("^(\\s)$") << QJsonValue(QJsonArray{QString(QChar(0xfeff))});
        QTest::newRow("no-groups") << QJsonValue(QStringLiteral("abc")) << QStringLiteral("abc") << valueJson("[]");
        QTest::newRow("no-match") << QJsonValue(QStringLiteral("x")) << QStringLiteral("(a)") << QJsonValue(QJsonValue::Null);
        QTest::newRow("array") << valueJson("[\"a12\",\"b\",null,42]") << QStringLiteral("(\\d+)") << valueJson("[[\"12\"],null,null,[\"42\"]]");
        QTest::newRow("first-match") << QJsonValue(QStringLiteral("a1 b2")) << QStringLiteral("([a-z])(\\d)") << valueJson("[\"a\",\"1\"]");
    }
    void capture()
    {
        QFETCH(QJsonValue,value); QFETCH(QString,pattern); QFETCH(QJsonValue,expected); BindingFixture f;
        const auto result = evaluate(f,QStringLiteral("regexCapture"),{{QStringLiteral("value"),value},{QStringLiteral("pattern"),pattern}});
        QVERIFY2(!result.failure,result.failure ? qPrintable(result.failure->message) : ""); QCOMPARE(result.value,expected);
    }
    void unsafePatterns_data()
    {
        QTest::addColumn<QString>("pattern");
        QTest::newRow("nested") << QStringLiteral("(a+)+$");
        QTest::newRow("bounded-nested") << QStringLiteral("(?:a?){25}a{25}[bd]");
        QTest::newRow("bounded-adjacent") << QStringLiteral("a{0,100}a{0,100}[bd]");
        QTest::newRow("overlap") << QStringLiteral("(a|aa)+$");
        QTest::newRow("adjacent") << QStringLiteral("a*a*");
        QTest::newRow("backreference") << QStringLiteral("(a)\\1");
        QTest::newRow("flag") << QStringLiteral("(?i)a");
        QTest::newRow("host-verb") << QStringLiteral("(*ACCEPT)");
        QTest::newRow("long-pattern") << QString(257,QLatin1Char('a'));
        QTest::newRow("invalid") << QStringLiteral("[");
    }
    void unsafePatterns()
    {
        QFETCH(QString,pattern); BindingFixture f;
        const auto result = evaluate(f,QStringLiteral("regexCapture"),{{QStringLiteral("value"),QStringLiteral("aaaa!")},{QStringLiteral("pattern"),pattern}});
        QVERIFY(result.failure); QVERIFY(result.value.isNull() || result.value.isUndefined());
    }
    void boundedAlternationGuard()
    {
        BindingFixture f;
        const auto result = evaluate(f,QStringLiteral("regexCapture"),{{QStringLiteral("value"),QString(100,QLatin1Char('a'))},
            {QStringLiteral("pattern"),QStringLiteral("^(a|aa){1,100}(?=b)")}});
        QVERIFY(result.failure); QVERIFY(result.failure->message.contains(QStringLiteral("OVERLAPPING_ALTERNATION")));
    }
    void textBudgets_data()
    {
        QTest::addColumn<QString>("name"); QTest::addColumn<QJsonValue>("value"); QTest::addColumn<bool>("valid");
        for (const auto &name : {QStringLiteral("split"),QStringLiteral("regexCapture")}) {
            QTest::newRow(qPrintable(name+QStringLiteral("-boundary"))) << name << QJsonValue(QString(4096,QLatin1Char('a'))) << true;
            QTest::newRow(qPrintable(name+QStringLiteral("-long"))) << name << QJsonValue(QString(4097,QLatin1Char('a'))) << false;
            QTest::newRow(qPrintable(name+QStringLiteral("-unicode-boundary"))) << name << QJsonValue(QStringLiteral("😀").repeated(4096)) << true;
            QTest::newRow(qPrintable(name+QStringLiteral("-aggregate"))) << name << QJsonValue(QJsonArray{QString(2049,QLatin1Char('a')),QString(2049,QLatin1Char('a'))}) << false;
            QJsonArray items; for (int i=0;i<257;++i) items.append(QString{});
            QTest::newRow(qPrintable(name+QStringLiteral("-items"))) << name << QJsonValue(items) << false;
        }
    }
    void textBudgets()
    {
        QFETCH(QString,name); QFETCH(QJsonValue,value); QFETCH(bool,valid); BindingFixture f;
        auto result = evaluate(f,name,{{QStringLiteral("value"),value},{name == QLatin1String("split") ? QStringLiteral("separator") : QStringLiteral("pattern"),name == QLatin1String("split") ? QStringLiteral(",") : QStringLiteral("^(.*)$")}});
        QCOMPARE(!result.failure,valid);
    }
    void dynamicArgumentsAndReactivity()
    {
        BindingFixture f; f.data().set(u"/input",QStringLiteral("a,b"));
        QJsonObject args{{QStringLiteral("value"),QJsonObject{{QStringLiteral("@path"),QStringLiteral("/input")}}},{QStringLiteral("separator"),QStringLiteral(",")}};
        QJsonObject expression{{QStringLiteral("@call"),QStringLiteral("split")},{QStringLiteral("catalogId"),McpUiBinding::catalogId()},{QStringLiteral("args"),args}};
        auto binding = f.data().subscribeDynamicValue(expression,{EvaluationUse::Binding},[](const Evaluation &) {});
        QCOMPARE(binding.value().value,valueJson("[\"a\",\"b\"]")); QVERIFY(binding.value().callMemory.expired());
        f.data().set(u"/input",QStringLiteral("c,d")); QCOMPARE(binding.value().value,valueJson("[\"c\",\"d\"]"));
        binding.handle.reset(); QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void scopedUpdatesAndCopies()
    {
        BindingFixture f; const QJsonObject source{{QStringLiteral("nested"),QJsonObject{{QStringLiteral("x"),1}}}};
        f.data().set(u"/source",source);
        const QJsonObject updates{{QStringLiteral("relative"),QJsonObject{{QStringLiteral("@path"),QStringLiteral("/source")}}},{QStringLiteral("/absolute"),42}};
        auto result = evaluateAction(f,QStringLiteral("updateDataModel"),{{QStringLiteral("updates"),updates}},QStringLiteral("/scope"));
        QVERIFY(!result.failure); QVERIFY(result.value.isNull()); QCOMPARE(f.data().get(u"/absolute"),QJsonValue(42));
        QCOMPARE(f.data().get(u"/scope/relative"),QJsonValue(source));
        f.data().set(u"/scope/relative/nested/x",2); QCOMPARE(f.data().get(u"/source"),QJsonValue(source));
    }
    void invalidUpdates_data()
    {
        QTest::addColumn<QJsonValue>("updates");
        QTest::newRow("null") << QJsonValue(QJsonValue::Null); QTest::newRow("array") << valueJson("[]"); QTest::newRow("number") << QJsonValue(42);
        QTest::newRow("empty-path") << valueJson("{\"/good\":1,\"\":2}");
        QTest::newRow("prototype") << valueJson("{\"/good\":1,\"/__proto__/x\":2}");
        QTest::newRow("constructor") << valueJson("{\"/good\":1,\"/constructor/x\":2}");
        QTest::newRow("relative-prototype") << valueJson("{\"/good\":1,\"nested/prototype\":2}");
        QTest::newRow("invalid-escape") << valueJson("{\"/good\":1,\"/z~2bad\":2}");
    }
    void invalidUpdates()
    {
        QFETCH(QJsonValue,updates); BindingFixture f;
        auto result = evaluateAction(f,QStringLiteral("updateDataModel"),{{QStringLiteral("updates"),updates}});
        QVERIFY(result.failure); QVERIFY(f.data().get(u"/good").isUndefined());
    }
    void deferredToolThenLocalUpdate()
    {
        BindingFixture f; f.allow();
        const QJsonObject expression{{QStringLiteral("@call"),QStringLiteral("updateDataModel")},{QStringLiteral("catalogId"),McpUiBinding::catalogId()},
            {QStringLiteral("args"),QJsonObject{{QStringLiteral("updates"),QJsonObject{{QStringLiteral("/after"),f.call()}}}}}};
        f.surface()->dispatchAction({{QStringLiteral("functionCall"),expression}},QStringLiteral("button"),{},QStringLiteral("/"),{},ActivationIntent::UserGesture);
        QCOMPARE(f.wire->calls.size(),1); QVERIFY(f.data().get(u"/after").isUndefined());
        f.wire->answerCall(0); QCOMPARE(f.data().get(u"/after").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("hello")));
        QCOMPARE(f.wire->calls.size(),1); QCOMPARE(f.surface()->subscriptionStats().total(),0);
        f.surface()->dispatchAction({{QStringLiteral("functionCall"),expression}},QStringLiteral("button"),{},QStringLiteral("/"),{},ActivationIntent::UserGesture);
        QCOMPARE(f.wire->calls.size(),2); auto failure = toolReply(); failure.insert(QStringLiteral("isError"),true); f.wire->answerCall(1,failure);
        QCOMPARE(f.data().get(u"/after").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("hello")));
        QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void patternCodePointBoundary()
    {
        BindingFixture f;
        for (const auto &unit : {QStringLiteral("a"),QStringLiteral("😀")}) {
            auto valid = evaluate(f,QStringLiteral("regexCapture"),{{QStringLiteral("value"),unit.repeated(256)},{QStringLiteral("pattern"),unit.repeated(256)}});
            QVERIFY2(!valid.failure,valid.failure ? qPrintable(valid.failure->message) : ""); QCOMPARE(valid.value,QJsonValue(QJsonArray{}));
            auto invalid = evaluate(f,QStringLiteral("regexCapture"),{{QStringLiteral("value"),unit},{QStringLiteral("pattern"),unit.repeated(257)}});
            QVERIFY(invalid.failure); QVERIFY(invalid.failure->message.contains(QStringLiteral("PATTERN_TOO_LONG")));
        }
    }
    void updatePathCountAndInputSize()
    {
        BindingFixture f; QJsonObject updates;
        for (int i=0;i<1001;++i) updates.insert(QStringLiteral("/field%1").arg(i),i);
        auto count = evaluateAction(f,QStringLiteral("updateDataModel"),{{QStringLiteral("updates"),updates}});
        QVERIFY(count.failure); QVERIFY(f.data().get(u"/field0").isUndefined());
        auto bytes = evaluateAction(f,QStringLiteral("updateDataModel"),{{QStringLiteral("updates"),QJsonObject{{QStringLiteral("/large"),QString(1024*1024,QLatin1Char('x'))}}}});
        QVERIFY(bytes.failure); QVERIFY(f.data().get(u"/large").isUndefined());
    }
    void updateStopsAfterSurfaceDisposal()
    {
        BindingFixture f; auto change = f.surface()->dataModel().changes().subscribe([&](const JsonPointer &) { f.remove(); });
        auto value = evaluateAction(f,QStringLiteral("updateDataModel"),{{QStringLiteral("updates"),QJsonObject{{QStringLiteral("/a"),1},{QStringLiteral("/b"),2}}}});
        QVERIFY(value.failure); QVERIFY(!f.processor.model().surface(u"s"));
        change.reset();
    }
    void countedExpansionIsBounded()
    {
        BindingFixture f;
        auto invalid = evaluate(f,QStringLiteral("regexCapture"),{{QStringLiteral("value"),QStringLiteral("a")},
            {QStringLiteral("pattern"),QStringLiteral("((a{65535}){65535})")}});
        QVERIFY(invalid.failure); QVERIFY(invalid.failure->message.contains(QStringLiteral("REGEX_COMPILE_LIMIT")));
        auto valid = evaluate(f,QStringLiteral("regexCapture"),{{QStringLiteral("value"),QString(4096,QLatin1Char('a'))},
            {QStringLiteral("pattern"),QStringLiteral("^(a{4096})$")}});
        QVERIFY2(!valid.failure,valid.failure ? qPrintable(valid.failure->message) : "");
        QCOMPARE(valid.value.toArray().size(),1); QCOMPARE(valid.value.toArray()[0].toString().size(),4096);
    }
    void evaluationUsePolicy_data()
    {
        QTest::addColumn<int>("use");
        QTest::newRow("binding") << int(EvaluationUse::Binding);
        QTest::newRow("check") << int(EvaluationUse::Check);
        QTest::newRow("action") << int(EvaluationUse::Action);
        QTest::newRow("one-shot") << int(EvaluationUse::OneShot);
        QTest::newRow("template-part") << int(EvaluationUse::TemplatePart);
        QTest::newRow("agent-call") << int(EvaluationUse::AgentCall);
    }
    void evaluationUsePolicy()
    {
        QFETCH(int,use); BindingFixture f; const auto policy = EvaluationUse(use);
        auto split = evaluate(f,QStringLiteral("split"),{{QStringLiteral("value"),QStringLiteral("a,b")},{QStringLiteral("separator"),QStringLiteral(",")}},QStringLiteral("/"),policy);
        QVERIFY(!split.failure); QCOMPARE(split.value,valueJson("[\"a\",\"b\"]"));
        auto capture = evaluate(f,QStringLiteral("regexCapture"),{{QStringLiteral("value"),QStringLiteral("a1")},{QStringLiteral("pattern"),QStringLiteral("(a)(1)")}},QStringLiteral("/"),policy);
        QVERIFY(!capture.failure); QCOMPARE(capture.value,valueJson("[\"a\",\"1\"]"));
        auto transformed = evaluate(f,QStringLiteral("transformData"),{{QStringLiteral("jmespath"),QStringLiteral("length(@)")},{QStringLiteral("data"),QStringLiteral("abc")}},QStringLiteral("/"),policy);
        QVERIFY(!transformed.failure); QCOMPARE(transformed.value,QJsonValue(3));
        auto update = evaluate(f,QStringLiteral("updateDataModel"),{{QStringLiteral("updates"),QJsonObject{{QStringLiteral("/value"),42}}}},QStringLiteral("/"),policy);
        QCOMPARE(!update.failure,policy == EvaluationUse::Action);
        if (policy == EvaluationUse::Action) QCOMPARE(f.data().get(u"/value"),QJsonValue(42));
        else {
            QVERIFY(f.data().get(u"/value").isUndefined());
            QCOMPARE(update.failure->category,QStringLiteral("ExpressionError")); QCOMPARE(update.failure->code,QStringLiteral("EXPRESSION_ERROR"));
            QVERIFY(update.failure->message.contains(QStringLiteral("requires action evaluation")));
        }
    }
    void renderBindingCannotWriteOrLoop()
    {
        BindingFixture f; f.data().set(u"/value",QStringLiteral("start")); int writes = 0;
        auto changes = f.surface()->dataModel().changes().subscribe([&](const JsonPointer &) { ++writes; });
        const QJsonObject format{{QStringLiteral("@call"),QStringLiteral("formatString")},{QStringLiteral("catalogId"),QStringLiteral("basic")},
            {QStringLiteral("args"),QJsonObject{{QStringLiteral("value"),QStringLiteral("${/value}x")}}}};
        const QJsonObject expression{{QStringLiteral("@call"),QStringLiteral("updateDataModel")},{QStringLiteral("catalogId"),McpUiBinding::catalogId()},
            {QStringLiteral("args"),QJsonObject{{QStringLiteral("updates"),QJsonObject{{QStringLiteral("/value"),format}}}}}};
        auto binding = f.data().subscribeDynamicValue(expression,{EvaluationUse::Binding},[](const Evaluation &) {});
        QVERIFY(binding.value().failure); QCOMPARE(writes,0); QCOMPARE(f.data().get(u"/value"),QJsonValue(QStringLiteral("start")));
        f.data().set(u"/value",QStringLiteral("changed"));
        QVERIFY(binding.value().failure); QCOMPARE(writes,1); QCOMPARE(f.data().get(u"/value"),QJsonValue(QStringLiteral("changed")));
        binding.handle.reset(); changes.reset(); QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
};
QTEST_GUILESS_MAIN(NativeFunctionsTest)
#include "tst_native_functions.moc"
