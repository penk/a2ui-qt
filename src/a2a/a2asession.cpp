// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "a2asession.h"
#include "codec.h"
#include <core/processing/peerlifetime.h>
#include <core/processing/processoraccess.h>
#include <QAuthenticator>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <array>
#include <deque>
#include <limits>

namespace a2ui::a2a {
namespace {
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QByteArray encode(QJsonObject value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
QUrl origin(QUrl url)
{
    url.setPath({});
    url.setPort(url.port(url.scheme() == QLatin1String("https") ? 443 : 80));
    return url;
}
bool allowedUrl(const QUrl &url, bool loopback)
{
    if (!url.isValid() || url.isRelative() || url.host().isEmpty() || url.hasQuery()
        || url.hasFragment() || !url.userInfo().isEmpty() || url.authority().contains(QLatin1Char('@')))
        return false;
    for (auto c : url.toString()) if (c.unicode() <= 0x20 || c.unicode() == 0x7f) return false;
    if (url.scheme() == QLatin1String("https")) return true;
    return loopback && url.scheme() == QLatin1String("http")
        && (QHostAddress(url.host()).isLoopback() || url.host() == QLatin1String("localhost"));
}
Limits codecLimits(const SessionLimits &s)
{
    Limits l;
    l.cardBytes = s.cardBytes; l.jsonBytes = s.jsonBytes; l.lineBytes = s.lineBytes;
    l.eventBytes = s.eventBytes; l.exchangeBytes = s.exchangeBytes; l.outgoingBytes = s.outgoingBytes;
    l.pendingBytes = s.pendingBytes; l.queuedEntries = s.queuedEntries;
    l.identityEntries = s.identityEntries; l.identityBytes = s.identityBytes;
    return l;
}
// Sequential uploads cannot be rewound for an authentication or socket retry.
class Upload final : public QIODevice {
public:
    explicit Upload(QByteArray bytes, QObject *parent) : QIODevice(parent), m_bytes(std::move(bytes))
    { open(ReadOnly); }
    bool isSequential() const override { return true; }
    bool reset() override { return false; }
    qint64 size() const override { return m_bytes.size(); }
    qint64 bytesAvailable() const override { return m_bytes.size() - m_pos + QIODevice::bytesAvailable(); }
    bool atEnd() const override { return m_pos == m_bytes.size(); }
protected:
    qint64 readData(char *data, qint64 maximum) override {
        const auto count = qMin(maximum, qint64(m_bytes.size() - m_pos));
        if (!count) return -1;
        memcpy(data, m_bytes.constData() + m_pos, size_t(count)); m_pos += count; return count;
    }
    qint64 writeData(const char *, qint64) override { return -1; }
private:
    QByteArray m_bytes;
    qsizetype m_pos = 0;
};
}
struct A2aSession::Private : std::enable_shared_from_this<Private> {
    enum Lane { Primary, Forward, Renderer, Control, Discovery, LaneCount };
    struct Output {
        Lane lane = Primary;
        QString turn, messageId = uuid(), task, call;
        QString state; // last task state of a primary request
        QJsonArray parts;
        detail::InvocationTicket ticket;
        bool ui = true;
        qsizetype charge = 0;
    };
    struct Request {
        Output output;
        quint64 epoch = 0;
        QString id = uuid();
        QPointer<QNetworkReply> reply;
        QPointer<QTimer> timer;
        QElapsedTimer elapsed, idle, responseElapsed;
        bool nonStreaming = false, pollRequest = false, pollScheduled = false;
        int polls = 0, pollDelay = 250;
        qint64 nextPoll = 0;
        quint64 exchange = 0;
        qsizetype exchangeBytes = 0, sentBytes = 0;
        bool headers = false, sse = false, finished = false, settled = false, scheduled = false, pumping = false;
        bool final = false, parsed = false, reportedUnrequestedUi = false;
        qsizetype received = 0;
        int httpStatus = 0;
        QByteArray body, chunk, event;
        qsizetype offset = 0;
        std::optional<Event> decoded;
        qsizetype item = 0;
        QSet<QString> touched;
        SseDecoder stream;
        std::shared_ptr<IdentityLedger> ledger;
        std::unique_ptr<EventDecoder> decoder;
        Request(Limits limits) : stream(limits) {}
    };
    QPointer<A2aSession> owner;
    MessageProcessor &processor;
    Options options;
    Limits limits;
    std::shared_ptr<detail::PeerLifetime> peer;
    QPointer<QNetworkAccessManager> network;
    State state = Closed;
    QString context, task;
    AgentCard card;
    QByteArray principal;
    bool discoveryLegacy = false;
    bool conversationUi = false, scheduled = false, stopping = false, opening = false, reopen = false;
    std::shared_ptr<IdentityLedger> ledger;
    std::deque<Output> queue;
    std::array<std::shared_ptr<Request>, LaneCount> active;
    QMap<QString, QString> incomingCalls;
    QMap<QString, QPointer<SurfaceModel>> promptSurfaces;
    Private(A2aSession &o, MessageProcessor &p, Options config)
        : owner(&o), processor(p), options(std::move(config)), limits(codecLimits(options.limits))
    {
        if (!p.model().surfaceIds().isEmpty()) throw A2uiStateError(QStringLiteral("A2A requires an empty processor"));
        try { PendingQueue validate(limits); }
        catch (const CodecError &) { throw A2uiStateError(QStringLiteral("Invalid A2A limits")); }
        if (options.headerTimeoutMs <= 0 || options.idleTimeoutMs <= 0 || options.totalTimeoutMs <= 0
            || (options.messageMode != Options::Automatic && options.messageMode != Options::Streaming && options.messageMode != Options::NonStreaming))
            throw A2uiStateError(QStringLiteral("Invalid A2A timeout"));
        peer = std::make_shared<detail::PeerLifetime>(p, o);
        network = new QNetworkAccessManager(&o);
        network->setAutoDeleteReplies(false);
        if (options.httpProxy) {
            if (options.httpProxy->host.isEmpty() || !options.httpProxy->port)
                throw A2uiStateError(QStringLiteral("Invalid HTTP proxy"));
            network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, options.httpProxy->host, options.httpProxy->port));
        }
    }
    bool current(quint64 epoch) const { return owner && peer->model && peer->epoch == epoch && !stopping; }
    bool current(std::shared_ptr<Request> r) const {
        return current(r->epoch) && !r->settled && active[r->output.lane] == r;
    }
    void setTask(QString value)
    {
        if (task != value) promptSurfaces.clear();
        task = std::move(value);
    }
    void attach()
    {
        const auto weak = weak_from_this();
        QObject::connect(peer->model, &QObject::destroyed, owner, [weak] {
            if (const auto self = weak.lock()) self->end(Closed);
        });
        QObject::connect(peer->model, &SurfaceGroupModel::surfaceAboutToBeRemoved, owner, [weak](const QString &id) {
            if (const auto self = weak.lock()) self->promptSurfaces.remove(id);
        });
        peer->installListener([weak](QJsonObject envelope) {
            if (const auto self = weak.lock()) self->outbound(std::move(envelope));
        }, [weak](QStringView surface) {
            const auto self = weak.lock();
            return self && self->admitAction(surface);
        });
        QObject::connect(network, &QNetworkAccessManager::authenticationRequired, owner,
            [weak](QNetworkReply *reply, QAuthenticator *) {
                if (const auto self = weak.lock()) {
                    for (auto r : self->active) if (r && r->reply == reply) {
                        self->fault(r, Http, 401, QStringLiteral("Authentication required")); break;
                    }
                }
            });
        QObject::connect(network, &QNetworkAccessManager::proxyAuthenticationRequired, owner,
            [weak](const QNetworkProxy &, QAuthenticator *) {
                if (const auto self = weak.lock()) self->end(Failed, Network, 407, QStringLiteral("Proxy authentication required"));
            });
    }
    bool changeState(State value, quint64 epoch)
    {
        if (!current(epoch)) return false;
        if (state != value) { state = value; emit owner->stateChanged(); }
        return current(epoch);
    }
    qsizetype pending() const
    {
        qsizetype bytes = 0;
        for (const auto &out : queue) bytes += out.charge;
        for (const auto &r : active) if (r) {
            bytes += r->output.charge + r->body.size() + r->chunk.size() + r->event.size() + r->stream.retainedBytes();
            if (r->decoded) {
                for (qsizetype i = r->item; i < r->decoded->items.size(); ++i) {
                    const auto &item = r->decoded->items[i];
                    bytes += 128 + (item.kind == Item::Text ? item.text.toUtf8().size() : encode(item.envelope).size());
                }
            }
        }
        return bytes;
    }
    void detach(std::shared_ptr<Request> r)
    {
        if (r->settled) return;
        r->settled = true;
        if (active[r->output.lane] == r) active[r->output.lane].reset();
        if (r->timer) { r->timer->stop(); r->timer->deleteLater(); }
        if (r->reply) {
            QObject::disconnect(r->reply, nullptr, owner, nullptr);
            r->reply->abort(); r->reply->deleteLater();
        }
    }
    void end(State next, Layer layer = Binding, int code = 0, QString reason = {}, bool notify = true, bool settleTurns = true)
    {
        if (stopping) return;
        stopping = true; opening = false; scheduled = false;
        const auto epoch = ++peer->epoch;
        state = next;
        if (next != Interrupted && next != Observing) { context.clear(); setTask({}); principal.clear(); }
        const auto cleanup = peer->prepareCleanup();
        auto oldRequests = active;
        auto oldQueue = std::exchange(queue, {});
        QList<QPair<QString, Outcome>> turns;
        QString failedTurn;
        for (const auto &r : oldRequests) if (r && !r->output.turn.isEmpty()) {
            failedTurn = r->output.turn;
            turns.append({r->output.turn, r->elapsed.isValid() ? Incomplete : RequestFailed});
        }
        for (const auto &out : oldQueue) if (!out.turn.isEmpty()) turns.append({out.turn, RequestFailed});
        // Clear correlations before abort or any application notification.
        peer->revoke(false);
        for (const auto &r : oldRequests) if (r) detach(r);
        conversationUi = false; incomingCalls.clear(); promptSurfaces.clear(); ledger.reset();
        if (peer->callbacks->depth) cleanup->schedule(); else cleanup->run();
        stopping = false;
        const bool requestedOpen = std::exchange(reopen, false);
        // Outcomes retain their local identity across a reentrant reopen.
        if (settleTurns) for (const auto &[turn, outcome] : turns) {
            if (!owner) return;
            emit owner->turnFinished(turn, outcome);
        }
        if (!owner || peer->epoch != epoch) return;
        if (requestedOpen) { open(); return; }
        if (notify) {
            if (!current(epoch)) return;
            emit owner->stateChanged();
            if (!current(epoch)) return;
            emit owner->contextChanged();
            if (!current(epoch)) return;
            emit owner->taskChanged();
            if (!current(epoch)) return;
            if (!reason.isEmpty()) {
                emit owner->failure(failedTurn, layer, code, reason);
                if (!current(epoch)) return;
            }
        }
    }
    void open()
    {
        if (!owner) return;
        if (stopping) { reopen = true; return; }
        if (opening) return;
        opening = true;
        const auto previous = peer->epoch;
        end(Closed, Binding, 0, {}, false);
        if (!owner || peer->epoch != previous + 1) return;
        opening = true;
        const auto epoch = peer->epoch;
        const auto weak = weak_from_this();
        peer->callbacks->post([weak, epoch] {
            const auto self = weak.lock();
            if (!self || !self->current(epoch) || !self->opening) return;
            self->opening = false;
            if (self->peer->cleanup && !self->peer->cleanup->finished) return;
            if (!allowedUrl(self->options.cardUrl, self->options.allowLoopbackHttp)
                || (self->options.cardUrl.scheme() == QLatin1String("http") && self->options.bearerToken)) {
                self->end(Failed, Binding, 0, QStringLiteral("Untrusted discovery URL")); return;
            }
            self->context = uuid(); self->setTask({});
            self->ledger = std::make_shared<IdentityLedger>(self->limits);
            if (!self->changeState(Discovering, epoch)) return;
            emit self->owner->contextChanged();
            if (!self->current(epoch)) return;
            emit self->owner->taskChanged();
            if (!self->current(epoch)) return;
            self->discoveryLegacy = false;
            Output out; out.lane = Discovery;
            self->start(std::move(out));
        });
    }
    bool expired(const std::shared_ptr<Request> &r) const
    {
        if (!r->elapsed.isValid()) return false;
        return r->elapsed.elapsed() >= options.totalTimeoutMs
            || (!r->pollScheduled && ((!r->headers && (!r->nonStreaming || r->pollRequest)
                    && r->responseElapsed.elapsed() >= options.headerTimeoutMs)
                || ((!r->nonStreaming || r->received > 0) && r->idle.elapsed() >= options.idleTimeoutMs)));
    }
    void arm(std::shared_ptr<Request> r)
    {
        if (!current(r) || !r->timer || !r->elapsed.isValid()) return;
        qint64 wait = options.totalTimeoutMs-r->elapsed.elapsed();
        if (r->pollScheduled) wait = qMin(wait,r->nextPoll-r->elapsed.elapsed());
        else {
            if (!r->headers && (!r->nonStreaming || r->pollRequest))
                wait = qMin(wait,options.headerTimeoutMs-r->responseElapsed.elapsed());
            if (!r->nonStreaming || r->received > 0)
                wait = qMin(wait,options.idleTimeoutMs-r->idle.elapsed());
        }
        r->timer->start(int(std::clamp<qint64>(wait,1,std::numeric_limits<int>::max())));
    }
    bool checkDeadlines()
    {
        const auto requests = active;
        for (const auto &r : requests) if (r && current(r) && expired(r)) {
            fault(r, Network, int(QNetworkReply::TimeoutError), QStringLiteral("Request timed out")); return false;
        }
        return true;
    }
    void poll(std::shared_ptr<Request> r)
    {
        if (!current(r)) return;
        if (r->polls >= 128) { fault(r,Binding,int(Error::Limit),QStringLiteral("Task poll limit exceeded")); return; }
        if (r->reply) {
            QObject::disconnect(r->reply,nullptr,owner,nullptr);
            r->reply->abort(); r->reply->deleteLater(); r->reply.clear();
        }
        r->pollScheduled = true;
        r->nextPoll = r->elapsed.elapsed()+r->pollDelay;
        r->pollDelay = qMin(2000,r->pollDelay*2);
        arm(r);
    }
    QString admit(QString text, bool ui, QString continuation = {})
    {
        if (!checkDeadlines()) return {};
        if (opening || stopping || !owner || (state != Ready && state != Streaming && state != InputRequired)) return {};
        if (state == InputRequired && continuation != task) return {};
        if (state != InputRequired && !continuation.isEmpty()) return {};
        Output out; out.turn = uuid(); out.ui = ui; out.task = std::move(continuation);
        out.parts.append(textPart(std::move(text)));
        const auto id = out.turn;
        if (!enqueue(std::move(out))) return {};
        return id;
    }
    bool enqueue(Output out)
    {
        try {
            out.charge = rpcJsonBytes(out.parts, limits.outgoingBytes, limits.depth) + 256;
            if (qsizetype(queue.size()) >= limits.queuedEntries || out.charge > limits.pendingBytes - pending()) return false;
            queue.push_back(std::move(out)); schedule(); return true;
        } catch (const A2uiError &) { return false; }
    }
    bool admitAction(QStringView surface)
    {
        if (!checkDeadlines()) return false;
        if (!owner || stopping || (state != Ready && state != Streaming && state != InputRequired) || !peer->model) return false;
        if (state == InputRequired) {
            const auto prompt = promptSurfaces.value(surface.toString());
            if (!prompt || prompt->isDisposed() || prompt != peer->model->surface(surface)) {
                emit owner->failure({}, Binding, 0, QStringLiteral("Input reply requires explicit task selection"));
                return false;
            }
        }
        return true;
    }
    void outbound(QJsonObject envelope)
    {
        if (!checkDeadlines()) return;
        if (!owner || stopping || (state != Ready && state != Streaming && state != InputRequired) || !peer->model) return;
        const auto callbacks = peer->callbacks;
        ++callbacks->depth;
        const auto leave = qScopeGuard([callbacks] { callbacks->leave(); });
        try {
            validateOutbound(envelope);
            Output out;
            const auto call = envelope.value(QStringLiteral("callAgentFunction")).toObject();
            const auto response = envelope.value(QStringLiteral("rendererFunctionResponse")).toObject();
            const auto error = envelope.value(QStringLiteral("error")).toObject();
            if (!call.isEmpty()) {
                out.lane = Forward; out.call = call.value(QStringLiteral("functionCallId")).toString();
                out.ticket = detail::ProcessorAccess::invocationTicket(processor, out.call);
            } else {
                const auto callId = (response.isEmpty() ? error : response).value(QStringLiteral("functionCallId")).toString();
                if (!callId.isEmpty() && incomingCalls.contains(callId)) {
                    out.lane = Renderer; out.call = callId;
                    ledger->rememberResult(callId, envelope);
                }
                // Repeated Core errors in the same queued turn need one reply.
                if (!error.isEmpty()) for (const auto &queued : queue)
                    if (queued.parts == QJsonArray{dataPart(envelope)}) return;
            }
            if (out.lane == Primary) out.turn = uuid();
            if (state == InputRequired) {
                const auto action = envelope.value(QStringLiteral("action")).toObject();
                if (!action.isEmpty()) {
                    const auto surface = action.value(QStringLiteral("surfaceId")).toString();
                    if (!admitAction(surface)) return;
                    out.task = task;
                } else if (out.lane == Renderer && incomingCalls.value(out.call) == task) out.task = task;
            }
            out.parts.append(dataPart(std::move(envelope)));
            if (!enqueue(std::move(out))) end(Failed, Binding, int(Error::Limit), QStringLiteral("Output queue limit exceeded"));
        } catch (...) {
            end(Failed, Binding, 0, QStringLiteral("Cannot encode renderer output"));
        }
    }
    void schedule()
    {
        if (scheduled || !owner || stopping) return;
        scheduled = true; const auto epoch = peer->epoch; const auto weak = weak_from_this();
        peer->callbacks->post([weak, epoch] {
            const auto self = weak.lock();
            if (!self || !self->current(epoch)) return;
            self->scheduled = false; self->dispatch();
        });
    }
    void dispatch()
    {
        if (!checkDeadlines()) return;
        if (state != Ready && state != Streaming && state != InputRequired) return;
        if (peer->cleanup && !peer->cleanup->finished) return;
        for (auto it = queue.begin(); it != queue.end();) {
            if (it->lane == Forward && !detail::ProcessorAccess::isCurrent(processor, it->ticket)) { it = queue.erase(it); continue; }
            if (active[it->lane] || (it->lane == Primary && state == InputRequired && it->task != task)) { ++it; continue; }
            auto out = std::move(*it); queue.erase(it);
            start(std::move(out));
            // start() can invoke a credential callback or a state notification.
            if (!owner || stopping) return;
            schedule(); return;
        }
    }
    void start(Output out, std::shared_ptr<Request> existing = {})
    {
        const auto epoch = peer->epoch;
        auto r = existing ? existing : std::make_shared<Request>(limits);
        if (!existing) {
            r->epoch = epoch; r->output = std::move(out);
            r->nonStreaming = r->output.lane != Discovery && r->output.lane != Control
                && (options.messageMode == Options::NonStreaming
                    || (options.messageMode == Options::Automatic && !card.streaming));
            active[r->output.lane] = r;
        } else {
            r->id = uuid();
            r->pollRequest = true; r->pollScheduled = false; ++r->polls;
            r->headers = r->finished = r->parsed = r->final = false;
            r->received = 0; r->body.clear(); r->chunk.clear(); r->event.clear(); r->offset = 0;
        }
        const auto exchange = ++r->exchange;
        try {
            QUrl url = r->output.lane == Discovery ? options.cardUrl : card.endpoint;
            QNetworkRequest request(url);
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
            request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
            request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
            request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
            request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
            request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
            request.setAttribute(QNetworkRequest::Http2AllowedAttribute, true);
            const bool modern = card.wireVersion == WireVersion::V10;
            request.setRawHeader("A2A-Version", r->output.lane == Discovery
                ? (discoveryLegacy ? "0.3" : "1.0") : (modern ? "1.0" : "0.3"));
            if (r->output.lane != Discovery && modern && !card.requiredExtensions.isEmpty())
                request.setRawHeader("A2A-Extensions", card.requiredExtensions.join(QLatin1Char(',')).toUtf8());
            request.setRawHeader("Accept-Encoding", "identity");
            request.setRawHeader("Accept", r->nonStreaming ? "application/json" : "text/event-stream, application/json");
            request.setTransferTimeout(0); // The deadline timer owns quiet/partial response semantics.
            // This exception is limited to explicit, credential-free local development.
            if (url.scheme() == QLatin1String("http") && url.host() == QLatin1String("localhost")) {
                auto dial = url; dial.setHost(QStringLiteral("127.0.0.1")); request.setUrl(dial);
                request.setRawHeader("Host", url.authority().toUtf8());
            }
            if (r->output.lane != Discovery && options.bearerToken) {
                const auto token = options.bearerToken(origin(url));
                if (!current(r)) return;
                if (expired(r)) { fault(r,Network,int(QNetworkReply::TimeoutError),QStringLiteral("Request timed out")); return; }
                bool valid = token.size() <= 8192 && !token.startsWith('=');
                bool padding = false;
                for (const auto c : token) {
                    if (c == '=') { padding = true; continue; }
                    valid = valid && !padding && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                        || (c >= '0' && c <= '9') || QByteArray("-._~+/").contains(c));
                }
                if (!valid) { fault(r, Binding, 0, QStringLiteral("Invalid bearer credential")); return; }
                const auto identity = QCryptographicHash::hash(token, QCryptographicHash::Sha256);
                if (!principal.isEmpty() && principal != identity) {
                    end(AuthRequired, Binding, 0, QStringLiteral("Credential identity changed; reopen required")); return;
                }
                principal = identity;
                if (card.requiresBearer && token.isEmpty()) { fault(r, Binding, 0, QStringLiteral("Bearer credential required")); return; }
                if (!token.isEmpty()) request.setRawHeader("Authorization", "Bearer " + token);
            }
            QByteArray body;
            if (r->output.lane == Control || r->pollRequest) {
                QJsonObject params{{QStringLiteral("id"), r->pollRequest ? r->decoder->taskId() : r->output.task}};
                if (state == Observing) params.insert(QStringLiteral("historyLength"), 0);
                if (modern && !card.tenant.isEmpty()) params.insert(QStringLiteral("tenant"), card.tenant);
                body = encode({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), r->id},
                    {QStringLiteral("method"), (r->pollRequest || state == Observing) ? (modern ? QStringLiteral("GetTask") : QStringLiteral("tasks/get"))
                        : (modern ? QStringLiteral("CancelTask") : QStringLiteral("tasks/cancel"))},
                    {QStringLiteral("params"), params}});
            } else if (r->output.lane != Discovery) {
                auto offer = makeOffer(card, processor.getRendererCapabilities(true), options.approvedInlineCatalogs,
                    r->output.ui, options.offerUnadvertisedA2ui, limits);
                conversationUi = conversationUi || offer.ui;
                offer.conversationUi = conversationUi;
                if (offer.advertised && offer.ui) request.setRawHeader(modern ? "A2A-Extensions" : "X-A2A-Extensions", extensionUri().toUtf8());
                body = makeRequest(r->id, r->output.messageId, context, r->output.parts, offer,
                    conversationUi ? peer->rendererDataModel() : std::nullopt, r->output.task, limits, card.wireVersion, card.tenant, !r->nonStreaming);
                r->ledger = ledger;
                r->decoder = std::make_unique<EventDecoder>(context, offer.ui, *r->ledger, limits, card.wireVersion);
            }
            if (body.size() > limits.outgoingBytes || body.size() + 256 > limits.pendingBytes - pending())
                throw CodecError(Error::Limit);
            r->output.charge -= r->sentBytes;
            r->sentBytes = body.size(); r->output.charge += r->sentBytes;
            if (r->nonStreaming) {
                if (body.size() > limits.exchangeBytes-r->exchangeBytes) throw CodecError(Error::Limit);
                r->exchangeBytes += body.size();
            }
            if (r->output.lane == Primary && !changeState(Streaming, epoch)) return;
            if (!current(r)) return;
            if (r->output.lane == Discovery) r->reply = network->get(request);
            else {
                request.setAttribute(QNetworkRequest::DoNotBufferUploadDataAttribute, true);
                request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
                request.setHeader(QNetworkRequest::ContentLengthHeader, body.size());
                auto *upload = new Upload(std::move(body), owner);
                r->reply = network->post(request, upload); upload->setParent(r->reply);
            }
            r->reply->setReadBufferSize(64 * 1024);
            if (!r->elapsed.isValid()) r->elapsed.start();
            r->responseElapsed.start(); r->idle.start();
            const auto weak = weak_from_this();
            QObject::connect(r->reply, &QNetworkReply::readyRead, owner, [weak, r, exchange] { if (auto self = weak.lock(); self && r->exchange == exchange) self->postPump(r); });
            QObject::connect(r->reply, &QNetworkReply::metaDataChanged, owner, [weak, r, exchange] { if (auto self = weak.lock(); self && r->exchange == exchange) self->postPump(r); });
            QObject::connect(r->reply, &QNetworkReply::finished, owner, [weak, r, exchange] {
                if (r->exchange != exchange) return;
                r->finished = true; if (auto self = weak.lock()) self->postPump(r);
            });
            if (!r->timer) {
                r->timer = new QTimer(owner); r->timer->setSingleShot(true); r->timer->setTimerType(Qt::PreciseTimer);
                QObject::connect(r->timer,&QTimer::timeout,owner,[weak,r] {
                    const auto self = weak.lock(); if (!self || !self->current(r)) return;
                    if (self->expired(r)) {
                        self->fault(r,Network,int(QNetworkReply::TimeoutError),QStringLiteral("Request timed out")); return;
                    }
                    if (r->pollScheduled && r->elapsed.elapsed() >= r->nextPoll) self->start({},r);
                    else self->arm(r);
                });
            }
            arm(r); postPump(r);
        } catch (const CodecError &error) { fault(r, Binding, int(error.code()), QStringLiteral("Request limit or binding failure")); }
        catch (...) { fault(r, Binding, 0, QStringLiteral("Cannot start request")); }
    }
    void postPump(std::shared_ptr<Request> r)
    {
        if (!current(r) || r->pollScheduled || !r->reply || r->pumping || std::exchange(r->scheduled, true)) return;
        const auto weak = weak_from_this();
        peer->callbacks->post([weak, r] {
            if (auto self = weak.lock(); self && self->current(r)) {
                r->scheduled = false; self->pump(r);
            }
        });
    }
    bool headers(std::shared_ptr<Request> r)
    {
        if (r->headers) return true;
        const auto value = r->reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
        if (!value.isValid()) {
            if (r->finished) fault(r, Network, int(r->reply->error()), QStringLiteral("Network request failed"));
            return false;
        }
        const auto status = value.toInt(); r->httpStatus = status;
        const auto contentEncoding = r->reply->rawHeader("Content-Encoding").trimmed().toLower();
        const auto mime = r->reply->rawHeader("Content-Type").split(';').first().trimmed().toLower();
        const bool errorBody = mime == "application/json" && (r->output.lane == Discovery
            ? status == 400 : status >= 400);
        if ((status < 200 || status >= 300) && !errorBody) {
            fault(r, Http, status, QStringLiteral("HTTP request refused")); return false;
        }
        r->sse = mime == "text/event-stream";
        if ((!contentEncoding.isEmpty() && contentEncoding != "identity")
            || (mime != "application/json" && (!r->sse || r->nonStreaming || r->output.lane == Discovery || r->output.lane == Control))) {
            fault(r, Binding, 0, QStringLiteral("Unsupported response encoding")); return false;
        }
        const auto maximum = r->output.lane == Discovery ? limits.cardBytes : r->sse ? limits.exchangeBytes : limits.jsonBytes;
        bool valid = false;
        const auto length = r->reply->rawHeader("Content-Length").toLongLong(&valid);
        if (valid && (length < 0 || length > maximum)) { fault(r, Binding, int(Error::Limit), QStringLiteral("Response size limit exceeded")); return false; }
        r->headers = true; r->idle.restart(); arm(r); return true;
    }
    void pump(std::shared_ptr<Request> r)
    {
        if (!current(r) || r->pollScheduled || !r->reply || std::exchange(r->pumping, true)) return;
        const auto reset = qScopeGuard([r] { r->pumping = false; });
        try {
            if (!headers(r)) return;
            qsizetype work = 0;
            int items = 0;
            while (current(r) && items < 32 && work < 64 * 1024) {
                if (r->decoded) {
                    auto &event = *r->decoded;
                    if (r->item < event.items.size()) {
                        auto item = std::move(event.items[r->item++]); ++items;
                        deliver(r, std::move(item)); continue;
                    }
                    const auto eventCopy = std::move(*r->decoded); r->decoded.reset();
                    status(r, eventCopy);
                    if (!current(r)) return;
                    if (r->final) { complete(r); return; }
                    continue;
                }
                if (!r->event.isEmpty()) {
                    auto bytes = std::exchange(r->event, {}); ++items; r->parsed = true;
                    auto reply = decodeReply(bytes, r->id, r->sse, limits, card.wireVersion,
                        r->output.lane == Control || r->pollRequest ? ReplyShape::Task
                            : r->nonStreaming ? ReplyShape::Send : ReplyShape::Stream);
                    if (reply.errorCode) { fault(r, JsonRpc, *reply.errorCode, QStringLiteral("JSON-RPC request failed")); return; }
                    if (r->httpStatus >= 400) { fault(r, Http, r->httpStatus, QStringLiteral("HTTP request refused")); return; }
                    if (r->output.lane == Control) { controlReply(r, std::move(reply.result)); return; }
                    r->decoded = r->nonStreaming ? r->decoder->decodeSnapshot(std::move(reply.result),r->pollRequest)
                        : r->decoder->decode(std::move(reply.result)); r->item = 0;
                    if (r->output.lane == Primary && !r->decoded->taskId.isEmpty() && task != r->decoded->taskId) {
                        if (!r->output.task.isEmpty() && r->output.task != r->decoded->taskId) throw CodecError(Error::IdentityConflict);
                        setTask(r->decoded->taskId); emit owner->taskChanged();
                        if (!current(r)) return;
                    }
                    if (pending() > limits.pendingBytes) throw CodecError(Error::Limit);
                    continue;
                }
                if (r->offset < r->chunk.size()) {
                    if (r->sse) {
                        // Stop at an event boundary so callbacks cannot accumulate an unbounded batch.
                        while (r->offset < r->chunk.size() && r->event.isEmpty() && work < 64 * 1024) {
                            const QByteArrayView byte(r->chunk.constData() + r->offset++, 1); ++work;
                            r->stream.feed(byte, [r](SseEvent event) { r->event = std::move(event.data); });
                        }
                    } else {
                        r->body.append(r->chunk.sliced(r->offset)); work += r->chunk.size() - r->offset; r->offset = r->chunk.size();
                    }
                    continue;
                }
                r->chunk.clear(); r->offset = 0;
                if (r->reply->bytesAvailable()) {
                    const auto maximum = r->output.lane == Discovery ? limits.cardBytes : r->sse ? limits.exchangeBytes : limits.jsonBytes;
                    const auto count = qMin<qint64>(64 * 1024, r->reply->bytesAvailable());
                    if (count > maximum - r->received || count > limits.pendingBytes - pending()) throw CodecError(Error::Limit);
                    if (r->nonStreaming && count > limits.exchangeBytes-r->exchangeBytes) throw CodecError(Error::Limit);
                    r->chunk = r->reply->read(count); r->received += r->chunk.size();
                    if (r->nonStreaming) r->exchangeBytes += r->chunk.size();
                    r->idle.restart(); arm(r); continue;
                }
                if (!r->finished) return;
                const auto networkError = r->reply->error();
                // Qt also reports HTTP content/server statuses through error().
                const bool httpError = r->httpStatus >= 400 && int(networkError) >= 200;
                if (networkError != QNetworkReply::NoError && !httpError) {
                    fault(r, Network, int(networkError), QStringLiteral("Network request interrupted")); return;
                }
                if (r->output.lane == Discovery) { discovered(r); return; }
                if (!r->sse && !r->parsed) {
                    if (r->body.isEmpty()) throw CodecError(Error::Malformed);
                    r->event = std::exchange(r->body, {}); continue;
                }
                r->stream.finish();
                if (r->decoder->completeAtEof()) complete(r);
                else if (r->nonStreaming && !r->decoder->taskId().isEmpty()) poll(r);
                else fault(r, Network, 0, QStringLiteral("Incomplete response stream"));
                return;
            }
        } catch (const CodecError &error) {
            if (r->httpStatus >= 400) fault(r, Http, r->httpStatus, QStringLiteral("HTTP request refused"));
            else fault(r, Binding, int(error.code()), error.code() == Error::UnsupportedBinding
                ? QStringLiteral("Unsupported A2A binding or security policy; REST and gRPC are not supported")
                : error.code() == Error::UnsupportedVersion ? QStringLiteral("No supported A2A protocol version")
                : error.code() == Error::UnsupportedExtension ? QStringLiteral("Unsupported required A2A extension")
                : QStringLiteral("Invalid or oversized response"));
        }
        catch (...) { fault(r, Binding, 0, QStringLiteral("Response processing failed")); }
        // The current pump owns r->pumping until it returns.
        if (current(r)) {
            const auto weak = weak_from_this();
            QTimer::singleShot(0, owner, [weak, r] { if (auto self = weak.lock()) self->postPump(r); });
        }
    }
    void discovered(std::shared_ptr<Request> r)
    {
        // Only an explicit protocol-version error permits a single read-only retry.
        // TLS, HTTP authentication, malformed cards and endpoint refusals never do.
        if (const auto error = decodeCardError(r->body, limits)) {
            if (*error == -32009 && !discoveryLegacy) {
                detach(r); discoveryLegacy = true;
                Output out; out.lane = Discovery; start(std::move(out)); return;
            }
            fault(r, JsonRpc, *error, QStringLiteral("Agent card version refused")); return;
        }
        if (r->httpStatus >= 400) { fault(r, Http, r->httpStatus, QStringLiteral("HTTP discovery refused")); return; }
        auto decoded = decodeCard(r->body, limits, [this](const QUrl &url) {
            return allowedUrl(url, options.allowLoopbackHttp) && origin(url) == origin(options.cardUrl);
        });
        if (!allowedUrl(decoded.endpoint, options.allowLoopbackHttp) || origin(decoded.endpoint) != origin(options.cardUrl))
            throw CodecError(Error::UnsupportedBinding);
        if (decoded.requiresBearer && (!options.bearerToken || decoded.endpoint.scheme() != QLatin1String("https")))
            throw CodecError(Error::UnsupportedBinding);
        card = std::move(decoded); detach(r);
        changeState(Ready, r->epoch);
    }
    void deliver(std::shared_ptr<Request> r, Item item)
    {
        if (!current(r)) return;
        if (item.kind == Item::Text) {
            if (r->output.lane == Primary) emit owner->textReceived(r->output.turn, item.text);
            return;
        }
        if (item.kind == Item::UnrequestedUi) {
            if (!std::exchange(r->reportedUnrequestedUi, true))
                emit owner->failure(r->output.turn, Binding, int(Error::UnsupportedBinding), QStringLiteral("Ignored A2UI data because UI was not offered"));
            return;
        }
        if (item.kind == Item::InvalidItem) {
            emit owner->failure(r->output.turn, Binding, 0, QStringLiteral("Invalid A2UI item")); return;
        }
        const auto response = item.envelope.value(QStringLiteral("agentFunctionResponse")).toObject();
        if (r->output.lane != Primary) {
            if (r->output.lane != Forward || response.isEmpty()
                || response.value(QStringLiteral("functionCallId")) != r->output.call)
                throw CodecError(Error::UnsupportedBinding);
            if (!detail::ProcessorAccess::isCurrent(processor, r->output.ticket)) return;
        } else if (!response.isEmpty()) {
            // A response belongs to the exact invocation admitted on its forward request.
            return;
        }
        const auto call = item.envelope.value(QStringLiteral("callRendererFunction")).toObject();
        if (!call.isEmpty()) incomingCalls.insert(call.value(QStringLiteral("functionCallId")).toString(), r->decoder->taskId());
        if (r->output.lane == Primary) {
            for (const auto &operation : {QStringLiteral("createSurface"), QStringLiteral("updateComponents"), QStringLiteral("updateDataModel")}) {
                const auto surface = item.envelope.value(operation).toObject().value(QStringLiteral("surfaceId")).toString();
                if (!surface.isEmpty()) r->touched.insert(surface);
            }
        }
        const auto callbacks = peer->callbacks;
        ++callbacks->depth;
        const auto leave = qScopeGuard([callbacks] { callbacks->leave(); });
        try { detail::ProcessorAccess::processPeerBytes(processor, encode(std::move(item.envelope))); }
        catch (const A2uiError &) {
            if (current(r)) emit owner->failure(r->output.turn, Core, 0, QStringLiteral("A2UI item refused"));
        }
    }
    void status(std::shared_ptr<Request> r, const Event &event)
    {
        if (r->output.lane != Primary) { r->final = event.finishesTurn; return; }
        if (!event.taskId.isEmpty() && event.taskId != task) {
            if (!r->output.task.isEmpty() && event.taskId != r->output.task) throw CodecError(Error::IdentityConflict);
            setTask(event.taskId); emit owner->taskChanged(); if (!current(r)) return;
        }
        if (!event.state.isEmpty()) {
            r->final = event.finishesTurn;
            r->output.state = event.state;
            emit owner->taskStatus(task, event.wireState);
            if (!current(r)) return;
            if (event.state == QLatin1String("unknown")) { end(Interrupted, Task, 0, QStringLiteral("Task state is unknown")); return; }
        }
    }
    void complete(std::shared_ptr<Request> r)
    {
        if (!current(r)) return;
        if (r->nonStreaming && expired(r)) { fault(r,Network,int(QNetworkReply::TimeoutError),QStringLiteral("Request timed out")); return; }
        const auto out = r->output;
        detach(r);
        if (out.lane != Primary) { schedule(); return; }
        Outcome result = Completed;
        State next = Ready;
        if (out.state == QLatin1String("input-required")) {
            result = NeedsInput; next = InputRequired;
            for (auto it = promptSurfaces.begin(); it != promptSurfaces.end();) {
                if (!it.value() || it.value()->isDisposed()) it = promptSurfaces.erase(it);
                else ++it;
            }
            for (const auto &surface : r->touched)
                if (auto *model = peer->model ? peer->model->surface(surface) : nullptr; model && !model->isDisposed()) promptSurfaces.insert(surface, model);
        }
        else if (out.state == QLatin1String("auth-required")) { result = NeedsAuth; next = AuthRequired; }
        else if (out.state == QLatin1String("failed")) result = TaskFailed;
        else if (out.state == QLatin1String("canceled")) result = Cancelled;
        else if (out.state == QLatin1String("rejected")) result = Rejected;
        if (next != InputRequired) promptSurfaces.clear();
        if (next == Ready) {
            setTask({});
            // A completed turn may have queued another primary request (including
            // Core error feedback). Don't publish an idle state between them.
            if (std::any_of(queue.begin(), queue.end(), [](const Output &queued) { return queued.lane == Primary; }))
                next = Streaming;
        }
        if (!changeState(next, r->epoch)) return;
        emit owner->taskChanged(); if (!current(r->epoch)) return;
        if (result == TaskFailed || result == Rejected) {
            emit owner->failure(out.turn, Task, 0, QStringLiteral("Task did not complete"));
            if (!current(r->epoch)) return;
        }
        emit owner->turnFinished(out.turn, result);
        if (current(r->epoch)) schedule();
    }
    void fault(std::shared_ptr<Request> r, Layer layer, int code, QString reason)
    {
        if (!current(r)) return;
        if (r->output.lane == Control) {
            detach(r);
            if (state == Observing) {
                if ((layer == Http && (code == 401 || code == 403 || code == 404)) || (layer == JsonRpc && code == -32001)) {
                    setTask({}); emit owner->taskChanged(); if (!current(r->epoch)) return;
                }
                if (!changeState(Interrupted, r->epoch)) return;
            }
            if (owner) emit owner->failure({}, layer, code, reason);
            return;
        }
        if (r->output.lane == Forward || r->output.lane == Renderer) {
            if (layer == Binding && (code == int(Error::Limit) || code == int(Error::IdentityConflict))) {
                end(Interrupted, layer, code, std::move(reason)); return;
            }
            const auto epoch = r->epoch; detach(r);
            emit owner->failure({}, layer, code, reason);
            if (current(epoch)) schedule();
            return;
        }
        end(r->output.lane == Discovery ? Failed : Interrupted, layer, code, std::move(reason));
    }
    bool control(bool observe)
    {
        if (!checkDeadlines()) return false;
        if (!owner || stopping || active[Control] || task.isEmpty()) return false;
        if (observe ? state != Interrupted : (state != Streaming && state != InputRequired)) return false;
        const auto epoch = peer->epoch;
        if (observe && !changeState(Observing, epoch)) return false;
        Output out; out.lane = Control; out.task = task; start(std::move(out)); return true;
    }
    void controlReply(std::shared_ptr<Request> r, QJsonObject value)
    {
        // Control responses are status-only; their history and message bodies never enter Core.
        IdentityLedger controlLedger(limits);
        EventDecoder decoder(context, false, controlLedger, limits, card.wireVersion);
        const auto event = decoder.decode(std::move(value), true);
        if (event.kind != Event::Task || event.taskId != r->output.task) throw CodecError(Error::IdentityConflict);
        const bool observation = state == Observing;
        detach(r);
        emit owner->taskStatus(event.taskId, event.wireState);
        if (!current(r->epoch)) return;
        if (observation) {
            if (event.state == QLatin1String("completed") || event.state == QLatin1String("failed")
                || event.state == QLatin1String("canceled") || event.state == QLatin1String("rejected")) {
                setTask({}); emit owner->taskChanged(); if (!current(r->epoch)) return;
            }
            changeState(Interrupted, r->epoch); return;
        }
        if (event.state == QLatin1String("canceled") && task == event.taskId) {
            const auto primary = active[Primary];
            // A continuation names its task before any stream event arrives.
            if (primary && (primary->output.task == event.taskId || primary->decoder->taskId() == event.taskId)) {
                primary->output.state = QStringLiteral("canceled"); complete(primary);
            } else { setTask({}); if (changeState(Ready, r->epoch)) emit owner->taskChanged(); }
        }
    }
};
A2aSession::A2aSession(MessageProcessor &processor, Options options, QObject *parent) : QObject(parent)
{
    Q_ASSERT(thread() == processor.model().thread());
    d = std::make_shared<Private>(*this, processor, std::move(options)); d->attach();
}
A2aSession::~A2aSession()
{
    const auto self = d; self->end(Closed, Binding, 0, {}, false, false); self->owner.clear(); self->peer->revoke(true);
}
A2aSession::State A2aSession::state() const { return d->state; }
QString A2aSession::contextId() const { return d->context; }
QString A2aSession::taskId() const { return d->task; }
void A2aSession::open() { const auto self = d; self->open(); }
QString A2aSession::sendText(QString text, bool ui) { const auto self = d; return self->admit(std::move(text), ui); }
QString A2aSession::replyToInput(QString task, QString text) { const auto self = d; return self->admit(std::move(text), true, std::move(task)); }
bool A2aSession::cancelTask() { const auto self = d; return self->control(false); }
bool A2aSession::observeInterruptedTask() { const auto self = d; return self->control(true); }
void A2aSession::close() { const auto self = d; self->end(Closed); }
}
