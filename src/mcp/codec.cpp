// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "codec.h"
#include "schema.h"
#include <QJsonDocument>
#include <QJsonParseError>
#include <QStringDecoder>
#include <cmath>

namespace a2ui::mcp::detail {
namespace {
Error invalid(QString message) { return {Error::InvalidMessage, std::move(message)}; }
bool validText(QStringView text)
{
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i].isHighSurrogate()) {
            if (++i == text.size() || !text[i].isLowSurrogate())
                return false;
        } else if (text[i].isLowSurrogate()) {
            return false;
        }
    }
    return true;
}
bool identifier(const QJsonValue &value, qsizetype bytes, bool empty = false)
{
    return value.isString() && (empty || !value.toString().isEmpty())
        && value.toString().toUtf8().size() <= bytes;
}
bool id(const QJsonValue &value, qsizetype bytes)
{
    if (value.isString())
        return identifier(value, bytes);
    const double n = value.toDouble();
    return value.isDouble() && std::isfinite(n) && std::floor(n) == n
        && std::abs(n) <= 9007199254740991.0;
}
bool integer(const QJsonValue &v)
{
    return v.isDouble() && std::isfinite(v.toDouble()) && std::floor(v.toDouble()) == v.toDouble();
}
QByteArray bytes(const QJsonValue &v)
{
    if (v.isObject()) return QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact);
    if (v.isArray()) return QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact);
    return QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact);
}
bool token(QByteArrayView value)
{
    if (value.isEmpty() || value.size() > 128)
        return false;
    for (char c : value) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
              || QByteArrayView("!#$%&'*+-.^_`|~").contains(c)))
            return false;
    }
    return true;
}
// Only schema positions are visited. Values under const/default/examples are
// instance data and must retain their spelling, including x-mcp-header keys.
QJsonValue prepareSchema(QJsonValue value, QStringList path, bool reachable,
                         QList<HeaderProperty> &headers, QSet<QByteArray> &seen,
                         QString &error, int depth = 0)
{
    if (!value.isObject() || !error.isEmpty()) return value;
    if (depth > 50) {
        error = QStringLiteral("Schema depth exceeds the local profile");
        return value;
    }
    auto object = value.toObject();
    if (object.contains(QStringLiteral("x-mcp-header"))) {
        const auto annotation = object.take(QStringLiteral("x-mcp-header"));
        const auto name = annotation.toString().toUtf8();
        const auto type = object.value(QStringLiteral("type")).toString();
        if (!reachable || path.isEmpty() || !annotation.isString() || !token(name)
            || seen.contains(name.toLower())
            || (type != QLatin1String("string") && type != QLatin1String("integer")
                && type != QLatin1String("boolean"))) {
            error = QStringLiteral("Invalid or unreachable x-mcp-header annotation");
            return value;
        }
        seen.insert(name.toLower());
        headers.append({path, name, type});
    }
    static const QStringList maps{QStringLiteral("properties"), QStringLiteral("patternProperties"),
        QStringLiteral("dependentSchemas"), QStringLiteral("$defs"), QStringLiteral("definitions")};
    static const QStringList arrays{QStringLiteral("allOf"), QStringLiteral("anyOf"),
        QStringLiteral("oneOf"), QStringLiteral("prefixItems")};
    static const QStringList singles{QStringLiteral("items"), QStringLiteral("contains"),
        QStringLiteral("unevaluatedItems"), QStringLiteral("additionalProperties"),
        QStringLiteral("propertyNames"), QStringLiteral("unevaluatedProperties"),
        QStringLiteral("not"), QStringLiteral("if"), QStringLiteral("then"), QStringLiteral("else"),
        QStringLiteral("contentSchema")};
    for (const auto &key : maps) {
        if (!object.value(key).isObject()) continue;
        auto children = object.value(key).toObject();
        for (auto it = children.begin(); it != children.end(); ++it) {
            auto childPath = path;
            childPath.append(it.key());
            it.value() = prepareSchema(it.value(), childPath,
                reachable && key == QLatin1String("properties")
                    && !object.contains(QStringLiteral("$ref"))
                    && !object.contains(QStringLiteral("$dynamicRef")), headers, seen, error, depth + 1);
        }
        object.insert(key, children);
    }
    for (const auto &key : arrays) {
        if (!object.value(key).isArray()) continue;
        auto children = object.value(key).toArray();
        for (qsizetype i = 0; i < children.size(); ++i)
            children[i] = prepareSchema(children[i], {}, false, headers, seen, error, depth + 1);
        object.insert(key, children);
    }
    for (const auto &key : singles) {
        if (object.contains(key))
            object.insert(key, prepareSchema(object.value(key), {}, false, headers, seen, error, depth + 1));
    }
    return object;
}
}
Error checkValue(const QJsonValue &root, const Limits &limits, qsizetype maxBytes)
{
    QList<std::pair<QJsonValue, qsizetype>> stack{{root, 0}};
    qsizetype nodes = 0;
    while (!stack.isEmpty()) {
        auto [value, depth] = stack.takeLast();
        if (++nodes > limits.jsonNodes || depth > limits.jsonDepth)
            return {Error::LimitExceeded, QStringLiteral("JSON structure budget exceeded")};
        if (value.isString() && !validText(value.toString()))
            return invalid(QStringLiteral("Unpaired Unicode surrogate"));
        if (value.isObject()) {
            auto object = value.toObject();
            if (object.size() > limits.jsonNodes - nodes - stack.size())
                return {Error::LimitExceeded, QStringLiteral("JSON node budget exceeded")};
            for (auto it = object.begin(); it != object.end(); ++it) {
                if (!validText(it.key())) return invalid(QStringLiteral("Invalid object key"));
                stack.append({it.value(), depth + 1});
            }
        } else if (value.isArray()) {
            auto array = value.toArray();
            if (array.size() > limits.jsonNodes - nodes - stack.size())
                return {Error::LimitExceeded, QStringLiteral("JSON node budget exceeded")};
            for (auto item : array) stack.append({item, depth + 1});
        }
    }
    if (bytes(root).size() > maxBytes)
        return {Error::LimitExceeded, QStringLiteral("JSON byte budget exceeded")};
    return {};
}
Error parse(QByteArrayView input, const Limits &limits, Message &message, bool allowNullErrorId)
{
    if (input.size() > limits.frameBytes)
        return {Error::LimitExceeded, QStringLiteral("JSON frame too large")};
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    decoder(input);
    if (decoder.hasError()) return invalid(QStringLiteral("Invalid UTF-8"));
    // Bound nesting before the allocating JSON parser. Brackets inside strings
    // do not count, and escape parity is tracked one byte at a time.
    bool quoted = false, escaped = false;
    qsizetype depth = 0;
    for (char c : input) {
        if (quoted) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') quoted = false;
        } else if (c == '"') quoted = true;
        else if (c == '{' || c == '[') {
            if (++depth > limits.jsonDepth + 1)
                return {Error::LimitExceeded, QStringLiteral("JSON depth budget exceeded")};
        } else if (c == '}' || c == ']') --depth;
    }
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(input.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return invalid(QStringLiteral("Expected one JSON object"));
    const auto object = document.object();
    if (auto error = checkValue(object, limits, limits.frameBytes)) return error;
    if (object.value(QStringLiteral("jsonrpc")) != QJsonValue(QStringLiteral("2.0")))
        return invalid(QStringLiteral("Invalid JSON-RPC version"));
    message = {};
    message.id = object.value(QStringLiteral("id"));
    const bool hasId = object.contains(QStringLiteral("id"));
    if (hasId && !id(message.id, limits.idBytes)
        && !(allowNullErrorId && message.id.isNull() && object.contains(QStringLiteral("error"))
            && !object.contains(QStringLiteral("method"))))
        return invalid(QStringLiteral("Invalid JSON-RPC id"));
    if (object.contains(QStringLiteral("method"))) {
        if (!identifier(object.value(QStringLiteral("method")), 256)
            || object.contains(QStringLiteral("result")) || object.contains(QStringLiteral("error"))
            || (object.contains(QStringLiteral("params")) && !object.value(QStringLiteral("params")).isObject()))
            return invalid(QStringLiteral("Invalid JSON-RPC request"));
        message.kind = hasId ? Message::Request : Message::Notification;
        message.method = object.value(QStringLiteral("method")).toString();
        message.params = object.value(QStringLiteral("params")).toObject();
    } else {
        if (!hasId || object.contains(QStringLiteral("params"))
            || object.contains(QStringLiteral("result")) == object.contains(QStringLiteral("error")))
            return invalid(QStringLiteral("Invalid JSON-RPC response"));
        if (object.contains(QStringLiteral("result"))) {
            if (!object.value(QStringLiteral("result")).isObject())
                return invalid(QStringLiteral("MCP result must be an object"));
            message.kind = Message::Result;
            message.result = object.value(QStringLiteral("result")).toObject();
        } else {
            const auto error = object.value(QStringLiteral("error")).toObject();
            const auto code = error.value(QStringLiteral("code"));
            if (!object.value(QStringLiteral("error")).isObject() || !integer(code)
                || code.toDouble() < -2147483648.0 || code.toDouble() > 2147483647.0
                || !error.value(QStringLiteral("message")).isString())
                return invalid(QStringLiteral("Invalid JSON-RPC error"));
            message.kind = Message::Failure;
            // Do not surface remote stack traces/data through local diagnostics.
            message.error = {Error::RemoteError, QStringLiteral("Remote JSON-RPC failure"), code.toInt()};
        }
    }
    return {};
}
QJsonObject params(Version version, QJsonObject object, const QJsonObject &clientInfo)
{
    if (version == Version::V20260728) {
        auto meta = object.value(QStringLiteral("_meta")).toObject();
        meta.insert(QStringLiteral("io.modelcontextprotocol/protocolVersion"), versionString(version));
        meta.insert(QStringLiteral("io.modelcontextprotocol/clientCapabilities"), QJsonObject{});
        meta.insert(QStringLiteral("io.modelcontextprotocol/clientInfo"), clientInfo);
        object.insert(QStringLiteral("_meta"), meta);
    }
    return object;
}
QJsonObject request(QString id, QString method, QJsonObject parameters)
{
    QJsonObject object{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                       {QStringLiteral("method"), method}, {QStringLiteral("params"), parameters}};
    if (!id.isEmpty()) object.insert(QStringLiteral("id"), id);
    return object;
}
bool modernError(int code)
{
    return code >= -32022 && code <= -32020;
}
Error resultType(const QJsonObject &result, Version version)
{
    const auto type = result.value(QStringLiteral("resultType"));
    if (type == QJsonValue(QStringLiteral("input_required")))
        return {Error::UnsupportedInteraction, QStringLiteral("Server interaction is unsupported")};
    if ((version == Version::V20260728 || !type.isUndefined())
        && type != QJsonValue(QStringLiteral("complete")))
        return invalid(QStringLiteral("Invalid or missing resultType"));
    return {};
}
Error cacheable(const QJsonObject &result, Version version)
{
    if (version != Version::V20260728) return {};
    const auto ttl = result.value(QStringLiteral("ttlMs"));
    const auto scope = result.value(QStringLiteral("cacheScope"));
    if (!integer(ttl) || ttl.toDouble() < 0 || ttl.toDouble() > 9007199254740991.0
        || (scope != QJsonValue(QStringLiteral("public")) && scope != QJsonValue(QStringLiteral("private"))))
        return invalid(QStringLiteral("Invalid or missing cache metadata"));
    return {};
}
Error discovery(const QJsonObject &result, Version version, ServerInfo &info)
{
    if (auto error = resultType(result, version)) return error;
    if (auto error = cacheable(result, version)) return error;
    if (!result.value(QStringLiteral("capabilities")).isObject())
        return invalid(QStringLiteral("Missing server capabilities"));
    if (version == Version::V20260728) {
        const auto supported = result.value(QStringLiteral("supportedVersions"));
        if (!supported.isArray()) return invalid(QStringLiteral("Missing supportedVersions"));
        for (auto entry : supported.toArray())
            if (!entry.isString()) return invalid(QStringLiteral("Invalid supportedVersions"));
        if (!supported.toArray().contains(versionString(version)))
            return {Error::UnsupportedVersion, QStringLiteral("Peer does not support 2026-07-28")};
        info.implementation = result.value(QStringLiteral("_meta")).toObject()
                                  .value(QStringLiteral("io.modelcontextprotocol/serverInfo")).toObject();
    } else {
        if (result.value(QStringLiteral("protocolVersion")) != QJsonValue(versionString(version)))
            return {Error::UnsupportedVersion, QStringLiteral("Peer did not select 2025-11-25")};
        if (!result.value(QStringLiteral("serverInfo")).isObject())
            return invalid(QStringLiteral("Missing serverInfo"));
        info.implementation = result.value(QStringLiteral("serverInfo")).toObject();
    }
    info.version = version;
    info.capabilities = result.value(QStringLiteral("capabilities")).toObject();
    info.instructions = result.value(QStringLiteral("instructions")).toString();
    for (const auto &name : {QStringLiteral("tools"), QStringLiteral("resources")}) {
        if (info.capabilities.contains(name) && !info.capabilities.value(name).isObject())
            return invalid(QStringLiteral("Invalid capability declaration"));
    }
    return {};
}
Error tool(const QJsonValue &value, Version version, const Limits &limits, CompiledTool &compiled)
{
    if (!value.isObject()) return invalid(QStringLiteral("Invalid tool descriptor"));
    const auto object = value.toObject();
    if (!identifier(object.value(QStringLiteral("name")), limits.identifierBytes)
        || !object.value(QStringLiteral("inputSchema")).isObject()
        || object.value(QStringLiteral("inputSchema")).toObject().value(QStringLiteral("type"))
               != QJsonValue(QStringLiteral("object")))
        return invalid(QStringLiteral("Invalid tool name or inputSchema"));
    compiled = {};
    auto &model = compiled.tool;
    model.name = object.value(QStringLiteral("name")).toString();
    model.description = object.value(QStringLiteral("description")).toString();
    model.inputSchema = object.value(QStringLiteral("inputSchema")).toObject();
    model.outputSchema = object.value(QStringLiteral("outputSchema"));
    model.annotations = object.value(QStringLiteral("annotations")).toObject();
    model.raw = object;
    QSet<QByteArray> seen;
    QString error;
    QJsonValue normalized;
    error = normalizeToolSchema(model.inputSchema, limits, normalized);
    if (!error.isEmpty()) { model.disabledReason = QStringLiteral("Input schema: ") + error; return {}; }
    const auto schema = prepareSchema(normalized, {}, true, compiled.headers, seen, error);
    if (version == Version::V20251125) compiled.headers.clear();
    if (!error.isEmpty()) {
        model.disabledReason = error;
        return {};
    }
    try {
        SchemaRegistry registry;
        SchemaValidator validator;
        compiled.input = validator.compile(schema, registry);
        if (!model.outputSchema.isUndefined()) {
            if ((!model.outputSchema.isObject() && !model.outputSchema.isBool())
                || (version == Version::V20251125 && model.outputSchema.toObject().value(QStringLiteral("type"))
                    != QJsonValue(QStringLiteral("object")))) {
                model.disabledReason = QStringLiteral("Unsupported output schema");
                return {};
            }
            // Header annotations belong only to input properties.
            QJsonValue normalizedOutput;
            const auto error = normalizeToolSchema(model.outputSchema, limits, normalizedOutput);
            if (!error.isEmpty()) { model.disabledReason = QStringLiteral("Output schema: ") + error; return {}; }
            compiled.output = validator.compile(normalizedOutput, registry);
        }
        model.enabled = true;
    } catch (const A2uiError &) {
        model.disabledReason = QStringLiteral("Schema is outside the supported closed 2020-12 profile");
    }
    return {};
}
QByteArray headerValue(const QString &value)
{
    bool encode = value.trimmed() != value
        || (value.startsWith(QLatin1String("=?base64?")) && value.endsWith(QLatin1String("?=")));
    for (QChar c : value)
        encode = encode || c.unicode() < 0x20 || c.unicode() > 0x7e;
    const auto utf8 = value.toUtf8();
    return encode ? QByteArray("=?base64?") + utf8.toBase64() + "?=" : utf8;
}
Error arguments(const CompiledTool &tool, const QJsonObject &object, const Limits &limits,
                QMap<QByteArray, QByteArray> &headers)
{
    if (!tool.tool.enabled)
        return {Error::UnsupportedSchema, QStringLiteral("Tool schema is unsupported")};
    if (auto error = checkValue(object, limits, limits.argumentsBytes)) return error;
    try {
        if (!SchemaValidator().isValid(tool.input, object))
            return {Error::InvalidArguments, QStringLiteral("Tool arguments do not match inputSchema")};
    } catch (const A2uiError &) {
        return {Error::LimitExceeded, QStringLiteral("Tool argument validation limit exceeded")};
    }
    for (const auto &header : tool.headers) {
        QJsonValue value = object;
        for (const auto &key : header.path) value = value.toObject().value(key);
        if (value.isNull() || value.isUndefined()) continue;
        QString text;
        if (value.isString()) text = value.toString();
        else if (value.isBool()) text = value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        else if (integer(value) && std::abs(value.toDouble()) <= 9007199254740991.0)
            text = QString::number(value.toInteger());
        else return {Error::InvalidArguments, QStringLiteral("Header argument must be a safe primitive")};
        headers.insert(QByteArray("Mcp-Param-") + header.token, headerValue(text));
    }
    return {};
}
Error toolResult(const CompiledTool &tool, const QJsonObject &result, Version version, const Limits &limits)
{
    if (auto error = checkValue(result, limits, limits.toolResultBytes)) return error;
    if (auto error = resultType(result, version)) return error;
    if (!result.value(QStringLiteral("content")).isArray()
        || (result.contains(QStringLiteral("isError")) && !result.value(QStringLiteral("isError")).isBool()))
        return {Error::InvalidResult, QStringLiteral("Invalid tool content")};
    for (auto item : result.value(QStringLiteral("content")).toArray()) {
        auto object = item.toObject();
        if (!item.isObject() || !identifier(object.value(QStringLiteral("type")), 128)
            || (object.value(QStringLiteral("type")) == QJsonValue(QStringLiteral("text"))
                && !object.value(QStringLiteral("text")).isString()))
            return {Error::InvalidResult, QStringLiteral("Invalid tool content item")};
    }
    if (result.value(QStringLiteral("isError")).toBool())
        return {Error::ToolError, QStringLiteral("Tool reported failure")};
    const auto structured = result.value(QStringLiteral("structuredContent"));
    if (!structured.isUndefined()) {
        if (version == Version::V20251125 && !structured.isObject())
            return {Error::InvalidResult, QStringLiteral("Legacy structuredContent must be an object")};
        try {
            if (tool.output.program && !SchemaValidator().isValid(tool.output, structured))
                return {Error::InvalidResult, QStringLiteral("structuredContent does not match outputSchema")};
        } catch (const A2uiError &) {
            return {Error::InvalidResult, QStringLiteral("structuredContent validation limit exceeded")};
        }
    }
    return {};
}
Error resources(const QJsonObject &result, Version version, const Limits &limits, QList<ResourceContent> &out)
{
    if (auto error = checkValue(result, limits, limits.resourceBytes)) return error;
    if (auto error = cacheable(result, version)) return error;
    if (auto error = resultType(result, version)) return error;
    const auto contents = result.value(QStringLiteral("contents"));
    if (!contents.isArray()) return {Error::InvalidResult, QStringLiteral("Missing resource contents")};
    QList<ResourceContent> parsed;
    for (auto value : contents.toArray()) {
        const auto object = value.toObject();
        const bool text = object.contains(QStringLiteral("text"));
        if (!value.isObject() || !identifier(object.value(QStringLiteral("uri")), limits.identifierBytes)
            || text == object.contains(QStringLiteral("blob"))
            || !object.value(text ? QStringLiteral("text") : QStringLiteral("blob")).isString()
            || (object.contains(QStringLiteral("mimeType")) && !object.value(QStringLiteral("mimeType")).isString()))
            return {Error::InvalidResult, QStringLiteral("Invalid resource content")};
        parsed.append({object.value(QStringLiteral("uri")).toString(),
                       object.value(QStringLiteral("mimeType")).toString(),
                       object.value(QStringLiteral("text")).toString(),
                       object.value(QStringLiteral("blob")).toString(), object, text});
    }
    out = std::move(parsed);
    return {};
}
}
