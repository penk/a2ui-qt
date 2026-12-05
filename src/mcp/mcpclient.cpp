// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "mcpclient.h"
#include "codec.h"
#include "ledger.h"
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <limits>
#include <cmath>

namespace a2ui::mcp {
using namespace detail;
ClientOptions::ClientOptions()
    : clientInfo{{QStringLiteral("name"), QStringLiteral("a2ui-qt")},
                 {QStringLiteral("version"), QStringLiteral(A2UI_MCP_VERSION)}} {}
namespace {
Error cancelledError() { return {Error::Cancelled, QStringLiteral("Request cancelled locally")}; }
bool validLimits(const Limits &l)
{
    return l.frameBytes > 0 && l.exchangeBytes >= l.frameBytes && l.outgoingBytes > 0
        && l.argumentsBytes > 0 && l.listBytes > 0 && l.toolResultBytes > 0 && l.resourceBytes > 0
        && l.jsonDepth > 0 && l.jsonDepth <= 100 && l.jsonNodes > 0 && l.idBytes >= 64
        && l.identifierBytes > 0 && l.tools > 0 && l.pages > 0 && l.inFlight > 0 && l.queued > 0
        && l.queuedBytes > 0 && l.tombstones > 0 && l.tombstoneBytes > 0 && l.stderrBytes > 0
        && l.openTimeoutMs > 0 && l.probeTimeoutMs > 0 && l.idleTimeoutMs > 0 && l.callTimeoutMs > 0;
}
}
struct McpClient::Private : std::enable_shared_from_this<Private> {
    QPointer<McpClient> owner;
    std::unique_ptr<McpTransport> transport;
    ClientOptions options;
    State state = Closed;
    ServerInfo info;
    QMap<QString, CompiledTool> tools;
    Ledger ledger;
    QStringList queue;
    QList<QMetaObject::Connection> connections;
    QPointer<QTimer> timer;
    QElapsedTimer clock;
    quint64 generation = 0;
    qint64 openingDeadline = 0;
    QString probeId;
    bool pumping = false;
    struct Listing {
        QMap<QString, CompiledTool> tools;
        QSet<QString> cursors;
        qsizetype pages = 0;
        bool opening = false;
    };
    std::shared_ptr<Listing> listing;

