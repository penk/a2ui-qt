// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "bindinghelpers.h"

namespace {
QJsonObject call(QString name, QJsonObject args, QString catalog = McpUiBinding::catalogId())
{
    return { { QStringLiteral("@call"), name }, { QStringLiteral("catalogId"), catalog },
        { QStringLiteral("args"), args } };
}
QJsonObject transform(QString query, QJsonValue data)
{
    return call(QStringLiteral("transformData"),
        { { QStringLiteral("jmespath"), query }, { QStringLiteral("data"), data } });
}
Evaluation evaluate(BindingFixture &fixture, QJsonObject args)
{
    return fixture.data().resolveDynamicValue(call(QStringLiteral("transformData"), args));
}
void addDeferred(BindingFixture &fixture, const std::shared_ptr<DeferredFunctionResult> &deferred)
{
    auto doc = fixture.binding->createCatalog().api().document();
    doc.insert(QStringLiteral("$id"), QStringLiteral("deferred"));
    doc.insert(QStringLiteral("catalogId"), QStringLiteral("deferred"));
    const QJsonObject function { { QStringLiteral("returnType"), QStringLiteral("any") },
        { QStringLiteral("allowedCallers"), QStringLiteral("rendererOnly") },
        { QStringLiteral("parameters"),
            QJsonObject { { QStringLiteral("type"), QStringLiteral("object") },
                { QStringLiteral("additionalProperties"), false } } } };
    doc.insert(QStringLiteral("functions"), QJsonObject { { QStringLiteral("defer"), function } });
    fixture.processor.addCatalog(Catalog(CatalogApi::fromJson(doc),
        { { QStringLiteral("defer"),
            [deferred](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
                return deferred;
            } } }));
    fixture.remove();
    fixture.processor.processMessages(uiCreate(QStringLiteral("s")));
    fixture.errorLease = fixture.surface()->errors().subscribe(
        [&fixture](const A2uiErrorInfo &error) { fixture.errors.append(error); });
}
bool action(BindingFixture &fixture, QJsonObject expression)
{
    return fixture.surface()->dispatchAction({ { QStringLiteral("functionCall"), expression } },
        QStringLiteral("button"),
        ActionDispatchOptions({}, [&fixture](QJsonValue value) { fixture.completions.append(value); }),
        QStringLiteral("/"), {}, ActivationIntent::UserGesture);
}
QJsonObject dataReply(int n)
{
    auto reply = toolReply();
    reply.insert(QStringLiteral("structuredContent"), QJsonObject { { QStringLiteral("n"), n } });
    return reply;
}
}
class TransformDataTest : public QObject {
    Q_OBJECT
private slots:
    void metadata()
    {
        BindingFixture f;
        const auto api = f.binding->createCatalog().api();
        const auto fn = api.functions().value(QStringLiteral("transformData"));
        QCOMPARE(fn.name, QStringLiteral("transformData"));
        QCOMPARE(fn.returnType, QStringLiteral("any"));
        QCOMPARE(fn.allowedCallers, AllowedCallers::RendererOnly);
        const auto parameters = fn.argsSchema.toObject();
        QCOMPARE(parameters.value(QStringLiteral("properties")).toObject().keys(),
            QStringList({ QStringLiteral("data"), QStringLiteral("jmespath") }));
        QVERIFY(api.document()
                .value(QStringLiteral("functions"))
                .toObject()
                .value(QStringLiteral("transformData"))
                .toObject()
                .value(QStringLiteral("description"))
                .toString()
                .contains(QStringLiteral("https://jmespath.org/specification.html")));
    }
    void results_data()
    {
        QTest::addColumn<QString>("query");
        QTest::addColumn<QJsonValue>("data");
        QTest::addColumn<QJsonValue>("expected");
        QTest::newRow("entries") << QStringLiteral("entries[*].name")
                                 << valueJson(R"({"entries":[{"name":"notes.md"},{"name":"todo.txt"}]})")
                                 << valueJson(R"(["notes.md","todo.txt"])");
        QTest::newRow("row-shape") << QStringLiteral("{\"/rows\": entries[].{name: name, size: size}}")
                                   << valueJson(R"({"entries":[{"name":"notes.md","size":10,"mode":"rw"}]})")
                                   << valueJson(R"({"/rows":[{"name":"notes.md","size":10}]})");
        QTest::newRow("missing") << QStringLiteral("entry.size") << valueJson(R"({"entry":{}})")
                                 << QJsonValue(QJsonValue::Null);
        QTest::newRow("wildcard")
            << QStringLiteral("foo[*].bar")
            << valueJson(R"({"foo":[{"bar":"one"},{"bar":"two"},{"bar":"three"},{"notbar":"four"}]})")
            << valueJson(R"(["one","two","three"])");
        QTest::newRow("object-wildcard")
            << QStringLiteral("foo.*.name")
            << valueJson(R"({"foo":{"bar":{"name":"one"},"baz":{"name":"two"}}})")
            << valueJson(R"(["one","two"])");
        QTest::newRow("filter-string")
            << QStringLiteral("foo[?name == 'a']") << valueJson(R"({"foo":[{"name":"a"},{"name":"b"}]})")
            << valueJson(R"([{"name":"a"}])");
        QTest::newRow("filter-number")
            << QStringLiteral("foo[?age > `25`]")
            << valueJson(R"({"foo":[{"age":20},{"age":25},{"age":30}]})") << valueJson(R"([{"age":30}])");
        QTest::newRow("hash") << QStringLiteral("foo.{bar: bar, baz: baz}")
                              << valueJson(R"({"foo":{"bar":"bar","baz":"baz","qux":"qux"}})")
                              << valueJson(R"({"bar":"bar","baz":"baz"})");
        QTest::newRow("list") << QStringLiteral("foo.[bar, baz]")
                              << valueJson(R"({"foo":{"bar":"bar","baz":"baz","qux":"qux"}})")
                              << valueJson(R"(["bar","baz"])");
        QTest::newRow("pipe-object") << QStringLiteral(
            "foo.*.baz | [0]") << valueJson(R"({"foo":{"bar":{"baz":"subkey"},"other":{"baz":"subkey"}}})")
                                     << QJsonValue(QStringLiteral("subkey"));
        QTest::newRow("pipe-list") << QStringLiteral("foo[*].bar | [1]")
                                   << valueJson(R"({"foo":[{"bar":"one"},{"bar":"two"}]})")
                                   << QJsonValue(QStringLiteral("two"));
        QTest::newRow("length-array") << QStringLiteral("length(strings)")
                                      << valueJson(R"({"strings":["a","b","c"]})") << QJsonValue(3);
        QTest::newRow("length-string")
            << QStringLiteral("length('abc')") << QJsonValue(QJsonObject {}) << QJsonValue(3);
        QTest::newRow("join") << QStringLiteral("join(', ', strings)")
                              << valueJson(R"({"strings":["a","b","c"]})")
                              << QJsonValue(QStringLiteral("a, b, c"));
        QTest::newRow("string") << QStringLiteral("to_string('foo')") << QJsonValue(QJsonObject {})
                                << QJsonValue(QStringLiteral("foo"));
        QTest::newRow("number-string") << QStringLiteral("to_string(`1.2`)") << QJsonValue(QJsonObject {})
                                       << QJsonValue(QStringLiteral("1.2"));
        QTest::newRow("array-string") << QStringLiteral("to_string(`[0, 1]`)") << QJsonValue(QJsonObject {})
                                      << QJsonValue(QStringLiteral("[0,1]"));
        QTest::newRow("false-data") << QStringLiteral("@") << QJsonValue(false) << QJsonValue(false);
        QTest::newRow("zero-data") << QStringLiteral("@") << QJsonValue(0) << QJsonValue(0);
    }
    void results()
    {
        QFETCH(QString, query);
        QFETCH(QJsonValue, data);
        QFETCH(QJsonValue, expected);
        BindingFixture f;
        const auto result
            = evaluate(f, { { QStringLiteral("jmespath"), query }, { QStringLiteral("data"), data } });
        QVERIFY2(!result.failure, result.failure ? qPrintable(result.failure->message) : "");
        QCOMPARE(result.value, expected);
        QVERIFY(!result.pending);
        QCOMPARE(f.wire->calls.size(), 0);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void errors_data()
    {
        QTest::addColumn<QString>("query");
        QTest::addColumn<QString>("prefix");
        for (const auto &query : { QStringLiteral("let $x = `1` in $x"), QStringLiteral("a ? b : c"),
                 QStringLiteral("`1` + `2`"), QStringLiteral("$.foo"), QStringLiteral("entries["),
                 QStringLiteral("{a: b"), QStringLiteral("[0:a]") })
            QTest::newRow(qPrintable(query)) << query << QStringLiteral("Invalid JMESPath expression: ");
        QTest::newRow("wrong-function-type") << QStringLiteral("length(count)")
                                             << QStringLiteral("JMESPath expression length(count) failed: ");
        QTest::newRow("budget") << QString(16385, QLatin1Char('a'))
                                << QStringLiteral("JMESPath expression length budget exceeded");
    }
    void errors()
    {
        QFETCH(QString, query);
        QFETCH(QString, prefix);
        BindingFixture f;
        for (int i = 0; i < 2; ++i) {
            const auto result = evaluate(f,
                { { QStringLiteral("jmespath"), query },
                    { QStringLiteral("data"), QJsonObject { { QStringLiteral("count"), 3 } } } });
            QVERIFY(result.failure);
            QCOMPARE(result.failure->code, QStringLiteral("EXPRESSION_ERROR"));
            QVERIFY2(result.failure->message.startsWith(prefix), qPrintable(result.failure->message));
            if (query.size() <= 16384)
                QVERIFY(result.failure->message.contains(query));
            else
                QVERIFY(result.failure->message.size() < 256);
        }
        QCOMPARE(f.wire->calls.size(), 0);
    }
    void invalidArguments_data()
    {
        QTest::addColumn<QJsonObject>("args");
        QTest::newRow("missing-data")
            << QJsonObject { { QStringLiteral("jmespath"), QStringLiteral("anything") } };
        QTest::newRow("null-data") << QJsonObject { { QStringLiteral("jmespath"), QStringLiteral("@") },
            { QStringLiteral("data"), QJsonValue(QJsonValue::Null) } };
        QTest::newRow("missing-query") << QJsonObject { { QStringLiteral("data"), QJsonObject {} } };
        int i = 0;
        for (const auto &query : { QJsonValue(QJsonValue::Null), QJsonValue(42),
                 QJsonValue(QJsonArray { QStringLiteral("entries") }),
                 QJsonValue(QJsonObject { { QStringLiteral("jmespath"), QStringLiteral("entries") } }) })
            QTest::newRow(qPrintable(QStringLiteral("non-string-%1").arg(i++)))
                << QJsonObject { { QStringLiteral("jmespath"), query },
                       { QStringLiteral("data"), QJsonObject {} } };
    }
    void invalidArguments()
    {
        QFETCH(QJsonObject, args);
        BindingFixture f;
        const auto result = evaluate(f, args);
        QVERIFY(result.failure);
        QCOMPARE(result.failure->category, QStringLiteral("ExpressionError"));
        QCOMPARE(result.failure->code, QStringLiteral("EXPRESSION_ERROR"));
        QVERIFY(!result.pending);
        QCOMPARE(f.wire->calls.size(), 0);
    }
    void repeatedValidExpressions()
    {
        BindingFixture f;
        for (int i = 0; i < 3; ++i) {
            const QJsonObject row { { QStringLiteral("id"), i } };
            const QJsonObject document { { QStringLiteral("items"), QJsonArray { row } } };
            const auto result = evaluate(f,
                { { QStringLiteral("jmespath"), QStringLiteral("items[*].id") },
                    { QStringLiteral("data"), document } });
            QVERIFY(!result.failure);
            QCOMPARE(result.value, QJsonValue(QJsonArray { i }));
        }
    }
    void pendingQueryAndData_data()
    {
        QTest::addColumn<bool>("queryPending");
        QTest::addColumn<bool>("reject");
        QTest::newRow("query") << true << false;
        QTest::newRow("data") << false << false;
        QTest::newRow("rejected-query") << true << true;
        QTest::newRow("rejected-data") << false << true;
    }
    void pendingQueryAndData()
    {
        QFETCH(bool, queryPending);
        QFETCH(bool, reject);
        BindingFixture f;
        const auto result = std::make_shared<DeferredFunctionResult>();
        addDeferred(f, result);
        const auto deferred = call(QStringLiteral("defer"), {}, QStringLiteral("deferred"));
        const auto data = valueJson(R"({"entries":[{"name":"notes.md"}]})");
        const auto expression = call(QStringLiteral("transformData"),
            { { QStringLiteral("jmespath"),
                  queryPending ? QJsonValue(deferred) : QJsonValue(QStringLiteral("entries[*].name")) },
                { QStringLiteral("data"), queryPending ? data : QJsonValue(deferred) } });
        int deliveries = 0;
        auto subscription = f.data().subscribeDynamicValue(
            expression, { EvaluationUse::Binding }, [&](const Evaluation &) { ++deliveries; });
        QVERIFY(subscription.value().pending);
        QVERIFY(subscription.value().value.isNull());
        QCOMPARE(deliveries, 1);
        if (reject)
            QVERIFY(result->reject(QStringLiteral("Argument rejected")));
        else
            QVERIFY(result->resolve(queryPending ? QJsonValue(QStringLiteral("entries[*].name")) : data));
        QCOMPARE(deliveries, 2);
        QVERIFY(!subscription.value().pending);
        if (reject) {
            QVERIFY(subscription.value().failure);
            QVERIFY(subscription.value().failure->message.contains(QStringLiteral("Argument rejected")));
        } else {
            QVERIFY(!subscription.value().failure);
            QCOMPARE(subscription.value().value, valueJson(R"(["notes.md"] )"));
        }
        subscription.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void toolResultIsData()
    {
        BindingFixture f;
        f.allow(ToolGrant::ReadOnlyBackground);
        f.data().set(u"/secret", QStringLiteral("leaked"));
        auto subscription
            = f.data().subscribeDynamicValue(transform(QStringLiteral("structuredContent.row"), f.call()),
                { EvaluationUse::Binding }, [](const Evaluation &) { });
        QVERIFY(subscription.value().pending);
        QCOMPARE(f.wire->calls.size(), 1);
        auto reply = toolReply();
        reply.insert(QStringLiteral("structuredContent"),
            QJsonObject { { QStringLiteral("row"),
                QJsonObject { { QStringLiteral("@path"), QStringLiteral("/secret") } } } });
        f.wire->answerCall(0, reply);
        QTRY_VERIFY(!subscription.value().pending);
        QVERIFY(!subscription.value().failure);
        QCOMPARE(subscription.value().value,
            QJsonValue(QJsonObject { { QStringLiteral("@path"), QStringLiteral("/secret") } }));
        subscription.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
        QCOMPARE(f.client->pendingRequests(), 0);
    }
    void pendingDataDefersQueryFailure()
    {
        BindingFixture f;
        const auto pending = std::make_shared<DeferredFunctionResult>();
        addDeferred(f, pending);
        auto subscription = f.data().subscribeDynamicValue(
            transform(
                QStringLiteral("entries["), call(QStringLiteral("defer"), {}, QStringLiteral("deferred"))),
            { EvaluationUse::Binding }, [](const Evaluation &) { });
        QVERIFY(subscription.value().pending);
        QVERIFY(!subscription.value().failure);
        QVERIFY(pending->resolve(QJsonObject {}));
        QVERIFY(!subscription.value().pending);
        QVERIFY(subscription.value().failure);
        QVERIFY(subscription.value().failure->message.startsWith(
            QStringLiteral("Invalid JMESPath expression: entries[")));
        subscription.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void actionCompositionAndTargetOrdering()
    {
        BindingFixture f;
        f.allow();
        const auto expression = call(QStringLiteral("updateDataModel"),
            { { QStringLiteral("updates"),
                transform(QStringLiteral("{\"/answer\": structuredContent.n}"),
                    f.call({ { QStringLiteral("targetDataPath"), QStringLiteral("/payload") } })) } });
        QVERIFY(action(f, expression));
        QVERIFY(action(f, expression));
        QCOMPARE(f.wire->calls.size(), 2);
        QVERIFY(f.data().get(u"/answer").isUndefined());
        QCOMPARE(f.completions.size(), 0);
        f.wire->answerCall(1, dataReply(2));
        QTRY_COMPARE(f.data().get(u"/answer"), QJsonValue(2));
        QCOMPARE(f.data().get(u"/payload/structuredContent/n"), QJsonValue(2));
        f.wire->answerCall(0, dataReply(1));
        QTRY_COMPARE(f.completions.size(), 2);
        // Only the explicit tool target has a latest-write guard. The enclosing
        // updateDataModel acts on its own successful return in response order.
        QCOMPARE(f.data().get(u"/answer"), QJsonValue(1));
        QCOMPARE(f.data().get(u"/payload/structuredContent/n"), QJsonValue(2));
        QVERIFY(action(f, expression));
        auto error = toolReply();
        error.insert(QStringLiteral("isError"), true);
        f.wire->answerCall(2, error);
        QTRY_COMPARE(f.binding->pendingOperations(), 0);
        QCOMPARE(f.data().get(u"/answer"), QJsonValue(1));
        QCOMPARE(f.data().get(u"/payload/structuredContent/n"), QJsonValue(2));
        QCOMPARE(f.wire->calls.size(), 3);
        QCOMPARE(f.client->pendingRequests(), 0);
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void pendingToolArgumentsRefuseActivation()
    {
        BindingFixture f;
        const auto pending = std::make_shared<DeferredFunctionResult>();
        addDeferred(f, pending);
        f.allow();
        auto args = transform(
            QStringLiteral("{value: @}"), call(QStringLiteral("defer"), {}, QStringLiteral("deferred")));
        const auto expression = f.call({ { QStringLiteral("arguments"), args } });
        action(f, expression);
        QCOMPARE(f.wire->calls.size(), 0);
        QVERIFY(pending->resolve(1));
        QCOMPARE(f.wire->calls.size(), 0);
        QVERIFY(!f.errors.isEmpty());
        QVERIFY2(f.errors.last().message.contains(QStringLiteral("activated action")),
            qPrintable(f.errors.last().message));
        QCOMPARE(f.surface()->subscriptionStats().total(), 0);
    }
    void disposalCancelsPendingData()
    {
        BindingFixture f;
        const auto pending = std::make_shared<DeferredFunctionResult>();
        addDeferred(f, pending);
        auto subscription = f.data().subscribeDynamicValue(
            transform(
                QStringLiteral("rows[0]"), call(QStringLiteral("defer"), {}, QStringLiteral("deferred"))),
            { EvaluationUse::Binding }, [](const Evaluation &) { });
        QVERIFY(subscription.value().pending);
        f.remove();
        QCOMPARE(pending->outcome().status, DeferredFunctionStatus::Cancelled);
        QVERIFY(!pending->resolve(QJsonObject { { QStringLiteral("rows"), QJsonArray { 1 } } }));
        subscription.handle.reset();
        QCOMPARE(f.client->pendingRequests(), 0);
    }
};
QTEST_GUILESS_MAIN(TransformDataTest)
#include "tst_transform_data.moc"
