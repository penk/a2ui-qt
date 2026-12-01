// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "rpc_clock.h"
#include <core/processing/agentcalls.h>
#include <QUuid>

static Catalog rpcCatalog(QMap<QString, FunctionImplementation> local = {}, QJsonObject remote = {}, QJsonObject metadata = {})
{
    const auto base = Catalog::basic(QStringLiteral("basic")); auto document = base.api().document();
    auto defs = document.value(QStringLiteral("$defs")).toObject(); defs.remove(QStringLiteral("anyFunction")); document.insert(QStringLiteral("$defs"), defs);
    auto functions = document.value(QStringLiteral("functions")).toObject();
    QMap<QString, FunctionImplementation> implementations;
    for (const auto &name : base.api().functions().keys()) implementations.insert(name, *base.implementation(name));
    QSet<QString> names;
    for (const auto &name : local.keys()) names.insert(name);
    for (const auto &name : remote.keys()) names.insert(name);
    for (const auto &name : names) {
        auto definition = metadata.value(name).toObject();
        definition.insert(QStringLiteral("returnType"), QStringLiteral("any"));
        if (!definition.contains(QStringLiteral("parameters"))) definition.insert(QStringLiteral("parameters"), remote.contains(name) ? remote.value(name) : QJsonValue(QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}));
        functions.insert(name, definition);
        if (local.contains(name)) implementations.insert(name, local.value(name)); else implementations.remove(name);
    }
    document.insert(QStringLiteral("functions"), functions);
    return Catalog(CatalogApi::fromJson(document), implementations);
}
static QJsonObject rpcQualified(QString name, QJsonObject args = {}, QString catalog = QStringLiteral("basic"))
{
    auto result = call(std::move(name), std::move(args)); result.insert(QStringLiteral("catalogId"), std::move(catalog)); return result;
}
static QJsonObject rpcPath(QString path) { return {{QStringLiteral("@path"), std::move(path)}}; }
static QJsonObject rpcInbound(QString name, QJsonObject args = {}, std::optional<QString> surface = {}, QString id = QStringLiteral("incoming"))
{
    QJsonObject body{{QStringLiteral("functionCallId"), std::move(id)}, {QStringLiteral("callFunction"), rpcQualified(std::move(name), std::move(args))}};
    if (surface) body.insert(QStringLiteral("surfaceId"), *surface);
    return envelope(QStringLiteral("callRendererFunction"), body);
}
static FunctionResult rpcEcho(const QJsonObject &args, FunctionInvocationContext &) { return QJsonValue(args); }
struct RpcFixture {
    rpc_test::Clock clock;
    QJsonArray outbound, calls, errors, responses, actions;
    std::unique_ptr<MessageProcessor> processor;
    explicit RpcFixture(Catalog catalog = Catalog::basic(QStringLiteral("basic")), ProcessorOptions options = {}) {
        options.rpcScheduler = clock.scheduler(); options.validationConfig.reset();
        processor = std::make_unique<MessageProcessor>(QList<Catalog>{std::move(catalog)}, options);
        processor->setOutboundListener([this](QJsonObject message) { record(message); });
        processor->processMessages(create());
    }
    void record(QJsonObject message) {
        validateOutbound(message); outbound.append(message);
        if (message.contains(QStringLiteral("callAgentFunction"))) calls.append(message.value(QStringLiteral("callAgentFunction")));
        if (message.contains(QStringLiteral("error"))) errors.append(message.value(QStringLiteral("error")));
        if (message.contains(QStringLiteral("rendererFunctionResponse"))) responses.append(message.value(QStringLiteral("rendererFunctionResponse")));
        if (message.contains(QStringLiteral("action"))) actions.append(message.value(QStringLiteral("action")));
    }
    SurfaceModel *surface() const { return processor->model().surface(u"s"); }
    QString id(qsizetype index) const { return calls[index].toObject().value(QStringLiteral("functionCallId")).toString(); }
    void answer(qsizetype index, QJsonValue value) { reply(id(index), {{QStringLiteral("value"), value}}); }
    void fail(qsizetype index, QString message = QStringLiteral("Remote failed")) { reply(id(index), {{QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), QStringLiteral("UNKNOWN_FUNCTION")}, {QStringLiteral("message"), std::move(message)}}}}); }
    void reply(QString id, QJsonObject outcome) {
        outcome.insert(QStringLiteral("functionCallId"), std::move(id));
        processor->processMessages(envelope(QStringLiteral("agentFunctionResponse"), outcome));
    }
    StateSubscription<Evaluation> bind(QJsonValue expression, EvaluationUse use = EvaluationUse::Binding) {
        return DataContext(surface()->dataModel(), {}, *surface()).subscribeDynamicValue(expression, {use}, [](const Evaluation &) {});
    }
    void action(QJsonObject expression) { surface()->dispatchAction({{QStringLiteral("functionCall"), expression}}, QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture); }
    void set(QString path, QJsonValue value) { processor->processMessages(envelope(QStringLiteral("updateDataModel"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}, {QStringLiteral("path"), std::move(path)}, {QStringLiteral("value"), value}})); }
    void remove() { processor->processMessages(envelope(QStringLiteral("deleteSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("s")}})); }
};
