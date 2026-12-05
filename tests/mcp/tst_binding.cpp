// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "bindinghelpers.h"
#include <mcp/bindingaccess.h>
#include <QTimer>
#include <core/resolution/noderesolver.h>
struct TwoPeerBindingFixture : BindingFixture {
    BindingTransport *wireB = nullptr;
    std::unique_ptr<McpClient> clientB;
    QList<A2uiErrorInfo> errorsB;
    Subscription errorLeaseB;
    explicit TwoPeerBindingFixture(BindingOptions options = {}, bool legacy = false)
        : BindingFixture(legacy,options)
    {
        processor.processMessages(uiCreate(QStringLiteral("second")));
        auto transport = std::make_unique<BindingTransport>(); wireB = transport.get();
        wireB->descriptor.insert(QStringLiteral("name"),QStringLiteral("echoB"));
        ClientOptions clientOptions; if (legacy) clientOptions.version = Version::V20251125;
        clientB = std::make_unique<McpClient>(std::move(transport),clientOptions); clientB->open();
        if (clientB->state() != McpClient::Ready) qFatal("Second test peer did not open");
        binding->addClient(QStringLiteral("second"),*clientB);
        binding->setGrants({grant(),grantB()});
        errorLeaseB = surfaceB()->errors().subscribe([this](const A2uiErrorInfo &error) { errorsB.append(error); });
    }
    ~TwoPeerBindingFixture() { if (binding) binding->close(); }
    SurfaceModel *surfaceB() { return processor.model().surface(u"second"); }
    DataContext dataB() { return DataContext(surfaceB()->dataModel(),{},*surfaceB()); }
    ToolGrant grantB() { auto value = grant(); value.clientId = QStringLiteral("second"); value.toolName = QStringLiteral("echoB"); value.surface = surfaceB(); return value; }
    bool actionB(QJsonObject args = {}) {
        return surfaceB()->dispatchAction({{QStringLiteral("functionCall"),call(args,QStringLiteral("echoB"))}},QStringLiteral("button"),{},QStringLiteral("/"),{},ActivationIntent::UserGesture);
    }
    a2ui::mcp::detail::BindingPeerRecords records(QStringView id) { return a2ui::mcp::detail::BindingAccess::peerRecords(*binding,id); }
    void warm(bool second, QString id, QString uri = QStringLiteral("a2ui://test/layout")) {
        auto wire = second ? wireB : this->wire;
        const auto calls = wire->calls.size(),reads = wire->reads.size();
        if (second) actionB(); else action();
        if (wire->calls.size() != calls+1) qFatal("Test template tool did not dispatch");
        wire->answerCall(calls,withReference(toolReply(),uri));
        if (wire->reads.size() != reads+1) qFatal("Test template resource did not dispatch");
        wire->answerRead(reads,resourceReply({uiCreate(id)},60000,uri));
    }
};
class BindingTest : public QObject {
    Q_OBJECT
private slots:
    void shapingGolden_data()
    {
        QTest::addColumn<QJsonObject>("result"); QTest::addColumn<QJsonObject>("expected");
        QFile file(QStringLiteral(A2UI_MCP_FIXTURES "/shaping-golden.json")); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto rows=QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("cases")).toArray();
        QVERIFY(!rows.isEmpty());
        for(const auto &value:rows) { const auto row=value.toObject(); QTest::newRow(qPrintable(row.value(QStringLiteral("name")).toString())) << row.value(QStringLiteral("result")).toObject() << row.value(QStringLiteral("expected")).toObject(); }
    }
    void shapingGolden()
    {
        QFETCH(QJsonObject,result); QFETCH(QJsonObject,expected);
        BindingFixture f; f.allow(); QVERIFY(f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}}));
        f.wire->answerCall(0,result); QCOMPARE(f.completions.size(),1);
        QCOMPARE(f.completions[0],QJsonValue(expected)); QCOMPARE(f.data().get(u"/answer"),QJsonValue(expected));
        QCOMPARE(f.wire->calls.size(),1); QCOMPARE(f.client->pendingRequests(),0); QCOMPARE(f.binding->pendingOperations(),0);
    }
    void staleCompletionReturnsItsOwnValue()
    {
        BindingFixture f; f.allow();
        const QJsonObject args{{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}};
        QVERIFY(f.action(args)); QVERIFY(f.action(args));
        QCOMPARE(f.wire->calls.size(),2);
        QVERIFY(f.wire->calls[0].id != f.wire->calls[1].id);
        f.wire->answerCall(1,toolReply(QStringLiteral("new")));
        f.wire->answerCall(0,toolReply(QStringLiteral("old")));
        QCOMPARE(f.completions.size(),2);
        QCOMPARE(f.completions[0].toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("new")));
        QCOMPARE(f.completions[1].toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("old")));
        QCOMPARE(f.data().get(u"/answer"),f.completions[0]);
        QCOMPARE(f.wire->calls.size(),2);
        QVERIFY(f.action(args)); QCOMPARE(f.wire->calls.size(),3);
        f.wire->answerCall(2,toolReply(QStringLiteral("third")));
        QCOMPARE(f.completions.size(),3); QCOMPARE(f.data().get(u"/answer"),f.completions[2]);
        f.errorLease.reset(); QCOMPARE(f.surface()->subscriptionStats().total(),0);
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0);
    }
    void resourceCompletionAfterCallerIdReuse()
    {
        BindingFixture f; f.allow(); QVERIFY(f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}}));
        f.wire->answerCall(0,withReference(toolReply())); QCOMPARE(f.wire->reads.size(),1);
        f.remove(); f.processor.processMessages(uiCreate(QStringLiteral("s")));
        f.data().set(u"/answer",QStringLiteral("replacement"));
        f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("late"))}));
        QVERIFY(!f.processor.model().surface(u"late"));
        QCOMPARE(f.data().get(u"/answer"),QJsonValue(QStringLiteral("replacement")));
        QCOMPARE(f.completions.size(),0); QCOMPARE(f.client->pendingRequests(),0);
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.surface()->subscriptionStats().total(),0);
        QVERIFY(f.action()); QCOMPARE(f.wire->calls.size(),1); // The old object's grant cannot authorize its replacement.
    }
    void failedResourceReadDoesNotApply()
    {
        BindingFixture f; f.allow(); f.data().set(u"/answer",17);
        QVERIFY(f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}}));
        f.wire->answerCall(0,withReference(uiReply({uiCreate(QStringLiteral("inline"))})));
        QCOMPARE(f.wire->reads.size(),1);
        emit f.wire->received(json(errorEnvelope(f.wire->reads[0].id,-32603)),{});
        QVERIFY(!f.processor.model().surface(u"inline")); QCOMPARE(f.data().get(u"/answer"),QJsonValue(17));
        QVERIFY(!f.errors.isEmpty()); QCOMPARE(f.completions.size(),0);
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0);
    }
    void unmountAndRevocationHaveSeparateEffects()
    {
        BindingFixture f; f.allow();
        auto create=uiCreate(QStringLiteral("s"));
        auto body=create.value(QStringLiteral("createSurface")).toObject();
        body.insert(QStringLiteral("components"),valueJson(R"([{"id":"root","component":"Text","text":{"@path":"/label"}}])"));
        create.insert(QStringLiteral("createSurface"),body);
        f.remove(); f.processor.processMessages(create); f.allow();
        f.data().set(u"/label",QStringLiteral("Mounted"));
        auto mounted=std::make_unique<NodeResolver>(*f.surface());
        QPointer<ComponentNode> oldNode=mounted->rootNode(); QVERIFY(oldNode);
        const auto oldWrite=oldNode->props().value(QStringLiteral("text")).value<WritableBinding>();
        QVERIFY(f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}}));
        mounted.reset(); QVERIFY(!oldNode || oldNode->disposed());
        QVERIFY_THROWS_EXCEPTION(A2uiStateError,oldWrite.set(QStringLiteral("withdrawn"))); QCOMPARE(f.data().get(u"/label"),QJsonValue(QStringLiteral("Mounted")));
        f.wire->answerCall(0); QCOMPARE(f.data().get(u"/answer").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("hello")));
        QVERIFY(f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}}));
        f.binding->revokeSurface(f.data().invocationOrigin());
        f.wire->answerCall(1,toolReply(QStringLiteral("revoked")));
        QCOMPARE(f.data().get(u"/answer").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("hello")));
        QVERIFY(f.action()); QCOMPARE(f.wire->calls.size(),2);
        auto remounted=std::make_unique<NodeResolver>(*f.surface()); QVERIFY(remounted->rootNode());
        remounted.reset(); QCOMPARE(f.surface()->subscriptionStats().total(),0);
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0);
    }
    void reentrantProcessorDeletion_data()
    {
        QTest::addColumn<bool>("sidecar"); QTest::addColumn<bool>("deleteBinding");
        QTest::newRow("standalone-processor") << false << false;
        QTest::newRow("standalone-both") << false << true;
        QTest::newRow("sidecar-processor") << true << false;
        QTest::newRow("sidecar-both") << true << true;
    }
    void reentrantProcessorDeletion()
    {
        QFETCH(bool,sidecar); QFETCH(bool,deleteBinding);
        auto transport=std::make_unique<BindingTransport>(); auto wire=transport.get();
        McpClient client(std::move(transport)); client.open(); QCOMPARE(client.state(),McpClient::Ready);
        auto ui=std::make_unique<MessageProcessor>(QList<Catalog>{Catalog::basic(QStringLiteral("basic"))});
        BindingOptions options; options.noticeCatalogId=QStringLiteral("basic");
        auto binding=std::make_unique<McpUiBinding>(*ui,options);
        ui->addCatalog(binding->createCatalog()); binding->addClient(QStringLiteral("peer"),client);
        std::unique_ptr<MessageProcessor> outer;
        if(sidecar) outer=std::make_unique<MessageProcessor>(QList<Catalog>{Catalog::basic(QStringLiteral("basic")),binding->createCatalog()});
        auto callerProcessor=sidecar?outer.get():ui.get(); callerProcessor->processMessages(uiCreate(QStringLiteral("s")));
        auto caller=callerProcessor->model().surface(u"s");
        ToolGrant grant; grant.clientId=QStringLiteral("peer"); grant.toolName=QStringLiteral("echo"); grant.surface=caller;
        grant.arguments=[](const QJsonObject &){return true;}; grant.allowHydration=true; grant.allowTargetWrite=true;
        grant.resourcePrefixes={QStringLiteral("a2ui://test/")}; binding->setGrants({grant});
        int completions=0;
        const QJsonObject expression{{QStringLiteral("@call"),QStringLiteral("callMcpTool")},{QStringLiteral("catalogId"),McpUiBinding::catalogId()},
            {QStringLiteral("args"),QJsonObject{{QStringLiteral("name"),QStringLiteral("echo")},{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}}}};
        QPointer<SurfaceGroupModel> model=&ui->model();
        connect(binding.get(),&McpUiBinding::surfaceAvailable,&client,[&] {if(deleteBinding) binding.reset(); ui.reset();});
        QVERIFY(caller->dispatchAction({{QStringLiteral("functionCall"),expression}},QStringLiteral("button"),ActionDispatchOptions({},[&](QJsonValue){++completions;}),QStringLiteral("/"),{},ActivationIntent::UserGesture));
        wire->answerCall(0,uiReply({uiCreate(QStringLiteral("native")),uiData(QStringLiteral("native"),42)}));
        QVERIFY(!ui); QVERIFY(model.isNull()); QCOMPARE(client.pendingRequests(),0); QCOMPARE(completions,0);
        if(binding) QCOMPARE(binding->pendingOperations(),0);
        if(sidecar) {QVERIFY(caller->dataModel().get(JsonPointer::parse(u"/answer")).isUndefined()); QCOMPARE(caller->subscriptionStats().total(),0);}
        wire->answerCall(0,uiReply({uiCreate(QStringLiteral("late"))})); QCOMPARE(completions,0);
    }
    void ownProfile()
    {
        BindingFixture f; auto catalog = f.binding->createCatalog();
        QVERIFY(catalog.api().id() != QStringLiteral("https://a2ui.org/specification/v1_0/catalogs/mcp/catalog.json"));
        QCOMPARE(catalog.api().functions().keys(),QStringList({QStringLiteral("callMcpTool"),QStringLiteral("regexCapture"),QStringLiteral("split"),QStringLiteral("transformData"),QStringLiteral("updateDataModel")}));
        QVERIFY(catalog.api().components().isEmpty());
        QVERIFY(!f.processor.hasOutboundListener());
    }
    void defaultDenyAndActivation()
    {
        BindingFixture f; f.action(); QCOMPARE(f.wire->calls.size(),0); QVERIFY(!f.errors.isEmpty());
        f.allow(); f.action({},ActivationIntent::Passive); QCOMPARE(f.wire->calls.size(),0);
        auto binding = f.bind(); QVERIFY(binding.value().failure); QCOMPARE(f.wire->calls.size(),0);
        binding.handle.reset();
        f.action(); f.action(); QCOMPARE(f.wire->calls.size(),2);
        QVERIFY(f.wire->calls[0].id != f.wire->calls[1].id);
        f.wire->answerCall(0); f.wire->answerCall(1);
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void explicitReadOnlyBinding()
    {
        BindingFixture f; f.allow(ToolGrant::ReadOnlyBackground);
        auto binding = f.bind(); QVERIFY(binding.value().pending); QVERIFY(binding.value().value.isNull());
        QCOMPARE(f.wire->calls.size(),1);
        f.wire->answerCall(0); QVERIFY(!binding.value().pending);
        QCOMPARE(binding.value().value.toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("hello")));
        QCOMPARE(f.wire->calls.size(),1); binding.handle.reset();
        QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void annotationCannotGrantOrOverrideEffects()
    {
        BindingFixture f;
        f.wire->descriptor.insert(QStringLiteral("annotations"),QJsonObject{{QStringLiteral("readOnlyHint"),true}});
        QVERIFY(f.client->refreshTools());
        auto denied = f.bind(); QVERIFY(denied.value().failure); denied.handle.reset();
        f.allow(ToolGrant::ReadOnlyBackground);
        f.wire->descriptor.insert(QStringLiteral("annotations"),QJsonObject{{QStringLiteral("destructiveHint"),true}});
        QVERIFY(f.client->refreshTools());
        auto effect = f.bind(); QVERIFY(effect.value().failure); QCOMPARE(f.wire->calls.size(),0); effect.handle.reset();
    }
    void argumentsAndTargets()
    {
        BindingFixture f; auto grant = f.grant(); grant.arguments = [](const QJsonObject &args) { return args.value(QStringLiteral("ok")).toBool(); };
        f.binding->setGrants({grant}); f.action(); QCOMPARE(f.wire->calls.size(),0);
        const QJsonObject args{{QStringLiteral("ok"),true}};
        f.action({{QStringLiteral("arguments"),args},{QStringLiteral("targetDataPath"),QStringLiteral("answer")}},ActivationIntent::UserGesture,QStringLiteral("/scope"));
        QCOMPARE(f.wire->calls.size(),1); f.wire->answerCall(0);
        QCOMPARE(f.data().get(u"/scope/answer").toObject().value(QStringLiteral("toolInput")),QJsonValue(args));
        f.action({{QStringLiteral("arguments"),42}}); QCOMPARE(f.wire->calls.size(),1);
        f.action({{QStringLiteral("arguments"),args},{QStringLiteral("targetDataPath"),QStringLiteral("/__proto__/x")}}); QCOMPARE(f.wire->calls.size(),1);
        grant.allowTargetWrite = false; f.binding->setGrants({grant});
        f.action({{QStringLiteral("arguments"),args},{QStringLiteral("targetDataPath"),QStringLiteral("/x")}}); QCOMPARE(f.wire->calls.size(),1);
    }
    void latestWrite_data()
    {
        QTest::addColumn<bool>("newestFails"); QTest::newRow("success") << false; QTest::newRow("failure") << true;
    }
    void latestWrite()
    {
        QFETCH(bool,newestFails); BindingFixture f; f.allow();
        const QJsonObject args{{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}};
        f.action(args); f.action(args);
        auto newest = toolReply(QStringLiteral("new")); if (newestFails) newest.insert(QStringLiteral("isError"),true);
        f.wire->answerCall(1,newest); f.wire->answerCall(0,toolReply(QStringLiteral("old")));
        if (newestFails) QVERIFY(f.data().get(u"/answer").isUndefined());
        else QCOMPARE(f.data().get(u"/answer").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("new")));
        QCOMPARE(f.binding->pendingOperations(),0);
    }
    void releaseAndLateResult()
    {
        BindingFixture f; f.allow(ToolGrant::ReadOnlyBackground);
        auto binding = f.bind({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        QCOMPARE(f.binding->pendingOperations(),1); binding.handle.reset();
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0);
        QCOMPARE(f.wire->cancelled.size(),1); QCOMPARE(f.surface()->subscriptionStats().total(),0);
        f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("late"))}));
        QVERIFY(!f.processor.model().surface(u"late")); QVERIFY(f.data().get(u"/answer").isUndefined());
    }
    void disposalAndReplacement()
    {
        BindingFixture f; f.allow(); f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        f.remove(); f.processor.processMessages(uiCreate(QStringLiteral("s")));
        f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("late"))}));
        QVERIFY(!f.processor.model().surface(u"late")); QVERIFY(f.data().get(u"/answer").isUndefined());
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0);
        f.action(); QCOMPARE(f.wire->calls.size(),1);
    }
    void revokedPolicyAtDispatch()
    {
        BindingFixture f; auto grant = f.grant(); int checks = 0;
        grant.arguments = [&](const QJsonObject &) { if (++checks == 2) f.binding->setGrants({}); return true; };
        f.binding->setGrants({grant}); f.action();
        QCOMPARE(checks,2); QCOMPARE(f.wire->calls.size(),0); QCOMPARE(f.binding->pendingOperations(),0);
    }
    void resultShaping()
    {
        BindingFixture f; f.allow(); f.action();
        auto result = toolReply(QStringLiteral("{\"a\":1}"));
        auto content = result.value(QStringLiteral("content")).toArray();
        content.append(QJsonObject{{QStringLiteral("type"),QStringLiteral("text")},{QStringLiteral("text"),QStringLiteral("prose")}});
        content.append(QJsonObject{{QStringLiteral("type"),QStringLiteral("text")},{QStringLiteral("text"),QStringLiteral("[2]")}});
        result.insert(QStringLiteral("content"),content); result.insert(QStringLiteral("structuredContent"),42);
        f.wire->answerCall(0,result); QCOMPARE(f.completions.size(),1);
        auto value = f.completions[0].toObject(); QCOMPARE(value.value(QStringLiteral("toolResult")),QJsonValue(result));
        QVERIFY(!value.contains(QStringLiteral("structuredContent")));
        QCOMPARE(value.value(QStringLiteral("json")),valueJson("[{\"a\":1},[2]]"));
        QCOMPARE(value.value(QStringLiteral("text")),QJsonValue(QStringLiteral("{\"a\":1}\nprose\n[2]")));
    }
    void inlineHydrationAndForeignCollision()
    {
        BindingFixture f; f.allow(); f.action();
        f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("native")),uiData(QStringLiteral("native"),7)}));
        auto surface = f.processor.model().surface(u"native"); QVERIFY(surface); QCOMPARE(surface->dataModel().get(JsonPointer::parse(u"/value")),QJsonValue(7));
        f.action(); f.wire->answerCall(1,uiReply({uiCreate(QStringLiteral("s")),uiData(QStringLiteral("native"),8)}));
        QCOMPARE(surface->dataModel().get(JsonPointer::parse(u"/value")),QJsonValue(7)); QVERIFY(!f.errors.isEmpty());
        f.binding->close(); QVERIFY(!f.processor.model().surface(u"native")); QVERIFY(f.surface());
    }
    void templateBeforeInlineAndCache()
    {
        BindingFixture f; f.allow(); f.action();
        f.wire->answerCall(0,withReference(uiReply({uiData(QStringLiteral("native"),7)})));
        QVERIFY(!f.processor.model().surface(u"native")); QCOMPARE(f.wire->reads.size(),1);
        f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("native"))}));
        auto surface = f.processor.model().surface(u"native"); QVERIFY(surface); QCOMPARE(surface->dataModel().get(JsonPointer::parse(u"/value")),QJsonValue(7));
        f.action(); f.wire->answerCall(1,withReference(uiReply({uiData(QStringLiteral("native"),8)})));
        QCOMPARE(f.wire->reads.size(),1); QCOMPARE(f.processor.model().surface(u"native"),surface);
        QCOMPARE(surface->dataModel().get(JsonPointer::parse(u"/value")),QJsonValue(8));
        f.processor.model().deleteSurface(u"native");
        f.action(); f.wire->answerCall(2,withReference(uiReply({uiData(QStringLiteral("native"),9)})));
        QCOMPARE(f.wire->reads.size(),1); QVERIFY(f.processor.model().surface(u"native"));
        QCOMPARE(f.processor.model().surface(u"native")->dataModel().get(JsonPointer::parse(u"/value")),QJsonValue(9));
    }
    void htmlNotice()
    {
        BindingFixture f; f.allow(); QSignalSpy notices(f.binding.get(),&McpUiBinding::unsupportedUi);
        f.action(); f.wire->answerCall(0,withReference(toolReply(),QStringLiteral("ui://web/secret")));
        QCOMPARE(f.wire->reads.size(),0); QCOMPARE(notices.size(),1);
        QCOMPARE(notices[0][0].toString(),QStringLiteral("This tool provides a web app that this client cannot display"));
        QCOMPARE(f.processor.model().surfaceIds().size(),2);
        for (const auto &id : f.processor.model().surfaceIds()) if (id != QLatin1String("s")) {
            auto component = f.processor.model().surface(id)->componentsModel().get(u"root"); QVERIFY(component);
            QCOMPARE(component->type,QStringLiteral("Text")); QCOMPARE(component->properties.value(QStringLiteral("text")),QJsonValue(notices[0][0].toString()));
        }
        QVERIFY(!f.completions[0].toObject().contains(QStringLiteral("html")));
    }
    void sidecarKeepsOuterListener()
    {
        BindingFixture f; MessageProcessor outer({Catalog::basic(QStringLiteral("basic")),f.binding->createCatalog()});
        QJsonArray outbound; outer.setOutboundListener([&](QJsonObject message) { outbound.append(message); });
        outer.processMessages(uiCreate(QStringLiteral("s"))); auto caller = outer.model().surface(u"s");
        auto grant = f.grant(); grant.surface = caller; f.binding->setGrants({grant});
        caller->dispatchAction({{QStringLiteral("functionCall"),f.call({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}})}},QStringLiteral("button"),{},QStringLiteral("/"),{},ActivationIntent::UserGesture);
        QCOMPARE(f.wire->calls.size(),1);
        f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("native")),uiData(QStringLiteral("native"),7)}));
        QVERIFY(f.processor.model().surface(u"native")); QVERIFY(!outer.model().surface(u"native"));
        QVERIFY(DataContext(caller->dataModel(),{},*caller).get(u"/answer").isObject());
        QVERIFY(f.data().get(u"/answer").isUndefined()); QVERIFY(outbound.isEmpty());
        caller->dispatchAction(valueJson("{\"event\":{\"name\":\"outer-event\",\"context\":{}}}").toObject(),QStringLiteral("button"));
        QCOMPARE(outbound.size(),1); QVERIFY(outbound[0].toObject().contains(QStringLiteral("action")));
        QVERIFY(outer.hasOutboundListener()); QVERIFY(!f.processor.hasOutboundListener());
    }
    void ambiguousRoutes()
    {
        BindingFixture f; auto transport = std::make_unique<BindingTransport>(); auto wire = transport.get();
        McpClient second(std::move(transport)); second.open(); f.binding->addClient(QStringLiteral("second"),second);
        auto a = f.grant(),b = a; b.clientId = QStringLiteral("second"); f.binding->setGrants({a,b});
        f.action(); QCOMPARE(f.wire->calls.size(),0); QCOMPARE(wire->calls.size(),0);
        f.binding->setGrants({b}); f.action(); QCOMPARE(wire->calls.size(),1); QCOMPARE(f.wire->calls.size(),0);
        wire->answerCall(0); f.binding->removeClient(u"second"); f.action(); QCOMPARE(wire->calls.size(),1);
    }
    void pendingArgumentsCannotCarryActivation()
    {
        BindingFixture f; auto deferred = std::make_shared<DeferredFunctionResult>();
        auto doc = Catalog::basic(QStringLiteral("argument")).api().document();
        auto defs = doc.value(QStringLiteral("$defs")).toObject(); defs.remove(QStringLiteral("anyFunction")); doc.insert(QStringLiteral("$defs"),defs);
        doc.insert(QStringLiteral("functions"),valueJson("{\"defer\":{\"returnType\":\"any\",\"parameters\":{\"type\":\"object\"}}}"));
        f.processor.addCatalog(Catalog(CatalogApi::fromJson(doc),{{QStringLiteral("defer"),[deferred](const QJsonObject &,FunctionInvocationContext &) -> FunctionResult { return deferred; }}}));
        // Catalog availability is a creation-time snapshot.
        f.remove(); f.processor.processMessages(uiCreate(QStringLiteral("s"))); f.allow();
        auto argument = valueJson("{\"@call\":\"defer\",\"catalogId\":\"argument\",\"args\":{}}").toObject();
        f.action({{QStringLiteral("arguments"),argument}}); QCOMPARE(f.wire->calls.size(),0);
        QVERIFY(deferred->resolve(QJsonObject{})); QCOMPARE(f.wire->calls.size(),0);
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void concurrentTemplateReadAndCancellation()
    {
        BindingFixture f; f.allow(ToolGrant::ReadOnlyBackground);
        auto a = f.bind({{QStringLiteral("arguments"),QJsonObject{{QStringLiteral("n"),1}}}});
        auto b = f.bind({{QStringLiteral("arguments"),QJsonObject{{QStringLiteral("n"),2}}}});
        f.wire->answerCall(0,withReference(uiReply({uiData(QStringLiteral("native"),1)})));
        f.wire->answerCall(1,withReference(uiReply({uiData(QStringLiteral("native"),2)})));
        QCOMPARE(f.wire->reads.size(),1); a.handle.reset(); QCOMPARE(f.client->pendingRequests(),1);
        f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("native"))}));
        QVERIFY(!b.value().pending); QVERIFY(!b.value().failure);
        QCOMPARE(f.processor.model().surface(u"native")->dataModel().get(JsonPointer::parse(u"/value")),QJsonValue(2));
        b.handle.reset(); QCOMPARE(f.surface()->subscriptionStats().total(),0); QCOMPARE(f.binding->pendingOperations(),0);
    }
    void ttlZeroAndInvalidation_data()
    {
        QTest::addColumn<bool>("legacy"); QTest::newRow("modern") << false; QTest::newRow("legacy") << true;
    }
    void ttlZeroAndInvalidation()
    {
        QFETCH(bool,legacy); BindingFixture f(legacy); f.allow();
        f.action(); f.wire->answerCall(0,withReference(toolReply()));
        f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("native"))},0));
        f.action(); f.wire->answerCall(1,withReference(toolReply()));
        QCOMPARE(f.wire->reads.size(),legacy ? 1 : 2);
        if (!legacy) f.wire->answerRead(1,resourceReply({uiCreate(QStringLiteral("native"))}));
        f.binding->invalidateTemplates(); QVERIFY(f.processor.model().surface(u"native"));
        f.action(); f.wire->answerCall(2,withReference(toolReply())); QCOMPARE(f.wire->reads.size(),legacy ? 2 : 3);
        f.binding->invalidateTemplates(); QCOMPARE(f.client->pendingRequests(),0); QCOMPARE(f.binding->pendingOperations(),0);
        f.wire->answerRead(f.wire->reads.size()-1,resourceReply({uiCreate(QStringLiteral("stale"))}));
        QVERIFY(!f.processor.model().surface(u"stale"));
    }
    void partialInstallationIsRefused()
    {
        BindingFixture f; f.allow(); f.action(); f.wire->answerCall(0,withReference(toolReply()));
        f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("one")),uiCreate(QStringLiteral("two"))}));
        QVERIFY(f.processor.model().surface(u"one")); QVERIFY(f.processor.model().surface(u"two"));
        f.processor.model().deleteSurface(u"one"); f.action();
        f.wire->answerCall(1,withReference(uiReply({uiData(QStringLiteral("two"),8)})));
        QVERIFY(!f.processor.model().surface(u"one"));
        QVERIFY(f.processor.model().surface(u"two")->dataModel().get(JsonPointer::parse(u"/value")).isUndefined());
        QVERIFY(!f.errors.isEmpty()); QCOMPARE(f.binding->pendingOperations(),0);
    }
    void audienceAndUntypedJson()
    {
        BindingFixture f; f.allow(); f.action();
        auto resource = typed({uiCreate(QStringLiteral("hidden"))}); resource.insert(QStringLiteral("annotations"),valueJson("{\"audience\":[\"assistant\"]}"));
        auto result = toolReply(QString::fromUtf8(QJsonDocument(QJsonArray{uiCreate(QStringLiteral("untyped"))}).toJson()));
        auto content = result.value(QStringLiteral("content")).toArray(); content.append(resource); result.insert(QStringLiteral("content"),content);
        f.wire->answerCall(0,result); QVERIFY(!f.processor.model().surface(u"hidden")); QVERIFY(!f.processor.model().surface(u"untyped"));
        QCOMPARE(f.completions.size(),1); QVERIFY(f.completions[0].toObject().contains(QStringLiteral("json")));
    }
    void invalidTypedDocuments_data()
    {
        QTest::addColumn<int>("which");
        const char *names[]{"missing-version","wrong-version","renderer-rpc","agent-response","blob","external-uri","malformed-json","foreign-update","mime-conflict"};
        for (int i=0;i<9;++i) QTest::newRow(names[i]) << i;
    }
    void invalidTypedDocuments()
    {
        QFETCH(int,which); BindingFixture f; f.allow(); f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        auto bad = uiCreate(QStringLiteral("bad"));
        if (which == 0) bad.remove(QStringLiteral("version"));
        if (which == 1) bad.insert(QStringLiteral("version"),QStringLiteral("0.9"));
        if (which == 2) bad = uiMessage(QStringLiteral("callRendererFunction"),valueJson("{\"surfaceId\":\"s\",\"functionCallId\":\"poison\",\"callFunction\":{\"@call\":\"openUrl\",\"catalogId\":\"basic\",\"args\":{\"url\":\"https://example.test/\"}}}").toObject());
        if (which == 3) bad = uiMessage(QStringLiteral("agentFunctionResponse"),valueJson("{\"functionCallId\":\"poison\",\"value\":42}").toObject());
        if (which == 7) bad = uiData(QStringLiteral("s"),42);
        auto block = typed({uiCreate(QStringLiteral("first")),bad}); auto resource = block.value(QStringLiteral("resource")).toObject();
        if (which == 4) { resource.remove(QStringLiteral("text")); resource.insert(QStringLiteral("blob"),QStringLiteral("e30=")); }
        if (which == 5) resource.insert(QStringLiteral("uri"),QStringLiteral("file:///private/resource"));
        if (which == 6) resource.insert(QStringLiteral("text"),QStringLiteral("{"));
        block.insert(QStringLiteral("resource"),resource);
        if (which == 8) block.insert(QStringLiteral("mimeType"),QStringLiteral("text/html"));
        auto result = toolReply(); result.insert(QStringLiteral("content"),QJsonArray{block});
        f.wire->answerCall(0,result); QVERIFY(!f.processor.model().surface(u"first")); QVERIFY(!f.processor.model().surface(u"bad"));
        QVERIFY(f.data().get(u"/answer").isUndefined()); QVERIFY(!f.errors.isEmpty()); QCOMPARE(f.binding->pendingOperations(),0);
    }
    void cacheReturnedUrisRemainGranted()
    {
        BindingFixture f; auto grant = f.grant(); grant.resourcePrefixes.clear();
        grant.resourceUris = {QStringLiteral("a2ui://test/layout"),QStringLiteral("a2ui://test/other")}; f.binding->setGrants({grant});
        f.action(); f.wire->answerCall(0,withReference(toolReply())); f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("native"))},60000,QStringLiteral("a2ui://test/other")));
        QVERIFY(f.processor.model().surface(u"native"));
        grant.resourceUris.removeLast(); f.binding->setGrants({grant}); f.action(); f.wire->answerCall(1,withReference(uiReply({uiData(QStringLiteral("native"),8)})));
        QCOMPARE(f.wire->reads.size(),1); QVERIFY(!f.errors.isEmpty());
        QVERIFY(f.processor.model().surface(u"native")->dataModel().get(JsonPointer::parse(u"/value")).isUndefined());
    }
    void reentrantSurfaceReplacementIsNeverOwned()
    {
        MessageProcessor ui({Catalog::basic(QStringLiteral("basic"))}); bool replace = true;
        connect(&ui.model(),&SurfaceGroupModel::surfaceAdded,&ui.model(),[&](SurfaceModel *surface) {
            if (replace && surface->id() == QLatin1String("native")) { replace = false; ui.model().deleteSurface(u"native"); ui.processMessages(uiCreate(QStringLiteral("native"))); }
        });
        McpUiBinding binding(ui); BindingFixture caller; ui.addCatalog(binding.createCatalog());
        binding.addClient(QStringLiteral("peer"),*caller.client); auto grant = caller.grant(); binding.setGrants({grant});
        // The caller's catalog must point at this binding, not its fixture binding.
        MessageProcessor outer({Catalog::basic(QStringLiteral("basic")),binding.createCatalog()}); outer.processMessages(uiCreate(QStringLiteral("s")));
        grant.surface = outer.model().surface(u"s"); binding.setGrants({grant});
        grant.surface->dispatchAction({{QStringLiteral("functionCall"),caller.call()}},QStringLiteral("button"),{},QStringLiteral("/"),{},ActivationIntent::UserGesture);
        caller.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("native")),uiData(QStringLiteral("native"),42)}));
        auto replacement = ui.model().surface(u"native"); QVERIFY(replacement);
        QVERIFY(replacement->dataModel().get(JsonPointer::parse(u"/value")).isUndefined());
        binding.close(); QCOMPARE(ui.model().surface(u"native"),replacement);
    }
    void failedHydrationCleansOnlyNewSurfaces()
    {
        BindingFixture f; f.allow(); f.action(); f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("existing"))}));
        auto invalid = uiMessage(QStringLiteral("updateComponents"),valueJson("{\"surfaceId\":\"fresh\",\"components\":[{\"id\":\"root\",\"component\":\"Unknown\"}]}").toObject());
        f.action(); f.wire->answerCall(1,uiReply({uiData(QStringLiteral("existing"),7),uiCreate(QStringLiteral("fresh")),invalid}));
        QVERIFY(!f.processor.model().surface(u"fresh"));
        QCOMPARE(f.processor.model().surface(u"existing")->dataModel().get(JsonPointer::parse(u"/value")),QJsonValue(7));
        QVERIFY(!f.errors.isEmpty());
    }
    void closeKeepsReplacements()
    {
        BindingFixture f; f.allow(); f.action(); f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("native"))}));
        f.processor.model().deleteSurface(u"native"); f.processor.processMessages(uiCreate(QStringLiteral("native")));
        auto replacement = f.processor.model().surface(u"native"); f.binding->close(); QCOMPARE(f.processor.model().surface(u"native"),replacement);
    }
    void operationDeadlineIncludesResources()
    {
        BindingOptions options; options.callTimeoutMs = 100; BindingFixture f(false,options); f.allow(); f.action();
        f.wire->answerCall(0,withReference(toolReply())); QCOMPARE(f.wire->reads.size(),1);
        QTRY_COMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0); QVERIFY(!f.errors.isEmpty());
        for (auto timer : f.binding->findChildren<QTimer *>()) QVERIFY(!timer->isActive());
        f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("late"))})); QVERIFY(!f.processor.model().surface(u"late"));
    }
    void independentPathsAndUiResponseOrder()
    {
        BindingFixture f; f.allow(); f.action(); f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("native"))}));
        f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/other")}});
        f.wire->answerCall(2,withReference(uiReply({uiData(QStringLiteral("native"),2)}),QString{}));
        f.wire->answerCall(3,toolReply(QStringLiteral("independent")));
        f.wire->answerCall(1,uiReply({uiData(QStringLiteral("native"),1)}));
        QCOMPARE(f.processor.model().surface(u"native")->dataModel().get(JsonPointer::parse(u"/value")),QJsonValue(1));
        QCOMPARE(f.data().get(u"/answer").toObject().value(QStringLiteral("toolResult")).toObject().value(QStringLiteral("content")).toArray(),uiReply({uiData(QStringLiteral("native"),2)}).value(QStringLiteral("content")).toArray());
        QCOMPARE(f.data().get(u"/other").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("independent")));
    }
    void failedToolNeverApplies_data()
    {
        QTest::addColumn<int>("which"); QTest::newRow("tool-error") << 0; QTest::newRow("interaction") << 1; QTest::newRow("rpc-error") << 2;
    }
    void failedToolNeverApplies()
    {
        QFETCH(int,which); BindingFixture f; f.allow(); f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        auto result = uiReply({uiCreate(QStringLiteral("refused"))});
        if (which == 0) result.insert(QStringLiteral("isError"),true);
        if (which == 1) result.insert(QStringLiteral("resultType"),QStringLiteral("input_required"));
        if (which == 2) emit f.wire->received(json(errorEnvelope(f.wire->calls[0].id,-32603)),{});
        else f.wire->answerCall(0,result);
        QVERIFY(!f.processor.model().surface(u"refused")); QVERIFY(f.data().get(u"/answer").isUndefined());
        QVERIFY(!f.errors.isEmpty()); QCOMPARE(f.binding->pendingOperations(),0);
    }
    void resourceNamespaceAndHydrationAuthority()
    {
        BindingFixture f; auto grant = f.grant(); grant.allowHydration = false; f.binding->setGrants({grant});
        f.action(); f.wire->answerCall(0,withReference(toolReply())); QCOMPARE(f.wire->reads.size(),0);
        grant.allowHydration = true; grant.resourcePrefixes.clear(); f.binding->setGrants({grant});
        f.action(); f.wire->answerCall(1,withReference(toolReply())); QCOMPARE(f.wire->reads.size(),0);
        grant.resourceUris = {QStringLiteral("a2ui://test/layout")}; f.binding->setGrants({grant});
        f.action(); f.wire->answerCall(2,withReference(toolReply())); QCOMPARE(f.wire->reads.size(),1);
        f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("bad"))},60000,QStringLiteral("a2ui://test/ungranted")));
        QVERIFY(!f.processor.model().surface(u"bad")); QCOMPARE(f.binding->pendingOperations(),0);
    }
    void budgetRefusals_data()
    {
        QTest::addColumn<int>("which"); QTest::newRow("messages") << 0; QTest::newRow("result") << 1; QTest::newRow("exchange") << 2; QTest::newRow("capacity") << 3; QTest::newRow("resource-count") << 4;
    }
    void budgetRefusals()
    {
        QFETCH(int,which); BindingOptions options;
        if (which == 0) options.maxMessages = 1;
        if (which == 1) options.maxResultBytes = 32;
        if (which == 2) options.maxExchangeBytes = 512;
        if (which == 3) options.maxSurfaceOperations = 1;
        if (which == 4) options.maxResources = 1;
        BindingFixture f(false,options); f.allow(); f.action();
        if (which == 3) { f.action(); QCOMPARE(f.wire->calls.size(),1); f.binding->setGrants({}); }
        else if (which == 4) {
            auto result = toolReply(); result.insert(QStringLiteral("content"),QJsonArray{typed({uiCreate(QStringLiteral("bad"))}),typed({uiCreate(QStringLiteral("other"))})});
            f.wire->answerCall(0,result);
        } else if (which == 2) {
            f.wire->answerCall(0,withReference(toolReply()));
            f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("bad")),uiData(QStringLiteral("bad"),QString(1024,QLatin1Char('x')))}));
        } else f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("bad")),uiData(QStringLiteral("bad"),42)}));
        QVERIFY(!f.processor.model().surface(u"bad")); QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0);
        QVERIFY(!f.errors.isEmpty());
    }
    void cacheEvictionKeepsLiveSurfaces()
    {
        BindingOptions options; options.maxTemplateEntries = 1; BindingFixture f(false,options); f.allow();
        for (int i=0;i<2;++i) {
            const auto id = QStringLiteral("native%1").arg(i),uri = QStringLiteral("a2ui://test/layout%1").arg(i);
            f.action(); f.wire->answerCall(i,withReference(toolReply(),uri)); f.wire->answerRead(i,resourceReply({uiCreate(id)},60000,uri));
        }
        QVERIFY(f.processor.model().surface(u"native0")); QVERIFY(f.processor.model().surface(u"native1"));
        f.action(); f.wire->answerCall(2,withReference(toolReply(),QStringLiteral("a2ui://test/layout0"))); QCOMPARE(f.wire->reads.size(),3);
        f.wire->answerRead(2,resourceReply({uiCreate(QStringLiteral("native0"))},60000,QStringLiteral("a2ui://test/layout0")));
        QCOMPARE(f.binding->pendingOperations(),0); QVERIFY(f.processor.model().surface(u"native0")); QVERIFY(f.errors.isEmpty());
    }
    void reentrantBindingDeletion()
    {
        BindingFixture f; f.allow();
        connect(f.binding.get(),&McpUiBinding::surfaceAvailable,&f.processor.model(),[&] { f.binding.reset(); });
        f.action(); f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("native")),uiData(QStringLiteral("native"),42)}));
        QVERIFY(!f.binding); QVERIFY(!f.processor.model().surface(u"native")); QCOMPARE(f.client->pendingRequests(),0);
    }
    void reentrantGrantReplacement()
    {
        BindingFixture f; f.allow(ToolGrant::ReadOnlyBackground); auto binding = f.bind();
        auto lease = f.data().subscribeDynamicValue(f.call({{QStringLiteral("arguments"),QJsonObject{{QStringLiteral("second"),true}}}}),{EvaluationUse::Binding},[&](const Evaluation &value) {
            if (value.cancelled) f.binding->setGrants({f.grant()});
        });
        f.binding->setGrants({}); binding.handle.reset(); lease.handle.reset();
        f.action(); QCOMPARE(f.wire->calls.size(),3); f.wire->answerCall(2); QCOMPARE(f.binding->pendingOperations(),0);
    }
    void legacyResourceNotificationInvalidates()
    {
        BindingFixture f(true); f.allow(); f.action(); f.wire->answerCall(0,withReference(toolReply()));
        f.wire->answerRead(0,resourceReply({uiCreate(QStringLiteral("native"))}));
        emit f.wire->received(json(QJsonObject{{QStringLiteral("jsonrpc"),QStringLiteral("2.0")},{QStringLiteral("method"),QStringLiteral("notifications/resources/updated")},
            {QStringLiteral("params"),QJsonObject{{QStringLiteral("uri"),QStringLiteral("a2ui://test/layout")}}}}),{});
        f.action(); f.wire->answerCall(1,withReference(toolReply())); QCOMPARE(f.wire->reads.size(),2);
        f.wire->answerRead(1,resourceReply({uiCreate(QStringLiteral("native"))})); QVERIFY(f.errors.isEmpty());
    }
    void agentRpcCannotInvokeTool()
    {
        BindingFixture f; f.allow(ToolGrant::ReadOnlyBackground); QJsonArray outbound;
        f.processor.setOutboundListener([&](QJsonObject message) { outbound.append(message); });
        f.processor.processMessages(uiMessage(QStringLiteral("callRendererFunction"),QJsonObject{
            {QStringLiteral("surfaceId"),QStringLiteral("s")},{QStringLiteral("functionCallId"),QStringLiteral("inbound")},
            {QStringLiteral("callFunction"),f.call()}}));
        QCOMPARE(f.wire->calls.size(),0); QVERIFY(!outbound.isEmpty());
        auto response = outbound.last().toObject().value(QStringLiteral("rendererFunctionResponse")).toObject();
        QVERIFY(response.contains(QStringLiteral("error"))); QCOMPARE(response.value(QStringLiteral("functionCallId")).toString(),QStringLiteral("inbound"));
    }
    void closeCancelsWorkAndOwnedUi()
    {
        BindingFixture f; f.allow(); f.action(); f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("native"))}));
        f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}}); f.client->close();
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0);
        QVERIFY(!f.processor.model().surface(u"native")); QVERIFY(f.surface());
        f.wire->answerCall(1,uiReply({uiCreate(QStringLiteral("late"))}));
        QVERIFY(!f.processor.model().surface(u"late")); QVERIFY(f.data().get(u"/answer").isUndefined());
        QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void typedHtmlAppUsesOnlyNotice()
    {
        BindingFixture f; f.allow(); f.action();
        const QJsonObject app{{QStringLiteral("id"),QStringLiteral("root")},{QStringLiteral("component"),QStringLiteral("McpApp")},
            {QStringLiteral("htmlContent"),QStringLiteral("<script>private source</script>")}};
        auto creation = uiCreate(QStringLiteral("app")); auto body = creation.value(QStringLiteral("createSurface")).toObject();
        body.insert(QStringLiteral("components"),QJsonArray{app}); creation.insert(QStringLiteral("createSurface"),body);
        QSignalSpy notices(f.binding.get(),&McpUiBinding::unsupportedUi); f.wire->answerCall(0,uiReply({creation}));
        QCOMPARE(notices.size(),1); QVERIFY(!f.processor.model().surface(u"app"));
        QCOMPARE(f.processor.model().surfaceIds().size(),2);
        QVERIFY(!f.completions[0].toObject().value(QStringLiteral("unsupportedUi")).toString().contains(QStringLiteral("script")));
    }
    void retiredPresentationRecordsAreReleased()
    {
        BindingOptions options; options.maxTemplateEntries = 2; BindingFixture f(false,options); f.allow();
        for (int i=0;i<24;++i) {
            const auto id = QStringLiteral("retired%1").arg(i),uri = QStringLiteral("a2ui://test/template%1").arg(i);
            f.action(); f.wire->answerCall(i,withReference(toolReply(),uri)); f.wire->answerRead(i,resourceReply({uiCreate(id)},60000,uri));
            QCOMPARE(a2ui::mcp::detail::BindingAccess::presentationRecords(*f.binding),(QPair<qsizetype,qsizetype>{1,1}));
            f.processor.model().deleteSurface(id);
            QCOMPARE(a2ui::mcp::detail::BindingAccess::presentationRecords(*f.binding),(QPair<qsizetype,qsizetype>{0,0}));
        }
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0); QVERIFY(f.errors.isEmpty());
    }
    void htmlFallbackDoesNotRequireNativeHydration()
    {
        BindingFixture f; auto grant = f.grant(); grant.allowHydration = false; f.binding->setGrants({grant});
        QSignalSpy notices(f.binding.get(),&McpUiBinding::unsupportedUi);
        f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        f.wire->answerCall(0,withReference(toolReply(QStringLiteral("plain summary")),QStringLiteral("ui://web/app")));
        QCOMPARE(notices.size(),1); QCOMPARE(f.wire->reads.size(),0); QCOMPARE(f.processor.model().surfaceIds().size(),1);
        QCOMPARE(f.data().get(u"/answer").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("plain summary")));
        QCOMPARE(f.data().get(u"/answer").toObject().value(QStringLiteral("unsupportedUi")),QJsonValue(notices[0][0].toString()));
        QCOMPARE(f.completions.size(),1); QVERIFY(f.errors.isEmpty());
    }
    void addingSurfaceGrantPreservesPendingCall()
    {
        BindingFixture f; f.allow(); f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        f.processor.processMessages(uiCreate(QStringLiteral("second")));
        auto a = f.grant(),b = a; b.surface = f.processor.model().surface(u"second");
        f.binding->setGrants({a,b});
        QCOMPARE(f.binding->pendingOperations(),1); QVERIFY(f.wire->cancelled.isEmpty());
        f.wire->answerCall(0,toolReply(QStringLiteral("surface A")));
        QCOMPARE(f.data().get(u"/answer").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("surface A")));
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.surface()->subscriptionStats().total(),0); QVERIFY(f.errors.isEmpty());
    }
    void queuedCallUsesReplacementPredicate()
    {
        ClientOptions options; options.limits.inFlight = 1; BindingFixture f(false,{},options);
        int oldChecks = 0,newChecks = 0; auto grant = f.grant();
        grant.arguments = [&](const QJsonObject &) { ++oldChecks; return true; }; f.binding->setGrants({grant});
        auto blocker = f.client->callTool(QStringLiteral("echo"),{},[](Reply) {});
        f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        QCOMPARE(f.wire->calls.size(),1); QCOMPARE(oldChecks,1);
        grant.arguments = [&](const QJsonObject &) { ++newChecks; return false; }; f.binding->setGrants({grant});
        QCOMPARE(f.binding->pendingOperations(),1);
        f.wire->answerCall(0);
        QCOMPARE(newChecks,1); QCOMPARE(f.wire->calls.size(),1); QCOMPARE(f.binding->pendingOperations(),0);
        QVERIFY(f.data().get(u"/answer").isUndefined()); QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void changedGrantStillCancels_data()
    {
        QTest::addColumn<int>("field");
        const char *names[]{"mode","target-write","hydration","resource-uris","resource-prefixes","removed","surface","tool","client"};
        for (int i=0;i<9;++i) QTest::newRow(names[i]) << i;
    }
    void changedGrantStillCancels()
    {
        QFETCH(int,field); BindingFixture f; auto grant = f.grant(); f.binding->setGrants({grant}); f.action();
        auto secondTransport = std::make_unique<BindingTransport>(); McpClient second(std::move(secondTransport));
        if (field == 0) grant.mode = ToolGrant::ReadOnlyBackground;
        if (field == 1) grant.allowTargetWrite = false;
        if (field == 2) grant.allowHydration = false;
        if (field == 3) grant.resourceUris.append(QStringLiteral("a2ui://test/extra"));
        if (field == 4) grant.resourcePrefixes.clear();
        if (field == 6) { f.processor.processMessages(uiCreate(QStringLiteral("other"))); grant.surface = f.processor.model().surface(u"other"); }
        if (field == 7) grant.toolName = QStringLiteral("other");
        if (field == 8) { second.open(); f.binding->addClient(QStringLiteral("second"),second); grant.clientId = QStringLiteral("second"); }
        f.binding->setGrants(field == 5 ? QList<ToolGrant>{} : QList<ToolGrant>{grant});
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0); QCOMPARE(f.wire->cancelled.size(),1);
        f.wire->answerCall(0,uiReply({uiCreate(QStringLiteral("late"))})); QVERIFY(!f.processor.model().surface(u"late"));
        QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void predicateCanReplaceItselfDuringAdmission()
    {
        BindingFixture f; struct Policy { bool allowed = true; }; auto state = std::make_shared<Policy>();
        std::weak_ptr<Policy> retired = state; bool aliveInside = false; int replacementChecks = 0;
        auto grant = f.grant(); grant.arguments = [&,state](const QJsonObject &) {
            auto replacement = f.grant();
            replacement.arguments = [&](const QJsonObject &) { ++replacementChecks; return true; };
            f.binding->setGrants({replacement});
            aliveInside = !retired.expired();
            return state->allowed;
        };
        f.binding->setGrants({grant}); grant.arguments = {}; state.reset();
        f.action(); QVERIFY(aliveInside); QVERIFY(retired.expired()); QCOMPARE(replacementChecks,1);
        QCOMPARE(f.wire->calls.size(),1); f.wire->answerCall(0); QVERIFY(f.errors.isEmpty());
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void toolsChangedKeepsOtherPeerResources()
    {
        TwoPeerBindingFixture f;
        f.warm(false,QStringLiteral("nativeA")); f.warm(true,QStringLiteral("nativeB"));
        auto quiet = f.processor.model().surface(u"nativeB"); QVERIFY(quiet);
        const auto slow = QStringLiteral("a2ui://test/slow");
        f.action(); f.wire->answerCall(1,withReference(toolReply(),slow));
        f.action(); // An A tool and an A resource must both be cancelled.
        f.actionB({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        f.wireB->answerCall(1,withReference(toolReply(QStringLiteral("B completed")),slow));
        QCOMPARE(f.records(u"peer").fetches,1); QCOMPARE(f.records(u"second").fetches,1);
        emit f.wire->received(json(QJsonObject{{QStringLiteral("jsonrpc"),QStringLiteral("2.0")},
            {QStringLiteral("method"),QStringLiteral("notifications/tools/list_changed")}}),{});
        QCOMPARE(f.client->state(),McpClient::Ready); QCOMPARE(f.clientB->state(),McpClient::Ready);
        QCOMPARE(f.records(u"peer").cacheEntries,0); QCOMPARE(f.records(u"peer").cacheBytes,0);
        QCOMPARE(f.records(u"peer").fetches,0); QCOMPARE(f.records(u"peer").operations,0); QCOMPARE(f.client->pendingRequests(),0);
        QCOMPARE(f.records(u"second").cacheEntries,1); QCOMPARE(f.records(u"second").fetches,1); QCOMPARE(f.records(u"second").operations,1);
        QVERIFY(f.wireB->cancelled.isEmpty()); QVERIFY(f.errorsB.isEmpty());
        f.wireB->answerRead(1,resourceReply({uiCreate(QStringLiteral("slowB"))},60000,slow));
        QVERIFY(f.processor.model().surface(u"slowB")); QCOMPARE(f.processor.model().surface(u"nativeB"),quiet);
        QCOMPARE(f.dataB().get(u"/answer").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("B completed")));
        QCOMPARE(f.records(u"second").cacheEntries,2); QCOMPARE(f.records(u"second").operations,0);
        f.actionB(); f.wireB->answerCall(2,withReference(toolReply())); QCOMPARE(f.wireB->reads.size(),2);
        f.action(); f.wire->answerCall(3,withReference(toolReply())); QCOMPARE(f.wire->reads.size(),3);
        f.wire->answerRead(2,resourceReply({uiCreate(QStringLiteral("nativeA"))}));
        f.wire->answerRead(1,resourceReply({uiCreate(QStringLiteral("lateA"))},60000,slow));
        QVERIFY(!f.processor.model().surface(u"lateA")); QVERIFY(f.errorsB.isEmpty());
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.surfaceB()->subscriptionStats().total(),0);
    }
    void peerLossKeepsOtherPeerWork_data()
    {
        QTest::addColumn<int>("loss");
        QTest::newRow("closed") << 0; QTest::newRow("failed") << 1;
        QTest::newRow("destroyed") << 2; QTest::newRow("removed") << 3;
    }
    void peerLossKeepsOtherPeerWork()
    {
        QFETCH(int,loss); TwoPeerBindingFixture f;
        f.warm(false,QStringLiteral("nativeA")); f.warm(true,QStringLiteral("nativeB"));
        auto surface = f.processor.model().surface(u"nativeB"); QVERIFY(surface);
        f.action(); f.wire->answerCall(1,withReference(toolReply(),QStringLiteral("a2ui://test/slow")));
        f.actionB({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        if (loss == 0) f.client->close();
        if (loss == 1) emit f.wire->failed({Error::Interrupted,QStringLiteral("Test peer disconnected")});
        if (loss == 2) f.client.reset();
        if (loss == 3) f.binding->removeClient(u"peer");
        QCOMPARE(f.records(u"peer").cacheEntries,0); QCOMPARE(f.records(u"peer").fetches,0); QCOMPARE(f.records(u"peer").operations,0);
        QVERIFY(!f.processor.model().surface(u"nativeA")); QCOMPARE(f.processor.model().surface(u"nativeB"),surface);
        QCOMPARE(f.records(u"second").cacheEntries,1); QCOMPARE(f.records(u"second").operations,1); QVERIFY(f.wireB->cancelled.isEmpty());
        f.wireB->answerCall(1,withReference(toolReply(QStringLiteral("still B"))));
        QCOMPARE(f.wireB->reads.size(),1); QCOMPARE(f.clientB->state(),McpClient::Ready);
        QCOMPARE(f.dataB().get(u"/answer").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("still B")));
        QCOMPARE(f.records(u"second").cacheEntries,1); QCOMPARE(f.records(u"second").operations,0);
        QVERIFY(f.errorsB.isEmpty()); QCOMPARE(f.surfaceB()->subscriptionStats().total(),0);
    }
    void cacheSharesProtectQuietPeer_data()
    {
        QTest::addColumn<bool>("bytes"); QTest::addColumn<int>("clients");
        QTest::newRow("entries-two") << false << 2; QTest::newRow("bytes-two") << true << 2;
        QTest::newRow("entries-three") << false << 3; QTest::newRow("bytes-three") << true << 3;
    }
    void cacheSharesProtectQuietPeer()
    {
        QFETCH(bool,bytes); QFETCH(int,clients); BindingOptions options;
        const auto sample = resourceReply({uiCreate(QStringLiteral("cache-a-0"))},60000,QStringLiteral("a2ui://test/layout0"));
        const auto size = QJsonDocument(QJsonArray{sample}).toJson(QJsonDocument::Compact).size();
        if (bytes) options.maxTemplateBytes = clients*2*size;
        else options.maxTemplateEntries = clients*2;
        TwoPeerBindingFixture f(options);
        auto transport = std::make_unique<BindingTransport>(); McpClient third(std::move(transport));
        if (clients == 3) { third.open(); f.binding->addClient(QStringLiteral("third"),third); }
        f.warm(true,QStringLiteral("cache-b-0"),QStringLiteral("a2ui://test/layout0"));
        const auto quietBytes = f.records(u"second").cacheBytes;
        for (int i=0;i<6;++i) f.warm(false,QStringLiteral("cache-a-%1").arg(i),QStringLiteral("a2ui://test/layout%1").arg(i));
        QCOMPARE(f.records(u"peer").cacheEntries,2); QCOMPARE(f.records(u"second").cacheEntries,1);
        QVERIFY(f.records(u"peer").cacheEntries <= options.maxTemplateEntries/clients);
        QVERIFY(f.records(u"peer").cacheBytes <= options.maxTemplateBytes/clients);
        QCOMPARE(f.records(u"second").cacheBytes,quietBytes);
        f.actionB(); f.wireB->answerCall(1,withReference(toolReply(),QStringLiteral("a2ui://test/layout0")));
        QCOMPARE(f.wireB->reads.size(),1); QVERIFY(f.wireB->cancelled.isEmpty());
        f.action(); f.wire->answerCall(6,withReference(toolReply(),QStringLiteral("a2ui://test/layout5"))); QCOMPARE(f.wire->reads.size(),6);
        f.action(); f.wire->answerCall(7,withReference(toolReply(),QStringLiteral("a2ui://test/layout0"))); QCOMPARE(f.wire->reads.size(),7);
        f.wire->answerRead(6,sample);
        QVERIFY(f.processor.model().surface(u"cache-b-0")); QVERIFY(f.processor.model().surface(u"cache-a-0"));
        QCOMPARE(f.binding->pendingOperations(),0); QVERIFY(f.errors.isEmpty()); QVERIFY(f.errorsB.isEmpty());
    }
    void registrationRebalancesOnlyCachedData()
    {
        BindingOptions options; options.maxTemplateEntries = 4; BindingFixture f(false,options); f.allow();
        for (int i=0;i<4;++i) {
            const auto uri = QStringLiteral("a2ui://test/layout%1").arg(i);
            f.action(); f.wire->answerCall(i,withReference(toolReply(),uri)); f.wire->answerRead(i,resourceReply({uiCreate(QStringLiteral("native%1").arg(i))},60000,uri));
        }
        f.action(); const auto slow = QStringLiteral("a2ui://test/slow"); f.wire->answerCall(4,withReference(toolReply(),slow));
        auto transport = std::make_unique<BindingTransport>(); McpClient second(std::move(transport)); second.open();
        f.binding->addClient(QStringLiteral("second"),second);
        auto records = a2ui::mcp::detail::BindingAccess::peerRecords(*f.binding,u"peer");
        QCOMPARE(records.cacheEntries,2); QCOMPARE(records.fetches,1); QCOMPARE(records.operations,1); QVERIFY(f.wire->cancelled.isEmpty());
        for (int i=0;i<4;++i) QVERIFY(f.processor.model().surface(QStringLiteral("native%1").arg(i)));
        f.wire->answerRead(4,resourceReply({uiCreate(QStringLiteral("slow"))},60000,slow));
        QVERIFY(f.processor.model().surface(u"slow")); QCOMPARE(f.binding->pendingOperations(),0); QVERIFY(f.errors.isEmpty());
    }
    void zeroCacheShareStillHydrates_data()
    {
        QTest::addColumn<bool>("bytes"); QTest::newRow("entries") << false; QTest::newRow("bytes") << true;
    }
    void zeroCacheShareStillHydrates()
    {
        QFETCH(bool,bytes); BindingOptions options;
        if (bytes) options.maxTemplateBytes = 1; else options.maxTemplateEntries = 1;
        TwoPeerBindingFixture f(options); f.warm(false,QStringLiteral("nativeA")); f.warm(true,QStringLiteral("nativeB"));
        QCOMPARE(f.records(u"peer").cacheEntries,0); QCOMPARE(f.records(u"second").cacheEntries,0);
        QCOMPARE(f.records(u"peer").cacheBytes,0); QCOMPARE(f.records(u"second").cacheBytes,0);
        QVERIFY(f.processor.model().surface(u"nativeA")); QVERIFY(f.processor.model().surface(u"nativeB"));
        QCOMPARE(f.binding->pendingOperations(),0); QVERIFY(f.errors.isEmpty()); QVERIFY(f.errorsB.isEmpty());
    }
    void resourceUpdateIsPeerAndUriScoped()
    {
        TwoPeerBindingFixture f({},true); const auto warm = QStringLiteral("a2ui://test/warm"),slow = QStringLiteral("a2ui://test/slow");
        f.warm(false,QStringLiteral("nativeA"),warm); f.warm(true,QStringLiteral("nativeB"),warm);
        f.action(); f.wire->answerCall(1,withReference(toolReply(),slow));
        f.actionB(); f.wireB->answerCall(1,withReference(toolReply(),slow));
        emit f.wire->received(json(QJsonObject{{QStringLiteral("jsonrpc"),QStringLiteral("2.0")},
            {QStringLiteral("method"),QStringLiteral("notifications/resources/updated")},
            {QStringLiteral("params"),QJsonObject{{QStringLiteral("uri"),slow}}}}),{});
        QCOMPARE(f.records(u"peer").cacheEntries,1); QCOMPARE(f.records(u"peer").fetches,0);
        QCOMPARE(f.records(u"second").cacheEntries,1); QCOMPARE(f.records(u"second").fetches,1); QVERIFY(f.wireB->cancelled.isEmpty());
        f.wireB->answerRead(1,resourceReply({uiCreate(QStringLiteral("slowB"))},60000,slow));
        QVERIFY(f.processor.model().surface(u"slowB"));
        f.action(); f.wire->answerCall(2,withReference(toolReply(),warm)); QCOMPARE(f.wire->reads.size(),2);
        f.actionB(); f.wireB->answerCall(2,withReference(toolReply(),warm)); QCOMPARE(f.wireB->reads.size(),2);
        QVERIFY(f.errorsB.isEmpty()); QCOMPARE(f.binding->pendingOperations(),0);
    }
    void explicitInvalidationStillClearsAllPeers()
    {
        TwoPeerBindingFixture f; f.warm(false,QStringLiteral("nativeA")); f.warm(true,QStringLiteral("nativeB"));
        const auto slow = QStringLiteral("a2ui://test/slow");
        f.action(); f.wire->answerCall(1,withReference(toolReply(),slow));
        f.actionB(); f.wireB->answerCall(1,withReference(toolReply(),slow));
        f.binding->invalidateTemplates();
        QCOMPARE(f.records(u"peer").cacheEntries,0); QCOMPARE(f.records(u"second").cacheEntries,0);
        QCOMPARE(f.records(u"peer").fetches,0); QCOMPARE(f.records(u"second").fetches,0);
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0); QCOMPARE(f.clientB->pendingRequests(),0);
        QVERIFY(!f.errors.isEmpty()); QVERIFY(!f.errorsB.isEmpty());
        QVERIFY(f.processor.model().surface(u"nativeA")); QVERIFY(f.processor.model().surface(u"nativeB"));
        for (auto timer : f.binding->findChildren<QTimer *>()) QVERIFY(!timer->isActive());
    }
    void otherPeerCanDisconnectDuringSurfaceCreation()
    {
        TwoPeerBindingFixture f; f.warm(false,QStringLiteral("nativeA"));
        connect(&f.processor.model(),&SurfaceGroupModel::surfaceAdded,&f.processor.model(),[&](SurfaceModel *surface) {
            if (surface->id() == QLatin1String("nativeB")) f.client->close();
        });
        f.warm(true,QStringLiteral("nativeB"));
        QVERIFY(!f.processor.model().surface(u"nativeA")); QVERIFY(f.processor.model().surface(u"nativeB"));
        QCOMPARE(f.records(u"second").cacheEntries,1); QCOMPARE(f.records(u"second").operations,0);
        QCOMPARE(a2ui::mcp::detail::BindingAccess::presentationRecords(*f.binding),(QPair<qsizetype,qsizetype>{1,1}));
        QVERIFY(f.errorsB.isEmpty()); QCOMPARE(f.clientB->state(),McpClient::Ready);
    }
    void peerLossPreservesOtherPeersLatestWrite()
    {
        TwoPeerBindingFixture f; auto b = f.grantB(); b.surface = f.surface(); f.binding->setGrants({f.grant(),b});
        f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        f.surface()->dispatchAction({{QStringLiteral("functionCall"),f.call({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}},QStringLiteral("echoB"))}},QStringLiteral("button"),{},QStringLiteral("/"),{},ActivationIntent::UserGesture);
        QCOMPARE(f.records(u"second").operations,1); f.client->close();
        f.wireB->answerCall(0,toolReply(QStringLiteral("B latest")));
        QCOMPARE(f.data().get(u"/answer").toObject().value(QStringLiteral("text")),QJsonValue(QStringLiteral("B latest")));
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.surface()->subscriptionStats().total(),0);
    }
    void peerRefreshKeepsReentrantCurrentCalls()
    {
        BindingFixture f; f.allow(); f.action(); f.wire->answerCall(0,withReference(toolReply())); bool retry = true;
        auto changes = f.surface()->errors().subscribe([&](const A2uiErrorInfo &) { if (retry) { retry = false; f.action(); } });
        QVERIFY(f.client->refreshTools());
        QCOMPARE(f.wire->calls.size(),2); QCOMPARE(f.binding->pendingOperations(),1);
        QCOMPARE(a2ui::mcp::detail::BindingAccess::peerRecords(*f.binding,u"peer").operations,1);
        f.wire->answerCall(1); QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.completions.size(),1);
    }

    void unsupportedUiVersionHasClearError_data()
    {
        QTest::addColumn<bool>("resource"); QTest::newRow("inline") << false; QTest::newRow("resource") << true;
    }
    void unsupportedUiVersionHasClearError()
    {
        QFETCH(bool,resource); BindingFixture f; f.allow(); f.action({{QStringLiteral("targetDataPath"),QStringLiteral("/answer")}});
        auto message = uiCreate(QStringLiteral("old")); message.insert(QStringLiteral("version"),QStringLiteral("v0.9"));
        if (resource) { f.wire->answerCall(0,withReference(toolReply())); f.wire->answerRead(0,resourceReply({message})); }
        else f.wire->answerCall(0,uiReply({message}));
        QVERIFY(!f.processor.model().surface(u"old")); QVERIFY(f.data().get(u"/answer").isUndefined());
        QCOMPARE(f.errors.size(),1); QCOMPARE(f.errors[0].code,QStringLiteral("EXECUTION_ERROR"));
        QVERIFY(f.errors[0].message.contains(QStringLiteral("requires explicit A2UI version 1.0")));
        QCOMPARE(f.binding->pendingOperations(),0); QCOMPARE(f.client->pendingRequests(),0);
    }

};
QTEST_GUILESS_MAIN(BindingTest)
#include "tst_binding.moc"