    Private(McpClient *o, std::unique_ptr<McpTransport> t, ClientOptions opts)
        : owner(o), transport(std::move(t)), options(std::move(opts)), ledger(options.limits) {}
    bool alive(quint64 epoch) const { return owner && generation == epoch; }
    void arm()
    {
        if (!timer) return;
        qint64 deadline = std::numeric_limits<qint64>::max();
        if (state == Opening || state == Discovering) deadline = openingDeadline;
        if (owner && state != Closed && state != Failed) {
            for (const auto &id : ledger.ids()) {
                const auto entry = ledger.find(id);
                deadline = std::min(deadline, entry->deadline);
                if (entry->idleDeadline) deadline = std::min(deadline, entry->idleDeadline);
            }
        }
        if (!owner || deadline == std::numeric_limits<qint64>::max()) timer->stop();
        else timer->start(int(std::clamp(deadline - clock.elapsed(), qint64(0), qint64(INT_MAX))));
    }
    void setState(State value)
    {
        state = value;
        if (owner) emit owner->stateChanged(value);
        arm();
    }
    void disconnect()
    {
        for (auto connection : connections) QObject::disconnect(connection);
        connections.clear();
    }
    void complete(Completion callback, Reply reply)
    {
        if (!owner || !callback) return;
        try { callback(std::move(reply)); }
        catch (...) {
            if (owner) {
                try { emit owner->errorOccurred({Error::InvalidResult, QStringLiteral("MCP completion failed")}); }
                catch (...) {} // Reporting must not prevent the remaining settlements.
            }
        }
    }
    void stop(Error error, State target, bool report)
    {
        ++generation;
        disconnect();
        if (timer) timer->stop();
        QList<Ledger::Entry> entries;
        for (const auto &id : ledger.ids()) entries.append(std::move(*ledger.take(id)));
        ledger.clear();
        queue.clear();
        probeId.clear();
        listing.reset();
        tools.clear();
        info = {};
        // Disconnect first: transports may emit synchronously while closing.
        if (transport) transport->close();
        const auto epoch = generation;
        setState(target);
        if (alive(epoch) && report) emit owner->errorOccurred(error);
        for (auto &entry : entries) {
            if (!owner) break;
            complete(std::move(entry.completion), {{}, error});
        }
    }
    void fail(Error error) { stop(std::move(error), Failed, true); }
    void deferredFailure(Completion callback, Error error)
    {
        const auto weak = weak_from_this();
        QTimer::singleShot(0, owner, [weak, callback = std::move(callback), error]() mutable {
            if (auto self = weak.lock(); self && self->owner) {
                self->complete(std::move(callback), {{}, error});
                self->pump();
            }
        });
    }
    void notification(QString method, QJsonObject parameters)
    {
        OutboundMessage outgoing;
        outgoing.version = info.version;
        outgoing.method = method;
        outgoing.object = request({}, method, params(info.version, parameters, options.clientInfo));
        transport->send(outgoing);
    }
    void settle(QString id, Reply reply)
    {
        auto entry = ledger.take(id);
        if (!entry) return;
        queue.removeAll(id);
        transport->finish(id);
        const auto epoch = generation;
        complete(std::move(entry->completion), std::move(reply));
        if (alive(epoch)) pump();
    }
    void cancel(QString id, Error error = cancelledError())
    {
        auto entry = ledger.find(id);
        if (!entry) return;
        const bool dispatched = entry->dispatched;
        const auto epoch = generation;
        // The tombstone precedes all reentrant transport callbacks.
        if (dispatched) {
            if (auto failure = ledger.tombstone(id)) { fail(failure); return; }
            // Remove before sending cancellation, so an immediate reply is late.
            auto terminal = ledger.take(id);
            queue.removeAll(id);
            if (transport->kind() != McpTransport::StreamableHttp || info.version == Version::V20251125)
                notification(QStringLiteral("notifications/cancelled"), {{QStringLiteral("requestId"), id}});
            if (alive(epoch)) transport->cancel(id);
            // Notification dispatch may reenter close/fail. This request was
            // already removed, so it still owns its one local settlement.
            complete(std::move(terminal->completion), {{}, error});
            if (alive(epoch)) pump();
        } else {
            settle(id, {{}, error});
        }
    }
    QString enqueue(QString method, QJsonObject parameters, Completion completion,
                    QMap<QByteArray, QByteArray> headers = {}, int timeout = 0, std::function<bool()> admission = {})
    {
        OutboundMessage message;
        message.id = ledger.freshId();
        message.method = method;
        message.version = info.version;
        message.name = parameters.value(method == QLatin1String("resources/read")
                            ? QStringLiteral("uri") : QStringLiteral("name")).toString();
        auto meta = parameters.value(QStringLiteral("_meta")).toObject();
        meta.insert(QStringLiteral("progressToken"),QStringLiteral("progress:")+message.id);
        parameters.insert(QStringLiteral("_meta"),meta);
        message.object = request(message.id, method, params(info.version, parameters, options.clientInfo));
        message.parameterHeaders = std::move(headers);
        if (admission) {
            const auto weak = weak_from_this(); const auto epoch = generation; const auto id = message.id;
            message.beforeDispatch = [weak,epoch,id,admission = std::move(admission)] {
                auto self = weak.lock();
                if (!self || !self->alive(epoch) || !self->ledger.find(id)) return false;
                const bool allowed = admission();
                return allowed && self->alive(epoch) && self->ledger.find(id);
            };
        }
        if (auto error = checkValue(message.object, options.limits, options.limits.outgoingBytes)) {
            deferredFailure(std::move(completion), error);
            return {};
        }
        auto id = message.id;
        const auto size = QJsonDocument(message.object).toJson(QJsonDocument::Compact).size();
        const auto deadline = clock.elapsed() + (timeout ? timeout : options.limits.callTimeoutMs);
        if (auto error = ledger.insert({std::move(message), completion, deadline, size, false})) {
            deferredFailure(std::move(completion), error);
            return {};
        }
        queue.append(id);
        arm();
        return id;
    }
    void pump()
    {
        if (pumping || !owner) return;
        pumping = true;
        const auto epoch = generation;
        while (alive(epoch) && !queue.isEmpty() && ledger.inFlight() < options.limits.inFlight) {
            auto id = queue.takeFirst();
            auto entry = ledger.find(id);
            if (!entry) continue;
            const auto admission = entry->message.beforeDispatch;
            if (admission) {
                bool allowed = false;
                try { allowed = admission(); } catch (...) {}
                if (!alive(epoch)) break;
                entry = ledger.find(id);
                if (!entry) continue;
                if (!allowed) { settle(id,{{},cancelledError()}); continue; }
            }
            entry->dispatched = true;
            // Copy before send: a synchronous transport error can remove entry.
            const auto message = entry->message;
            transport->send(message);
        }
        pumping = false;
        arm();
        if (owner && generation != epoch) pump();
    }
    void beginDiscovery(bool legacy)
    {
        info.version = legacy ? Version::V20251125 : Version::V20260728;
        const auto epoch = generation;
        const auto weak = weak_from_this();
        QJsonObject parameters;
        if (legacy) parameters = {{QStringLiteral("protocolVersion"), versionString(info.version)},
            {QStringLiteral("clientInfo"), options.clientInfo}, {QStringLiteral("capabilities"), QJsonObject{}}};
        const auto method = legacy ? QStringLiteral("initialize") : QStringLiteral("server/discover");
        probeId = enqueue(method, parameters, [weak, epoch, legacy](Reply reply) {
            auto self = weak.lock();
            if (!self || !self->alive(epoch)) return;
            self->probeId.clear();
            if (!reply.ok()) {
                const bool fallback = !legacy && self->options.version == Version::Auto
                    && ((self->transport->kind() != McpTransport::StreamableHttp
                         && ((reply.error.code == Error::RemoteError && !modernError(reply.error.remoteCode))
                             || reply.error.code == Error::Timeout))
                        || reply.error.code == Error::LegacyDiscovery);
                if (fallback) { self->beginDiscovery(true); return; }
                if (reply.error.code == Error::LegacyDiscovery)
                    reply.error = {Error::HttpError,QStringLiteral("MCP discovery refused"),
                        reply.error.remoteCode,reply.error.httpStatus};
                self->fail(reply.error);
                return;
            }
            ServerInfo info;
            if (auto error = discovery(reply.result, self->info.version, info)) { self->fail(error); return; }
            self->info = std::move(info);
            if (legacy) self->notification(QStringLiteral("notifications/initialized"), {});
            if (!self->alive(epoch)) return;
            if (self->info.capabilities.contains(QStringLiteral("tools"))) self->startListing(true);
            else self->setState(Ready);
        }, {}, (!legacy && transport->kind() != McpTransport::StreamableHttp
                    ? std::min(options.limits.probeTimeoutMs, options.limits.openTimeoutMs)
                    : options.limits.openTimeoutMs));
        pump();
    }
    bool startListing(bool opening)
    {
        if (listing || !info.capabilities.contains(QStringLiteral("tools"))) return false;
        auto job = std::make_shared<Listing>();
        job->opening = opening;
        listing = job;
        fetchPage(job, {});
        return true;
    }
    void fetchPage(const std::shared_ptr<Listing> &job, QString cursor)
    {
        if (++job->pages > options.limits.pages) { fail({Error::LimitExceeded, QStringLiteral("Too many tools/list pages")}); return; }
        QJsonObject parameters;
        if (!cursor.isEmpty()) parameters.insert(QStringLiteral("cursor"), cursor);
        auto weak = weak_from_this();
        const auto epoch = generation;
        enqueue(QStringLiteral("tools/list"), parameters, [weak, epoch, job](Reply reply) {
            auto self = weak.lock();
            if (!self || !self->alive(epoch) || self->listing != job) return;
            if (!reply.ok()) { self->fail(reply.error); return; }
            if (auto error = resultType(reply.result, self->info.version)) { self->fail(error); return; }
            if (auto error = cacheable(reply.result, self->info.version)) { self->fail(error); return; }
            if (auto error = checkValue(reply.result, self->options.limits, self->options.limits.listBytes)) {
                self->fail(error); return;
            }
            if (!reply.result.value(QStringLiteral("tools")).isArray()) {
                self->fail({Error::InvalidMessage, QStringLiteral("Missing tools array")}); return;
            }
            for (auto value : reply.result.value(QStringLiteral("tools")).toArray()) {
                CompiledTool compiled;
                if (auto error = tool(value, self->info.version, self->options.limits, compiled)) {
                    self->fail(error); return;
                }
                if (job->tools.contains(compiled.tool.name) || job->tools.size() >= self->options.limits.tools) {
                    self->fail({Error::LimitExceeded, QStringLiteral("Duplicate tool or tool count exceeded")}); return;
                }
                job->tools.insert(compiled.tool.name, std::move(compiled));
            }
            const auto next = reply.result.value(QStringLiteral("nextCursor"));
            if (!next.isUndefined() && (!next.isString() || next.toString().isEmpty()
                || next.toString().toUtf8().size() > self->options.limits.identifierBytes
                || job->cursors.contains(next.toString()))) {
                self->fail({Error::InvalidMessage, QStringLiteral("Invalid or repeated tools/list cursor")}); return;
            }
            if (!next.isUndefined()) {
                job->cursors.insert(next.toString());
                self->fetchPage(job, next.toString());
                return;
            }
            self->tools = std::move(job->tools);
            self->listing.reset();
            emit self->owner->toolsChanged();
            if (self->alive(epoch) && job->opening) self->setState(Ready);
        });
        pump();
    }
    bool expired(const Ledger::Entry &entry, qint64 now) const
    { return now >= entry.deadline || (entry.idleDeadline && now >= entry.idleDeadline); }
    void progress(const QJsonObject &parameters, const QString &exchange)
    {
        const auto token = parameters.value(QStringLiteral("progressToken"));
        if (!token.isString() || !token.toString().startsWith(QLatin1String("progress:"))) return;
        const auto id = token.toString().mid(9);
        auto entry = ledger.find(id);
        if (!entry || !entry->dispatched || (!exchange.isEmpty() && exchange != id)) return;
        const auto now = clock.elapsed();
        if (expired(*entry,now)) { cancel(id,{Error::Timeout,QStringLiteral("MCP request timed out")}); return; }
        const auto value = parameters.value(QStringLiteral("progress"));
        const auto total = parameters.value(QStringLiteral("total"));
        if (!value.isDouble() || !std::isfinite(value.toDouble()) || value.toDouble() < 0
            || value.toDouble() <= entry->progress
            || (!total.isUndefined() && (!total.isDouble() || !std::isfinite(total.toDouble()) || total.toDouble() < value.toDouble()))) return;
        // At most ten accepted updates per second per live request. Ignored
        // updates neither refresh idle time nor extend the absolute deadline.
        if (entry->lastProgress >= 0 && now-entry->lastProgress < 100) return;
        entry->progress = value.toDouble();
        entry->lastProgress = now;
        entry->idleDeadline = now+options.limits.idleTimeoutMs;
        arm();
    }
    void receive(QByteArray json, QString exchange)
    {
        Message message;
        if (auto error = parse(json, options.limits, message)) { fail(error); return; }
        if (message.kind == Message::Request) {
            if (info.version == Version::V20260728) {
                fail({Error::InvalidMessage, QStringLiteral("Modern server initiated a request")}); return;
            }
            QJsonObject response{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), message.id}};
            if (message.method == QLatin1String("ping")) response.insert(QStringLiteral("result"), QJsonObject{});
            else response.insert(QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), -32601},
                                 {QStringLiteral("message"), QStringLiteral("Method not supported")}});
            OutboundMessage outgoing;
            outgoing.version = info.version;
            outgoing.object = response;
            transport->send(outgoing);
            return;
        }
        if (message.kind == Message::Notification) {
            // Progress only refreshes the matching live request's idle deadline.
            if (message.method == QLatin1String("notifications/progress")) { progress(message.params,exchange); return; }
            // Notifications never execute code, satisfy a request or mutate UI.
            if (info.version == Version::V20251125 && message.method == QLatin1String("notifications/resources/updated")) {
                const auto uri = message.params.value(QStringLiteral("uri"));
                if (uri.isString() && uri.toString().toUtf8().size() <= options.limits.identifierBytes)
                    emit owner->resourceUpdated(uri.toString());
                return;
            }
            if (message.method == QLatin1String("notifications/tools/list_changed") && state == Ready && !listing) {
                tools.clear();
                const auto epoch = generation;
                emit owner->toolsChanged();
                if (alive(epoch)) startListing(false);
            }
            return;
        }
        // All our request IDs are strings. Numeric equivalents never match.
        if (!message.id.isString() || (!exchange.isEmpty() && message.id.toString() != exchange)) {
            fail({Error::InvalidMessage, QStringLiteral("Response id does not match request")}); return;
        }
        const auto id = message.id.toString();
        if (ledger.cancelled(id)) return;
        auto entry = ledger.find(id);
        if (!entry || !entry->dispatched) {
            fail({Error::InvalidMessage, QStringLiteral("Unknown or duplicate response id")}); return;
        }
        if (expired(*entry,clock.elapsed())) { cancel(id,{Error::Timeout,QStringLiteral("MCP request timed out")}); return; }
        if (message.error.remoteCode == -32020) {
            fail({Error::HeaderMismatch, QStringLiteral("Server rejected mirrored headers"), -32020}); return;
        }
        settle(id, {message.result, message.error});
    }
    void tick()
    {
        const auto epoch = generation;
        const auto now = clock.elapsed();
        if ((state == Opening || state == Discovering) && now >= openingDeadline) {
            fail({Error::Timeout, QStringLiteral("MCP opening timed out")}); return;
        }
        for (const auto &id : ledger.ids()) {
            const auto entry = ledger.find(id);
            if (entry && expired(*entry,now)) {
                // Discovery probe timeout allows the single stdio fallback.
                cancel(id, {Error::Timeout, QStringLiteral("MCP request timed out")});
                if (!alive(epoch)) break;
            }
        }
        arm();
    }
};

