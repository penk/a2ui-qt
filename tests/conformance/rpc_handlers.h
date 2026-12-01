// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Included inside processing_handlers.cpp's anonymous namespace, sharing its
// strict assertions and catalog loader. No alternative RPC implementation.
QJsonObject rpcEnvelope(QString key, QJsonObject body)
{
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {std::move(key), std::move(body)}};
}
QJsonObject rpcDeclaration(QString name, QJsonObject metadata)
{
    const auto args = metadata.contains(QStringLiteral("args")) ? metadata.take(QStringLiteral("args"))
        : metadata.contains(QStringLiteral("parameters")) ? metadata.take(QStringLiteral("parameters"))
        : QJsonValue(QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}});
    metadata.remove(QStringLiteral("catalogId"));
    metadata.insert(QStringLiteral("type"), QStringLiteral("object"));
    if (!metadata.contains(QStringLiteral("returnType"))) metadata.insert(QStringLiteral("returnType"), QStringLiteral("any"));
    metadata.insert(QStringLiteral("properties"), QJsonObject{{QStringLiteral("@call"), QJsonObject{{QStringLiteral("const"), name}}}, {QStringLiteral("args"), args}});
    metadata.insert(QStringLiteral("required"), QJsonArray{QStringLiteral("@call")});
    return metadata;
}
Catalog routingCatalog(QJsonObject definition)
{
    const auto base = Catalog::basic(definition.value(QStringLiteral("catalogId")).toString());
    auto document = base.api().document(); auto defs = document.value(QStringLiteral("$defs")).toObject(); defs.remove(QStringLiteral("anyFunction"));
    document.insert(QStringLiteral("$defs"), defs);
    QJsonObject functions; QMap<QString, FunctionImplementation> implementations;
    for (const auto &name : definition.value(QStringLiteral("localFunctions")).toArray()) {
        functions.insert(name.toString(), document.value(QStringLiteral("functions")).toObject().value(name.toString()));
        const auto impl = base.implementation(name.toString()); require(impl, QStringLiteral("Missing basic function: ") + name.toString());
        implementations.insert(name.toString(), *impl);
    }
    const auto remote = definition.value(QStringLiteral("agentFunctions")).toObject();
    for (auto it = remote.begin(); it != remote.end(); ++it) functions.insert(it.key(), rpcDeclaration(it.key(), it.value().toObject()));
    document.insert(QStringLiteral("functions"), functions);
    return Catalog(CatalogApi::fromJson(document), implementations);
}
void rpcCreate(MessageProcessor &processor, QString surface, std::optional<QString> catalog, QJsonObject model = {})
{
    QJsonObject body{{QStringLiteral("surfaceId"), surface}, {QStringLiteral("dataModel"), model}};
    if (catalog) body.insert(QStringLiteral("catalogId"), *catalog);
    processor.processMessages(rpcEnvelope(QStringLiteral("createSurface"), body));
}
void rpcRespond(MessageProcessor &processor, const QString &id, QJsonObject outcome)
{
    outcome.insert(QStringLiteral("functionCallId"), id);
    processor.processMessages(rpcEnvelope(QStringLiteral("agentFunctionResponse"), outcome));
}
Outcome routeAgentCase(const Case &test)
{
    rpc_test::Clock clock;
    ProcessorOptions options; options.validationConfig.reset(); options.rpcScheduler = clock.scheduler();
    QList<Catalog> catalogs;
    for (const auto &definition : test.data.value(QStringLiteral("catalogs")).toArray()) catalogs.append(routingCatalog(definition.toObject()));
    MessageProcessor processor(catalogs, options);
    QJsonArray sent, errors, actions, allCalls;
    if (test.data.value(QStringLiteral("surface")).toObject().value(QStringLiteral("outboundListener")) != QJsonValue(false)) processor.setOutboundListener([&](QJsonObject message) {
        validateOutbound(message);
        if (message.contains(QStringLiteral("callAgentFunction"))) { sent.append(message.value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("callFunction"))); allCalls.append(message.value(QStringLiteral("callAgentFunction"))); }
    });
    const auto surfaceDefinition = test.data.value(QStringLiteral("surface")).toObject();
    rpcCreate(processor, QStringLiteral("main"), surfaceDefinition.contains(QStringLiteral("catalogId")) ? std::optional<QString>(surfaceDefinition.value(QStringLiteral("catalogId")).toString()) : std::nullopt, test.data.value(QStringLiteral("dataModel")).toObject());
    auto *surface = processor.model().surface(u"main");
    auto errorHandle = surface->errors().subscribe([&](const A2uiErrorInfo &e) { errors.append(QJsonObject{{QStringLiteral("code"), e.code}, {QStringLiteral("message"), e.message}}); });
    auto actionHandle = surface->actions().subscribe([&](const QJsonObject &a) {
        QJsonObject projected{{QStringLiteral("name"), a.value(QStringLiteral("name"))}, {QStringLiteral("context"), a.value(QStringLiteral("context"))}};
        if (a.contains(QStringLiteral("userMessage"))) projected.insert(QStringLiteral("userMessage"), a.value(QStringLiteral("userMessage")));
        actions.append(projected);
    });
    std::vector<StateSubscription<Evaluation>> bindings;
    std::vector<QPointer<ComponentNode>> checkNodes;
    std::vector<bool> checks;
    std::unique_ptr<NodeResolver> checkResolver;
    QJsonArray checkChildren;
    std::shared_ptr<const Catalog> probeCatalog;
    for (const auto &value : test.data.value(QStringLiteral("steps")).toArray()) {
        const auto step = value.toObject();
        keys(step, {QStringLiteral("evaluate"), QStringLiteral("as"), QStringLiteral("respond"), QStringLiteral("updateData"), QStringLiteral("cancelSurfaceCalls"), QStringLiteral("deleteSurface"), QStringLiteral("expectOutbound"), QStringLiteral("outboundInAnyOrder"), QStringLiteral("expectErrors"), QStringLiteral("expectValues"), QStringLiteral("expectActions"), QStringLiteral("expectValidationErrors"), QStringLiteral("expectValidationResults")});
        sent = {}; errors = {}; actions = {};
        if (step.contains(QStringLiteral("evaluate"))) {
            const auto kind = step.value(QStringLiteral("as")).toString(QStringLiteral("binding"));
            const auto expression = step.value(QStringLiteral("evaluate"));
            if (kind == QLatin1String("action") || kind == QLatin1String("event")) surface->dispatchAction(QJsonObject{{kind == QLatin1String("action") ? QStringLiteral("functionCall") : QStringLiteral("event"), expression}}, QStringLiteral("source"), {}, QStringLiteral("/"), {}, ActivationIntent::UserGesture);
            else {
                checks.push_back(kind == QLatin1String("check"));
                if (checks.back()) {
                    if (!probeCatalog) {
                        require(!catalogs.isEmpty(), QStringLiteral("Missing check probe catalog"));
                        probeCatalog = surface->resolveCatalog(catalogs.first().api().id());
                    }
                    const auto id = QStringLiteral("probe_%1").arg(bindings.size());
                    checkChildren.append(id);
                    const QJsonArray rules{QJsonObject{{QStringLiteral("condition"), expression},
                        {QStringLiteral("message"), QStringLiteral("Check failed")}}};
                    surface->componentsModel().replaceComponents({
                        {QStringLiteral("root"), QStringLiteral("Column"), probeCatalog,
                            {{QStringLiteral("children"), checkChildren}}, {}},
                        {id, QStringLiteral("TextField"), probeCatalog,
                            {{QStringLiteral("label"), QStringLiteral("")}, {QStringLiteral("value"), QStringLiteral("")},
                             {QStringLiteral("@checks"), rules}}, {}}
                    });
                    if (!checkResolver) checkResolver = std::make_unique<NodeResolver>(*surface);
                    auto *root = checkResolver->rootNode();
                    require(root, QStringLiteral("Missing check probe root"));
                    auto *node = root->children()->at(checkChildren.size() - 1);
                    require(node && node->componentId() == id, QStringLiteral("Missing check probe node"));
                    bindings.emplace_back();
                    checkNodes.emplace_back(node);
                } else {
                    checkNodes.emplace_back();
                    bindings.push_back(DataContext(surface->dataModel(), {}, *surface).subscribeDynamicValue(expression, {EvaluationUse::Binding}, [](const Evaluation &) {}));
                }
            }
        } else if (step.contains(QStringLiteral("respond"))) {
            auto response = step.value(QStringLiteral("respond")).toObject(); const auto index = response.take(QStringLiteral("call")).toInt();
            require(index >= 0 && index < allCalls.size(), QStringLiteral("Response refers to missing call"));
            rpcRespond(processor, allCalls[index].toObject().value(QStringLiteral("functionCallId")).toString(), response);
        } else if (step.contains(QStringLiteral("updateData"))) {
            const auto update = step.value(QStringLiteral("updateData")).toObject();
            processor.processMessages(rpcEnvelope(QStringLiteral("updateDataModel"), {{QStringLiteral("surfaceId"), QStringLiteral("main")}, {QStringLiteral("path"), update.value(QStringLiteral("path"))}, {QStringLiteral("value"), update.value(QStringLiteral("value"))}}));
        } else if (step.contains(QStringLiteral("cancelSurfaceCalls"))) processor.rpc().cancelSurfaceCalls(u"main");
        else if (step.contains(QStringLiteral("deleteSurface"))) { processor.processMessages(rpcEnvelope(QStringLiteral("deleteSurface"), {{QStringLiteral("surfaceId"), QStringLiteral("main")}})); surface = nullptr; }
        else fail(QStringLiteral("Unknown routing step"));
        if (step.value(QStringLiteral("outboundInAnyOrder")).toBool()) {
            auto sort = [](QJsonArray array) { QList<QString> result; for (const auto &v : array) result.append(json(v)); result.sort(); return QJsonArray::fromStringList(result); };
            equal(sort(sent), sort(step.value(QStringLiteral("expectOutbound")).toArray()), QStringLiteral("Routed outbound set"));
        } else equal(sent, step.value(QStringLiteral("expectOutbound")).toArray(), QStringLiteral("Routed outbound"));
        const auto expectedErrors = step.value(QStringLiteral("expectErrors")).toArray();
        equal(errors.size(), expectedErrors.size(), QStringLiteral("Routing error count"));
        for (qsizetype i = 0; i < expectedErrors.size(); ++i) {
            equal(errors[i].toObject().value(QStringLiteral("code")), expectedErrors[i].toObject().value(QStringLiteral("code")), QStringLiteral("Routing error code"));
            const auto needle = expectedErrors[i].toObject().value(QStringLiteral("message"));
            if (needle.isString()) require(errors[i].toObject().value(QStringLiteral("message")).toString().contains(needle.toString()), QStringLiteral("Routing error message: ") + json(errors[i]));
        }
        if (step.contains(QStringLiteral("expectValues"))) {
            QJsonArray values;
            for (size_t i = 0; i < bindings.size(); ++i) {
                if (checks[i]) {
                    values.append(checkNodes[i] ? QJsonValue::fromVariant(checkNodes[i]->props().value(QStringLiteral("isValid")))
                                               : QJsonValue(QJsonValue::Null));
                } else {
                    const auto evaluation = bindings[i].value();
                    values.append(evaluation.value.isUndefined() ? QJsonValue(QJsonValue::Null) : evaluation.value);
                }
            }
            equal(values, step.value(QStringLiteral("expectValues")), QStringLiteral("Routing values"));
        }
        for (const auto &field : {QStringLiteral("expectValidationErrors"), QStringLiteral("expectValidationResults")}) {
            if (!step.contains(field)) continue;
            const auto property = field == QLatin1String("expectValidationErrors")
                ? QStringLiteral("validationErrors") : QStringLiteral("validationResults");
            QJsonArray observed;
            for (const auto &node : checkNodes) {
                if (node) observed.append(QJsonArray::fromVariantList(node->props().value(property).toList()));
            }
            equal(observed, step.value(field), QStringLiteral("Routing node ") + property);
        }
        equal(actions, step.value(QStringLiteral("expectActions")).toArray(), QStringLiteral("Routing actions"));
    }
    processor.dispose();
    equal(processor.rpc().pendingCallCount(), 0, QStringLiteral("Routing pending cleanup"));
    equal(clock.pending(), 0, QStringLiteral("Routing timer cleanup"));
    return {QStringLiteral("passed"), {}};
}
// Metadata functions are host test doubles, executed by the product evaluator.
FunctionImplementation rpcImplementation(QString name)
{
    return [name](const QJsonObject &args, FunctionInvocationContext &context) -> FunctionResult {
        if (name == QLatin1String("playMedia")) return QJsonObject{{QStringLiteral("playing"), true}, {QStringLiteral("timestamp"), 0}};
        if (name == QLatin1String("openExternalUrl")) return QJsonObject{{QStringLiteral("opened"), true}};
        if (name == QLatin1String("failingFunction")) throw std::runtime_error("Private host exception text");
        if (name == QLatin1String("echoArgs")) return args;
        if (name == QLatin1String("renderTemplate")) return context.formatString(args.value(QStringLiteral("value")));
        if (name == QLatin1String("tagValue")) return QStringLiteral("tagged:") + dynamicString(args.value(QStringLiteral("value")));
        if (name == QLatin1String("agentSecret")) return QJsonValue(QStringLiteral("AGENT_OK"));
        return QJsonValue(QJsonValue::Null);
    };
}
QList<Catalog> rpcMetadataCatalogs(QJsonObject args)
{
    QMap<QString, QJsonObject> groups;
    QMap<QString, QMap<QString, FunctionImplementation>> implementations;
    const auto metadata = args.value(QStringLiteral("functionMetadata")).toObject();
    const auto outerCatalog = args.value(QStringLiteral("message")).toObject().value(QStringLiteral("callRendererFunction")).toObject().value(QStringLiteral("callFunction")).toObject().value(QStringLiteral("catalogId")).toString(QStringLiteral("basic"));
    const auto defaultId = args.value(QStringLiteral("catalogId")).toString(outerCatalog == QLatin1String("non_existent_catalog") ? QStringLiteral("basic") : outerCatalog);
    groups[defaultId] = {};
    for (auto it = metadata.begin(); it != metadata.end(); ++it) {
        const auto definition = it.value().toObject(); const auto id = definition.value(QStringLiteral("catalogId")).toString(defaultId);
        groups[id].insert(it.key(), rpcDeclaration(it.key(), definition)); implementations[id].insert(it.key(), rpcImplementation(it.key()));
    }
    QList<Catalog> result;
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        const QJsonObject doc{{QStringLiteral("catalogId"), it.key()}, {QStringLiteral("protocolVersion"), args.value(QStringLiteral("catalogVersion")).toString(QStringLiteral("1.0"))}, {QStringLiteral("functions"), it.value()}};
        result.append(Catalog(CatalogApi::fromJson(doc), implementations.value(it.key())));
    }
    return result;
}
Outcome rpcUiCase(QJsonObject args, QJsonObject expected)
{
    const bool binding = args.contains(QStringLiteral("uiBindingScenario"));
    const auto scenario = args.value(binding ? QStringLiteral("uiBindingScenario") : QStringLiteral("uiActionFallbackScenario")).toObject();
    auto basic = Catalog::basic(scenario.value(QStringLiteral("catalogId")).toString()); auto document = basic.api().document();
    auto functions = document.value(QStringLiteral("functions")).toObject(); auto defs = document.value(QStringLiteral("$defs")).toObject(); defs.remove(QStringLiteral("anyFunction")); document.insert(QStringLiteral("$defs"), defs);
    QMap<QString, FunctionImplementation> implementations;
    for (const auto &name : basic.api().functions().keys()) implementations.insert(name, *basic.implementation(name));
    const auto local = scenario.value(QStringLiteral("localFunctions")).toObject();
    for (auto it = local.begin(); it != local.end(); ++it) {
        auto declaration = it.value().toObject(); const auto effect = declaration.take(QStringLiteral("effect")).toObject();
        functions.insert(it.key(), rpcDeclaration(it.key(), declaration));
        implementations.insert(it.key(), [effect](const QJsonObject &, FunctionInvocationContext &context) -> FunctionResult {
            const auto set = effect.value(QStringLiteral("setData")).toObject();
            if (!set.isEmpty()) context.data.set(set.value(QStringLiteral("path")).toString(), set.value(QStringLiteral("value")));
            return QJsonValue(true);
        });
    }
    document.insert(QStringLiteral("functions"), functions);
    rpc_test::Clock clock; ProcessorOptions options; options.validationConfig.reset(); options.rpcScheduler = clock.scheduler();
    MessageProcessor processor({Catalog(CatalogApi::fromJson(document), implementations)}, options);
    QJsonArray outbound; processor.setOutboundListener([&](QJsonObject e) { validateOutbound(e); outbound.append(e); });
    const auto id = scenario.value(QStringLiteral("surfaceId")).toString(); rpcCreate(processor, id, basic.api().id()); auto *surface = processor.model().surface(id);
    QJsonArray components = scenario.value(QStringLiteral("components")).toArray();
    if (scenario.contains(QStringLiteral("component"))) components.append(scenario.value(QStringLiteral("component")));
    std::unique_ptr<NodeResolver> resolver;
    std::optional<QJsonValue> actionResult;
    if (binding) {
        processor.processMessages(rpcEnvelope(QStringLiteral("updateComponents"), {{QStringLiteral("surfaceId"), id}, {QStringLiteral("components"), components}}));
        resolver = std::make_unique<NodeResolver>(*surface);
    } else surface->dispatchAction(scenario.value(QStringLiteral("actionPayload")).toObject(), QStringLiteral("source"), ActionDispatchOptions({}, [&](QJsonValue result) { actionResult = result; }), QStringLiteral("/"), {}, ActivationIntent::UserGesture);
    require(outbound.size() == 1, QStringLiteral("UI scenario must send exactly one request"));
    const auto request = outbound.first().toObject();
    auto expectedRequest = expected.value(QStringLiteral("outboundCall")).toObject();
    auto comparable = request; auto comparableCall = comparable.value(QStringLiteral("callAgentFunction")).toObject(); comparableCall.remove(QStringLiteral("functionCallId")); comparable.insert(QStringLiteral("callAgentFunction"), comparableCall);
    equal(comparable, expectedRequest, QStringLiteral("UI outbound request"));
    const auto callId = request.value(QStringLiteral("callAgentFunction")).toObject().value(QStringLiteral("functionCallId")).toString();
    const auto observe = scenario.value(QStringLiteral("observe")).toObject();
    const auto observedId = observe.value(QStringLiteral("componentId")).toString(components.isEmpty() ? QStringLiteral("root") : components.first().toObject().value(QStringLiteral("id")).toString());
    const auto property = observe.value(QStringLiteral("property")).toString(QStringLiteral("text"));
    const auto findNode = [&](const QString &name) {
        ComponentNode *found = nullptr;
        const auto walk = [&](auto &&self, ComponentNode *node) -> void { if (!node) return; if (node->componentId() == name) found = node; for (auto *child : node->findChildren<ComponentNode *>(QString(), Qt::FindDirectChildrenOnly)) self(self, child); };
        if (resolver) walk(walk, resolver->rootNode());
        // Node arenas own descendants independently of view-tree QObject parents.
        if (resolver && resolver->rootNode() && !found) for (auto *node : resolver->rootNode()->parent()->findChildren<ComponentNode *>()) if (node->componentId() == name) found = node;
        return found;
    };
    if (expected.contains(QStringLiteral("initialValue"))) {
        auto *node = findNode(observedId); require(node, QStringLiteral("Missing observed node"));
        const auto value = node->props().value(property).value<ResolvedBinding>().value;
        equal(value.isUndefined() ? QJsonValue(QJsonValue::Null) : value, expected.value(QStringLiteral("initialValue")), QStringLiteral("Initial binding"));
    }
    QJsonObject outcome;
    if (scenario.contains(QStringLiteral("inboundResponseError"))) outcome.insert(QStringLiteral("error"), scenario.value(QStringLiteral("inboundResponseError")));
    else outcome.insert(QStringLiteral("value"), scenario.value(QStringLiteral("inboundResponseValue")));
    rpcRespond(processor, callId, outcome);
    if (expected.contains(QStringLiteral("resolvedValue"))) {
        auto *node = findNode(observedId); require(node, QStringLiteral("Missing resolved node"));
        equal(node->props().value(property).value<ResolvedBinding>().value, expected.value(QStringLiteral("resolvedValue")), QStringLiteral("Resolved binding"));
    }
    if (expected.contains(QStringLiteral("surfaceError"))) {
        require(outbound.size() == 2, QStringLiteral("Expected one outbound failure")); auto failure = expected.value(QStringLiteral("surfaceError")).toObject();
        if (failure.value(QStringLiteral("functionCallId")) == QLatin1String("$outboundCallId")) failure.insert(QStringLiteral("functionCallId"), callId);
        subset(outbound.last().toObject().value(QStringLiteral("error")), failure, QStringLiteral("UI surface error"));
    } else equal(outbound.size(), 1, QStringLiteral("Unexpected UI outbound"));
    if (expected.contains(QStringLiteral("dataModel"))) equal(surface->dataModel().jsonSnapshot(), expected.value(QStringLiteral("dataModel")), QStringLiteral("UI data model"));
    if (expected.contains(QStringLiteral("result"))) { require(actionResult.has_value(), QStringLiteral("Action did not complete")); equal(*actionResult, expected.value(QStringLiteral("result")), QStringLiteral("Action returned response")); }
    const auto siblings = expected.value(QStringLiteral("siblings")).toObject();
    for (auto it = siblings.begin(); it != siblings.end(); ++it) {
        auto *node = findNode(it.key()); require(node, QStringLiteral("Sibling disappeared"));
        const auto props = it.value().toObject(); for (auto p = props.begin(); p != props.end(); ++p) equal(node->props().value(p.key()).value<ResolvedBinding>().value, p.value(), QStringLiteral("Sibling binding"));
    }
    if (expected.contains(QStringLiteral("validationResult"))) {
        auto *node = findNode(observedId); require(node, QStringLiteral("Missing check node"));
        const auto results = QJsonArray::fromVariantList(node->props().value(QStringLiteral("validationResults")).toList());
        require(results.size() == 1, QStringLiteral("Expected one failed check")); subset(results.first(), expected.value(QStringLiteral("validationResult")), QStringLiteral("UI validation result"));
    }
    processor.dispose(); equal(clock.pending(), 0, QStringLiteral("UI timer cleanup"));
    return {QStringLiteral("passed"), {}};
}
Outcome rpcCase(const Case &test)
{
    const auto args = test.data.value(QStringLiteral("args")).toObject(); const auto expected = test.data.value(QStringLiteral("expect")).toObject();
    if (args.contains(QStringLiteral("uiBindingScenario")) || args.contains(QStringLiteral("uiActionFallbackScenario"))) return rpcUiCase(args, expected);
    rpc_test::Clock clock; ProcessorOptions options; options.rpcScheduler = clock.scheduler();
    MessageProcessor processor(rpcMetadataCatalogs(args), options);
    QJsonArray outbound;
    if (args.value(QStringLiteral("outboundListener")) != QJsonValue(false)) processor.setOutboundListener([&](QJsonObject message) { validateOutbound(message); outbound.append(message); });
    if (args.contains(QStringLiteral("surfaceId"))) rpcCreate(processor, args.value(QStringLiteral("surfaceId")).toString(), std::nullopt, args.value(QStringLiteral("dataModel")).toObject());
    if (args.contains(QStringLiteral("outboundCall"))) {
        const auto call = args.value(QStringLiteral("outboundCall")).toObject();
        const auto surfaceId = call.value(QStringLiteral("surfaceId")).toString();
        if (!processor.model().surface(surfaceId)) rpcCreate(processor, surfaceId, std::nullopt);
        const auto make = [&](QJsonObject c, RpcCompletion complete) {
            CallOptions options; options.functionCallId = c.value(QStringLiteral("functionCallId")).toString();
            if (c.contains(QStringLiteral("timeoutMs"))) options.timeout = std::chrono::milliseconds(c.value(QStringLiteral("timeoutMs")).toInt());
            return processor.callAgentFunction(c.value(QStringLiteral("surfaceId")).toString(), c.value(QStringLiteral("callFunction")).toObject(), std::move(complete), options);
        };
        std::optional<RpcResult> result, second;
        auto handle = make(call, [&](RpcResult r) { result = std::move(r); });
        RpcHandle secondHandle;
        if (args.contains(QStringLiteral("secondOutboundCall"))) secondHandle = make(args.value(QStringLiteral("secondOutboundCall")).toObject(), [&](RpcResult r) { second = std::move(r); });
        if (args.contains(QStringLiteral("inboundResponse"))) processor.processMessages(args.value(QStringLiteral("inboundResponse")));
        const auto after = args.value(QStringLiteral("afterCall")).toString();
        if (after == QLatin1String("cancel")) processor.rpc().cancelSurfaceCalls(call.value(QStringLiteral("surfaceId")).toString());
        if (after == QLatin1String("dispose")) {
            processor.rpc().dispose();
            require(result && result->error, QStringLiteral("Missing disposed in-flight completion"));
            equal(result->error->code, expected.value(QStringLiteral("inFlightError")).toObject().value(QStringLiteral("code")), QStringLiteral("In-flight disposal code"));
            secondHandle = make(call, [&](RpcResult r) { second = std::move(r); });
        }
        if (!result && !second) clock.advance(call.value(QStringLiteral("timeoutMs")).toInt(30000));
        const auto error = test.data.value(QStringLiteral("expectError")).toObject();
        if (!error.isEmpty()) {
            const auto outcome = second ? second : result; require(outcome && outcome->error, QStringLiteral("Missing RPC error")); equal(outcome->error->code, error.value(QStringLiteral("code")), QStringLiteral("RPC completion error"));
        } else { require(result && !result->error, QStringLiteral("Missing RPC answer")); equal(result->value, expected.value(QStringLiteral("result")), QStringLiteral("RPC result")); }
        if (expected.contains(QStringLiteral("correlatedCallId"))) { require(result.has_value(), QStringLiteral("Missing correlation")); equal(result->functionCallId, expected.value(QStringLiteral("correlatedCallId")), QStringLiteral("RPC correlation")); }
        if (args.contains(QStringLiteral("lateInboundResponse"))) {
            const auto before = outbound; const auto outcome = result ? result->value : QJsonValue{}; const auto code = result && result->error ? result->error->code : QString{};
            processor.processMessages(args.value(QStringLiteral("lateInboundResponse")));
            equal(outbound, before, QStringLiteral("Late answer emitted output")); require(result && result->value == outcome && (!result->error || result->error->code == code), QStringLiteral("Late answer changed settlement")); equal(processor.rpc().pendingCallCount(), 0, QStringLiteral("Late answer pending count"));
        }
    } else {
        std::optional<A2uiErrorInfo> error;
        try { processor.processMessages(args.value(QStringLiteral("message"))); }
        catch (const A2uiError &e) { error = e.info(); }
        if (expected.contains(QStringLiteral("error"))) {
            require(error.has_value(), QStringLiteral("Expected inbound validation failure"));
            if (test.data.contains(QStringLiteral("expectError"))) matchError(*error, test.data.value(QStringLiteral("expectError")), outbound);
            const auto expectedBody = expected.value(QStringLiteral("error")).toObject();
            if (expectedBody.contains(QStringLiteral("message"))) require(error->message.contains(expectedBody.value(QStringLiteral("message")).toString()), QStringLiteral("Malformed RPC message differs"));
        } else {
            require(!error, error ? error->message : QString{});
            if (expected.value(QStringLiteral("response")).isNull()) { equal(outbound.size(), 0, QStringLiteral("Unknown response ignored")); equal(processor.rpc().pendingCallCount(), 0, QStringLiteral("Unknown response pending")); }
            else {
                require(outbound.size() == 1, QStringLiteral("Inbound RPC must answer exactly once"));
                const auto want = expected.value(QStringLiteral("response")).toObject();
                auto actual = outbound.first().toObject();
                equal(actual.value(QStringLiteral("version")), want.value(QStringLiteral("version")), QStringLiteral("RPC response version"));
                equal(actual.value(QStringLiteral("rendererFunctionResponse")).toObject().value(QStringLiteral("functionCallId")), want.value(QStringLiteral("rendererFunctionResponse")).toObject().value(QStringLiteral("functionCallId")), QStringLiteral("RPC response correlation"));
                const auto expectedFault = want.value(QStringLiteral("rendererFunctionResponse")).toObject().value(QStringLiteral("error"));
                if (expectedFault.isObject()) {
                    const auto fault = actual.value(QStringLiteral("rendererFunctionResponse")).toObject().value(QStringLiteral("error")).toObject();
                    equal(fault.value(QStringLiteral("code")), expectedFault.toObject().value(QStringLiteral("code")), QStringLiteral("Inbound RPC code"));
                    require(fault.value(QStringLiteral("message")).toString().contains(expectedFault.toObject().value(QStringLiteral("message")).toString()), QStringLiteral("Inbound RPC message: ") + json(fault));
                } else equal(actual, want, QStringLiteral("Inbound RPC response"));
            }
        }
    }
    processor.dispose(); equal(clock.pending(), 0, QStringLiteral("RPC clock cleanup"));
    return {QStringLiteral("passed"), {}};
}
