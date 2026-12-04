// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "testhelpers.h"
#include <mcp/mcpuibinding.h>
#include <core/common/activation.h>
using namespace a2ui;
using namespace a2ui::mcp;

inline QJsonValue valueJson(const char *text)
{
    QJsonParseError error;
    auto document = QJsonDocument::fromJson(text,&error);
    if (error.error != QJsonParseError::NoError) qFatal("Invalid test JSON");
    return document.isArray() ? QJsonValue(document.array()) : QJsonValue(document.object());
}
inline QJsonObject uiMessage(QString kind,QJsonObject body)
{
    return {{QStringLiteral("version"),QStringLiteral("1.0")},{kind,body}};
}
inline QJsonObject uiCreate(QString id)
{
    return uiMessage(QStringLiteral("createSurface"),{{QStringLiteral("surfaceId"),id},{QStringLiteral("catalogId"),QStringLiteral("basic")}});
}
inline QJsonObject uiData(QString id,QJsonValue value,QString path = QStringLiteral("/value"))
{
    return uiMessage(QStringLiteral("updateDataModel"),{{QStringLiteral("surfaceId"),id},{QStringLiteral("path"),path},{QStringLiteral("value"),value}});
}
inline QJsonObject toolReply(QString text = QStringLiteral("hello"))
{
    return {{QStringLiteral("resultType"),QStringLiteral("complete")},{QStringLiteral("content"),QJsonArray{QJsonObject{
        {QStringLiteral("type"),QStringLiteral("text")},{QStringLiteral("text"),text}}}}};
}
inline QJsonObject typed(QJsonArray messages,QString uri = QStringLiteral("a2ui://test/data"))
{
    return {{QStringLiteral("type"),QStringLiteral("resource")},{QStringLiteral("resource"),QJsonObject{
        {QStringLiteral("uri"),uri},{QStringLiteral("mimeType"),QStringLiteral("application/a2ui+json")},
        {QStringLiteral("text"),QString::fromUtf8(QJsonDocument(messages).toJson(QJsonDocument::Compact))}}}};
}
inline QJsonObject uiReply(QJsonArray messages)
{
    auto result = toolReply(); result.insert(QStringLiteral("content"),QJsonArray{typed(messages)}); return result;
}
inline QJsonObject resourceReply(QJsonArray messages,int ttl = 60000,QString uri = QStringLiteral("a2ui://test/layout"))
{
    return {{QStringLiteral("resultType"),QStringLiteral("complete")},{QStringLiteral("contents"),QJsonArray{typed(messages,uri).value(QStringLiteral("resource"))}},
        {QStringLiteral("ttlMs"),ttl},{QStringLiteral("cacheScope"),QStringLiteral("private")}};
}
inline QJsonObject withReference(QJsonObject result,QString uri = QStringLiteral("a2ui://test/layout"))
{
    result.insert(QStringLiteral("_meta"),QJsonObject{{QStringLiteral("ui"),QJsonObject{{QStringLiteral("resourceUri"),uri}}}}); return result;
}
class BindingTransport : public McpTransport {
public:
    QList<OutboundMessage> calls,reads;
    QStringList cancelled;
    QJsonObject descriptor{{QStringLiteral("name"),QStringLiteral("echo")},{QStringLiteral("inputSchema"),QJsonObject{{QStringLiteral("type"),QStringLiteral("object")}}}};
    bool closed = false;
    Kind kind() const override { return Custom; }
    void open() override { closed = false; emit opened(); }
    void send(const OutboundMessage &message) override {
        if (message.method == QLatin1String("server/discover")) answer(message.id,fixture("modern-discover"));
        else if (message.method == QLatin1String("initialize")) answer(message.id,fixture("legacy-initialize"));
        else if (message.method == QLatin1String("tools/list")) {
            auto page = fixture("modern-tools"); page.insert(QStringLiteral("tools"),QJsonArray{descriptor}); answer(message.id,page);
        } else if (message.method == QLatin1String("tools/call")) calls.append(message);
        else if (message.method == QLatin1String("resources/read")) reads.append(message);
    }
    void finish(const QString &) override {}
    void cancel(const QString &id) override { cancelled.append(id); }
    void close() override { closed = true; }
    void answer(QString id,QJsonObject result) { emit received(json(resultEnvelope(id,result)),{}); }
    void answerCall(qsizetype index,QJsonObject result = toolReply()) { answer(calls[index].id,result); }
    void answerRead(qsizetype index,QJsonObject result) { answer(reads[index].id,result); }
};
struct BindingFixture {
    MessageProcessor processor{QList<Catalog>{Catalog::basic(QStringLiteral("basic"))}};
    std::unique_ptr<McpUiBinding> binding;
    BindingTransport *wire = nullptr;
    std::unique_ptr<McpClient> client;
    Subscription errorLease;
    QList<A2uiErrorInfo> errors;
    QList<QJsonValue> completions;
    explicit BindingFixture(bool legacy = false,BindingOptions options = {},ClientOptions opts = {}) {
        options.noticeCatalogId = QStringLiteral("basic");
        binding = std::make_unique<McpUiBinding>(processor,options);
        processor.addCatalog(binding->createCatalog());
        processor.processMessages(uiCreate(QStringLiteral("s")));
        errorLease = surface()->errors().subscribe([this](const A2uiErrorInfo &error) { errors.append(error); });
        auto transport = std::make_unique<BindingTransport>(); wire = transport.get();
        if (legacy) opts.version = Version::V20251125;
        client = std::make_unique<McpClient>(std::move(transport),opts); client->open();
        if (client->state() != McpClient::Ready) qFatal("Test peer did not open");
        binding->addClient(QStringLiteral("peer"),*client);
    }
    SurfaceModel *surface() { return processor.model().surface(u"s"); }
    DataContext data(QString scope = QStringLiteral("/")) { return DataContext(surface()->dataModel(),JsonPointer::parse(scope),*surface()); }
    ToolGrant grant(ToolGrant::Mode mode = ToolGrant::ActivatedAction) {
        ToolGrant result; result.clientId = QStringLiteral("peer"); result.toolName = QStringLiteral("echo"); result.surface = surface(); result.mode = mode;
        result.arguments = [](const QJsonObject &) { return true; }; result.allowTargetWrite = true; result.allowHydration = true;
        result.resourcePrefixes = {QStringLiteral("a2ui://test/")}; return result;
    }
    void allow(ToolGrant::Mode mode = ToolGrant::ActivatedAction) { binding->setGrants({grant(mode)}); }
    QJsonObject call(QJsonObject args = {},QString name = QStringLiteral("echo")) {
        args.insert(QStringLiteral("name"),name);
        return {{QStringLiteral("@call"),QStringLiteral("callMcpTool")},{QStringLiteral("catalogId"),McpUiBinding::catalogId()},{QStringLiteral("args"),args}};
    }
    bool action(QJsonObject args = {},ActivationIntent intent = ActivationIntent::UserGesture,QString scope = QStringLiteral("/")) {
        return surface()->dispatchAction({{QStringLiteral("functionCall"),call(args)}},QStringLiteral("button"),
            ActionDispatchOptions({},[this](QJsonValue value) { completions.append(value); }),scope,{},intent);
    }
    StateSubscription<Evaluation> bind(QJsonObject args = {}) { return data().subscribeDynamicValue(call(args),{EvaluationUse::Binding},[](const Evaluation &) {}); }
    void remove() { processor.model().deleteSurface(u"s"); }
};