McpClient::McpClient(std::unique_ptr<McpTransport> transport, ClientOptions options, QObject *parent)
    : QObject(parent), d(std::make_shared<Private>(this, std::move(transport), std::move(options)))
{
    d->timer = new QTimer(this);
    d->timer->setSingleShot(true);
    d->timer->setTimerType(Qt::PreciseTimer);
    auto weak = std::weak_ptr<Private>(d);
    connect(d->timer, &QTimer::timeout, this, [weak] { if (auto self = weak.lock()) self->tick(); });
}
McpClient::~McpClient()
{
    auto self = d;
    self->owner.clear();
    self->stop(cancelledError(), Closed, false);
}
void McpClient::open()
{
    auto self = d;
    Q_ASSERT(thread() == QThread::currentThread());
    if (self->state != Closed && self->state != Failed) return;
    if (!self->transport || self->transport->parent() || self->transport->thread() != thread()
        || !validLimits(self->options.limits)
        || !self->options.clientInfo.value(QStringLiteral("name")).isString()
        || !self->options.clientInfo.value(QStringLiteral("version")).isString()
        || (self->options.version != Version::Auto && self->options.version != Version::V20260728
            && self->options.version != Version::V20251125)) {
        self->fail({Error::InvalidOptions, QStringLiteral("Invalid MCP client options or transport ownership")}); return;
    }
    if (self->transport->kind() == McpTransport::LegacySse && self->options.version == Version::V20260728) {
        self->fail({Error::UnsupportedVersion,QStringLiteral("Legacy SSE requires MCP 2025-11-25")}); return;
    }
    ++self->generation;
    self->ledger.clear();
    self->clock.start();
    self->openingDeadline = self->options.limits.openTimeoutMs;
    const auto epoch = self->generation;
    auto weak = std::weak_ptr<Private>(self);
    auto transport = self->transport.get();
    self->connections.append(connect(transport, &McpTransport::opened, this, [weak, epoch] {
        if (auto self = weak.lock(); self && self->alive(epoch)) {
            self->setState(Discovering);
            if (self->alive(epoch)) self->beginDiscovery(self->options.version == Version::V20251125 || self->transport->kind() == McpTransport::LegacySse);
        }
    }));
    self->connections.append(connect(transport, &McpTransport::received, this, [weak, epoch](QByteArray data, QString id) {
        if (auto self = weak.lock(); self && self->alive(epoch)) self->receive(std::move(data), std::move(id));
    }));
    self->connections.append(connect(transport, &McpTransport::requestFailed, this, [weak, epoch](QString id, Error error) {
        if (auto self = weak.lock(); self && self->alive(epoch)) {
            // Legacy replies share the GET stream: retain cancellation identity
            // even when a POST or transport deadline ended this request first.
            if (self->transport->kind() == McpTransport::LegacySse) self->cancel(id,error);
            else self->settle(id, {{}, error});
        }
    }));
    self->connections.append(connect(transport, &McpTransport::failed, this, [weak, epoch](Error error) {
        if (auto self = weak.lock(); self && self->alive(epoch)) self->fail(error);
    }));
    self->connections.append(connect(transport, &McpTransport::closed, this, [weak, epoch] {
        if (auto self = weak.lock(); self && self->alive(epoch))
            self->fail({Error::Interrupted, QStringLiteral("MCP transport closed")});
    }));
    self->setState(Opening);
    if (self->alive(epoch)) transport->open();
}
void McpClient::close() { auto self = d; self->stop(cancelledError(), Closed, false); }
McpClient::State McpClient::state() const { return d->state; }
ServerInfo McpClient::serverInfo() const { return d->info; }
QList<Tool> McpClient::tools() const
{
    QList<Tool> out;
    for (const auto &compiled : d->tools) out.append(compiled.tool);
    return out;
}
qsizetype McpClient::pendingRequests() const { return d->ledger.pending(); }
bool McpClient::refreshTools() { auto self = d; return self->state == Ready && self->startListing(false); }
RequestHandle McpClient::callTool(QString name, QJsonObject args, Completion completion, std::function<bool()> admission)
{
    auto self = d;
    if (self->state != Ready || !self->info.capabilities.contains(QStringLiteral("tools"))) {
        self->deferredFailure(std::move(completion), {Error::NotReady, QStringLiteral("Tools are not available")}); return {};
    }
    auto it = self->tools.constFind(name);
    if (it == self->tools.cend()) {
        self->deferredFailure(std::move(completion), {Error::InvalidArguments, QStringLiteral("Unknown tool")}); return {};
    }
    QMap<QByteArray, QByteArray> headers;
    if (auto error = arguments(it.value(), args, self->options.limits, headers)) {
        self->deferredFailure(std::move(completion), error); return {};
    }
    const auto tool = it.value();
    const auto epoch = self->generation;
    const auto weak = std::weak_ptr<Private>(self);
    auto id = self->enqueue(QStringLiteral("tools/call"), {{QStringLiteral("name"), name}, {QStringLiteral("arguments"), args}},
        [weak, epoch, tool, completion = std::move(completion)](Reply reply) {
            auto self = weak.lock();
            if (!self || !self->owner) return;
            // stop() also settles outstanding calls after advancing generation.
            if (reply.ok() && self->alive(epoch)) reply.error = toolResult(tool, reply.result, self->info.version, self->options.limits);
            if (completion) completion(std::move(reply));
        }, headers, 0, std::move(admission));
    self->pump();
    return RequestHandle([weak, epoch, id] {
        if (auto self = weak.lock(); self && self->alive(epoch)) self->cancel(id);
    });
}
RequestHandle McpClient::readResource(QString uri, Completion completion, std::function<bool()> admission)
{
    auto self = d;
    if (self->state != Ready || !self->info.capabilities.contains(QStringLiteral("resources"))) {
        self->deferredFailure(std::move(completion), {Error::NotReady, QStringLiteral("Resources are not available")}); return {};
    }
    if (uri.isEmpty() || uri.toUtf8().size() > self->options.limits.identifierBytes) {
        self->deferredFailure(std::move(completion), {Error::InvalidArguments, QStringLiteral("Invalid resource identifier")}); return {};
    }
    const auto epoch = self->generation;
    auto weak = std::weak_ptr<Private>(self);
    auto id = self->enqueue(QStringLiteral("resources/read"), {{QStringLiteral("uri"), uri}}, std::move(completion), {}, 0, std::move(admission));
    self->pump();
    return RequestHandle([weak, epoch, id] {
        if (auto self = weak.lock(); self && self->alive(epoch)) self->cancel(id);
    });
}
Error McpClient::decodeResources(const Reply &reply, Version version, QList<ResourceContent> &contents, Limits limits)
{
    return reply.error ? reply.error : resources(reply.result, version, limits, contents);
}
}
