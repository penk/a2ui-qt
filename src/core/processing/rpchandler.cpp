// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "rpchandler.h"
#include "invocationticket.h"
#include "messageprocessor.h"
#include <core/datamodel/datacontext.h>
#include <core/common/identifier.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <cmath>
#include <map>
#include <deque>

namespace a2ui {
QString rpcErrorCode(RpcErrorCode code)
{
    switch (code) {
#define RPC_CODE(name) case RpcErrorCode::name: return QStringLiteral(#name)
    RPC_CODE(INVALID_FUNCTION_CALL); RPC_CODE(EXECUTION_ERROR); RPC_CODE(TIMEOUT);
    RPC_CODE(DUPLICATE); RPC_CODE(CANCELLED); RPC_CODE(DISPOSED); RPC_CODE(NO_LISTENER);
#undef RPC_CODE
    }
    Q_UNREACHABLE_RETURN(QString{});
}
qsizetype rpcJsonBytes(QJsonValue value, qsizetype maximumBytes, int maximumDepth)
{
    qsizetype visits = 0, estimate = 0;
    const auto unicode = [](QStringView text) {
        for (qsizetype i = 0; i < text.size(); ++i) {
            if (text[i].isHighSurrogate()) { if (++i == text.size() || !text[i].isLowSurrogate()) throw A2uiExpressionError(QStringLiteral("RPC value has invalid Unicode")); }
            else if (text[i].isLowSurrogate()) throw A2uiExpressionError(QStringLiteral("RPC value has invalid Unicode"));
        }
    };
    const auto inspect = [&](auto &&self, QJsonValue item, int depth) -> void {
        if (depth > maximumDepth || ++visits > limits::EvaluationVisits)
            throw RpcLimitError(QStringLiteral("RPC JSON depth/work limit exceeded"));
        if (item.isUndefined() || (item.isDouble() && !std::isfinite(item.toDouble())))
            throw A2uiExpressionError(QStringLiteral("RPC value has no faithful JSON representation"));
        if (item.isString()) unicode(item.toString());
        estimate += item.isString() ? item.toString().toUtf8().size() : 1;
        if (estimate > maximumBytes) throw RpcLimitError(QStringLiteral("RPC value byte limit exceeded"));
        if (item.isArray()) for (const auto &child : item.toArray()) self(self, child, depth + 1);
        else if (item.isObject()) {
            const auto object = item.toObject();
            for (auto it = object.begin(); it != object.end(); ++it) {
                unicode(it.key()); estimate += it.key().toUtf8().size();
                self(self, it.value(), depth + 1);
            }
        }
    };
    inspect(inspect, value, 0);
    const auto bytes = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact).size() - 2;
    if (bytes > maximumBytes) throw RpcLimitError(QStringLiteral("RPC value byte limit exceeded"));
    return bytes;
}
struct RpcHandler::State : std::enable_shared_from_this<State> {
    struct Pending {
        QString surface;
        std::shared_ptr<const int> identity;
        RpcCompletion complete;
        RpcHandle timer;
        qsizetype bytes = 0;
        std::shared_ptr<RpcResult> response;
    };
    std::map<QString, Pending> pending;
    QHash<QString, qsizetype> counts, requestBytes;
    RpcScheduler schedule;
    std::chrono::milliseconds timeout;
    std::function<void(QJsonObject, std::weak_ptr<SurfaceLifetime>)> listener;
    std::function<std::weak_ptr<SurfaceLifetime>(QStringView)> surfaceLookup;
    std::function<bool(std::weak_ptr<SurfaceLifetime>)> surfaceAdmission;
    struct Job {
        std::function<void()> run;
        bool terminal = false;
    };
    std::deque<Job> jobs;
    bool disposed = false, draining = false, terminalLimitReported = false;
    RpcHandle continuation;
    bool continuationPending = false;
    quint64 continuationId = 0;
    quint64 generation = 0;
    qsizetype bytes = 0;
    qsizetype holds = 0;
    static RpcResult failure(QString id, RpcErrorCode code, QString message) {
        RpcResult r; r.functionCallId = std::move(id);
        r.error = A2uiErrorInfo{QStringLiteral("RpcError"), rpcErrorCode(code), std::move(message), {}, r.functionCallId, {}, {}};
        return r;
    }
    static RpcResult limitFailure(QString id, QString message) {
        auto r = failure(std::move(id), RpcErrorCode::EXECUTION_ERROR, std::move(message));
        r.error->category = QStringLiteral("ExpressionError"); r.error->code = QStringLiteral("EXPRESSION_ERROR"); r.limitExceeded = true; return r;
    }
    void drain() {
        const auto self = shared_from_this();
        if (draining || holds) return;
        draining = true;
        std::exception_ptr first;
        qsizetype waves = 0;
        while (!disposed && !jobs.empty() && waves++ < limits::DrainWaves) {
            auto wave = std::exchange(jobs, {});
            for (auto &job : wave) {
                try {
                    job.run();
                } catch (...) {
                    if (!first) first = std::current_exception();
                }
            }
        }
        if (disposed) flushTerminalJobs(self);
        draining = false;
        if (!jobs.empty() && !continuationPending) {
            const auto weak = weak_from_this();
            const auto ticket = ++continuationId;
            continuationPending = true;
            const auto resume = [weak, ticket] {
                const auto state = weak.lock();
                if (!state || !state->continuationPending || state->continuationId != ticket) return;
                state->continuationPending = false;
                auto previous = std::move(state->continuation);
                previous.reset();
                try {
                    state->drain();
                } catch (...) {
                    qWarning("A2UI RPC delivery failed");
                }
            };
            RpcHandle next;
            try {
                next = schedule(std::chrono::milliseconds(0), resume);
            } catch (...) {
                // A failed injected scheduler must not strand a finite queue.
                // Use the owning thread's dispatcher when one is available.
                try {
                    if (continuationPending && continuationId == ticket)
                        next = defaultRpcScheduler()(std::chrono::milliseconds(0), resume);
                } catch (...) {
                    shutdown(self);
                    if (!first) first = std::current_exception();
                }
            }
            // An inline callback may already have installed its successor.
            if (continuationPending && continuationId == ticket)
                continuation = std::move(next);
        }
        if (first) std::rethrow_exception(first);
    }
    void enqueue(std::function<void()> run, bool terminal = false) {
        jobs.push_back({std::move(run), terminal});
        if (!draining && !holds && !continuationPending) drain();
    }
    static void erase(const std::shared_ptr<State> &state, const QString &id) {
        const auto found = state->pending.find(id);
        if (found == state->pending.end()) return;
        auto p = std::move(found->second); state->pending.erase(found);
        if (--state->counts[p.surface] == 0) state->counts.remove(p.surface);
        state->bytes -= p.bytes;
        if ((state->requestBytes[p.surface] -= p.bytes) == 0) state->requestBytes.remove(p.surface);
        p.timer.reset();
    }
    static void finish(const std::shared_ptr<State> &state, RpcResult result) {
        const auto found = state->pending.find(result.functionCallId);
        if (found == state->pending.end()) return;
        auto callback = std::move(found->second.complete);
        erase(state, result.functionCallId);
        if (callback) {
            auto complete = [callback = std::move(callback), result = std::move(result)]() mutable {
                try { callback(std::move(result)); } catch (...) { qWarning("A2UI RPC completion failed"); }
            };
            state->enqueue(std::move(complete), true);
        }
    }
    static void cancel(const std::shared_ptr<State> &state, std::optional<QStringView> surface = {}) {
        QStringList ids;
        for (const auto &[id, pending] : state->pending) {
            if (!surface || pending.surface == *surface) ids.append(id);
        }
        ++state->holds;
        const auto message = surface ? QStringLiteral("Surface calls cancelled.") : QStringLiteral("Agent calls cancelled.");
        for (const auto &id : ids)
            finish(state, failure(id, RpcErrorCode::CANCELLED, message));
        --state->holds;
        if (!state->holds && !state->draining) state->enqueue([] {});
    }
    static void shutdown(const std::shared_ptr<State> &state) {
        if (std::exchange(state->disposed, true)) return;
        ++state->generation;
        state->continuationPending = false;
        ++state->continuationId;
        auto continuation = std::move(state->continuation);
        auto listener = std::exchange(state->listener, {});
        auto lookup = std::exchange(state->surfaceLookup, {});
        ++state->holds;
        cancel(state);
        continuation.reset();
        --state->holds;
        // An active drain still owns its current wave. Let it finish that wave
        // before delivering cancellations, without scheduling a weak wakeup.
        if (!state->draining) flushTerminalJobs(state);
    }
    static void flushTerminalJobs(const std::shared_ptr<State> &state) {
        ++state->holds;
        qsizetype waves = 0;
        while (!state->jobs.empty() && waves++ < limits::DrainWaves) {
            auto jobs = std::exchange(state->jobs, {});
            for (auto &job : jobs) {
                if (!job.terminal) continue;
                try {
                    job.run();
                } catch (...) {
                    qWarning("A2UI RPC completion failed");
                }
            }
        }
        // All completions owed at shutdown were in the first wave. Only
        // reentrant DISPOSED rejection callbacks can remain: these calls were
        // never accepted. Do not let a retrying host make destruction infinite.
        if (!state->jobs.empty()) {
            state->jobs.clear();
            if (!std::exchange(state->terminalLimitReported, true))
                qWarning("A2UI RPC terminal drain wave limit exceeded; disposed retries stopped");
        }
        --state->holds;
    }
    void deliver(QJsonObject envelope, QString callId = {}, std::shared_ptr<const int> identity = {}, std::weak_ptr<SurfaceLifetime> origin = {}) {
        validateOutbound(envelope);
        const auto peer = generation;
        const auto weak = weak_from_this();
        enqueue([weak, peer, envelope = std::move(envelope), callId, identity, origin] {
            const auto s = weak.lock();
            if (!s || s->disposed || s->generation != peer || !s->listener) return;
            const auto current = [&] {
                const auto found = s->pending.find(callId);
                return found != s->pending.end() && found->second.identity == identity;
            };
            if (identity && !current()) return;
            const auto listener = s->listener;
            try { listener(envelope, origin); }
            catch (...) {
                if (identity && current()) finish(s, failure(callId, RpcErrorCode::EXECUTION_ERROR, QStringLiteral("Outbound listener failed.")));
                else qWarning("A2UI outbound listener failed");
            }
        });
    }
};
RpcHandler::RpcHandler(RpcScheduler scheduler, std::chrono::milliseconds timeout) : m_state(std::make_shared<State>())
{
    if (timeout.count() < 0) throw A2uiStateError(QStringLiteral("Invalid RPC timeout"));
    m_state->schedule = scheduler ? std::move(scheduler) : defaultRpcScheduler(); m_state->timeout = timeout;
}
RpcHandler::~RpcHandler() { dispose(); }
qsizetype RpcHandler::pendingCallCount() const { return qsizetype(m_state->pending.size()); }
qsizetype RpcHandler::pendingRequestBytes() const { return m_state->bytes; }
detail::InvocationTicket RpcHandler::invocationTicket(QStringView id) const
{
    detail::InvocationTicket ticket;
    const auto found = m_state->pending.find(id.toString());
    if (found == m_state->pending.end() || found->second.response || m_state->disposed) return ticket;
    ticket.m_state = m_state;
    ticket.m_identity = found->second.identity;
    ticket.m_id = id.toString();
    ticket.m_epoch = m_state->generation;
    return ticket;
}
bool RpcHandler::isCurrent(const detail::InvocationTicket &ticket) const
{
    if (m_state->disposed || ticket.m_state.lock() != m_state || ticket.m_epoch != m_state->generation) return false;
    const auto identity = ticket.m_identity.lock();
    if (!identity) return false;
    const auto found = m_state->pending.find(ticket.m_id);
    return found != m_state->pending.end() && found->second.identity == identity && !found->second.response;
}
RpcHandle RpcHandler::deferDelivery() {
    const auto state = m_state; ++state->holds;
    return RpcHandle([state] { if (--state->holds == 0 && !state->draining) state->enqueue([] {}); });
}
void RpcHandler::send(QJsonObject envelope, std::weak_ptr<SurfaceLifetime> origin) { const auto state = m_state; state->deliver(std::move(envelope), {}, {}, std::move(origin)); }
void RpcHandler::setSurfaceLookup(std::function<std::weak_ptr<SurfaceLifetime>(QStringView)> lookup) { m_state->surfaceLookup = std::move(lookup); }
void RpcHandler::setSurfaceAdmission(std::function<bool(std::weak_ptr<SurfaceLifetime>)> admission) { m_state->surfaceAdmission = std::move(admission); }
quint64 RpcHandler::peerEpoch() const { return m_state->generation; }
std::function<std::function<bool()>()> RpcHandler::capturePeer() const {
    return [weak = std::weak_ptr<State>(m_state)]() -> std::function<bool()> {
        const auto state = weak.lock();
        const auto peer = state ? state->generation : 0;
        return [weak, peer] {
            const auto state = weak.lock();
            return state && !state->disposed && state->generation == peer;
        };
    };
}
void RpcHandler::setOutboundListener(std::function<void(QJsonObject, std::weak_ptr<SurfaceLifetime>)> send)
{
    const auto state = m_state;
    ++state->generation;
    state->listener = std::move(send);
}
RpcHandle RpcHandler::callAgentFunction(QString surface, QJsonObject call, RpcCompletion complete, CallOptions options)
{
    const auto state = m_state;
    const auto id = options.functionCallId.value_or(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto reject = [&](RpcResult failure) {
        if (!complete) return;
        state->enqueue([complete, failure = std::move(failure)]() mutable {
            try {
                complete(std::move(failure));
            } catch (...) {
                qWarning("A2UI RPC completion failed");
            }
        }, true);
    };
    if (state->disposed) { reject(State::failure(id, RpcErrorCode::DISPOSED, QStringLiteral("RpcHandler has been disposed."))); return {}; }
    if (!state->listener) { reject(State::failure(id, RpcErrorCode::NO_LISTENER, QStringLiteral("No outbound listener."))); return {}; }
    const auto origin = state->surfaceLookup ? state->surfaceLookup(surface) : std::weak_ptr<SurfaceLifetime>{};
    if (origin.expired()) { reject(State::failure(id, RpcErrorCode::CANCELLED, QStringLiteral("Surface is not active."))); return {}; }
    if (state->surfaceAdmission && !state->surfaceAdmission(origin)) { reject(State::failure(id, RpcErrorCode::NO_LISTENER, QStringLiteral("No agent listener for this surface."))); return {}; }
    if (state->pending.contains(id)) { reject(State::failure(id, RpcErrorCode::DUPLICATE, QStringLiteral("Duplicate pending functionCallId."))); return {}; }
    if (state->pending.size() >= size_t(limits::PendingAgentCalls) || state->counts.value(surface) >= limits::SurfacePendingAgentCalls) {
        reject(State::limitFailure(id, QStringLiteral("Pending agent call limit exceeded"))); return {};
    }
    if (!call.contains(QStringLiteral("args"))) call.insert(QStringLiteral("args"), QJsonObject{});
    QJsonObject envelope{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("callAgentFunction"), QJsonObject{
        {QStringLiteral("surfaceId"), surface}, {QStringLiteral("functionCallId"), id}, {QStringLiteral("callFunction"), call}}}};
    qsizetype bytes = 0;
    try {
        const auto name = call.value(QStringLiteral("@call")).toString();
        if (id.isEmpty() || !isIdentifier(name) || name.startsWith(QLatin1Char('@')) || !call.value(QStringLiteral("catalogId")).isString()) throw A2uiExpressionError(QStringLiteral("Invalid agent function call"));
        // Includes identifiers and framing as well as args. The factor two
        // conservatively includes the surface's single canonical key copy.
        bytes = 2 * rpcJsonBytes(envelope, limits::RpcArgumentsBytes);
        validateOutbound(envelope);
        if (options.timeout && options.timeout->count() < 0) throw A2uiExpressionError(QStringLiteral("Invalid timeout"));
    } catch (const RpcLimitError &e) { reject(State::limitFailure(id, e.info().message)); return {}; }
    catch (const A2uiError &e) { reject(State::failure(id, RpcErrorCode::INVALID_FUNCTION_CALL, e.info().message)); return {}; }
    if (bytes > limits::PendingRequestBytes - state->requestBytes.value(surface)) {
        reject(State::limitFailure(id, QStringLiteral("Surface pending request byte limit exceeded"))); return {};
    }
    const auto identity = std::make_shared<const int>(0);
    state->pending.emplace(id, State::Pending{surface, identity, std::move(complete), {}, bytes, {}});
    ++state->counts[surface]; state->requestBytes[surface] += bytes; state->bytes += bytes;
    const auto weak = std::weak_ptr<State>(state);
    try {
        auto timer = state->schedule(options.timeout.value_or(state->timeout), [weak, id, identity] {
            if (const auto s = weak.lock(); s && !s->disposed) {
                const auto pending = s->pending.find(id);
                if (pending != s->pending.end() && pending->second.identity == identity && !pending->second.response)
                    State::finish(s, State::failure(id, RpcErrorCode::TIMEOUT, QStringLiteral("Agent function call timed out.")));
            }
        });
        const auto pending = state->pending.find(id);
        if (pending != state->pending.end() && pending->second.identity == identity && !state->disposed) {
            pending->second.timer = std::move(timer);
            state->deliver(std::move(envelope), id, identity, origin);
        }
    } catch (...) {
        const auto pending = state->pending.find(id);
        if (pending != state->pending.end() && pending->second.identity == identity)
            State::finish(state, State::failure(id, RpcErrorCode::EXECUTION_ERROR, QStringLiteral("RPC scheduling or delivery failed.")));
    }
    return RpcHandle([weak, id, identity] {
        if (const auto state = weak.lock()) {
            const auto pending = state->pending.find(id);
            if (pending != state->pending.end() && pending->second.identity == identity)
                State::erase(state, id);
        }
    });
}
void RpcHandler::handleAgentFunctionResponse(const AgentFunctionResponseMessage &response)
{
    const auto state = m_state;
    const auto found = state->pending.find(response.functionCallId);
    if (found == state->pending.end() || found->second.response) return;
    RpcResult result;
    result.functionCallId = response.functionCallId;
    if (response.error) {
        auto text = response.error->value(QStringLiteral("message")).toString().left(limits::RpcErrorMessageUnits);
        if (!text.isEmpty() && text.back().isHighSurrogate()) text.chop(1);
        result.error = A2uiErrorInfo{QStringLiteral("RpcError"), rpcErrorCode(RpcErrorCode::EXECUTION_ERROR), text, {}, result.functionCallId, {}, {}};
    } else {
        result.value = response.value.value_or(QJsonValue(QJsonValue::Null));
        try {
            rpcJsonBytes(result.value, limits::RpcAnswerBytes);
        } catch (const A2uiError &error) {
            result = State::limitFailure(response.functionCallId, error.info().message);
        }
    }
    const auto received = std::make_shared<RpcResult>(std::move(result));
    found->second.response = received;
    auto timer = std::move(found->second.timer);
    timer.reset();
    state->enqueue([state, received] {
        const auto pending = state->pending.find(received->functionCallId);
        if (pending != state->pending.end() && pending->second.response == received)
            State::finish(state, std::move(*received));
    });
}
void RpcHandler::cancelSurfaceCalls(QStringView surface)
{
    const auto state = m_state;
    State::cancel(state, surface);
}
void RpcHandler::cancelAgentCalls()
{
    const auto state = m_state;
    ++state->generation;
    State::cancel(state);
}
void RpcHandler::dispose() noexcept
{
    const auto state = m_state;
    try {
        State::shutdown(state);
    } catch (...) {
        qWarning("A2UI RPC cancellation failed");
    }
}
void RpcHandler::handleCallRendererFunction(const CallRendererFunctionMessage &message, DataContext context)
{
    const auto state = m_state;
    const auto peer = state->generation;
    if (state->disposed) return;
    QJsonObject response{{QStringLiteral("functionCallId"), message.functionCallId}};
    const QJsonObject call{{QStringLiteral("@call"), message.name}, {QStringLiteral("catalogId"), message.catalogId}, {QStringLiteral("args"), message.args}};
    auto evaluated = context.resolveDynamicValue(call, {EvaluationUse::AgentCall, Caller::Agent, false});
    if (state->disposed || !state->listener || state->generation != peer) return;
    if (!evaluated.failure) {
        if (evaluated.value.isUndefined()) evaluated.value = QJsonValue(QJsonValue::Null);
        try { rpcJsonBytes(evaluated.value, limits::RpcAnswerBytes); }
        catch (const A2uiError &e) { evaluated.failure = e.info(); evaluated.failure->code = QStringLiteral("EXECUTION_ERROR"); }
    }
    if (evaluated.failure) response.insert(QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), evaluated.failure->code == QLatin1String("INVALID_FUNCTION_CALL") ? QStringLiteral("INVALID_FUNCTION_CALL") : QStringLiteral("EXECUTION_ERROR")}, {QStringLiteral("message"), evaluated.failure->message}});
    else response.insert(QStringLiteral("value"), evaluated.value);
    auto envelope = QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("rendererFunctionResponse"), response}};
    try { validateOutbound(envelope); }
    catch (...) {
        response.remove(QStringLiteral("value"));
        response.insert(QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), QStringLiteral("EXECUTION_ERROR")}, {QStringLiteral("message"), QStringLiteral("An error occurred during function execution.")}});
        envelope.insert(QStringLiteral("rendererFunctionResponse"), response);
    }
    if (!state->disposed && state->generation == peer) state->deliver(std::move(envelope));
}
}
