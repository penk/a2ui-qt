// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "httptransport.h"
#include "codec.h"
#include "sse.h"
#include <QAuthenticator>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTimer>
#include <QUuid>
#include <cstring>
#include <utility>
#include <algorithm>
#include <climits>

namespace a2ui::mcp {
namespace {
QUrl origin(QUrl url)
{
    url.setPath({}); url.setQuery({}); url.setFragment({});
    url.setPort(url.port(url.scheme() == QLatin1String("https") ? 443 : 80));
    return url;
}
bool allowedUrl(const QUrl &url, bool loopback)
{
    if (!url.isValid() || url.isRelative() || url.host().isEmpty() || url.hasQuery()
        || url.hasFragment() || !url.userInfo().isEmpty() || url.authority().contains(QLatin1Char('@')))
        return false;
    for (QChar c : url.toString())
        if (c.unicode() <= 0x20 || c.unicode() == 0x7f) return false;
    return url.scheme() == QLatin1String("https")
        || (loopback && url.scheme() == QLatin1String("http")
            && (QHostAddress(url.host()).isLoopback() || url.host() == QLatin1String("localhost")));
}
bool legacyEndpoint(const QUrl &configured, QByteArrayView data, qsizetype limit, QUrl &endpoint)
{
    if (data.isEmpty() || data.size() > limit) return false;
    for (char c : data) if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7f) return false;
    const auto relative = QUrl::fromEncoded(data.toByteArray(),QUrl::StrictMode);
    if (!relative.isValid() || relative.hasFragment() || !relative.userInfo().isEmpty()
        || relative.authority().contains(QLatin1Char('@'))) return false;
    const auto resolved = configured.resolved(relative);
    auto plain = resolved; plain.setQuery({});
    if (!allowedUrl(plain,true) || origin(resolved) != origin(configured)
        || resolved.toEncoded().size() > limit || resolved.query(QUrl::FullyEncoded).toUtf8().size() > limit) return false;
    // The host-selected GET directory is the reviewed POST namespace. Decode
    // before comparing, refusing traversal and alternate path separators.
    const auto path = resolved.path(QUrl::FullyDecoded);
    const auto base = configured.path(QUrl::FullyDecoded);
    const auto prefix = base.left(base.lastIndexOf(QLatin1Char('/'))+1);
    if (!path.startsWith(prefix.isEmpty() ? QStringLiteral("/") : prefix) || path.contains(QLatin1Char('\\'))) return false;
    for (const auto &part : path.split(QLatin1Char('/')))
        if (part == QLatin1String(".") || part == QLatin1String("..")) return false;
    for (QChar c : path+resolved.query(QUrl::FullyDecoded))
        if (c.unicode() < 0x20 || c.unicode() == 0x7f) return false;
    endpoint = resolved;
    return true;
}
bool validToken(QByteArrayView token)
{
    if (token.size() > 8192 || token.startsWith('=')) return false;
    bool padding = false;
    for (char c : token) {
        if (c == '=') { padding = true; continue; }
        if (padding || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
            || (c >= '0' && c <= '9') || QByteArrayView("-._~+/").contains(c))) return false;
    }
    return true;
}
bool validHeader(QByteArrayView value)
{
    for (char c : value) if (c < 0x20 || c > 0x7e) return false;
    return value.isEmpty() || (value.front() != ' ' && value.back() != ' ');
}
bool parameterName(QByteArrayView name)
{
    if (!name.startsWith("Mcp-Param-") || name.size() <= 10 || name.size() > 138) return false;
    for (char c : name.sliced(10)) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
              || QByteArrayView("!#$%&'*+-.^_`|~").contains(c))) return false;
    }
    return true;
}
// A sequential, non-rewindable upload prevents Qt's authentication/socket
// machinery from replaying a dispatched POST. No retry loop exists here.
class Upload final : public QIODevice {
public:
    explicit Upload(QByteArray bytes, QObject *parent) : QIODevice(parent), m_bytes(std::move(bytes)) { open(ReadOnly); }
    bool isSequential() const override { return true; }
    bool reset() override { return false; }
    qint64 size() const override { return m_bytes.size(); }
    qint64 bytesAvailable() const override { return m_bytes.size() - m_pos + QIODevice::bytesAvailable(); }
    bool atEnd() const override { return m_pos == m_bytes.size(); }
protected:
    qint64 readData(char *data, qint64 maximum) override
    {
        const auto count = qMin(maximum, qint64(m_bytes.size() - m_pos));
        if (!count) return -1;
        std::memcpy(data,m_bytes.constData() + m_pos,size_t(count)); m_pos += count; return count;
    }
    qint64 writeData(const char *, qint64) override { return -1; }
private:
    QByteArray m_bytes;
    qsizetype m_pos = 0;
};
}
struct HttpTransport::Private : std::enable_shared_from_this<Private> {
    QPointer<HttpTransport> owner;
    HttpOptions options;
    QPointer<QNetworkAccessManager> network;
    QPointer<QTimer> timer;
    bool active = false;
    quint64 generation = 0;
    Version era = Version::Auto;
    bool legacyAllowed = false;
    QByteArray session, principal, lastToken;
    struct Exchange {
        QString key, id, method;
        Version version = Version::Auto;
        QPointer<QNetworkReply> reply;
        detail::SseDecoder decoder;
        QByteArray body;
        QElapsedTimer elapsed, idle;
        qsizetype bytes = 0;
        bool headers = false, sse = false;
        int status = 0;
        explicit Exchange(qsizetype limit) : decoder(limit) {}
        bool waitingControlHeaders() const
        {
            return !headers && method != QLatin1String("tools/call") && method != QLatin1String("resources/read");
        }
    };
    QMap<QString,std::shared_ptr<Exchange>> exchanges;
    std::shared_ptr<Exchange> stream;
    QUrl postEndpoint;
    bool legacySse() const { return options.mode == HttpOptions::LegacySse; }
    Private(HttpTransport *o, HttpOptions opts) : owner(o), options(std::move(opts)) {}
    bool alive(quint64 epoch) const { return owner && active && generation == epoch; }
    bool current(const std::shared_ptr<Exchange> &exchange, quint64 epoch) const
    { return alive(epoch) && (exchanges.value(exchange->key) == exchange || stream == exchange); }
    void arm()
    {
        if (!timer) return;
        qint64 remaining = INT_MAX;
        if (!active || (exchanges.isEmpty() && (!stream || (!postEndpoint.isEmpty() && !stream->idle.isValid())))) { timer->stop(); return; }
        if (stream && postEndpoint.isEmpty()) {
            remaining = std::min(remaining,qint64(options.limits.openTimeoutMs)-stream->elapsed.elapsed());
            if (!stream->headers) remaining = std::min(remaining,qint64(options.headerTimeoutMs)-stream->elapsed.elapsed());
        }
        if (stream && stream->idle.isValid())
            remaining = std::min(remaining,qint64(options.limits.idleTimeoutMs)-stream->idle.elapsed());
        for (const auto &exchange : exchanges) {
            remaining = std::min(remaining,qint64(options.limits.callTimeoutMs)-exchange->elapsed.elapsed());
            if (exchange->idle.isValid()) remaining = std::min(remaining,qint64(options.limits.idleTimeoutMs)-exchange->idle.elapsed());
            if (exchange->waitingControlHeaders()) remaining = std::min(remaining,qint64(options.headerTimeoutMs)-exchange->elapsed.elapsed());
        }
        timer->start(int(std::clamp(remaining,qint64(0),qint64(INT_MAX))));
    }
    void expire()
    {
        const auto epoch = generation;
        if (stream && postEndpoint.isEmpty() && ((!stream->headers && stream->elapsed.elapsed() >= options.headerTimeoutMs)
            || stream->elapsed.elapsed() >= options.limits.openTimeoutMs)) {
            fail({Error::Timeout,QStringLiteral("Legacy SSE endpoint timed out")}); return;
        }
        if (stream && stream->idle.isValid() && stream->idle.elapsed() >= options.limits.idleTimeoutMs) {
            fail({Error::Timeout,QStringLiteral("MCP HTTP stream stalled")}); return;
        }
        for (const auto &exchange : exchanges.values()) {
            if (!current(exchange,epoch)) continue;
            if ((exchange->waitingControlHeaders() && exchange->elapsed.elapsed() >= options.headerTimeoutMs)
                || (exchange->idle.isValid() && exchange->idle.elapsed() >= options.limits.idleTimeoutMs)
                || exchange->elapsed.elapsed() >= options.limits.callTimeoutMs)
                requestError(exchange,{Error::Timeout,QStringLiteral("MCP HTTP request timed out")});
        }
        arm();
    }
    QNetworkRequest baseRequest(const QUrl &endpoint) const
    {
        QNetworkRequest request(endpoint);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,QNetworkRequest::AlwaysNetwork);
        request.setAttribute(QNetworkRequest::CacheSaveControlAttribute,false);
        request.setAttribute(QNetworkRequest::HttpPipeliningAllowedAttribute,false);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute,true);
        request.setRawHeader("Accept","application/json, text/event-stream");
        request.setRawHeader("Accept-Encoding","identity");
        request.setTransferTimeout(0); // Quiet waits use the absolute call/header deadlines.
        if (endpoint.scheme() == QLatin1String("http") && endpoint.host() == QLatin1String("localhost")) {
            auto dial = endpoint; dial.setHost(QStringLiteral("127.0.0.1"));
            request.setUrl(dial); request.setRawHeader("Host",endpoint.authority().toUtf8());
        }
        if (endpoint.scheme() == QLatin1String("https")) {
            auto ssl = request.sslConfiguration(); ssl.setPeerVerifyMode(QSslSocket::VerifyPeer);
            request.setSslConfiguration(ssl);
        }
        return request;
    }
    void remove(std::shared_ptr<Exchange> exchange)
    {
        if (stream == exchange) stream.reset();
        else exchanges.remove(exchange->key);
        arm();
        if (exchange->reply) {
            if (!exchange->reply->isFinished()) exchange->reply->abort();
            exchange->reply->deleteLater();
        }
    }
    void requestError(const std::shared_ptr<Exchange> &exchange, Error error)
    {
        const auto id = exchange->id;
        remove(exchange);
        if (!owner) return;
        if (id.isEmpty()) fail(error);
        else emit owner->requestFailed(id,error);
    }
    void fail(Error error)
    {
        if (!active) return;
        // A fatal identity/session/transport failure never starts cleanup traffic
        // with a stale credential. close() below only aborts this generation.
        const auto epoch = generation;
        session.clear(); lastToken.clear();
        if (owner) emit owner->failed(error);
        if (active && generation == epoch) stop(false);
    }
    void stop(bool terminate)
    {
        active = false;
        if (timer) timer->stop();
        const auto epoch = ++generation;
        const auto oldSession = std::exchange(session,{});
        const auto oldToken = std::exchange(lastToken,{});
        const auto oldEra = era;
        principal.clear(); era = Version::Auto; legacyAllowed = false; postEndpoint.clear();
        if (stream) remove(stream);
        const auto pending = exchanges.values();
        for (const auto &exchange : pending) remove(exchange);
        auto manager = network.data(); network.clear();
        if (!manager) return;
        manager->disconnect();
        if (!legacySse() && terminate && options.terminateSessionOnClose && oldEra == Version::V20251125 && !oldSession.isEmpty()) {
            auto request = baseRequest(options.endpoint);
            request.setRawHeader("MCP-Protocol-Version","2025-11-25");
            request.setRawHeader("Mcp-Session-Id",oldSession);
            if (!oldToken.isEmpty()) request.setRawHeader("Authorization","Bearer " + oldToken);
            auto reply = manager->deleteResource(request);
            reply->setReadBufferSize(1024);
            auto weak = weak_from_this();
            QObject::connect(reply,&QNetworkReply::finished,manager,[weak,manager,epoch] {
                manager->deleteLater();
                if (auto self = weak.lock(); self && self->owner && self->generation == epoch)
                    emit self->owner->closed();
            });
            // Best effort, bounded, and still parented to the transport. Owner
            // destruction aborts it immediately instead of leaving an orphan.
            QTimer::singleShot(2000,manager,[manager] { manager->deleteLater(); });
        } else {
            manager->deleteLater();
            if (owner) emit owner->closed();
        }
    }
    void streamEvent(const detail::SseEvent &event, quint64 epoch)
    {
        if (event.data.isEmpty() && event.type != QLatin1String("endpoint")) return;
        if (postEndpoint.isEmpty()) {
            QUrl endpoint;
            if (event.type != QLatin1String("endpoint")
                || !legacyEndpoint(options.endpoint,event.data,options.limits.identifierBytes,endpoint)) {
                fail({Error::InvalidMessage,QStringLiteral("Invalid legacy SSE endpoint event")}); return;
            }
            postEndpoint = endpoint;
            arm();
            if (owner) emit owner->opened();
            return;
        }
        if (event.type == QLatin1String("endpoint")) {
            fail({Error::InvalidMessage,QStringLiteral("Repeated legacy SSE endpoint event")}); return;
        }
        if (event.type != QLatin1String("message")) return;
        detail::Message message;
        if (auto error = detail::parse(event.data,options.limits,message)) { fail(error); return; }
        if (message.id.isString()) if (auto pending = exchanges.value(message.id.toString())) {
            if (event.data.size() > options.limits.exchangeBytes-pending->bytes) {
                requestError(pending,{Error::LimitExceeded,QStringLiteral("Legacy SSE exchange budget exceeded")}); return;
            }
            pending->bytes += event.data.size();
        }
        if (alive(epoch) && owner) emit owner->received(event.data,{});
    }
    bool authorize(QNetworkRequest &request, quint64 epoch)
    {
        if (!options.bearerToken) return true;
        QByteArray token;
        try { token = options.bearerToken(origin(options.endpoint)); }
        catch (...) {
            if (alive(epoch)) fail({Error::AuthenticationError,QStringLiteral("MCP credential provider failed")});
            return false;
        }
        if (!alive(epoch)) return false;
        if (!validToken(token)) { fail({Error::AuthenticationError,QStringLiteral("Invalid MCP bearer credential")}); return false; }
        const auto identity = QCryptographicHash::hash(token,QCryptographicHash::Sha256);
        if (!principal.isEmpty() && principal != identity) {
            fail({Error::AuthenticationError,QStringLiteral("Credential identity changed; reopen required")}); return false;
        }
        principal = identity; lastToken = token;
        if (!token.isEmpty()) request.setRawHeader("Authorization","Bearer " + token);
        return true;
    }
    void startStream()
    {
        const auto epoch = generation;
        auto exchange = std::make_shared<Exchange>(options.limits.frameBytes);
        exchange->key = QUuid::createUuid().toString(QUuid::WithoutBraces);
        exchange->method = QStringLiteral("GET"); exchange->version = Version::V20251125;
        auto request = baseRequest(options.endpoint);
        if (!authorize(request,epoch)) return;
        request.setRawHeader("Accept","text/event-stream");
        request.setTransferTimeout(0); // A quiet notification stream is not a request timeout.
        exchange->reply = network->get(request);
        exchange->reply->setReadBufferSize(64*1024);
        exchange->elapsed.start(); stream = exchange;
        auto weak = weak_from_this(); auto reply = exchange->reply.data();
        QObject::connect(reply,&QNetworkReply::metaDataChanged,owner,[weak,exchange,epoch] {
            if (auto self = weak.lock(); self && self->current(exchange,epoch)) self->headers(exchange);
        });
        QObject::connect(reply,&QIODevice::readyRead,owner,[weak,exchange,epoch] {
            if (auto self = weak.lock()) self->read(exchange,epoch);
        });
        QObject::connect(reply,&QNetworkReply::finished,owner,[weak,exchange,epoch] {
            if (auto self = weak.lock()) self->completed(exchange,epoch);
        });
        QObject::connect(reply,&QNetworkReply::sslErrors,owner,[weak,epoch](const QList<QSslError> &) {
            if (auto self = weak.lock(); self && self->alive(epoch)) self->fail({Error::NetworkError,QStringLiteral("MCP TLS verification failed")});
        });
        arm();
    }
    bool headers(const std::shared_ptr<Exchange> &exchange)
    {
        if (exchange->headers) return true;
        auto reply = exchange->reply;
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
        if (!status.isValid()) return false;
        exchange->headers = true;
        arm();
        exchange->status = status.toInt();
        qsizetype headerBytes = 0;
        int sessions = 0;
        QByteArray receivedSession;
        for (const auto &header : reply->rawHeaderPairs()) {
            headerBytes += header.first.size() + header.second.size();
            if (headerBytes > options.limits.outgoingBytes) {
                requestError(exchange,{Error::LimitExceeded,QStringLiteral("HTTP header budget exceeded")}); return false;
            }
            if (header.first.compare("Mcp-Session-Id",Qt::CaseInsensitive) == 0) {
                ++sessions; receivedSession = header.second;
            }
        }
        if (exchange->status == 401 || exchange->status == 403) {
            fail({Error::AuthenticationError,QStringLiteral("MCP authentication failed"),0,exchange->status}); return false;
        }
        if (legacySse() && stream != exchange && exchange->status == 404) {
            fail({Error::HttpError,QStringLiteral("Legacy SSE endpoint unavailable"),0,404}); return false;
        }
        if (exchange->status == 404 && exchange->version == Version::V20251125 && !session.isEmpty()) {
            fail({Error::HttpError,QStringLiteral("MCP session expired"),0,404}); return false;
        }
        if (exchange->status >= 300 && exchange->status < 400) {
            fail({Error::HttpError,QStringLiteral("MCP redirect refused"),0,exchange->status}); return false;
        }
        if (legacySse() && stream != exchange && exchange->status >= 200 && exchange->status < 300) {
            if (exchange->status != 202) {
                requestError(exchange,{Error::InvalidMessage,QStringLiteral("Legacy SSE POST requires HTTP 202")}); return false;
            }
            return true;
        }
        const auto length = reply->header(QNetworkRequest::ContentLengthHeader);
        if (length.isValid() && (length.toLongLong() < 0 || length.toLongLong() > options.limits.exchangeBytes - exchange->bytes)) {
            requestError(exchange,{Error::LimitExceeded,QStringLiteral("HTTP body budget exceeded")}); return false;
        }
        // Error bodies are bounded and inspected only after their complete EOF.
        if (exchange->status < 200 || exchange->status >= 300) return true;
        if (legacySse() && sessions) {
            fail({Error::InvalidMessage,QStringLiteral("Session headers are not used by legacy SSE")}); return false;
        }
        if (sessions) {
            bool valid = sessions == 1 && !receivedSession.isEmpty() && receivedSession.size() <= options.limits.identifierBytes;
            for (char c : receivedSession) valid = valid && c >= 0x21 && c <= 0x7e;
            if (!valid || exchange->version != Version::V20251125
                || (exchange->method != QLatin1String("initialize") && receivedSession != session)) {
                fail({Error::InvalidMessage,QStringLiteral("Invalid MCP session header")}); return false;
            }
            if (exchange->method == QLatin1String("initialize") && exchange->status == 200) session = receivedSession;
        }
        if (exchange->status == 202 && exchange->id.isEmpty()) return true;
        const auto contentType = reply->header(QNetworkRequest::ContentTypeHeader).toByteArray().toLower();
        const auto mediaType = contentType.split(';').value(0).trimmed();
        if (mediaType != "application/json" && mediaType != "text/event-stream") {
            requestError(exchange,{Error::InvalidMessage,QStringLiteral("Unsupported MCP response media type")}); return false;
        }
        for (auto parameter : contentType.split(';').mid(1)) {
            parameter = parameter.trimmed();
            if (parameter.startsWith("charset=") && parameter != "charset=utf-8" && parameter != "charset=\"utf-8\"") {
                requestError(exchange,{Error::InvalidMessage,QStringLiteral("MCP requires UTF-8")}); return false;
            }
        }
        exchange->sse = mediaType == "text/event-stream";
        if (stream == exchange && (exchange->status != 200 || !exchange->sse)) {
            fail({Error::InvalidMessage,QStringLiteral("Legacy SSE GET requires an event stream")}); return false;
        }
        return true;
    }
    void read(const std::shared_ptr<Exchange> &exchange, quint64 epoch)
    {
        if (!current(exchange,epoch) || !exchange->reply || !headers(exchange) || !current(exchange,epoch)) return;
        auto reply = exchange->reply;
        qsizetype handled = 0;
        while (current(exchange,epoch) && reply->bytesAvailable() > 0 && handled < 256 * 1024) {
            const auto chunk = reply->read(16 * 1024);
            if (chunk.isEmpty()) break;
            handled += chunk.size();
            if (stream != exchange && chunk.size() > options.limits.exchangeBytes - exchange->bytes) {
                requestError(exchange,{Error::LimitExceeded,QStringLiteral("HTTP exchange budget exceeded")}); return;
            }
            if (stream != exchange) exchange->bytes += chunk.size();
            if (exchange->sse && exchange->status >= 200 && exchange->status < 300) {
                QList<detail::SseEvent> events;
                if (auto error = exchange->decoder.append(chunk,events)) { requestError(exchange,error); return; }
                if (exchange->decoder.pending()) exchange->idle.start();
                else exchange->idle.invalidate();
                arm();
                for (const auto &event : events) {
                    if (stream == exchange) {
                        streamEvent(event,epoch);
                        if (!current(exchange,epoch)) return;
                        continue;
                    }
                    if (event.type != QLatin1String("message") || event.data.isEmpty()) continue;
                    if (owner) emit owner->received(event.data,exchange->id);
                    if (!current(exchange,epoch)) return;
                }
            } else {
                const auto budget = exchange->status >= 200 && exchange->status < 300
                    ? options.limits.frameBytes : options.limits.listBytes;
                if (chunk.size() > budget - exchange->body.size()) {
                    requestError(exchange,{Error::LimitExceeded,QStringLiteral("HTTP JSON body budget exceeded")}); return;
                }
                exchange->body.append(chunk);
                exchange->idle.start();
                arm();
            }
        }
        if (current(exchange,epoch) && reply->bytesAvailable() > 0) {
            auto weak = weak_from_this();
            QTimer::singleShot(0,reply,[weak,exchange,epoch] { if (auto self = weak.lock()) self->read(exchange,epoch); });
        }
    }
    void completed(const std::shared_ptr<Exchange> &exchange, quint64 epoch)
    {
        if (!current(exchange,epoch) || !exchange->reply) return;
        read(exchange,epoch);
        if (!current(exchange,epoch)) return;
        if (exchange->reply->bytesAvailable() > 0) {
            auto weak = weak_from_this();
            QTimer::singleShot(0,exchange->reply,[weak,exchange,epoch] { if (auto self = weak.lock()) self->completed(exchange,epoch); });
            return;
        }
        if (!exchange->headers) {
            requestError(exchange,{Error::NetworkError,QStringLiteral("MCP connection failed before headers")}); return;
        }
        if (exchange->status < 200 || exchange->status >= 300) {
            detail::Message message;
            auto parseError = detail::parse(exchange->body,options.limits,message,
                options.mode == HttpOptions::Streamable && exchange->status == 400
                    && exchange->method == QLatin1String("server/discover"));
            if (!parseError && message.kind == detail::Message::Failure) {
                if (message.error.remoteCode == -32020) {
                    fail({Error::HeaderMismatch,QStringLiteral("Server rejected mirrored headers"),-32020,exchange->status}); return;
                }
                if (options.mode == HttpOptions::Streamable
                    && exchange->method == QLatin1String("server/discover") && exchange->status == 400
                    && !detail::modernError(message.error.remoteCode)
                    && (message.id.isNull() || (message.id.isString() && message.id.toString() == exchange->id))) {
                    // The effect-free probe may be rejected before ID routing
                    // by older servers. Only a bounded JSON-RPC error with the
                    // probe ID or null permits the single older initialization.
                    legacyAllowed = true;
                    requestError(exchange,{Error::LegacyDiscovery,QStringLiteral("Legacy discovery opening permitted"),message.error.remoteCode,400}); return;
                }
                if (!message.id.isString() || message.id.toString() != exchange->id) {
                    requestError(exchange,{Error::InvalidMessage,QStringLiteral("HTTP error id mismatch")}); return;
                }
                message.error.httpStatus = exchange->status;
                requestError(exchange,message.error); return;
            }
            requestError(exchange,{Error::HttpError,QStringLiteral("MCP HTTP request failed"),0,exchange->status}); return;
        }
        if (stream == exchange) {
            const auto error = exchange->decoder.finish();
            fail(error ? error : Error{Error::Interrupted,QStringLiteral("Legacy SSE stream ended")}); return;
        }
        if (exchange->reply->error() != QNetworkReply::NoError) {
            requestError(exchange,{Error::Interrupted,QStringLiteral("MCP response interrupted")}); return;
        }
        if (legacySse() && exchange->status == 202) {
            if (exchange->id.isEmpty()) remove(exchange);
            else { exchange->reply->deleteLater(); exchange->reply.clear(); exchange->body.clear(); exchange->idle.invalidate(); arm(); }
            return;
        }
        if (exchange->id.isEmpty() && exchange->status == 202 && exchange->body.isEmpty()) { remove(exchange); return; }
        if (exchange->sse) {
            const auto error = exchange->decoder.finish();
            requestError(exchange,error ? error : Error{Error::Interrupted,QStringLiteral("SSE ended before a terminal response")});
            return;
        }
        if (owner) emit owner->received(exchange->body,exchange->id);
        // The client calls finish() upon settlement. Direct transport consumers
        // can also finish explicitly; an empty-id notification needs no reply.
        if (current(exchange,epoch) && exchange->id.isEmpty()) remove(exchange);
    }
};
HttpTransport::HttpTransport(HttpOptions options, QObject *parent)
    : McpTransport(parent), d(std::make_shared<Private>(this,std::move(options)))
{
    d->timer = new QTimer(this);
    d->timer->setSingleShot(true);
    d->timer->setTimerType(Qt::PreciseTimer);
    const auto weak = std::weak_ptr<Private>(d);
    connect(d->timer,&QTimer::timeout,this,[weak] { if (auto self = weak.lock()) self->expire(); });
}
McpTransport::Kind HttpTransport::kind() const
{ return d->legacySse() ? McpTransport::LegacySse : McpTransport::StreamableHttp; }
HttpTransport::~HttpTransport()
{
    auto self = d; self->owner.clear(); self->stop(false);
}
void HttpTransport::open()
{
    auto self = d;
    if (self->active) return;
    if ((self->options.mode != HttpOptions::Streamable && self->options.mode != HttpOptions::LegacySse)
        || !allowedUrl(self->options.endpoint,self->options.allowLoopbackHttp)
        || self->options.endpoint.toEncoded().size() > self->options.limits.identifierBytes
        || (self->options.endpoint.scheme() == QLatin1String("http") && self->options.bearerToken)
        || self->options.headerTimeoutMs <= 0 || self->options.limits.idleTimeoutMs <= 0
        || self->options.limits.callTimeoutMs <= 0 || self->options.limits.inFlight <= 0
        || self->options.limits.frameBytes <= 0 || self->options.limits.exchangeBytes <= 0
        || self->options.limits.outgoingBytes <= 0 || self->options.limits.listBytes <= 0
        || (self->options.httpProxy && (self->options.httpProxy->host.isEmpty() || !self->options.httpProxy->port))) {
        emit failed({Error::InvalidOptions,QStringLiteral("Invalid MCP HTTP endpoint, credentials or limits")}); return;
    }
    const auto epoch = ++self->generation;
    self->active = true;
    auto manager = new QNetworkAccessManager(this); self->network = manager;
    manager->setAutoDeleteReplies(false);
    if (self->options.httpProxy)
        manager->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy,self->options.httpProxy->host,self->options.httpProxy->port));
    else manager->setProxy(QNetworkProxy::applicationProxy());
    auto weak = std::weak_ptr<Private>(self);
    connect(manager,&QNetworkAccessManager::authenticationRequired,this,[weak,epoch](QNetworkReply *,QAuthenticator *) {
        if (auto self = weak.lock(); self && self->alive(epoch))
            self->fail({Error::AuthenticationError,QStringLiteral("MCP credentials refused"),0,401});
    });
    connect(manager,&QNetworkAccessManager::proxyAuthenticationRequired,this,[weak,epoch](const QNetworkProxy &,QAuthenticator *) {
        if (auto self = weak.lock(); self && self->alive(epoch))
            self->fail({Error::AuthenticationError,QStringLiteral("MCP proxy authentication is unsupported"),0,407});
    });
    if (self->legacySse()) self->startStream();
    else emit opened();
}
void HttpTransport::send(const OutboundMessage &message)
{
    auto self = d;
    const auto epoch = self->generation;
    auto reject = [&](Error error) {
        if (message.id.isEmpty()) self->fail(error);
        else if (self->owner) emit self->owner->requestFailed(message.id,error);
    };
    if (!self->active || !self->network) { reject({Error::NotReady,QStringLiteral("HTTP transport is closed")}); return; }
    if ((self->legacySse() && message.version != Version::V20251125)
        || (message.version != Version::V20260728 && message.version != Version::V20251125)) {
        reject({Error::UnsupportedVersion,QStringLiteral("Unsupported HTTP MCP version")}); return;
    }
    if (self->era != Version::Auto && self->era != message.version
        && !(self->era == Version::V20260728 && message.version == Version::V20251125
             && message.method == QLatin1String("initialize") && self->legacyAllowed)) {
        self->fail({Error::UnsupportedVersion,QStringLiteral("Version change outside discovery refused")}); return;
    }
    if (self->legacySse() && self->postEndpoint.isEmpty()) {
        reject({Error::NotReady,QStringLiteral("Legacy SSE endpoint is not ready")}); return;
    }
    self->era = message.version;
    if (self->exchanges.size() >= self->options.limits.inFlight + self->options.limits.queued) {
        reject({Error::LimitExceeded,QStringLiteral("HTTP exchange capacity exceeded")}); return;
    }
    if (auto error = detail::checkValue(message.object,self->options.limits,self->options.limits.outgoingBytes)) { reject(error); return; }
    auto request = self->baseRequest(self->legacySse() ? self->postEndpoint : self->options.endpoint);
    if (!self->authorize(request,epoch)) return;
    if (message.version == Version::V20260728 || message.method != QLatin1String("initialize"))
        request.setRawHeader("MCP-Protocol-Version",versionString(message.version).toUtf8());
    if (message.version == Version::V20251125 && !self->session.isEmpty()) request.setRawHeader("Mcp-Session-Id",self->session);
    if (message.version == Version::V20260728) {
        if (message.method.isEmpty() || !validHeader(message.method.toUtf8())) {
            reject({Error::InvalidMessage,QStringLiteral("Invalid MCP method header")}); return;
        }
        request.setRawHeader("Mcp-Method",message.method.toUtf8());
        if (!message.name.isEmpty()) request.setRawHeader("Mcp-Name",detail::headerValue(message.name));
        QSet<QByteArray> seen;
        for (auto it = message.parameterHeaders.begin(); it != message.parameterHeaders.end(); ++it) {
            if (!parameterName(it.key()) || !validHeader(it.value()) || seen.contains(it.key().toLower())) {
                reject({Error::InvalidArguments,QStringLiteral("Invalid mirrored parameter header")}); return;
            }
            seen.insert(it.key().toLower()); request.setRawHeader(it.key(),it.value());
        }
    }
    auto body = QJsonDocument(message.object).toJson(QJsonDocument::Compact);
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    request.setHeader(QNetworkRequest::ContentLengthHeader,body.size());
    // Reserve bounded room for Qt's Host/connection headers as well.
    qsizetype bytes = body.size() + self->options.endpoint.authority().toUtf8().size() + 256;
    for (const auto &name : request.rawHeaderList()) bytes += name.size() + request.rawHeader(name).size() + 4;
    if (bytes > self->options.limits.outgoingBytes || bytes > self->options.limits.exchangeBytes) {
        reject({Error::LimitExceeded,QStringLiteral("HTTP outgoing byte budget exceeded")}); return;
    }
    auto exchange = std::make_shared<Private::Exchange>(self->options.limits.frameBytes);
    exchange->id = message.id;
    exchange->key = message.id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : message.id;
    if (self->exchanges.contains(exchange->key)) { self->fail({Error::InvalidMessage,QStringLiteral("Duplicate HTTP exchange id")}); return; }
    exchange->method = message.method; exchange->version = message.version; exchange->bytes = bytes;
    request.setAttribute(QNetworkRequest::DoNotBufferUploadDataAttribute,true);
    if (message.beforeDispatch) {
        bool allowed = false;
        try { allowed = message.beforeDispatch(); } catch (...) {}
        if (!self->alive(epoch)) return;
        if (!allowed) { reject({Error::Cancelled,QStringLiteral("Admission revoked before HTTP dispatch")}); return; }
    }
    auto upload = new Upload(std::move(body),self->network);
    exchange->reply = self->network->post(request,upload); upload->setParent(exchange->reply);
    exchange->reply->setReadBufferSize(64 * 1024);
    exchange->elapsed.start();
    self->exchanges.insert(exchange->key,exchange);
    auto weak = std::weak_ptr<Private>(self);
    auto reply = exchange->reply.data();
    connect(reply,&QNetworkReply::metaDataChanged,this,[weak,exchange,epoch] {
        if (auto self = weak.lock(); self && self->current(exchange,epoch)) self->headers(exchange);
    });
    connect(reply,&QIODevice::readyRead,this,[weak,exchange,epoch] {
        if (auto self = weak.lock()) self->read(exchange,epoch);
    });
    connect(reply,&QNetworkReply::finished,this,[weak,exchange,epoch] {
        if (auto self = weak.lock()) self->completed(exchange,epoch);
    });
    connect(reply,&QNetworkReply::sslErrors,this,[weak,epoch](const QList<QSslError> &) {
        if (auto self = weak.lock(); self && self->alive(epoch))
            self->fail({Error::NetworkError,QStringLiteral("MCP TLS verification failed")});
    });
    self->arm();
}
void HttpTransport::finish(const QString &id)
{
    auto self = d;
    if (auto exchange = self->exchanges.value(id)) self->remove(exchange);
}
void HttpTransport::cancel(const QString &id) { finish(id); }
void HttpTransport::close() { auto self = d; self->stop(true); }
}
