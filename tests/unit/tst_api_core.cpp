// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QtTest>
#include <core/catalog/catalog.h>
#include <core/datamodel/datacontext.h>
#include <core/processing/messageprocessor.h>
#include <core/resolution/node.h>
#include "rpc_clock.h"
#include <type_traits>

using namespace a2ui;

template<class T> concept HasLifetime = requires(T &value) { value.lifetime(); };
template<class T> concept HasActivationFlag = requires(T &value) { value.userActivated; };
template<class T> concept HasConstModel = requires(const T &value) { value.model(); value.rpc(); };
template<class T> concept HasTryProcess = requires(T &value) { value.tryProcessBytes(QByteArray{}); };

static QJsonObject envelope(QString action, QJsonObject body)
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {std::move(action), std::move(body)}};
}

static QJsonObject call()
{
    return {{QStringLiteral("@call"), QStringLiteral("remote")}, {QStringLiteral("catalogId"), QStringLiteral("basic")}};
}

class ApiCoreTest : public QObject {
    Q_OBJECT
private slots:
    void actionAdmissionRefusals()
    {
        verifyActionAdmission<SurfaceModel>();
    }

    void rpcConstructionBelongsToProcessor()
    {
        QVERIFY(!std::is_default_constructible_v<RpcHandler>);
        QVERIFY((!std::is_constructible_v<RpcHandler, RpcScheduler, std::chrono::milliseconds>));
        MessageProcessor processor;
        QCOMPARE(processor.rpc().pendingCallCount(), 0);
    }

    void catalogRequiresValidConstruction()
    {
        QVERIFY(!std::is_default_constructible_v<CatalogApi>);
    }

    void movedCatalogsRemainUsable()
    {
        QVERIFY(!std::is_default_constructible_v<CatalogApi>);
        auto source = Catalog::basic(QStringLiteral("moved"));
        auto api = source.api();
        auto movedApi = std::move(api);
        QCOMPARE(api.document(), movedApi.document());
        api = std::move(movedApi);
        QCOMPARE(movedApi.id(), QStringLiteral("moved"));
        auto target = std::move(source);
        QCOMPARE(source.api().id(), target.api().id());
        QVERIFY(source.implementation(u"formatString"));
        source = std::move(target);
        QVERIFY(target.implementation(u"formatString"));
        PayloadValidator temporary(Catalog::basic());
        QVERIFY(!temporary.validateFunction(u"formatString", {{QStringLiteral("value"), QStringLiteral("text")}}).isEmpty());
    }

    void validatorOwnsCatalog()
    {
        auto retained = std::make_shared<int>(0);
        const auto weak = std::weak_ptr<int>(retained);
        auto catalog = std::make_unique<Catalog>(Catalog::basic().api(), QMap<QString, FunctionImplementation>{
            {QStringLiteral("formatString"), [retained](const QJsonObject &, FunctionInvocationContext &) -> FunctionResult {
                return QJsonValue(*retained);
            }}});
        PayloadValidator validator(*catalog);
        retained.reset();
        catalog.reset();
        QVERIFY(!weak.expired());
        validator.validateComponent({{QStringLiteral("id"), QStringLiteral("root")},
            {QStringLiteral("component"), QStringLiteral("Text")}, {QStringLiteral("text"), QStringLiteral("hello")}});
    }

