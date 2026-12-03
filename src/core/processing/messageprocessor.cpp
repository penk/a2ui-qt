// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include "messageprocessor.h"
#include <QScopeGuard>
#include <core/datamodel/datacontext.h>
#include <core/common/identifier.h>
#include <core/expressions/expression.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QStringDecoder>
#include <QRegularExpression>

namespace a2ui {
CreateSurfaceMessage::CreateSurfaceMessage(QJsonObject o)
    : surfaceId(o.value(QStringLiteral("surfaceId")).toString()), sendDataModel(o.value(QStringLiteral("sendDataModel")).toBool()), dataModel(o.value(QStringLiteral("dataModel")).toObject()), metadata(o.value(QStringLiteral("metadata")))
{
    if (o.contains(QStringLiteral("catalogId"))) catalogId = o.value(QStringLiteral("catalogId")).toString();
    if (o.contains(QStringLiteral("components"))) components = o.value(QStringLiteral("components")).toArray();
}
QJsonObject CreateSurfaceMessage::json() const
{
    QJsonObject o{{QStringLiteral("surfaceId"), surfaceId}, {QStringLiteral("sendDataModel"), sendDataModel}, {QStringLiteral("dataModel"), dataModel}};
    if (catalogId) o.insert(QStringLiteral("catalogId"), *catalogId);
    if (components) o.insert(QStringLiteral("components"), *components);
    if (!metadata.isUndefined()) o.insert(QStringLiteral("metadata"), metadata);
    return o;
}
UpdateComponentsMessage::UpdateComponentsMessage(QJsonObject o)
    : surfaceId(o.value(QStringLiteral("surfaceId")).toString()), components(o.value(QStringLiteral("components")).toArray()) {}
QJsonObject UpdateComponentsMessage::json() const { return {{QStringLiteral("surfaceId"), surfaceId}, {QStringLiteral("components"), components}}; }
UpdateDataModelMessage::UpdateDataModelMessage(QJsonObject o)
    : surfaceId(o.value(QStringLiteral("surfaceId")).toString()), value(o.value(QStringLiteral("value")))
{ if (o.contains(QStringLiteral("path"))) path = o.value(QStringLiteral("path")).toString(); }
QJsonObject UpdateDataModelMessage::json() const
{
    QJsonObject o{{QStringLiteral("surfaceId"), surfaceId}, {QStringLiteral("value"), value}};
    if (path) o.insert(QStringLiteral("path"), *path);
    return o;
}
DeleteSurfaceMessage::DeleteSurfaceMessage(QJsonObject o) : surfaceId(o.value(QStringLiteral("surfaceId")).toString()) {}
QJsonObject DeleteSurfaceMessage::json() const { return {{QStringLiteral("surfaceId"), surfaceId}}; }
CallRendererFunctionMessage::CallRendererFunctionMessage(QJsonObject o)
    : functionCallId(o.value(QStringLiteral("functionCallId")).toString())
{
    if (o.contains(QStringLiteral("surfaceId"))) surfaceId = o.value(QStringLiteral("surfaceId")).toString();
    const auto call = o.value(QStringLiteral("callFunction")).toObject();
    name = call.value(QStringLiteral("@call")).toString(); catalogId = call.value(QStringLiteral("catalogId")).toString(); args = call.value(QStringLiteral("args")).toObject();
}
QJsonObject CallRendererFunctionMessage::json() const
{
    QJsonObject o{{QStringLiteral("functionCallId"), functionCallId}, {QStringLiteral("callFunction"), QJsonObject{{QStringLiteral("@call"), name}, {QStringLiteral("catalogId"), catalogId}, {QStringLiteral("args"), args}}}};
    if (surfaceId) o.insert(QStringLiteral("surfaceId"), *surfaceId);
    return o;
}
AgentFunctionResponseMessage::AgentFunctionResponseMessage(QJsonObject o)
    : functionCallId(o.value(QStringLiteral("functionCallId")).toString())
{
    if (o.contains(QStringLiteral("value"))) value = o.value(QStringLiteral("value"));
    if (o.contains(QStringLiteral("error"))) error = o.value(QStringLiteral("error")).toObject();
}
QJsonObject AgentFunctionResponseMessage::json() const
{
    QJsonObject o{{QStringLiteral("functionCallId"), functionCallId}};
    if (value) o.insert(QStringLiteral("value"), *value);
    if (error) o.insert(QStringLiteral("error"), *error);
    return o;
}
namespace {
const QStringList actions{QStringLiteral("createSurface"), QStringLiteral("updateComponents"), QStringLiteral("updateDataModel"), QStringLiteral("deleteSurface"), QStringLiteral("callRendererFunction"), QStringLiteral("agentFunctionResponse")};
QString escape(QString v) { return v.replace(QLatin1Char('~'), QStringLiteral("~0")).replace(QLatin1Char('/'), QStringLiteral("~1")); }
void unicode(QStringView text)
{
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i].isHighSurrogate()) { if (++i == text.size() || !text[i].isLowSurrogate()) throw A2uiValidationError(QStringLiteral("Invalid Unicode surrogate")); }
        else if (text[i].isLowSurrogate()) throw A2uiValidationError(QStringLiteral("Invalid Unicode surrogate"));
    }
}
void pointer(QStringView text, QString path, bool absolute = false)
{
    try {
        if (absolute && !text.isEmpty() && !text.startsWith(QLatin1Char('/'))) validationFailure(QStringLiteral("Invalid path syntax: path must be a JSON Pointer"), path);
        JsonPointer::resolve(text, {});
    } catch (const A2uiDataError &e) {
        if (e.info().message.contains(QStringLiteral("Forbidden"), Qt::CaseInsensitive)) throw;
        validationFailure(QStringLiteral("Invalid path syntax: ") + e.info().message, path);
    }
}
// A single mutable path belongs to the active DFS stack. Siblings never own
// copies of their ancestors' keys, even when a long key contains a wide array.
void inspect(QJsonValue value, qsizetype startingDepth, qsizetype &nodes,
             qsizetype maximumNodes, qsizetype *pathBytes = nullptr, bool rpcDepth = false, bool wrapper = false, bool *malformedBarePath = nullptr)
{
    QString path;
    const auto visit = [&](auto &&self, QJsonValue item, qsizetype depth, bool semantic) -> void {
        if (++nodes > maximumNodes) throw A2uiRecursionError(QStringLiteral("Message node limit exceeded"));
        if (depth > (rpcDepth ? 102 : 50)) throw A2uiRecursionError(QStringLiteral("Global recursion limit exceeded: JSON depth"));
        if (item.isString()) unicode(item.toString());
        const auto child = [&](QJsonValue v, QString key) {
            const auto size = path.size();
            path += QLatin1Char('/');
            path += escape(key);
            if (pathBytes) *pathBytes = qMax(*pathBytes, path.capacity() * 2);
            const bool opaque = !wrapper && (path == QLatin1String("/agentFunctionResponse/value")
                || path == QLatin1String("/callRendererFunction/callFunction/args")
                || path == QLatin1String("/createSurface/dataModel")
                || path == QLatin1String("/updateDataModel/value")
                || path == QLatin1String("/createSurface/metadata")
                || key == QLatin1String("@metadata")
                || path == QLatin1String("/createSurface/theme"));
            const bool pointerField = key == QLatin1String("@path")
                || path == QLatin1String("/updateDataModel/path")
                || (wrapper && key == QLatin1String("path"));
            if (semantic && !opaque && pointerField && v.isString())
                pointer(v.toString(), path);
            if (malformedBarePath && !*malformedBarePath && semantic && !opaque
                && key == QLatin1String("path") && v.isString()) {
                try { JsonPointer::resolve(v.toString(), {}); }
                catch (const A2uiDataError &) { *malformedBarePath = true; }
            }
            self(self, v, depth + 1, semantic && !opaque);
            path.resize(size);
        };
        if (item.isObject()) {
            const auto object = item.toObject();
            if (object.size() > maximumNodes - nodes) throw A2uiRecursionError(QStringLiteral("Message node limit exceeded"));
            for (auto it = object.begin(); it != object.end(); ++it) {
                const auto key = it.key();
                unicode(key);
                if (semantic && (key == QLatin1String("__proto__") || key == QLatin1String("constructor") || key == QLatin1String("prototype")))
                    throw A2uiDataError(QStringLiteral("Forbidden prototype key: ") + key);
                child(it.value(), key);
            }
        } else if (item.isArray()) {
            const auto array = item.toArray();
            if (array.size() > maximumNodes - nodes) throw A2uiRecursionError(QStringLiteral("Message node limit exceeded"));
            for (qsizetype i = 0; i < array.size(); ++i) child(array[i], QString::number(i));
        }
    };
    visit(visit, value, startingDepth, true);
}
// Bare path fields have meaning only where the catalog declares a ChildList.
static void inspectPointers(const PropertyPlan &plan, QJsonValue value, const QString &path,
                            const CatalogApi &catalog)
{
    if (plan.kind == PropertyKind::ChildList) {
        const auto binding = value.toObject().value(QStringLiteral("path"));
        if (binding.isString()) pointer(binding.toString(), path + QStringLiteral("/path"));
        return;
    }
    for (const auto &branch : plan.alternatives) {
        if (catalog.matches(branch.schema, value)) {
            inspectPointers(branch, value, path, catalog);
            return;
        }
    }
    if (value.isObject()) {
        const auto object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            const auto found = plan.properties.constFind(it.key());
            if (found != plan.properties.cend())
                inspectPointers(found.value(), it.value(), path + QLatin1Char('/') + escape(it.key()), catalog);
            else if (plan.additionalProperties)
                inspectPointers(*plan.additionalProperties, it.value(), path + QLatin1Char('/') + escape(it.key()), catalog);
        }
    } else if (value.isArray() && plan.items) {
        const auto array = value.toArray();
        for (qsizetype i = 0; i < array.size(); ++i)
            inspectPointers(*plan.items, array[i], path + QLatin1Char('/') + QString::number(i), catalog);
    }
}
QList<QJsonValue> unwrap(QJsonValue input, const ProcessorLimits &limits)
{
    struct Item { QJsonValue value; qsizetype depth; };
    QList<Item> pending{{input, 0}}; QList<QJsonValue> output; qsizetype nodes = 0;
    while (!pending.isEmpty()) {
        auto item = pending.takeLast();
        if (item.depth > 50) throw A2uiRecursionError(QStringLiteral("Global recursion limit exceeded: wrapper depth > 50"));
        if (++nodes > limits.maxNodes) throw A2uiRecursionError(QStringLiteral("Wrapper node limit exceeded"));
        if (item.value.isNull() || item.value.isUndefined()) continue;
        if (item.value.isArray()) {
            const auto array = item.value.toArray();
            if (array.size() > limits.maxNodes - nodes - pending.size()) throw A2uiRecursionError(QStringLiteral("Wrapper size limit exceeded"));
            for (qsizetype i = array.size(); i > 0; --i) pending.append({array[i - 1], item.depth + 1});
        } else if (item.value.isObject() && item.value.toObject().contains(QStringLiteral("messages"))) {
            auto wrapper = item.value.toObject(); const auto messages = wrapper.take(QStringLiteral("messages"));
            inspect(wrapper, item.depth, nodes, limits.maxNodes, nullptr, false, true);
            if (!messages.isArray()) throw A2uiValidationError(QStringLiteral("messages must be an array"));
            pending.append({messages, item.depth + 1});
        } else {
            // Each message starts at zero, independent of its wrapper nesting.
            if (output.size() >= limits.maxMessages) throw A2uiValidationError(QStringLiteral("Message batch limit exceeded"));
            output.append(item.value);
        }
    }
    return output;
}
void known(const QJsonObject &o, const QStringList &allowed, const QString &prefix = {})
{
    for (auto it = o.begin(); it != o.end(); ++it) if (!allowed.contains(it.key())) validationFailure(QStringLiteral("Unknown field: ") + it.key(), prefix + QLatin1Char('/') + escape(it.key()));
}
void requireString(const QJsonObject &o, const QString &key, QString prefix = {})
{
    if (!o.value(key).isString()) validationFailure(key + QStringLiteral(" must be a string"), prefix + QLatin1Char('/') + key);
}
enum class ParsingMode { Strict, Permissive };
ParsingMode parsingMode(const std::optional<ValidationConfig> &config)
{
    return !config || (config->allowOrphanComponents && config->allowDanglingReferences
                       && config->allowMissingRoot && config->allowUnknownElements)
        ? ParsingMode::Permissive : ParsingMode::Strict;
}
AgentToRendererMessage parse(QJsonValue input, const ProcessorLimits &limits, ParsingMode mode = ParsingMode::Strict, qsizetype *pathBytes = nullptr, bool *malformedBarePath = nullptr)
{
    qsizetype nodes = 0;
    const auto object = input.toObject();
    const bool rpcDepth = object.value(QStringLiteral("callRendererFunction")).isObject()
        || object.value(QStringLiteral("agentFunctionResponse")).isObject();
    inspect(input, 0, nodes, limits.maxNodes, pathBytes, rpcDepth, false, malformedBarePath);
    if (!input.isObject()) throw A2uiValidationError(QStringLiteral("Message must be an object"));
    const auto o = input.toObject();
    if (!o.contains(QStringLiteral("version"))) validationFailure(QStringLiteral("Missing required version field"), {}, QStringLiteral("VALIDATION_FAILED"), {{QStringLiteral("messages.0.version"), {}, QStringLiteral("missing_field"), QStringLiteral("Missing required version field")}});
    if (o.value(QStringLiteral("version")) != QLatin1String("1.0")) throw A2uiValidationError(QStringLiteral("Unsupported protocol version '%1'").arg(o.value(QStringLiteral("version")).toString()));
    QString action;
    for (const auto &a : actions) if (o.contains(a)) { if (!action.isEmpty()) throw A2uiValidationError(QStringLiteral("Message contains multiple conflicting update actions")); action = a; }
    if (action.isEmpty()) {
        for (auto it = o.begin(); it != o.end(); ++it) if (it.key() != QLatin1String("version")) throw A2uiValidationError(QStringLiteral("action '%1' is not supported in protocol version 1.0").arg(it.key()));
        throw A2uiValidationError(QStringLiteral("Missing action"));
    }
    known(o, {QStringLiteral("version"), action});
    if (!o.value(action).isObject()) validationFailure(action + QStringLiteral(" must be an object"));
    auto body = o.value(action).toObject();
    if (action == QLatin1String("callRendererFunction") || action == QLatin1String("agentFunctionResponse")) {
        requireString(body, QStringLiteral("functionCallId"));
        if (action == QLatin1String("callRendererFunction")) {
            known(body, {QStringLiteral("surfaceId"), QStringLiteral("functionCallId"), QStringLiteral("callFunction")});
            if (body.contains(QStringLiteral("surfaceId"))) requireString(body, QStringLiteral("surfaceId"));
            if (!body.value(QStringLiteral("callFunction")).isObject()) validationFailure(QStringLiteral("callFunction must be an object"));
            const auto call = body.value(QStringLiteral("callFunction")).toObject(); known(call, {QStringLiteral("@call"), QStringLiteral("catalogId"), QStringLiteral("args")});
            requireString(call, QStringLiteral("@call"));
            requireString(call, QStringLiteral("catalogId"));
            const auto name = call.value(QStringLiteral("@call")).toString();
            if (name != QLatin1String("@index") && !isIdentifier(name))
                validationFailure(QStringLiteral("Function must be a valid UAX #31 identifier: ") + name);
            if (call.contains(QStringLiteral("args")) && !call.value(QStringLiteral("args")).isObject()) validationFailure(QStringLiteral("args must be an object"));
            return CallRendererFunctionMessage{body};
        }
        known(body, {QStringLiteral("functionCallId"), QStringLiteral("value"), QStringLiteral("error")});
        if (body.contains(QStringLiteral("value")) == body.contains(QStringLiteral("error"))) validationFailure(QStringLiteral("Function response must contain exactly one outcome"));
        if (body.contains(QStringLiteral("error"))) {
            if (!body.value(QStringLiteral("error")).isObject()) validationFailure(QStringLiteral("error must be an object"));
            const auto e = body.value(QStringLiteral("error")).toObject(); known(e, {QStringLiteral("code"), QStringLiteral("message")}); requireString(e, QStringLiteral("code")); requireString(e, QStringLiteral("message"));
        }
        return AgentFunctionResponseMessage{body};
    }
    if (body.contains(QStringLiteral("surfaceId")) && !body.value(QStringLiteral("surfaceId")).isString())
        validationFailure(QStringLiteral("surfaceId must be a string"), QStringLiteral("/surfaceId"), QStringLiteral("VALIDATION_FAILED"), {{QStringLiteral("messages.0.") + action + QStringLiteral(".surfaceId"), {}, QStringLiteral("type_mismatch"), QStringLiteral("surfaceId must be a string")}});
    requireString(body, QStringLiteral("surfaceId"));
    if (action == QLatin1String("deleteSurface")) { known(body, {QStringLiteral("surfaceId")}); return DeleteSurfaceMessage{body}; }
    if (action == QLatin1String("updateDataModel")) {
        known(body, {QStringLiteral("surfaceId"), QStringLiteral("path"), QStringLiteral("value")});
        if (!body.contains(QStringLiteral("value"))) validationFailure(QStringLiteral("value is required"), QStringLiteral("/value"));
        if (body.contains(QStringLiteral("path"))) { requireString(body, QStringLiteral("path")); pointer(body.value(QStringLiteral("path")).toString(), QStringLiteral("/path"), true); }
        return UpdateDataModelMessage{body};
    }
    if (action == QLatin1String("createSurface")) {
        // v1.0 removed theme. Inspect the original input for safety first, then
        // discard the field at the version boundary under relaxed parsing.
        if (mode == ParsingMode::Permissive) body.remove(QStringLiteral("theme"));
        known(body, {QStringLiteral("surfaceId"), QStringLiteral("catalogId"), QStringLiteral("sendDataModel"), QStringLiteral("components"), QStringLiteral("dataModel"), QStringLiteral("metadata")});
        if (body.contains(QStringLiteral("catalogId"))) requireString(body, QStringLiteral("catalogId"));
        if (body.contains(QStringLiteral("sendDataModel")) && !body.value(QStringLiteral("sendDataModel")).isBool()) validationFailure(QStringLiteral("sendDataModel must be boolean"), QStringLiteral("/sendDataModel"));
        if (body.contains(QStringLiteral("dataModel")) && !body.value(QStringLiteral("dataModel")).isObject()) validationFailure(QStringLiteral("dataModel must be an object"), QStringLiteral("/dataModel"));
        validateMetadata(body.value(QStringLiteral("metadata")));
    } else known(body, {QStringLiteral("surfaceId"), QStringLiteral("components")});
    if (body.contains(QStringLiteral("components")) || action == QLatin1String("updateComponents")) {
        if (!body.value(QStringLiteral("components")).isArray() || body.value(QStringLiteral("components")).toArray().isEmpty()) validationFailure(QStringLiteral("components must be a non-empty array"), QStringLiteral("/components"));
        if (body.value(QStringLiteral("components")).toArray().size() > limits.maxComponents) throw A2uiValidationError(QStringLiteral("Component definition limit exceeded"));
    }
    if (action == QLatin1String("createSurface")) return CreateSurfaceMessage{body};
    return UpdateComponentsMessage{body};
}
[[noreturn]] void raise(A2uiErrorInfo info)
{
    if (info.category == QLatin1String("IntegrityError")) throw A2uiIntegrityError(std::move(info));
    if (info.category == QLatin1String("RecursionError")) throw A2uiRecursionError(std::move(info));
    if (info.category == QLatin1String("ValidationError")) throw A2uiValidationError(std::move(info));
    if (info.category == QLatin1String("CatalogError")) throw A2uiCatalogError(std::move(info));
    if (info.category == QLatin1String("DataError")) throw A2uiDataError(std::move(info));
    if (info.category == QLatin1String("ParseError")) throw A2uiParseError(std::move(info));
    if (info.category == QLatin1String("StateError")) throw A2uiStateError(std::move(info));
    if (info.category == QLatin1String("ExpressionError")) throw A2uiExpressionError(std::move(info));
    if (info.category == QLatin1String("RpcError")) throw A2uiRpcError(std::move(info));
    throw A2uiError(std::move(info));
}
A2uiErrorInfo correlate(A2uiErrorInfo info, QJsonValue value)
{
    auto o = value.toObject(); QJsonObject body; QString action;
    for (const auto &key : actions) if (o.value(key).isObject()) { body = o.value(key).toObject(); action = key; break; }
    auto safeString = [](QJsonValue value) {
        if (!value.isString()) return false;
        try { unicode(value.toString()); return true; } catch (const A2uiError &) { return false; }
    };
    if ((action == QLatin1String("callRendererFunction") || action == QLatin1String("agentFunctionResponse")) && safeString(body.value(QStringLiteral("functionCallId")))) {
        info.functionCallId = body.value(QStringLiteral("functionCallId")).toString(); info.surfaceId.reset();
        if (info.code == QLatin1String("VALIDATION_FAILED")) info.code = QStringLiteral("INVALID_FUNCTION_CALL");
    } else { info.surfaceId = safeString(body.value(QStringLiteral("surfaceId"))) ? body.value(QStringLiteral("surfaceId")).toString() : QString{}; info.functionCallId.reset(); }
    if (info.path && !action.isEmpty() && info.path->startsWith(QLatin1Char('/') + action + QLatin1Char('/')))
        info.path = info.path->mid(action.size() + 1);
    if (info.category == QLatin1String("CatalogError")) info.code = QStringLiteral("CATALOG_NOT_FOUND");
    if (info.code == QLatin1String("VALIDATION_FAILED") && !info.path) info.path = QString{};
    return info;
}
}
QList<AgentToRendererMessage> parseAll(QJsonValue input)
{
    QList<AgentToRendererMessage> result;
    for (const auto &value : unwrap(input, {})) result.append(parse(value, {}));
    return result;
}
QJsonObject serializeError(const A2uiErrorInfo &info)
{
    QJsonObject error{{QStringLiteral("code"), info.code}, {QStringLiteral("message"), info.message}};
    const bool validation = info.code == QLatin1String("VALIDATION_FAILED") || info.code == QLatin1String("UNALLOWED_PARENT") || info.code == QLatin1String("UNALLOWED_CHILD");
    if (validation) { error.insert(QStringLiteral("surfaceId"), info.surfaceId.value_or(QString{})); error.insert(QStringLiteral("path"), info.path.value_or(QString{})); }
    else if (info.functionCallId) error.insert(QStringLiteral("functionCallId"), *info.functionCallId);
    else error.insert(QStringLiteral("surfaceId"), info.surfaceId.value_or(QString{}));
    return {{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("error"), error}};
}
void validateOutbound(QJsonObject envelope)
{
    // renderer_to_agent's FunctionCall references the negotiated catalog.json
    // placeholder, not the Basic catalog. A remote function can be undeclared;
    // its static args were validated against its declaration before routing.
    // Bind that placeholder to the strict remote-call envelope shape here.
    static const auto registry = [] {
        SchemaRegistry registry;
        const auto identifier = QStringLiteral(R"(^[\p{XID_Start}_][\p{XID_Continue}]*$)");
        QJsonObject properties;
        properties.insert(QStringLiteral("@call"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}, {QStringLiteral("pattern"), identifier}});
        properties.insert(QStringLiteral("catalogId"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}});
        properties.insert(QStringLiteral("args"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("propertyNames"), QJsonObject{{QStringLiteral("pattern"), identifier}}}});
        const QJsonObject function{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), properties},
            {QStringLiteral("required"), QJsonArray{QStringLiteral("@call"), QStringLiteral("catalogId"), QStringLiteral("args")}}, {QStringLiteral("additionalProperties"), false}};
        const QJsonObject catalog{{QStringLiteral("$defs"), QJsonObject{{QStringLiteral("anyFunction"), function}}}};
        registry.add(QUrl(QStringLiteral("catalog.json")), catalog);
        registry.add(QUrl(QStringLiteral("https://a2ui.org/specification/v1_0/catalog.json")), catalog);
        for (const auto &name : {QStringLiteral("common_types.json"), QStringLiteral("renderer_to_agent.json")})
            registry.add(QUrl(name), QJsonDocument::fromJson(SchemaRegistry::bundledBytes(name)).object());
        return registry;
    }();
    // A bounded value of depth 50 has additional protocol-envelope levels.
    static const SchemaValidator validator([] { SchemaLimits limits; limits.instanceDepth = 64; return limits; }());
    static const auto schema = validator.compile(QJsonDocument::fromJson(SchemaRegistry::bundledBytes(u"renderer_to_agent.json")).object(), registry);
    const auto issues = validator.validate(schema, envelope, true);
    if (!issues.isEmpty()) throw A2uiStateError(QStringLiteral("Invalid outbound envelope: ") + issues.first().message);
}
MessageProcessor::MessageProcessor(QList<Catalog> catalogs, ProcessorOptions options) : m_options(std::move(options)), m_rpc(m_options.rpcScheduler, m_options.defaultRpcTimeout)
{
    if (m_options.limits.maxSurfaces < 1 || m_options.limits.maxDataModelBytes < 32 || m_options.limits.maxEvaluatedTextBytes < 1 || m_options.limits.maxBytes < 1 || m_options.limits.maxMessages < 1 || m_options.limits.maxComponents < 1 || m_options.limits.maxNodes < 1) throw A2uiStateError(QStringLiteral("Invalid processor limits"));
    for (auto &catalog : catalogs) addCatalog(std::move(catalog));
    m_rpc.setSurfaceLookup([this, weak = std::weak_ptr<bool>(m_alive)](QStringView id) -> std::weak_ptr<SurfaceLifetime> {
        const auto alive = weak.lock();
        if (!alive || !*alive) return {};
        const auto *surface = m_model.surface(id);
        return surface && !surface->isDisposed() ? detail::SurfaceAccess::lifetime(*surface) : std::weak_ptr<SurfaceLifetime>{};
    });
}
MessageProcessor::~MessageProcessor() { *m_alive = false; dispose(); }
void MessageProcessor::addCatalog(Catalog catalog)
{
    if (m_disposed) throw A2uiStateError(QStringLiteral("Processor disposed"));
    const auto id = catalog.api().id(); if (m_catalogs.contains(id)) throw A2uiCatalogError(QStringLiteral("Catalog already registered: ") + id);
    m_catalogs.insert(id, std::make_shared<const Catalog>(std::move(catalog)));
}
void MessageProcessor::setOutboundListener(std::function<void(QJsonObject)> listener)
{
    OutboundListener withOrigin;
    if (listener) withOrigin = [listener = std::move(listener)](QJsonObject message, std::weak_ptr<SurfaceLifetime>) { listener(std::move(message)); };
    setOutboundListenerWithOrigin(std::move(withOrigin));
}
void MessageProcessor::setOutboundListenerWithOrigin(OutboundListener listener, std::function<bool(std::weak_ptr<SurfaceLifetime>)> admission,
    std::function<bool(QStringView)> actionAdmission)
{
    const auto alive = m_alive;
    // A moved-from std::function may keep its target; exchange clears it.
    auto previous = std::exchange(m_outbound, {});
    m_rpc.setOutboundListener({});
    const auto transition = m_rpc.peerEpoch() + 1;
    cancelAgentCalls();
    if (!*alive || m_disposed || m_rpc.peerEpoch() != transition) return;
    m_outbound = std::move(listener);
    m_actionAdmission = std::move(actionAdmission);
    m_rpc.setSurfaceAdmission(std::move(admission));
    // Host outbound callbacks start their own work, outside the input that sent it.
    if (m_outbound) m_rpc.setOutboundListener([listener = m_outbound, input = m_inputSurface](QJsonObject message, std::weak_ptr<SurfaceLifetime> origin) {
        const auto previous = std::exchange(*input, {});
        const auto restore = qScopeGuard([input, previous] { *input = previous; });
        listener(std::move(message), std::move(origin));
    });
    const auto peer = m_rpc.peerEpoch();
    const auto ids = m_model.surfaceIds();
    for (const auto &id : ids) {
        if (!*alive || m_disposed || m_rpc.peerEpoch() != peer) return;
        if (auto *surface = m_model.surface(id)) installAgentCaller(*surface);
    }
}
void MessageProcessor::installAgentCaller(SurfaceModel &surface)
{
    if (const auto lifetime = detail::SurfaceAccess::lifetime(surface).lock()) {
        lifetime->capturePeer = m_rpc.capturePeer();
        lifetime->admitAction = {};
        if (m_actionAdmission) {
            const auto current = lifetime->capturePeer();
            lifetime->admitAction = [admit = m_actionAdmission, id = surface.id(), current, weak = std::weak_ptr<bool>(m_alive)] {
                const auto alive = weak.lock();
                return alive && *alive && current() && admit(id);
            };
        }
    }
    if (!m_outbound || m_disposed) { detail::SurfaceAccess::setAgentFunctionCaller(surface, {}); return; }
    const auto weak = std::weak_ptr<bool>(m_alive);
    detail::SurfaceAccess::setAgentFunctionCaller(surface, [this, weak, id = surface.id()](QJsonObject call, RpcCompletion done) {
        if (const auto alive = weak.lock(); alive && *alive && !m_disposed)
            return m_rpc.callAgentFunction(id, std::move(call), std::move(done));
        return RpcHandle{};
    }, [this, weak] {
        const auto alive = weak.lock();
        return alive && *alive && !m_disposed ? m_rpc.deferDelivery() : RpcHandle{};
    });
}
void MessageProcessor::cancelAgentCalls()
{
    const auto alive = m_alive;
    const auto peer = m_rpc.peerEpoch() + 1;
    m_rpc.cancelAgentCalls();
    if (!*alive || m_disposed || m_rpc.peerEpoch() != peer) return;
    const auto ids = m_model.surfaceIds();
    for (const auto &id : ids) {
        if (!*alive || m_disposed || m_rpc.peerEpoch() != peer) return;
        if (auto *surface = m_model.surface(id)) installAgentCaller(*surface);
    }
}

