// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "codec.h"
#include <core/processing/messageprocessor.h>
#include <QJsonDocument>
#include <QSet>
#include <QStringDecoder>
#include <cmath>
#include <limits>

namespace a2ui::a2a {
CodecError::CodecError(Error code) : std::runtime_error("Invalid A2A value"), m_code(code) {}
static void require(bool valid, Error code = Error::Malformed)
{
    if (!valid) throw CodecError(code);
}
static void validateLimits(const Limits &limits)
{
    for (auto bound : {limits.cardBytes, limits.jsonBytes, limits.lineBytes, limits.eventBytes,
         limits.exchangeBytes, limits.outgoingBytes, limits.pendingBytes, limits.queuedEntries,
         limits.listItems, limits.identityEntries, limits.identityBytes, limits.idBytes})
        require(bound > 0, Error::Limit);
    require(limits.depth > 0 && limits.depth <= 50, Error::Limit);
}
PendingQueue::PendingQueue(Limits limits) : m_limits(limits) { validateLimits(limits); }
bool PendingQueue::append(QByteArray value)
{
    const auto available = m_limits.pendingBytes - m_bytes;
    if (entries() >= m_limits.queuedEntries || available < 64 || value.size() > available - 64) return false;
    const auto charge = value.size() + 64;
    m_values.push_back(std::move(value)); m_bytes += charge;
    return true;
}
QByteArray PendingQueue::take()
{
    require(!m_values.empty());
    auto value = std::move(m_values.front()); m_values.pop_front(); m_bytes -= value.size() + 64;
    return value;
}
void PendingQueue::clear() { m_values.clear(); m_bytes = 0; }
static void utf8(QByteArrayView bytes)
{
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString text = decoder(bytes);
    Q_UNUSED(text);
    require(!decoder.hasError());
}
static QString id(QJsonValue value, const Limits &limits, bool optional = false)
{
    if (optional && value.isUndefined()) return {};
    require(value.isString() && !value.toString().isEmpty());
    const auto text = value.toString();
    require(text.toUtf8().size() <= limits.idBytes, Error::Limit);
    return text;
}
static qsizetype valueBytes(QJsonValue value, qsizetype maximum, const Limits &limits)
{
    try {
        return rpcJsonBytes(value, maximum, limits.depth);
    }
    catch (const RpcLimitError &) { throw CodecError(Error::Limit); }
    catch (const A2uiError &) { throw CodecError(Error::Malformed); }
}
// Check depth, node count and duplicate keys before Qt constructs the tree.
class JsonScan {
public:
    JsonScan(QByteArrayView bytes, const Limits &limits) : m_bytes(bytes), m_limits(limits) {}
    void run() { value(0); space(); require(m_pos == m_bytes.size()); }
private:
    QByteArrayView m_bytes;
    const Limits &m_limits;
    qsizetype m_pos = 0, m_nodes = 0;
    void space() {
        while (m_pos < m_bytes.size() && (m_bytes[m_pos] == ' ' || m_bytes[m_pos] == '\t'
            || m_bytes[m_pos] == '\r' || m_bytes[m_pos] == '\n')) ++m_pos;
    }
    char peek() { space(); return m_pos < m_bytes.size() ? m_bytes[m_pos] : '\0'; }
    QByteArrayView string() {
        require(peek() == '"'); const auto begin = m_pos++;
        while (m_pos < m_bytes.size()) {
            const auto c = m_bytes[m_pos++];
            if (c == '"') return m_bytes.sliced(begin, m_pos - begin);
            if (c == '\\') { require(m_pos < m_bytes.size()); ++m_pos; }
            else require(static_cast<unsigned char>(c) >= 0x20);
        }
        throw CodecError(Error::Malformed);
    }
    void value(int depth) {
        require(depth <= m_limits.depth && ++m_nodes <= 200000, Error::Limit);
        const auto token = peek(); require(token != '\0');
        if (token == '"') { string(); return; }
        if (token != '{' && token != '[') {
            const auto begin = m_pos;
            while (m_pos < m_bytes.size() && m_bytes[m_pos] != ',' && m_bytes[m_pos] != ']'
                && m_bytes[m_pos] != '}' && m_bytes[m_pos] != ' ' && m_bytes[m_pos] != '\r'
                && m_bytes[m_pos] != '\n' && m_bytes[m_pos] != '\t') ++m_pos;
            require(begin != m_pos); return;
        }
        ++m_pos; QSet<QString> keys;
        const auto close = token == '{' ? '}' : ']';
        if (peek() == close) { ++m_pos; return; }
        for (;;) {
            if (token == '{') {
                const auto key = string();
                QByteArray encoded("["); encoded.append(key.data(), key.size()); encoded.append(']');
                QJsonParseError error;
                const auto parsed = QJsonDocument::fromJson(encoded, &error).array();
                require(error.error == QJsonParseError::NoError && parsed.size() == 1);
                const auto name = parsed[0].toString();
                require(!keys.contains(name)); keys.insert(name);
                require(peek() == ':'); ++m_pos;
            }
            value(depth + 1);
            const auto next = peek(); require(next == close || next == ','); ++m_pos;
            if (next == close) return;
        }
    }
};
static QJsonObject parse(QByteArrayView bytes, qsizetype maximum, const Limits &limits)
{
    validateLimits(limits);
    require(bytes.size() <= maximum, Error::Limit);
    utf8(bytes); JsonScan(bytes, limits).run();
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(QByteArray(bytes.data(), bytes.size()), &error);
    require(error.error == QJsonParseError::NoError && document.isObject());
    valueBytes(document.object(), maximum, limits);
    return document.object();
}
SseDecoder::SseDecoder(Limits limits) : m_limits(limits) { validateLimits(limits); }
qsizetype SseDecoder::retainedBytes() const
{
    return m_line.size() + m_data.size() + m_event.toUtf8().size() + m_id.toUtf8().size();
}
void SseDecoder::line(const std::function<void(SseEvent)> &consume)
{
    if (m_first) {
        m_first = false;
        if (m_line.startsWith(QByteArray::fromHex("efbbbf"))) m_line.remove(0, 3);
    }
    utf8(m_line);
    if (m_line.isEmpty()) {
        const bool dispatch = m_hasData && (m_event.isEmpty() || m_event == QLatin1String("message"));
        SseEvent event;
        if (dispatch) {
            event = {std::move(m_data), m_id, m_retry};
            event.data.chop(1);
        }
        m_data.clear(); m_event.clear(); m_hasData = false; m_eventBytes = 0;
        if (dispatch) consume(std::move(event));
        return;
    }
    if (m_line[0] == ':') { m_line.clear(); return; }
    const auto colon = m_line.indexOf(':');
    const auto field = colon < 0 ? m_line : m_line.first(colon);
    auto value = colon < 0 ? QByteArray{} : m_line.sliced(colon + 1);
    if (value.startsWith(' ')) value.remove(0, 1);
    if (field == "data") {
        require(value.size() + 1 <= m_limits.eventBytes - m_data.size(), Error::Limit);
        m_data.append(value); m_data.append('\n'); m_hasData = true;
    } else if (field == "event") m_event = QString::fromUtf8(value);
    else if (field == "id" && !value.contains('\0')) {
        require(value.size() <= m_limits.idBytes, Error::Limit);
        m_id = QString::fromUtf8(value);
    } else if (field == "retry" && !value.isEmpty()) {
        bool decimal = true;
        for (auto c : value) decimal = decimal && c >= '0' && c <= '9';
        bool valid = false; const auto retry = value.toULongLong(&valid);
        if (decimal && valid) m_retry = retry;
    }
    m_line.clear();
}
void SseDecoder::feed(QByteArrayView bytes, const std::function<void(SseEvent)> &consume)
{
    require(!m_finished && !m_failed);
    try {
        require(bytes.size() <= m_limits.exchangeBytes - m_received, Error::Limit);
        m_received += bytes.size();
        for (auto c : bytes) {
            if (m_skipLf) {
                m_skipLf = false;
                if (c == '\n') continue;
            }
            require(m_eventBytes < m_limits.eventBytes, Error::Limit); ++m_eventBytes;
            if (c == '\r' || c == '\n') {
                m_skipLf = c == '\r'; line(consume);
            } else {
                require(m_line.size() < m_limits.lineBytes, Error::Limit);
                m_line.append(c);
            }
        }
    } catch (...) {
        m_failed = true; m_line.clear(); m_data.clear(); m_event.clear(); m_id.clear();
        throw;
    }
}
void SseDecoder::finish()
{
    require(!m_failed);
    if (m_finished) return;
    m_finished = true;
    const auto pending = std::exchange(m_line, {});
    m_data.clear(); m_event.clear(); m_id.clear();
    utf8(pending);
}
RpcReply decodeReply(QByteArrayView bytes, QStringView expectedId, bool streamed, Limits limits, WireVersion wire, ReplyShape shape)
{
    const auto object = parse(bytes, streamed ? limits.eventBytes : limits.jsonBytes, limits);
    require(object.value(QStringLiteral("jsonrpc")) == QLatin1String("2.0"));
    const auto replyId = object.value(QStringLiteral("id"));
    const bool uncorrelatedError = !streamed && replyId.isNull() && object.contains(QStringLiteral("error"));
    require(uncorrelatedError || id(replyId, limits) == expectedId);
    require(!object.contains(QStringLiteral("method")) && !object.contains(QStringLiteral("params")));
    const bool result = object.contains(QStringLiteral("result"));
    require(result != object.contains(QStringLiteral("error")));
    RpcReply reply;
    if (result) {
        require(object.value(QStringLiteral("result")).isObject());
        reply.result = object.value(QStringLiteral("result")).toObject();
        if (wire == WireVersion::V03) {
            const auto kind = reply.result.value(QStringLiteral("kind")).toString();
            require(kind == QLatin1String("message") || kind == QLatin1String("task")
                || (shape == ReplyShape::Stream && (kind == QLatin1String("status-update") || kind == QLatin1String("artifact-update"))));
        } else if (shape != ReplyShape::Task) {
            int choices = 0;
            for (const auto *key : {"task", "message", "statusUpdate", "artifactUpdate"}) {
                if (!reply.result.contains(QLatin1String(key))) continue;
                ++choices; require(reply.result.value(QLatin1String(key)).isObject());
                if (shape == ReplyShape::Send) require(QLatin1String(key) == QLatin1String("task") || QLatin1String(key) == QLatin1String("message"));
            }
            require(choices == 1 && reply.result.size() == 1);
        } else {
            require(reply.result.value(QStringLiteral("id")).isString()
                && reply.result.value(QStringLiteral("status")).isObject()
                && !reply.result.contains(QStringLiteral("kind")));
        }
    } else {
        require(object.value(QStringLiteral("error")).isObject());
        const auto error = object.value(QStringLiteral("error")).toObject();
        const auto code = error.value(QStringLiteral("code")); const auto number = code.toDouble();
        require(code.isDouble() && std::isfinite(number) && number == std::trunc(number)
            && number >= std::numeric_limits<qint32>::min() && number <= std::numeric_limits<qint32>::max());
        require(error.value(QStringLiteral("message")).isString());
        reply.errorCode = qint32(number); reply.errorMessage = error.value(QStringLiteral("message")).toString();
        reply.errorData = error.value(QStringLiteral("data"));
    }
    return reply;
}
std::optional<qint32> decodeCardError(QByteArrayView bytes, Limits limits)
{
    const auto value = parse(bytes, limits.cardBytes, limits);
    if (!value.contains(QStringLiteral("error"))) return {};
    return decodeReply(bytes, {}, false, limits).errorCode;
}
QString extensionUri() { return QStringLiteral("https://a2ui.org/a2a-extension/a2ui/v1.0"); }
bool isA2uiPart(const QJsonObject &part, WireVersion wire)
{
    const auto metadata = part.value(QStringLiteral("metadata"));
    require(metadata.isUndefined() || metadata.isObject());
    const auto oldMime = metadata.toObject().value(QStringLiteral("mimeType"));
    require(oldMime.isUndefined() || oldMime.isString());
    const auto mime = part.value(QStringLiteral("mediaType"));
    if (wire == WireVersion::V10) {
        require(mime.isUndefined() || mime.isString());
        require(mime.isUndefined() || oldMime.isUndefined() || mime == oldMime);
    }
    return (wire == WireVersion::V10 ? part.contains(QStringLiteral("data")) : part.value(QStringLiteral("kind")) == QLatin1String("data"))
        && (oldMime == QLatin1String("application/a2ui+json")
            || (wire == WireVersion::V10 && mime == QLatin1String("application/a2ui+json")));
}
static QStringList strings(QJsonValue value, const Limits &limits)
{
    require(value.isArray()); require(value.toArray().size() <= limits.listItems, Error::Limit);
    QStringList result;
    for (const auto &item : value.toArray()) { require(item.isString()); result.append(item.toString()); }
    return result;
}
static QUrl endpoint(QJsonValue value)
{
    require(value.isString());
    const auto text = value.toString();
    for (auto c : text) require(c.unicode() > 0x20 && c.unicode() != 0x7f);
    const QUrl url(text, QUrl::StrictMode);
    require(url.isValid() && !url.isRelative() && !url.host().isEmpty()
        && (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http"))
        && url.userInfo().isEmpty() && !url.hasQuery() && !url.hasFragment());
    return url;
}
static std::optional<WireVersion> wireVersion(QStringView version)
{
    if (version == u"0.3" || version == u"0.3.0") return WireVersion::V03;
    if (version == u"1.0" || version == u"1.0.1") return WireVersion::V10;
    return {};
}
AgentCard decodeCard(QByteArrayView bytes, Limits limits,
    const std::function<bool(const QUrl &)> &acceptEndpoint)
{
    const auto card = parse(bytes, limits.cardBytes, limits);
    // Card schema and selected service dialect are independent (including hybrid cards).
    const auto topVersion = card.value(QStringLiteral("protocolVersion"));
    if (!topVersion.isUndefined()) require(topVersion.isString());
    const bool legacy = wireVersion(topVersion.toString()) == WireVersion::V03;
    AgentCard result;
    bool versionSupported = false, selected = false;
    const auto consider = [&](QJsonObject interface, bool modern, QString fallback = {}) {
        const auto binding = interface.value(modern ? QStringLiteral("protocolBinding") : QStringLiteral("transport"));
        require(binding.isString() && !binding.toString().isEmpty());
        auto version = interface.value(QStringLiteral("protocolVersion"));
        if (!modern && version.isUndefined()) version = fallback;
        require(version.isString() && !version.toString().isEmpty());
        const auto url = interface.value(QStringLiteral("url"));
        require(url.isString() && !url.toString().isEmpty());
        const auto tenant = interface.value(QStringLiteral("tenant"));
        if (!tenant.isUndefined()) { require(tenant.isString()); require(tenant.toString().toUtf8().size() <= limits.idBytes, Error::Limit); }
        const auto wire = wireVersion(version.toString());
        versionSupported = versionSupported || wire.has_value();
        if (!wire || binding != QLatin1String("JSONRPC")) return;
        const auto candidate = endpoint(url);
        if (selected || (acceptEndpoint && !acceptEndpoint(candidate))) return;
        result.endpoint = candidate; result.wireVersion = *wire;
        if (*wire == WireVersion::V10) result.tenant = tenant.toString();
        selected = true;
    };
    if (card.contains(QStringLiteral("supportedInterfaces"))) {
        const auto interfaces = card.value(QStringLiteral("supportedInterfaces"));
        require(interfaces.isArray() && !interfaces.toArray().isEmpty());
        require(interfaces.toArray().size() <= limits.listItems, Error::Limit);
        for (const auto &entry : interfaces.toArray()) {
            require(entry.isObject()); consider(entry.toObject(), true);
        }
    } else {
        require(legacy, Error::UnsupportedVersion);
        if (card.contains(QStringLiteral("preferredTransport"))) require(card.value(QStringLiteral("preferredTransport")).isString());
        consider({{QStringLiteral("transport"), card.value(QStringLiteral("preferredTransport")).toString(QStringLiteral("JSONRPC"))},
            {QStringLiteral("url"), card.value(QStringLiteral("url"))}}, false, topVersion.toString());
        if (card.contains(QStringLiteral("additionalInterfaces"))) {
            const auto interfaces = card.value(QStringLiteral("additionalInterfaces")); require(interfaces.isArray());
            require(interfaces.toArray().size() <= limits.listItems, Error::Limit);
            for (const auto &entry : interfaces.toArray()) {
                require(entry.isObject()); consider(entry.toObject(), false, topVersion.toString());
            }
        }
    }
    require(versionSupported, Error::UnsupportedVersion);
    require(selected, Error::UnsupportedBinding);
    const auto capabilities = card.value(QStringLiteral("capabilities")); require(capabilities.isObject());
    const auto caps = capabilities.toObject();
    const auto streaming = caps.value(QStringLiteral("streaming"));
    require(streaming.isUndefined() || streaming.isBool());
    result.streaming = streaming.toBool();
    if (caps.contains(QStringLiteral("extensions"))) {
        const auto extensions = caps.value(QStringLiteral("extensions")); require(extensions.isArray());
        require(extensions.toArray().size() <= limits.listItems, Error::Limit);
        QSet<QString> seen;
        for (const auto &entry : extensions.toArray()) {
            require(entry.isObject()); const auto extension = entry.toObject();
            const auto uri = extension.value(QStringLiteral("uri")); require(uri.isString() && !uri.toString().isEmpty());
            require(!seen.contains(uri.toString())); seen.insert(uri.toString());
            if (extension.contains(QStringLiteral("required"))) require(extension.value(QStringLiteral("required")).isBool());
            if (uri != extensionUri()) {
                require(!extension.value(QStringLiteral("required")).toBool(), Error::UnsupportedExtension); continue;
            }
            result.a2ui = true;
            if (extension.value(QStringLiteral("required")).toBool()) result.requiredExtensions.append(uri.toString());
            const auto params = extension.value(QStringLiteral("params"));
            if (params.isUndefined() || params.isNull()) continue;
            require(params.isObject()); const auto inner = params.toObject();
            require(!inner.contains(QStringLiteral("1.0")));
            if (inner.contains(QStringLiteral("acceptsInlineCatalogs"))) {
                require(inner.value(QStringLiteral("acceptsInlineCatalogs")).isBool());
                result.acceptsInlineCatalogs = inner.value(QStringLiteral("acceptsInlineCatalogs")).toBool();
            }
            if (inner.contains(QStringLiteral("supportedCatalogIds"))) result.supportedCatalogIds = strings(inner.value(QStringLiteral("supportedCatalogIds")), limits);
        }
    }
    // Hybrid cards can carry both schemas. Compare their complete requirements
    // and scheme declarations before choosing a policy; never guess between them.
    const bool oldDeclared = card.contains(QStringLiteral("security"));
    const bool newDeclared = card.contains(QStringLiteral("securityRequirements"));
    const bool dual = oldDeclared && newDeclared;
    struct SecurityPolicy {
        bool anonymous = true, bearer = false;
        QSet<QByteArray> alternatives;
        QJsonObject schemes;
    };
    const auto securityPolicy = [&](bool old) {
        SecurityPolicy policy;
        const auto schemesValue = card.value(QStringLiteral("securitySchemes"));
        require(schemesValue.isUndefined() || schemesValue.isObject());
        const auto schemes = schemesValue.toObject();
        require(schemes.size() <= limits.listItems, Error::Limit);
        QSet<QString> bearerSchemes;
        const QMap<QString, QString> choices{
            {QStringLiteral("httpAuthSecurityScheme"), QStringLiteral("http")},
            {QStringLiteral("apiKeySecurityScheme"), QStringLiteral("apiKey")},
            {QStringLiteral("oauth2SecurityScheme"), QStringLiteral("oauth2")},
            {QStringLiteral("openIdConnectSecurityScheme"), QStringLiteral("openIdConnect")},
            {QStringLiteral("mtlsSecurityScheme"), QStringLiteral("mutualTLS")}};
        for (auto it = schemes.begin(); it != schemes.end(); ++it) {
            require(!it.key().isEmpty() && it.value().isObject());
            const auto scheme = it.value().toObject();
            QJsonObject details;
            QString type;
            if (old) {
                require(scheme.value(QStringLiteral("type")).isString());
                type = scheme.value(QStringLiteral("type")).toString();
                require(choices.values().contains(type));
                details = scheme; details.remove(QStringLiteral("type"));
                for (auto choice = choices.begin(); choice != choices.end(); ++choice) {
                    if (details.contains(choice.key())) require(dual);
                    details.remove(choice.key());
                }
            } else {
                int count = 0;
                for (auto choice = choices.begin(); choice != choices.end(); ++choice) {
                    if (!scheme.contains(choice.key())) continue;
                    ++count; require(scheme.value(choice.key()).isObject());
                    details = scheme.value(choice.key()).toObject(); type = choice.value();
                }
                require(count == 1 && (dual || !scheme.contains(QStringLiteral("type"))));
                if (type == QLatin1String("apiKey") && details.contains(QStringLiteral("location")))
                    details.insert(QStringLiteral("in"), details.take(QStringLiteral("location")));
            }
            // Descriptions and empty protobuf defaults don't change credentials.
            details.remove(QStringLiteral("description"));
            for (auto field = details.begin(); field != details.end();) {
                if (field.value() == QJsonValue(QString())) field = details.erase(field);
                else ++field;
            }
            if (type == QLatin1String("http")) {
                require(details.value(QStringLiteral("scheme")).isString());
                const auto protocol = details.value(QStringLiteral("scheme")).toString().toLower();
                details.insert(QStringLiteral("scheme"), protocol);
                if (protocol == QLatin1String("bearer")) bearerSchemes.insert(it.key());
            }
            policy.schemes.insert(it.key(), QJsonObject{{QStringLiteral("type"), type}, {QStringLiteral("details"), details}});
        }
        const auto security = card.value(old ? QStringLiteral("security") : QStringLiteral("securityRequirements"));
        if (security.isUndefined()) return policy;
        require(security.isArray());
        require(security.toArray().size() <= limits.listItems, Error::Limit);
        policy.anonymous = security.toArray().isEmpty();
        for (const auto &alternative : security.toArray()) {
            require(alternative.isObject());
            auto requirements = alternative.toObject();
            if (!old) {
                const auto value = requirements.value(QStringLiteral("schemes"));
                require(value.isUndefined() || value.isObject());
                require(requirements.isEmpty() || (requirements.size() == 1 && requirements.contains(QStringLiteral("schemes"))));
                requirements = value.toObject();
            }
            require(requirements.size() <= limits.listItems, Error::Limit);
            if (requirements.isEmpty()) policy.anonymous = true;
            bool supported = !requirements.isEmpty();
            QJsonObject normalized;
            for (auto it = requirements.begin(); it != requirements.end(); ++it) {
                require(schemes.contains(it.key()));
                QJsonValue scopes = it.value();
                if (!old) {
                    require(scopes.isObject());
                    const auto wrapper = scopes.toObject();
                    require(wrapper.isEmpty() || (wrapper.size() == 1 && wrapper.contains(QStringLiteral("list"))));
                    scopes = wrapper.value(QStringLiteral("list"));
                    if (scopes.isUndefined()) scopes = QJsonArray{};
                }
                auto names = strings(scopes, limits); names.sort(); names.removeDuplicates();
                normalized.insert(it.key(), QJsonArray::fromStringList(names));
                supported = supported && bearerSchemes.contains(it.key()) && names.isEmpty();
            }
            policy.alternatives.insert(QJsonDocument(normalized).toJson(QJsonDocument::Compact));
            policy.bearer = policy.bearer || supported;
        }
        // [] and [{}] both declare anonymous access.
        if (policy.anonymous) policy.alternatives.insert(QByteArray("{}"));
        return policy;
    };
    const auto policy = securityPolicy(oldDeclared || (!newDeclared && legacy));
    if (dual) {
        const auto modernPolicy = securityPolicy(false);
        require(policy.alternatives == modernPolicy.alternatives && policy.schemes == modernPolicy.schemes);
    }
    require(policy.anonymous || policy.bearer, Error::UnsupportedBinding);
    result.requiresBearer = !policy.anonymous;
    return result;
}
bool activate(const AgentCard &card, const QStringList &requested)
{
    return card.a2ui && requested.contains(extensionUri());
}
Offer makeOffer(const AgentCard &card, QJsonObject capabilities, const QStringList &approved,
    bool offerUi, bool allowUnadvertised, Limits limits)
{
    validateLimits(limits);
    Offer result; result.advertised = card.a2ui;
    result.ui = offerUi && (card.a2ui || allowUnadvertised); result.conversationUi = result.ui;
    if (!result.ui) return result;
    require(capabilities.value(QStringLiteral("1.0")).isObject());
    auto inner = capabilities.value(QStringLiteral("1.0")).toObject();
    strings(inner.value(QStringLiteral("supportedCatalogIds")), limits);
    const auto inlineValue = inner.value(QStringLiteral("inlineCatalogs"));
    if (!inlineValue.isUndefined()) {
        require(inlineValue.isArray());
        require(inlineValue.toArray().size() <= limits.listItems, Error::Limit);
    }
    inner.remove(QStringLiteral("inlineCatalogs"));
    if (card.a2ui && card.acceptsInlineCatalogs && inlineValue.isArray()) {
        QJsonArray filtered;
        for (const auto &catalog : inlineValue.toArray()) {
            require(catalog.isObject()); const auto name = catalog.toObject().value(QStringLiteral("catalogId"));
            require(name.isString());
            if (approved.contains(name.toString()) && !card.supportedCatalogIds.contains(name.toString())) filtered.append(catalog);
        }
        inner.insert(QStringLiteral("inlineCatalogs"), filtered);
    }
    result.capabilities.insert(QStringLiteral("1.0"), inner);
    valueBytes(result.capabilities, limits.outgoingBytes, limits);
    return result;
}
QJsonObject textPart(QString text, WireVersion wire)
{
    QJsonObject result{{QStringLiteral("text"), std::move(text)}};
    if (wire == WireVersion::V03) result.insert(QStringLiteral("kind"), QStringLiteral("text"));
    return result;
}
QJsonObject dataPart(QJsonObject data, WireVersion wire)
{
    QJsonObject result{{QStringLiteral("data"), std::move(data)},
        {QStringLiteral("metadata"), QJsonObject{{QStringLiteral("mimeType"), QStringLiteral("application/a2ui+json")}}}};
    if (wire == WireVersion::V03) result.insert(QStringLiteral("kind"), QStringLiteral("data"));
    else result.insert(QStringLiteral("mediaType"), QStringLiteral("application/a2ui+json"));
    return result;
}
static QString nativePartKind(const QJsonObject &part);
QByteArray makeRequest(QString rpcId, QString messageId, QString contextId, QJsonArray parts,
    const Offer &offer, std::optional<QJsonObject> dataModel, QString taskId, Limits limits, WireVersion wire, QString tenant, bool streaming)
{
    validateLimits(limits);
    id(rpcId, limits); id(messageId, limits); id(contextId, limits);
    if (!taskId.isEmpty()) id(taskId, limits);
    require(parts.size() <= limits.listItems, Error::Limit);
    for (const auto &value : parts) {
        require(value.isObject()); const auto part = value.toObject();
        if (wire == WireVersion::V10 && !part.contains(QStringLiteral("kind"))) nativePartKind(part);
        if (part.value(QStringLiteral("kind")) == QLatin1String("text")
            || (wire == WireVersion::V10 && part.contains(QStringLiteral("text"))))
            require(part.value(QStringLiteral("text")).isString() && !part.contains(QStringLiteral("data")) && !part.contains(QStringLiteral("file")));
        else {
            require(offer.conversationUi && isA2uiPart(part, part.contains(QStringLiteral("kind")) ? WireVersion::V03 : wire) && part.value(QStringLiteral("data")).isObject());
            try { validateOutbound(part.value(QStringLiteral("data")).toObject()); }
            catch (const A2uiError &) { throw CodecError(Error::Malformed); }
        }
    }
    if (wire == WireVersion::V10) {
        QJsonArray converted;
        for (const auto &value : parts) {
            auto part = value.toObject(); part.remove(QStringLiteral("kind"));
            if (part.contains(QStringLiteral("data"))) part.insert(QStringLiteral("mediaType"), QStringLiteral("application/a2ui+json"));
            converted.append(part);
        }
        parts = std::move(converted);
    }
    QJsonObject metadata;
    if (offer.ui) metadata.insert(QStringLiteral("a2uiRendererCapabilities"), offer.capabilities);
    if (offer.conversationUi && dataModel) {
        require(dataModel->size() == 2 && dataModel->value(QStringLiteral("version")) == QLatin1String("1.0")
            && dataModel->value(QStringLiteral("surfaces")).isObject());
        const auto surfaces = dataModel->value(QStringLiteral("surfaces")).toObject();
        for (auto it = surfaces.begin(); it != surfaces.end(); ++it) require(it.value().isObject());
        if (!dataModel->value(QStringLiteral("surfaces")).toObject().isEmpty()) metadata.insert(QStringLiteral("a2uiRendererDataModel"), *dataModel);
    }
    QJsonObject message{{QStringLiteral("kind"), QStringLiteral("message")}, {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("messageId"), messageId}, {QStringLiteral("contextId"), contextId}, {QStringLiteral("parts"), parts}};
    if (wire == WireVersion::V10) {
        message.remove(QStringLiteral("kind")); message.insert(QStringLiteral("role"), QStringLiteral("ROLE_USER"));
    }
    if (!metadata.isEmpty()) message.insert(QStringLiteral("metadata"), metadata);
    if (!taskId.isEmpty()) message.insert(QStringLiteral("taskId"), taskId);
    QJsonObject request{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), rpcId},
        {QStringLiteral("method"), streaming ? QStringLiteral("message/stream") : QStringLiteral("message/send")},
        {QStringLiteral("params"), QJsonObject{{QStringLiteral("message"), message}}}};
    if (wire == WireVersion::V10) {
        request.insert(QStringLiteral("method"), streaming ? QStringLiteral("SendStreamingMessage") : QStringLiteral("SendMessage"));
        if (!tenant.isEmpty()) {
            require(tenant.toUtf8().size() <= limits.idBytes, Error::Limit);
            auto params = request.value(QStringLiteral("params")).toObject(); params.insert(QStringLiteral("tenant"), tenant);
            request.insert(QStringLiteral("params"), params);
        }
    }
    if (!streaming) {
        auto params = request.value(QStringLiteral("params")).toObject();
        params.insert(QStringLiteral("configuration"), QJsonObject{{wire == WireVersion::V10
            ? QStringLiteral("returnImmediately") : QStringLiteral("blocking"),wire == WireVersion::V10}});
        request.insert(QStringLiteral("params"),params);
    }
    valueBytes(request, limits.outgoingBytes, limits);
    return QJsonDocument(request).toJson(QJsonDocument::Compact);
}
IdentityLedger::IdentityLedger(Limits limits) : m_limits(limits) { validateLimits(limits); }
qsizetype IdentityLedger::rememberMessage(QString context, QString task, QString messageId, QJsonArray parts)
{
    return rememberParts(QStringLiteral("message"),std::move(context),std::move(task),std::move(messageId),std::move(parts));
}
qsizetype IdentityLedger::rememberArtifact(QString context, QString task, QString artifactId, QJsonArray parts)
{
    return rememberParts(QStringLiteral("artifact"),std::move(context),std::move(task),std::move(artifactId),std::move(parts));
}
qsizetype IdentityLedger::rememberParts(QString kind, QString context, QString task, QString messageId, QJsonArray parts)
{
    id(context, m_limits); id(messageId, m_limits); if (!task.isEmpty()) id(task, m_limits);
    require(parts.size() <= m_limits.listItems, Error::Limit);
    const auto key = QString::fromUtf8(QJsonDocument(QJsonArray{kind, context, task, messageId}).toJson(QJsonDocument::Compact));
    const auto found = m_messages.constFind(key);
    qsizetype prefix = 0, previousBytes = 0;
    if (found != m_messages.cend()) {
        const auto previous = QJsonDocument::fromJson(*found).array();
        prefix = previous.size(); require(parts.size() >= prefix, Error::IdentityConflict);
        for (qsizetype i = 0; i < prefix; ++i) require(previous[i] == parts[i], Error::IdentityConflict);
        previousBytes = found->size();
    } else require(entries() < m_limits.identityEntries, Error::Limit);
    const auto bytes = valueBytes(parts, m_limits.identityBytes, m_limits);
    const auto charge = bytes - previousBytes + (found == m_messages.cend() ? 128 + 2 * key.size() : 0);
    require(charge <= m_limits.identityBytes - m_bytes, Error::Limit);
    m_messages.insert(key, QJsonDocument(parts).toJson(QJsonDocument::Compact)); m_bytes += charge;
    return prefix;
}
bool IdentityLedger::rememberCall(QString callId, QJsonObject call)
{
    id(callId, m_limits);
    const auto bytes = valueBytes(call, m_limits.identityBytes, m_limits);
    const auto encoded = QJsonDocument(call).toJson(QJsonDocument::Compact);
    const auto found = m_calls.constFind(callId);
    if (found != m_calls.cend()) { require(found->payload == encoded, Error::IdentityConflict); return false; }
    require(entries() < m_limits.identityEntries, Error::Limit);
    const auto charge = bytes + 128 + 2 * callId.size();
    require(charge <= m_limits.identityBytes - m_bytes, Error::Limit);
    m_calls.insert(std::move(callId), {encoded, {}}); m_bytes += charge;
    return true;
}
void IdentityLedger::rememberResult(QString callId, QJsonObject result)
{
    const auto found = m_calls.find(callId); require(found != m_calls.end());
    const auto bytes = valueBytes(result, m_limits.identityBytes, m_limits);
    const auto encoded = QJsonDocument(result).toJson(QJsonDocument::Compact);
    if (found->result) { require(*found->result == encoded, Error::IdentityConflict); return; }
    require(bytes <= m_limits.identityBytes - m_bytes, Error::Limit);
    found->result = encoded; m_bytes += bytes;
}
std::optional<QJsonObject> IdentityLedger::callResult(QStringView callId) const
{
    const auto found = m_calls.constFind(callId.toString());
    if (found == m_calls.cend() || !found->result) return {};
    return QJsonDocument::fromJson(*found->result).object();
}
EventDecoder::EventDecoder(QString context, bool offeredUi, IdentityLedger &identities, Limits limits, WireVersion wire)
    : m_limits(limits), m_wire(wire), m_context(std::move(context)), m_ui(offeredUi), m_identities(identities)
{
    validateLimits(limits); id(m_context, limits);
}
void EventDecoder::bind(QString context, QString task)
{
    require(context == m_context);
    require(m_task.isEmpty() || task == m_task);
    if (!task.isEmpty()) m_task = std::move(task);
}
static QString nativePartKind(const QJsonObject &part)
{
    require(!part.contains(QStringLiteral("kind")) && !part.contains(QStringLiteral("file"))
        && !part.contains(QStringLiteral("content")));
    QString kind; int contents = 0;
    for (const auto *key : {"text", "data", "raw", "url"}) {
        if (!part.contains(QLatin1String(key))) continue;
        ++contents; kind = QString::fromUtf8(key);
        if (kind != QLatin1String("data")) require(part.value(QLatin1String(key)).isString());
    }
    require(contents == 1);
    for (const auto *key : {"mediaType", "filename"})
        if (part.contains(QLatin1String(key))) require(part.value(QLatin1String(key)).isString());
    isA2uiPart(part, WireVersion::V10); // includes conflicting MIME and metadata
    return kind;
}
static void optionalObject(const QJsonObject &object, const char *key)
{
    const auto value = object.value(QLatin1String(key));
    require(value.isUndefined() || value.isObject());
}
static void optionalList(const QJsonObject &object, const char *key, const Limits &limits)
{
    const auto value = object.value(QLatin1String(key));
    if (value.isUndefined()) return;
    require(value.isArray()); require(value.toArray().size() <= limits.listItems, Error::Limit);
}
QList<Item> EventDecoder::message(QJsonObject message, QString task, bool artifact)
{
    const bool modern = m_wire == WireVersion::V10;
    if (modern) require(!message.contains(QStringLiteral("kind")));
    else require(message.value(QStringLiteral("kind")) == QLatin1String("message"));
    const auto role = message.value(QStringLiteral("role"));
    require(modern ? (role == QLatin1String("ROLE_USER") || role == QLatin1String("ROLE_AGENT"))
                   : (role == QLatin1String("user") || role == QLatin1String("agent")));
    const auto messageId = id(message.value(QStringLiteral("messageId")), m_limits);
    const auto context = id(message.value(QStringLiteral("contextId")), m_limits, !modern);
    const auto explicitTask = id(message.value(QStringLiteral("taskId")), m_limits, true);
    require(context.isEmpty() || context == m_context);
    require(explicitTask.isEmpty() || task.isEmpty() || explicitTask == task);
    if (!explicitTask.isEmpty()) { bind(m_context, explicitTask); task = explicitTask; }
    require(message.value(QStringLiteral("parts")).isArray());
    const auto parts = message.value(QStringLiteral("parts")).toArray();
    require(parts.size() <= m_limits.listItems, Error::Limit);
    optionalObject(message, "metadata");
    for (const auto *key : {"extensions", "referenceTaskIds"}) {
        optionalList(message, key, m_limits);
        if (message.contains(QLatin1String(key))) strings(message.value(QLatin1String(key)), m_limits);
    }
    if (modern) for (const auto &part : parts) {
        require(part.isObject()); nativePartKind(part.toObject());
    }
    QList<Item> result;
    qsizetype retainedBytes = 0;
    const auto append = [&](Item item) {
        const auto available = m_limits.pendingBytes - retainedBytes;
        require(available >= 128, Error::Limit);
        const auto payload = item.kind == Item::Text ? item.text.toUtf8().size()
            : item.kind == Item::Envelope ? valueBytes(item.envelope, m_limits.eventBytes, m_limits) : 0;
        require(payload <= available - 128, Error::Limit);
        result.append(std::move(item)); retainedBytes += payload + 128;
    };
    // Echoes are structurally checked but never admitted as agent identities.
    if (role == (modern ? QLatin1String("ROLE_USER") : QLatin1String("user"))) return result;
    const auto prefix = artifact ? m_identities.rememberArtifact(m_context,task,messageId,parts)
        : m_identities.rememberMessage(m_context, task, messageId, parts);
    for (qsizetype i = prefix; i < parts.size(); ++i) {
        require(parts[i].isObject()); const auto part = parts[i].toObject();
        auto kind = part.value(QStringLiteral("kind"));
        if (modern) kind = nativePartKind(part);
        require(kind.isString());
        if (kind == QLatin1String("text")) {
            require(!part.contains(QStringLiteral("data")) && !part.contains(QStringLiteral("file")) && part.value(QStringLiteral("text")).isString());
            append({Item::Text, part.value(QStringLiteral("text")).toString(), {}});
        } else if (kind == QLatin1String("data")) {
            require(!part.contains(QStringLiteral("text")) && !part.contains(QStringLiteral("file")));
            require(part.contains(QStringLiteral("data")));
            if (!isA2uiPart(part, m_wire)) continue;
            if (!m_ui) { append({Item::UnrequestedUi, {}, {}}); continue; }
            const auto payload = part.value(QStringLiteral("data"));
            require(payload.isObject() || payload.isArray());
            const QJsonArray items = payload.isArray() ? payload.toArray() : QJsonArray{payload};
            require(items.size() <= m_limits.listItems, Error::Limit);
            for (const auto &item : items) {
                if (!item.isObject() || item.toObject().contains(QStringLiteral("messages"))) {
                    append({Item::InvalidItem, {}, {}}); continue;
                }
                const auto envelope = item.toObject();
                // Reject legacy and renderer-direction envelopes locally. Other
                // malformed objects still receive Core's ordinary validation.
                if ((envelope.contains(QStringLiteral("version")) && envelope.value(QStringLiteral("version")) != QLatin1String("1.0"))
                    || envelope.contains(QStringLiteral("action")) || envelope.contains(QStringLiteral("error"))
                    || envelope.contains(QStringLiteral("callAgentFunction")) || envelope.contains(QStringLiteral("rendererFunctionResponse"))) {
                    append({Item::InvalidItem, {}, {}}); continue;
                }
                for (const auto &operation : {QStringLiteral("callRendererFunction"), QStringLiteral("agentFunctionResponse")}) {
                    const auto body = envelope.value(operation).toObject();
                    const auto callId = body.value(QStringLiteral("functionCallId"));
                    if (callId.isString() && !callId.toString().isEmpty()) id(callId, m_limits);
                }
                const auto call = envelope.value(QStringLiteral("callRendererFunction")).toObject();
                const auto callId = call.value(QStringLiteral("functionCallId"));
                if (callId.isString() && !callId.toString().isEmpty()) {
                    if (!m_identities.rememberCall(callId.toString(), envelope)) continue;
                }
                append({Item::Envelope, {}, envelope});
            }
        }
    }
    return result;
}
static bool terminal(QStringView state)
{
    return state == u"completed" || state == u"failed" || state == u"canceled" || state == u"rejected";
}
Event EventDecoder::decode(QJsonObject value, bool controlTask, bool snapshot)
{
    valueBytes(value, m_limits.eventBytes, m_limits);
    const bool modern = m_wire == WireVersion::V10;
    QJsonValue kind = value.value(QStringLiteral("kind"));
    if (modern) {
        require(!m_messageOnly);
        if (controlTask) kind = QStringLiteral("task");
        else {
            int choices = 0;
            QJsonObject content;
            for (const auto *key : {"task", "message", "statusUpdate", "artifactUpdate"}) {
                if (!value.contains(QLatin1String(key))) continue;
                ++choices; require(value.value(QLatin1String(key)).isObject());
                content = value.value(QLatin1String(key)).toObject();
                kind = QLatin1String(key) == QLatin1String("statusUpdate") ? QStringLiteral("status-update")
                    : QLatin1String(key) == QLatin1String("artifactUpdate") ? QStringLiteral("artifact-update") : QString::fromUtf8(key);
            }
            require(choices == 1 && value.size() == 1);
            value = std::move(content);
        }
        require(!value.contains(QStringLiteral("kind")) && !value.contains(QStringLiteral("final")));
        if (!m_started) require(kind == QLatin1String("task") || kind == QLatin1String("message"));
        else require(kind != QLatin1String("task") && kind != QLatin1String("message"));
        m_started = true;
    }
    require(kind.isString());
    Event event; event.contextId = m_context;
    optionalObject(value, "metadata");
    if (m_finalSeen) return event;
    if (kind == QLatin1String("message")) {
        require(!value.contains(QStringLiteral("status")) && !value.contains(QStringLiteral("artifact"))
            && !value.contains(QStringLiteral("id")) && !value.contains(QStringLiteral("final")));
        event.kind = Event::Message; event.items = message(value, m_task);
        if (m_indeterminate) event.items.clear();
        // A direct agent message is a supported message-only response. A user
        // echo alone cannot prove completion.
        if (value.value(QStringLiteral("role")) == (modern ? QLatin1String("ROLE_AGENT") : QLatin1String("agent")) && m_task.isEmpty()) {
            m_complete = true;
            if (modern) m_messageOnly = true;
        }
        event.taskId = m_task; return event;
    }
    const bool task = kind == QLatin1String("task");
    require(task || kind == QLatin1String("status-update") || kind == QLatin1String("artifact-update"));
    bind(id(value.value(QStringLiteral("contextId")), m_limits), id(value.value(task ? QStringLiteral("id") : QStringLiteral("taskId")), m_limits));
    event.taskId = m_task;
    if (kind == QLatin1String("artifact-update")) {
        event.kind = Event::Artifact; require(value.value(QStringLiteral("artifact")).isObject());
        const auto artifact = value.value(QStringLiteral("artifact")).toObject();
        event.artifactId = id(artifact.value(QStringLiteral("artifactId")), m_limits);
        require(artifact.value(QStringLiteral("parts")).isArray());
        optionalList(artifact, "parts", m_limits); optionalObject(artifact, "metadata");
        if (modern) for (const auto &part : artifact.value(QStringLiteral("parts")).toArray()) {
            require(part.isObject()); nativePartKind(part.toObject());
        }
        require(!value.contains(QStringLiteral("status")));
        for (const auto &flag : {QStringLiteral("append"), QStringLiteral("lastChunk")})
            if (value.contains(flag)) require(value.value(flag).isBool());
        event.append = value.value(QStringLiteral("append")).toBool(); event.lastChunk = value.value(QStringLiteral("lastChunk")).toBool();
        return event;
    }
    event.kind = task ? Event::Task : Event::Status;
    require(!value.contains(QStringLiteral("artifact")));
    if (task) {
        optionalList(value, "history", m_limits); optionalList(value, "artifacts", m_limits);
    }
    require(value.value(QStringLiteral("status")).isObject()); const auto status = value.value(QStringLiteral("status")).toObject();
    auto state = status.value(QStringLiteral("state"));
    if (modern && state.isUndefined()) state = QStringLiteral("TASK_STATE_UNSPECIFIED");
    require(state.isString()); event.wireState = state.toString(); event.state = event.wireState;
    if (modern) {
        static const QMap<QString, QString> states{
            {QStringLiteral("TASK_STATE_UNSPECIFIED"), QStringLiteral("unknown")},
            {QStringLiteral("TASK_STATE_SUBMITTED"), QStringLiteral("submitted")},
            {QStringLiteral("TASK_STATE_WORKING"), QStringLiteral("working")},
            {QStringLiteral("TASK_STATE_INPUT_REQUIRED"), QStringLiteral("input-required")},
            {QStringLiteral("TASK_STATE_AUTH_REQUIRED"), QStringLiteral("auth-required")},
            {QStringLiteral("TASK_STATE_COMPLETED"), QStringLiteral("completed")},
            {QStringLiteral("TASK_STATE_FAILED"), QStringLiteral("failed")},
            {QStringLiteral("TASK_STATE_CANCELED"), QStringLiteral("canceled")},
            {QStringLiteral("TASK_STATE_REJECTED"), QStringLiteral("rejected")}};
        require(states.contains(event.wireState)); event.state = states.value(event.wireState);
    }
    require(terminal(event.state) || event.state == QLatin1String("submitted") || event.state == QLatin1String("working")
        || event.state == QLatin1String("input-required") || event.state == QLatin1String("auth-required") || event.state == QLatin1String("unknown"));
    if (status.contains(QStringLiteral("timestamp"))) {
        require(status.value(QStringLiteral("timestamp")).isString()); event.timestamp = status.value(QStringLiteral("timestamp")).toString();
    }
    if (value.contains(QStringLiteral("final"))) require(!task && value.value(QStringLiteral("final")).isBool());
    event.final = value.value(QStringLiteral("final")).toBool();
    m_indeterminate = event.state == QLatin1String("unknown");
    qsizetype retained = 0;
    const auto appendItems = [&](QList<Item> items) {
        for (auto &item : items) {
            const auto payload = item.kind == Item::Text ? item.text.toUtf8().size()
                : item.kind == Item::Envelope ? valueBytes(item.envelope,m_limits.eventBytes,m_limits) : 0;
            require(retained <= m_limits.pendingBytes-128 && payload <= m_limits.pendingBytes-retained-128,Error::Limit);
            retained += payload+128; event.items.append(std::move(item));
        }
    };
    if (snapshot && task) {
        for (const auto &entry : value.value(QStringLiteral("history")).toArray()) {
            require(entry.isObject()); appendItems(message(entry.toObject(),m_task));
        }
        for (const auto &entry : value.value(QStringLiteral("artifacts")).toArray()) {
            require(entry.isObject()); const auto artifact = entry.toObject();
            id(artifact.value(QStringLiteral("artifactId")),m_limits);
            optionalObject(artifact,"metadata");
            QJsonObject body{{QStringLiteral("messageId"),artifact.value(QStringLiteral("artifactId"))},
                {QStringLiteral("contextId"),m_context},{QStringLiteral("parts"),artifact.value(QStringLiteral("parts"))},
                {QStringLiteral("role"),modern ? QStringLiteral("ROLE_AGENT") : QStringLiteral("agent")}};
            if (!modern) body.insert(QStringLiteral("kind"),QStringLiteral("message"));
            appendItems(message(body,m_task,true));
        }
    }
    if (status.contains(QStringLiteral("message"))) {
        require(status.value(QStringLiteral("message")).isObject()); appendItems(message(status.value(QStringLiteral("message")).toObject(), m_task));
    }
    if (m_indeterminate) event.items.clear();
    event.finishesTurn = event.final || terminal(event.state) || (modern && event.state == QLatin1String("auth-required"));
    m_complete = event.finishesTurn || event.state == QLatin1String("input-required");
    m_finalSeen = event.finishesTurn;
    return event;
}
Event EventDecoder::decodeSnapshot(QJsonObject value, bool rawTask)
{
    const auto body = m_wire == WireVersion::V10 && !rawTask
        ? value.value(value.contains(QStringLiteral("task")) ? QStringLiteral("task") : QStringLiteral("message")).toObject() : value;
    if (body.contains(QStringLiteral("contextId"))) require(body.value(QStringLiteral("contextId")) == m_context,Error::IdentityConflict);
    if (!m_task.isEmpty() && body.contains(QStringLiteral("id"))) require(body.value(QStringLiteral("id")) == m_task,Error::IdentityConflict);
    EventDecoder decoder(m_context,m_ui,m_identities,m_limits,m_wire);
    decoder.m_task = m_task;
    auto event = decoder.decode(std::move(value),rawTask,true);
    require(rawTask ? event.kind == Event::Task : event.kind == Event::Message || event.kind == Event::Task);
    if (event.kind == Event::Message)
        require(body.value(QStringLiteral("role")) == (m_wire == WireVersion::V10 ? QLatin1String("ROLE_AGENT") : QLatin1String("agent")));
    m_task = decoder.m_task;
    event.finishesTurn = event.kind == Event::Message || terminal(event.state)
        || event.state == QLatin1String("input-required") || event.state == QLatin1String("auth-required");
    m_complete = event.finishesTurn;
    return event;
}
}