    void oldHandleCannotCancelReentrantReplacement()
    {
        rpc_test::Clock clock;
        ProcessorOptions options;
        options.rpcScheduler = clock.scheduler();
        MessageProcessor processor({Catalog::basic(QStringLiteral("basic"))}, options);
        processor.setOutboundListener([](QJsonObject) {});
        processor.processMessages(envelope(QStringLiteral("createSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}}));
        CallOptions explicitId;
        explicitId.functionCallId = QStringLiteral("same");
        RpcHandle second;
        int completions = 0;
        auto first = processor.callAgentFunction(QStringLiteral("s"), call(), [&](RpcResult result) {
            QVERIFY(!result.error);
            ++completions;
            // Deliberately violate the fresh-ID contract to test token identity.
            second = processor.callAgentFunction(QStringLiteral("s"), call(), [&](RpcResult next) {
                QVERIFY(!next.error);
                ++completions;
            }, explicitId);
        }, explicitId);
        const auto reply = envelope(QStringLiteral("agentFunctionResponse"), {
            {QStringLiteral("functionCallId"), QStringLiteral("same")}, {QStringLiteral("value"), 7}});
        processor.processMessages(reply);
        QCOMPARE(completions, 1);
        first.reset();
        QCOMPARE(processor.rpc().pendingCallCount(), 1);
        processor.processMessages(reply);
        QCOMPARE(completions, 2);
        QCOMPARE(clock.pending(), 0);
    }

    void invocationIsSynchronousBorrow()
    {
        QVERIFY(!std::is_copy_constructible_v<FunctionInvocationContext>);
        QVERIFY(!std::is_move_constructible_v<FunctionInvocationContext>);
    }

    void invocationSnapshotsSurviveDestruction()
    {
        std::unique_ptr<MessageProcessor> processor;
        QJsonValue read;
        QJsonValue formatted;
        QString locale;
        Catalog catalog(Catalog::basic(QStringLiteral("basic")).api(), {
            {QStringLiteral("formatString"), [&](const QJsonObject &args, FunctionInvocationContext &context) -> FunctionResult {
                read = context.read(u"/value");
                processor->processMessages(envelope(QStringLiteral("updateDataModel"), {
                    {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), QStringLiteral("/value")},
                    {QStringLiteral("value"), QStringLiteral("after")}}));
                formatted = context.interpolate(args.value(QStringLiteral("value")));
                locale = context.localeName();
                processor.reset();
                return formatted;
            }}});
        processor = std::make_unique<MessageProcessor>(QList<Catalog>{catalog});
        processor->processMessages(envelope(QStringLiteral("createSurface"), {
            {QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("catalogId"), QStringLiteral("basic")},
            {QStringLiteral("dataModel"), QJsonObject{{QStringLiteral("value"), QStringLiteral("before")}}}}));
        const DataContext data(processor->model().surface(u"s")->dataModel(), {}, *processor->model().surface(u"s"));
        const auto evaluated = data.resolveDynamicValue(QJsonObject{
            {QStringLiteral("@call"), QStringLiteral("formatString")},
            {QStringLiteral("args"), QJsonObject{{QStringLiteral("value"), QStringLiteral("${/value}")}}}});
        Q_UNUSED(evaluated);
        QVERIFY(!processor);
        QCOMPARE(read, QJsonValue(QStringLiteral("before")));
        QCOMPARE(formatted, QJsonValue(QStringLiteral("after")));
        QCOMPARE(locale, QStringLiteral("en-US"));
    }

    void processorHasConstViewsAndNoRawLifetime()
    {
        QVERIFY(HasConstModel<MessageProcessor>);
        QVERIFY(!HasLifetime<SurfaceModel>);
        verifyConstModel<MessageProcessor>();
        QVERIFY((std::is_const_v<std::remove_reference_t<decltype(std::declval<SurfaceModel &>().actions())>>));
        QVERIFY((std::is_const_v<std::remove_reference_t<decltype(std::declval<SurfaceModel &>().metadataSource())>>));
        QVERIFY(!std::is_copy_constructible_v<MessageProcessor>);
        QVERIFY(!std::is_move_constructible_v<MessageProcessor>);
    }

    void actionOptionsRequireExplicitConstruction()
    {
        QVERIFY((!std::is_convertible_v<QVariant, ActionDispatchOptions>));
        QVERIFY(!HasActivationFlag<ActionDispatchOptions>);
    }

    void utf8Diagnostic()
    {
        MessageProcessor processor;
        QByteArray input("{\"x\":\"");
        input.append(char(0xc3));
        input.append("\"}");
        try {
            processor.processBytes(input);
            QFAIL("Invalid UTF-8 was accepted");
        } catch (const A2uiParseError &error) {
            QCOMPARE(error.info().message, QStringLiteral("Invalid UTF-8"));
        }
    }

    void truncatedUtf8Diagnostic()
    {
        MessageProcessor processor;
        const QByteArray input = QByteArray("[]") + char(0xc3);
        try {
            processor.processBytes(input);
            QFAIL("Truncated UTF-8 was accepted");
        } catch (const A2uiParseError &error) {
            QCOMPARE(error.info().message, QStringLiteral("Invalid UTF-8"));
        }
    }

    void nonthrowingIngress()
    {
        verifyTryProcess<MessageProcessor>();
    }

private:
    template<class T> void verifyActionAdmission()
    {
        if constexpr (std::is_same_v<decltype(std::declval<T &>().dispatchAction(QJsonObject{}, QString{})), bool>) {
            T surface(QStringLiteral("s"), {});
            QVERIFY(!NodeAction{}.invoke());
            int errors = 0;
            auto reports = surface.errors().subscribe([&](const A2uiErrorInfo &) { ++errors; });
            const QJsonObject event{{QStringLiteral("event"), QJsonObject{{QStringLiteral("name"), QStringLiteral("go")}}}};
            QVERIFY(!surface.dispatchAction({}, QStringLiteral("root")));
            QVERIFY(!surface.dispatchAction({{QStringLiteral("event"), QJsonObject{}}}, QStringLiteral("root")));
            QVERIFY(!surface.dispatchAction(event, QStringLiteral("root"), ActionDispatchOptions{QVariantMap{{QStringLiteral("invalid"), true}}}));
            QVERIFY(!surface.dispatchAction(event, QStringLiteral("root"), {}, QStringLiteral("/~bad")));
            QCOMPARE(errors, 4);
            QVERIFY(surface.dispatchAction(event, QStringLiteral("root")));
            surface.dispose();
            QVERIFY(!surface.dispatchAction(event, QStringLiteral("root")));
        } else {
            QFAIL("dispatchAction must return admission");
        }
    }

    template<class T> void verifyConstModel()
    {
        if constexpr (HasConstModel<T>) {
            QVERIFY((std::is_same_v<decltype(std::declval<const T &>().model().surface(u"s")), const SurfaceModel *>));
        } else {
            QFAIL("Const processor views are missing");
        }
    }

    template<class T> void verifyTryProcess()
    {
        if constexpr (HasTryProcess<T>) {
            T processor;
            int reports = 0;
            processor.setOutboundListener([&](QJsonObject message) {
                validateOutbound(message);
                ++reports;
            });
            static_assert(noexcept(processor.tryProcessBytes(QByteArray{})));
            const auto error = processor.tryProcessBytes(QByteArray("{"));
            QVERIFY(error);
            QCOMPARE(error->category, QStringLiteral("ParseError"));
            QCOMPARE(reports, 1);
            QVERIFY(!processor.tryProcessBytes(QByteArray("[]")));
            QCOMPARE(reports, 1);
            auto doomed = std::make_unique<T>();
            doomed->setOutboundListener([&](QJsonObject) { doomed.reset(); });
            const auto destroyedError = doomed->tryProcessBytes(QByteArray("{"));
            QVERIFY(!doomed);
            QVERIFY(destroyedError);
            QCOMPARE(destroyedError->category, QStringLiteral("ParseError"));
        } else {
            QFAIL("tryProcessBytes is missing");
        }
    }
};

QTEST_GUILESS_MAIN(ApiCoreTest)
#include "tst_api_core.moc"