void MessageProcessor::emitOutbound(QJsonObject envelope, std::weak_ptr<SurfaceLifetime> origin) { m_rpc.send(std::move(envelope), std::move(origin)); }
void MessageProcessor::forward(SurfaceModel &surface)
{
    const auto id = surface.id();
    QObject::connect(&surface, &SurfaceModel::aboutToDispose, &surface, [this, weak = std::weak_ptr<bool>(m_alive), id] {
        const auto alive = weak.lock();
        if (!alive || !*alive) return;
        m_forwarders.erase(id);
        m_rpc.cancelSurfaceCalls(id);
    });
    auto &handles = m_forwarders[surface.id()];
    handles.push_back(surface.errors().subscribe([this, origin = detail::SurfaceAccess::lifetime(surface)](const A2uiErrorInfo &e) {
        const bool inputError = !origin.owner_before(*m_inputSurface) && !m_inputSurface->owner_before(origin);
        emitOutbound(serializeError(e), inputError ? std::weak_ptr<SurfaceLifetime>{} : origin);
    }));
    handles.push_back(surface.actions().subscribe([this, origin = detail::SurfaceAccess::lifetime(surface)](const QJsonObject &action) { emitOutbound({{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("action"), action}}, origin); }));
}
void MessageProcessor::processMessages(QJsonValue input, ExecutionContext context)
{
    if (m_disposed) {
        if (input.toObject().contains(QStringLiteral("agentFunctionResponse"))) return;
        throw A2uiStateError(QStringLiteral("Processor disposed"));
    }
    processNow(std::move(input), std::move(context));
}
std::weak_ptr<SurfaceLifetime> MessageProcessor::errorOrigin(const A2uiErrorInfo &info) const
{
    const auto *surface = info.surfaceId ? m_model.surface(*info.surfaceId) : nullptr;
    return surface ? detail::SurfaceAccess::lifetime(*surface) : std::weak_ptr<SurfaceLifetime>{};
}
void MessageProcessor::processNow(QJsonValue input, ExecutionContext context)
{
    const bool peerInput = std::exchange(*m_peerInput, false);
    if (m_disposed) return;
    const auto alive = m_alive;
    const auto peer = m_rpc.peerEpoch();
    QList<QJsonValue> messages;
    try {
        QList<QPair<QJsonValue, qsizetype>> bytesTodo{{input, 0}};
        qsizetype visits = 0, bytes = 0;
        while (!bytesTodo.isEmpty()) {
            const auto item = bytesTodo.takeLast();
            if (++visits > m_options.limits.maxNodes || item.second > 102) throw A2uiRecursionError(QStringLiteral("Input container work/depth limit exceeded"));
            bytes += item.first.isString() ? item.first.toString().size() : 1;
            if (bytes > m_options.limits.maxBytes) throw A2uiValidationError(QStringLiteral("Message byte limit exceeded"));
            if (item.first.isArray()) {
                const auto a = item.first.toArray();
                if (a.size() > m_options.limits.maxNodes - visits - bytesTodo.size()) throw A2uiRecursionError(QStringLiteral("Input node limit exceeded"));
                for (const auto &v : a) bytesTodo.append({v, item.second + 1});
            } else if (item.first.isObject()) {
                const auto o = item.first.toObject();
                if (o.size() > m_options.limits.maxNodes - visits - bytesTodo.size()) throw A2uiRecursionError(QStringLiteral("Input node limit exceeded"));
                for (auto it = o.begin(); it != o.end(); ++it) { bytes += it.key().size(); bytesTodo.append({it.value(), item.second + 1}); }
            }
        }
        const auto encoded = QJsonDocument(QJsonArray{input}).toJson(QJsonDocument::Compact);
        if (encoded.size() > m_options.limits.maxBytes) throw A2uiValidationError(QStringLiteral("Message byte limit exceeded"));
        messages = unwrap(input, m_options.limits);
    } catch (const A2uiError &e) { auto info = correlate(e.info(), input); emitOutbound(serializeError(info), peerInput ? std::weak_ptr<SurfaceLifetime>{} : errorOrigin(info)); raise(std::move(info)); }
    const auto config = context.validationConfig ? context.validationConfig : m_options.validationConfig;
    m_inspectionPathBytes = 0;
    for (const auto &message : messages) {
        if (!*alive || m_disposed || m_rpc.peerEpoch() != peer) break;
        try {
            bool malformedBarePath = false;
            auto typed = parse(message, m_options.limits, parsingMode(config), &m_inspectionPathBytes, &malformedBarePath);
            if (config && config->allowedMessages) {
                const auto name = actions[qsizetype(typed.index())];
                if (!config->allowedMessages->contains(name)) throw A2uiValidationError(QStringLiteral("Message not allowed: ") + name);
            }
            apply(typed, config, malformedBarePath, peerInput);
        } catch (const A2uiError &e) {
            if (!*alive) return;
            auto info = correlate(e.info(), message);
            if (!m_disposed && m_rpc.peerEpoch() == peer)
                emitOutbound(serializeError(info), peerInput ? std::weak_ptr<SurfaceLifetime>{} : errorOrigin(info));
            raise(std::move(info));
        }
    }
}
void MessageProcessor::processBytes(QByteArrayView input, ExecutionContext context)
{
    if (m_disposed) throw A2uiStateError(QStringLiteral("Processor disposed"));
    QJsonValue parsed;
    try {
        if (input.size() > m_options.limits.maxBytes) throw A2uiValidationError(QStringLiteral("Message byte limit exceeded"));
        QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
        const QString decoded = decoder(input);
        Q_UNUSED(decoded);
        if (decoder.hasError()) throw A2uiParseError(QStringLiteral("Invalid UTF-8"));
        bool string = false, escaped = false; int nesting = 0;
        for (const auto c : input) {
            if (string) { if (escaped) escaped = false; else if (c == '\\') escaped = true; else if (c == '"') string = false; }
            else if (c == '"') string = true;
            else if (c == '[' || c == '{') { if (++nesting > 102) throw A2uiRecursionError(QStringLiteral("Global recursion limit exceeded: byte nesting")); }
            else if (c == ']' || c == '}') --nesting;
        }
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(QByteArray(input.data(), input.size()), &error);
        if (error.error != QJsonParseError::NoError) throw A2uiParseError(QStringLiteral("JSON parse error: ") + error.errorString());
        if (document.isNull()) throw A2uiParseError(QStringLiteral("Message must be object or array"));
        parsed = document.isArray() ? QJsonValue(document.array()) : QJsonValue(document.object());
    } catch (const A2uiError &e) { auto info = correlate(e.info(), {}); emitOutbound(serializeError(info)); raise(std::move(info)); }
    processMessages(parsed, context);
}
std::optional<A2uiErrorInfo> MessageProcessor::tryProcessBytes(QByteArray input, ExecutionContext context) noexcept
{
    try {
        processBytes(input, std::move(context));
        return std::nullopt;
    } catch (const A2uiError &error) {
        return error.info();
    } catch (...) {
        return A2uiErrorInfo{QStringLiteral("Error"), QStringLiteral("EXECUTION_ERROR"),
                            QStringLiteral("Message processing failed"), {}, {}, {}, {}};
    }
}
void MessageProcessor::update(SurfaceModel &surface, QJsonArray input, const std::optional<ValidationConfig> &config, bool malformedBarePath)
{
    QList<ComponentModel> batch; QSet<QString> ids; QList<A2uiErrorInfo> failures;
    if (input.size() > m_options.limits.maxComponents) throw A2uiValidationError(QStringLiteral("Component definition limit exceeded"));
    for (qsizetype i = 0; i < input.size(); ++i) {
        const auto path = QStringLiteral("/components/") + QString::number(i);
        if (!input[i].isObject()) validationFailure(QStringLiteral("Component must be an object"), path);
        auto object = input[i].toObject();
        requireString(object, QStringLiteral("id"), path); requireString(object, QStringLiteral("component"), path);
        const auto id = object.value(QStringLiteral("id")).toString(); const auto type = object.value(QStringLiteral("component")).toString();
        if (!isIdentifier(id)) validationFailure(QStringLiteral("Component id '%1' must be a valid UAX #31 identifier").arg(id), path + QStringLiteral("/id"));
        if (!isIdentifier(type) || type == QLatin1String("Surface")) validationFailure(QStringLiteral("Invalid component type: ") + type, path + QStringLiteral("/component"));
        if (ids.contains(id)) throw A2uiIntegrityError(QStringLiteral("Duplicate component ID: ") + id);
        ids.insert(id);
        std::optional<QString> catalogId;
        bool bareRoutes = false;
        if (object.contains(QStringLiteral("@catalogId"))) { requireString(object, QStringLiteral("@catalogId"), path); catalogId = object.value(QStringLiteral("@catalogId")).toString(); }
        else if (object.contains(QStringLiteral("catalogId"))) {
            // Routing consults the default schema first, not the value's type.
            // Python message_processor.py:1004-1029,1100-1107.
            bool custom = false;
            if (surface.defaultCatalogId()) {
                const auto defaults = surface.resolveCatalog(std::nullopt);
                custom = defaults->api().components().value(type).properties.contains(QStringLiteral("catalogId"));
            }
            if (!custom) { requireString(object, QStringLiteral("catalogId"), path); catalogId = object.value(QStringLiteral("catalogId")).toString(); bareRoutes = true; }
        }
        const auto catalog = surface.resolveCatalog(catalogId);
        object = PayloadValidator(*catalog).normalizeComponent(object, bareRoutes);
        auto validationObject = object;
        if (catalog->api().id() == surface.defaultCatalogId().value_or(QString{})) validationObject.remove(QStringLiteral("@catalogId"));
        else validationObject.insert(QStringLiteral("@catalogId"), catalog->api().id());
        try { if (config) PayloadValidator(*catalog).validateComponent(validationObject, config->allowUnknownElements); }
        catch (const A2uiValidationError &e) { auto info = e.info(); info.path = path + info.path.value_or(QString{}); failures.append(std::move(info)); }
        validateMetadata(object.value(QStringLiteral("@metadata")));
        const auto componentApi = catalog->api().components().constFind(type);
        // The structural scan already accepted every other bare path string.
        // Resolve schema alternatives only to locate a malformed ChildList path.
        if (malformedBarePath && componentApi != catalog->api().components().cend()) {
            for (auto it = componentApi->properties.begin(); it != componentApi->properties.end(); ++it) {
                if (object.contains(it.key()))
                    inspectPointers(it.value(), object.value(it.key()), path + QLatin1Char('/') + escape(it.key()), catalog->api());
            }
        }
        // Route all nested calls before mutation, including calls in arbitrary arrays.
        std::function<void(QJsonValue, QString, bool)> nested = [&](QJsonValue value, QString at, bool root) {
            if (value.isArray()) { const auto a = value.toArray(); for (qsizetype j = 0; j < a.size(); ++j) nested(a[j], at + QLatin1Char('/') + QString::number(j), false); return; }
            if (!value.isObject()) return;
            const auto o = value.toObject();
            if (!root && o.contains(QStringLiteral("@path"))) {
                if (o.size() != 1 || !o.value(QStringLiteral("@path")).isString()) validationFailure(QStringLiteral("Malformed @path binding"), at);
            }
            if (o.contains(QStringLiteral("@call"))) {
                known(o, {QStringLiteral("@call"), QStringLiteral("args"), QStringLiteral("catalogId")}, at);
                requireString(o, QStringLiteral("@call"), at);
                if (o.contains(QStringLiteral("args")) && !o.value(QStringLiteral("args")).isObject()) validationFailure(QStringLiteral("args must be an object"), at + QStringLiteral("/args"));
                const auto args = o.value(QStringLiteral("args")).toObject();
                for (auto it = args.begin(); it != args.end(); ++it) if (!isIdentifier(it.key())) validationFailure(QStringLiteral("Invalid UAX #31 argument identifier: ") + it.key(), at + QStringLiteral("/args"));
                const auto name = o.value(QStringLiteral("@call")).toString();
                if (name.startsWith(QLatin1Char('@'))) {
                    if (name != QLatin1String("@index") || o.contains(QStringLiteral("catalogId"))) validationFailure(QStringLiteral("Invalid system function: ") + name, at);
                } else {
                    if (!isIdentifier(name)) validationFailure(QStringLiteral("Function must be a valid UAX #31 identifier: ") + name, at);
                    std::optional<QString> target;
                    if (o.contains(QStringLiteral("catalogId"))) { requireString(o, QStringLiteral("catalogId"), at); target = o.value(QStringLiteral("catalogId")).toString(); }
                    const auto functionCatalog = surface.resolveCatalog(target);
                    const auto api = functionCatalog->api().functions().constFind(name);
                    if (api != functionCatalog->api().functions().cend() && api->allowedCallers == AllowedCallers::AgentOnly) validationFailure(QStringLiteral("Function '%1' is agentOnly").arg(name), at);
                    try { if (config) PayloadValidator(*functionCatalog).validateFunction(name, o.value(QStringLiteral("args")).toObject(), config->allowUnknownElements); }
                    catch (const A2uiValidationError &e) { validationFailure(e.info().message, at + e.info().path.value_or(QString{})); }
                    if (name == QLatin1String("formatString") && o.value(QStringLiteral("args")).toObject().value(QStringLiteral("value")).isString()) {
                        try { parseExpressionTemplate(o.value(QStringLiteral("args")).toObject().value(QStringLiteral("value")).toString()); }
                        catch (const A2uiExpressionError &e) { validationFailure(e.info().message, at + QStringLiteral("/args/value")); }
                    }
                }
            }
            for (auto it = o.begin(); it != o.end(); ++it) {
                if (root && (it.key() == QLatin1String("@metadata") || it.key() == QLatin1String("@catalogId"))) continue;
                const bool envelopeKey = root && (it.key() == QLatin1String("@checks") || it.key() == QLatin1String("@accessibility"));
                if (root && !it.key().startsWith(QLatin1Char('@')) && !isIdentifier(it.key())) validationFailure(QStringLiteral("Invalid UAX #31 property identifier: ") + it.key(), at);
                if (!envelopeKey && it.key().startsWith(QLatin1Char('@')) && !it.key().startsWith(QLatin1String("@@")) && it.key() != QLatin1String("@path") && it.key() != QLatin1String("@call")) validationFailure(QStringLiteral("INVALID_RESERVED_KEY: ") + it.key(), at + QLatin1Char('/') + escape(it.key()));
                nested(it.value(), at + QLatin1Char('/') + escape(it.key()), false);
            }
        };
        try { nested(object, path, true); }
        catch (const A2uiValidationError &e) {
            bool duplicate = false;
            for (const auto &prior : failures) if (prior.path == e.info().path && prior.message == e.info().message) duplicate = true;
            if (!duplicate) failures.append(e.info());
        }
        auto props = object; props.remove(QStringLiteral("id")); props.remove(QStringLiteral("component")); props.remove(QStringLiteral("@catalogId")); props.remove(QStringLiteral("@metadata"));
        batch.append({id, type, catalog, props, object.contains(QStringLiteral("@metadata")) ? object.value(QStringLiteral("@metadata")).toVariant() : QVariant{}});
    }
    if (!failures.isEmpty()) {
        auto info = failures.first();
        if (failures.size() > 1) {
            info.details.clear();
            for (const auto &failure : failures) info.details.append({failure.path.value_or(QString{}), {}, failure.code, failure.message});
        }
        throw A2uiValidationError(std::move(info));
    }
    auto candidateCount = surface.componentsModel().snapshot().size();
    for (const auto &c : batch) if (!surface.componentsModel().get(c.id)) ++candidateCount;
    if (candidateCount > m_options.limits.maxComponents) throw A2uiValidationError(QStringLiteral("Surface component limit exceeded"));
    if (config) {
        surface.componentsModel().validateComponentsUpdate(batch, *config);
        auto graph = surface.componentsModel().snapshot();
        for (const auto &component : batch) graph.insert(component.id, component);
        QSet<QPair<QString, bool>> visited;
        QList<QPair<QString, bool>> todo{{QStringLiteral("root"), false}};
        while (!todo.isEmpty()) {
            const auto scope = todo.takeLast();
            if (visited.contains(scope) || !graph.contains(scope.first)) continue;
            visited.insert(scope);
            const auto component = graph.value(scope.first);
            if (!scope.second) {
                QList<QJsonValue> values{component.properties};
                while (!values.isEmpty()) {
                    const auto value = values.takeLast();
                    if (value.isObject()) {
                        const auto o = value.toObject();
                        if (o.value(QStringLiteral("@call")) == QLatin1String("@index")) validationFailure(QStringLiteral("@index function can only be evaluated inside a collection template iteration scope."));
                        for (const auto &child : o) values.append(child);
                    } else if (value.isArray()) for (const auto &child : value.toArray()) values.append(child);
                }
            }
            for (const auto &ref : SurfaceComponentsModel::references(component)) todo.append({ref.id, scope.second || ref.collection});
        }
    }
    surface.componentsModel().replaceComponents(batch);
}
void MessageProcessor::apply(const AgentToRendererMessage &message, const std::optional<ValidationConfig> &config, bool malformedBarePath, bool peerInput)
{
    std::visit([&](const auto &m) {
        using T = std::decay_t<decltype(m)>; const auto body = m.json();
        const auto input = m_inputSurface;
        const auto *surface = m_model.surface(body.value(QStringLiteral("surfaceId")).toString());
        const auto previous = std::exchange(*input, surface && peerInput ? detail::SurfaceAccess::lifetime(*surface) : std::weak_ptr<SurfaceLifetime>{});
        const auto leaveInput = qScopeGuard([input, previous] { *input = previous; });
        if constexpr (std::is_same_v<T, AgentFunctionResponseMessage>) {
            m_rpc.handleAgentFunctionResponse(m);
        } else if constexpr (std::is_same_v<T, CallRendererFunctionMessage>) {
            // This scope is independent of surface deletion during host code.
            // DataContext borrows only weak data-model state, while the catalog
            // and host snapshots remain valid until the request has answered.
            auto *target = m.surfaceId ? m_model.surface(*m.surfaceId) : nullptr;
            if (m.surfaceId && !target) {
                emitOutbound({{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("rendererFunctionResponse"), QJsonObject{
                    {QStringLiteral("functionCallId"), m.functionCallId}, {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), QStringLiteral("INVALID_FUNCTION_CALL")}, {QStringLiteral("message"), QStringLiteral("Surface not found: ") + *m.surfaceId}}}}}});
                return;
            }
            auto catalogs = m_catalogs;
            if (target) { const auto available = target->availableCatalogs(); for (auto it = available.begin(); it != available.end(); ++it) catalogs.insert(it.key(), it.value()); }
            DataModel empty;
            auto data = target ? DataContext(target->dataModel(), {}, *target) : DataContext(empty);
            data.configureAgent(std::move(catalogs), target ? target->defaultCatalogId() : std::nullopt,
                                target ? target->hostFunctions() : m_options.host);
            m_rpc.handleCallRendererFunction(m, data);
        } else {
            const auto id = body.value(QStringLiteral("surfaceId")).toString();
            if constexpr (std::is_same_v<T, DeleteSurfaceMessage>) {
                m_model.deleteSurface(id);
            } else if constexpr (std::is_same_v<T, CreateSurfaceMessage>) {
                if (m_model.surface(id)) throw A2uiIntegrityError(QStringLiteral("Surface already exists: ") + id);
                if (m_model.surfaceIds().size() >= m_options.limits.maxSurfaces)
                    throw A2uiValidationError(QStringLiteral("Live surface limit exceeded"));
                std::optional<QString> defaultCatalog;
                if (body.contains(QStringLiteral("catalogId"))) defaultCatalog = body.value(QStringLiteral("catalogId")).toString();
                auto surface = std::make_unique<SurfaceModel>(id, m_catalogs, defaultCatalog, body.value(QStringLiteral("sendDataModel")).toBool(), m_options.host, m_options.limits.maxDataModelBytes, m_options.limits.maxEvaluatedTextBytes);
                if (body.contains(QStringLiteral("metadata"))) surface->setMetadata(body.value(QStringLiteral("metadata")).toVariant());
                const auto initial = body.value(QStringLiteral("dataModel")).toObject();
                for (auto it = initial.begin(); it != initial.end(); ++it) surface->dataModel().set(JsonPointer{}.child(it.key()), it.value());
                if (body.contains(QStringLiteral("components"))) update(*surface, body.value(QStringLiteral("components")).toArray(), config, malformedBarePath);
                installAgentCaller(*surface);
                forward(*surface); m_model.addSurface(std::move(surface));
            } else {
                auto *surface = m_model.surface(id);
                if (!surface) throw A2uiIntegrityError(QStringLiteral("Surface not found for message: ") + id);
                if constexpr (std::is_same_v<T, UpdateComponentsMessage>) update(*surface, body.value(QStringLiteral("components")).toArray(), config, malformedBarePath);
                else {
                    const auto path = JsonPointer::parse(body.value(QStringLiteral("path")).toString(QStringLiteral("/")));
                    const auto value = body.value(QStringLiteral("value"));
                    if (path.segments().isEmpty() && !value.isObject() && !value.isNull()) throw A2uiDataError(QStringLiteral("Synchronized surface data model root must be an object"));
                    surface->dataModel().set(path, value);
                }
            }
        }
    }, message);
}
QJsonObject MessageProcessor::getRendererCapabilities(bool inlineCatalogs) const
{
    QJsonArray ids, catalogs;
    for (auto it = m_catalogs.begin(); it != m_catalogs.end(); ++it) { ids.append(it.key()); if (inlineCatalogs) catalogs.append(it.value()->api().document()); }
    QJsonObject version{{QStringLiteral("supportedCatalogIds"), ids}}; if (inlineCatalogs) version.insert(QStringLiteral("inlineCatalogs"), catalogs);
    return {{QStringLiteral("1.0"), version}};
}
std::optional<QJsonObject> MessageProcessor::getRendererDataModel(QStringView version) const
{
    if (version != QLatin1String("1.0")) return {};
    QJsonObject surfaces;
    for (const auto &id : m_model.surfaceIds()) { auto *s = m_model.surface(id); if (s->sendDataModel()) surfaces.insert(id, s->dataModel().jsonSnapshot()); }
    if (surfaces.isEmpty()) return {};
    return QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("surfaces"), surfaces}};
}
void MessageProcessor::dispose() noexcept
{
    if (std::exchange(m_disposed, true)) return;
    // Revoke callbacks before group disposal can destroy this processor.
    const auto alive = m_alive;
    m_forwarders.clear();
    m_outbound = {};
    m_rpc.dispose();
    if (!*alive) return;
    m_model.dispose();
}
}
