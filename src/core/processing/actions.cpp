// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include "surface.h"
#include "agentcalls.h"
#include "messageprocessor.h"
#include <core/datamodel/datacontext.h>
#include <core/common/activation.h>
#include <QDateTime>
#include <QJsonArray>

namespace a2ui {
struct ActionContinuation : std::enable_shared_from_this<ActionContinuation> {
    std::weak_ptr<SurfaceLifetime> lifetime;
    DataContext data;
    ReactiveScheduler scheduler;
    QJsonObject event, context;
    QJsonValue function;
    QStringList entries;
    QString source;
    QVariant metadata;
    std::function<void(QJsonValue)> completion;
    std::function<bool()> peerCurrent;
    quint64 id = 0;
    qsizetype step = 0;
    bool activated = false, setup = false, finished = false;
    Evaluation current;
    std::shared_ptr<EvaluationMemory> memory;
    std::vector<StateSubscription<QJsonValue>> waiting;
    std::vector<StateSubscription<AgentCallStatus>> agentWaiting;
    std::vector<StateSubscription<DeferredFunctionOutcome>> deferredWaiting;
    std::shared_ptr<void> wireLease;
    std::vector<std::shared_ptr<void>> contextLeases;
    void clearWaiting() {
        if (const auto surface = lifetime.lock()) surface->actionSubscriptions -= qsizetype(waiting.size() + agentWaiting.size() + deferredWaiting.size());
        waiting.clear(); agentWaiting.clear(); deferredWaiting.clear();
    }
    explicit ActionContinuation(DataContext d, ReactiveScheduler s) : data(std::move(d)), scheduler(std::move(s)) {}
    void finish() {
        if (std::exchange(finished, true)) return;
        clearWaiting();
        if (const auto retired = std::exchange(memory, {})) cancelDeferredCalls(*retired);
        DataContext::releaseText(current); current = {};
        wireLease.reset(); contextLeases.clear(); event = {}; context = {}; function = {}; metadata = {}; completion = {};
        if (auto surface = lifetime.lock()) surface->actions.erase(id);
    }
    void abortOverflow() {
        UserActivationScope activation(false);
        if (finished) return;
        const auto surface = lifetime.lock();
        finish();
        if (surface && surface->owner)
            surface->owner->report({QStringLiteral("ExpressionError"), QStringLiteral("EXPRESSION_ERROR"),
                QStringLiteral("Action resume exceeded reactive drain wave limit"), {}, {}, {}, {}});
    }
    void dirty() {
        if (setup || finished) return;
        activated = false;
        scheduler.enqueue(shared_from_this(), [weak = weak_from_this()] {
            if (const auto self = weak.lock(); self && !self->finished) self->resume();
        }, ReactiveScheduler::Phase::Computation, [weak = weak_from_this()] {
            if (const auto self = weak.lock()) self->abortOverflow();
        });
    }
    bool evaluate(QJsonValue expression, QString label = {}) {
        clearWaiting(); DataContext::releaseText(current);
        EvaluationOptions options{EvaluationUse::Action, Caller::Renderer, activated};
        options.memory = memory; options.errorContext = std::move(label);
        auto next = data.resolveDynamicValue(std::move(expression), options);
        const auto surface = lifetime.lock();
        if (finished || !surface || !surface->owner || next.failure || next.cancelled) {
            DataContext::releaseText(next);
            finish();
            return false;
        }
        current = std::move(next);
        if (!current.pending) return true;
        if (!memory->retainActions) {
            const auto waiting = std::count_if(surface->actions.begin(), surface->actions.end(), [](const auto &entry) {
                return entry.second->memory && entry.second->memory->retainActions;
            });
            if (waiting >= limits::WaitingActions)
                throw RpcLimitError(QStringLiteral("Waiting action limit exceeded"));
            // Pure synchronous actions keep their existing limits. Charge all
            // frozen snapshots only once the invocation actually needs to wait.
            for (auto &[position, completed] : memory->completed)
                completed.retained = retainActionValue(surface,
                    QJsonObject{{QStringLiteral("position"), position}, {QStringLiteral("value"), completed.value}});
            if (!context.isEmpty()) contextLeases.push_back(retainActionValue(surface, context));
            memory->retainActions = true;
        }
        if (!wireLease) wireLease = retainActionValue(surface,
            QJsonObject{{QStringLiteral("event"), event}, {QStringLiteral("function"), function},
                        {QStringLiteral("source"), source}, {QStringLiteral("metadata"), QJsonValue::fromVariant(metadata)}});
        struct Setup {
            bool &flag;
            explicit Setup(bool &f) : flag(f) { flag = true; }
            ~Setup() { flag = false; }
        };
        bool cancelled = false;
        bool settled = false;
        {
            Setup settingUp(setup);
            std::vector<StateSubscription<QJsonValue>> nextWaiting;
            std::vector<StateSubscription<AgentCallStatus>> nextAgents;
            std::vector<StateSubscription<DeferredFunctionOutcome>> nextDeferred;
            const auto streams = current.streams;
            const auto agents = current.agentStreams;
            for (const auto &stream : streams) {
                nextWaiting.push_back(stream->subscribe([weak = weak_from_this()](const QJsonValue &) {
                    if (auto self = weak.lock()) self->dirty();
                }, [weak = weak_from_this()] {
                    if (auto self = weak.lock()) self->abortOverflow();
                }));
                if (finished || !surface->owner) return false;
            }
            for (const auto &stream : agents) {
                nextAgents.push_back(stream->subscribe([weak = weak_from_this()](AgentCallStatus status) {
                    if (auto self = weak.lock(); self && !self->setup) {
                        if (status == AgentCallStatus::Cancelled) self->finish();
                        else self->dirty();
                    }
                }, [weak = weak_from_this()] {
                    if (auto self = weak.lock()) self->abortOverflow();
                }));
                if (finished || !surface->owner) return false;
                cancelled |= stream->value() == AgentCallStatus::Cancelled;
                settled |= stream->value() != AgentCallStatus::Pending;
            }
            const auto deferred = current.deferredStreams;
            for (const auto &stream : deferred) {
                nextDeferred.push_back(stream->subscribe([weak = weak_from_this()](const DeferredFunctionOutcome &outcome) {
                    if (auto self = weak.lock(); self && !self->setup) {
                        if (outcome.status == DeferredFunctionStatus::Cancelled) self->finish();
                        else self->dirty();
                    }
                }, [weak = weak_from_this()] {
                    if (auto self = weak.lock()) self->abortOverflow();
                }));
                if (finished || !surface->owner) return false;
                cancelled |= stream->outcome().status == DeferredFunctionStatus::Cancelled;
                settled |= stream->outcome().status != DeferredFunctionStatus::Pending;
            }
            deferredWaiting = std::move(nextDeferred);
            waiting = std::move(nextWaiting);
            agentWaiting = std::move(nextAgents);
            surface->actionSubscriptions += qsizetype(waiting.size() + agentWaiting.size() + deferredWaiting.size());
        }
        if (cancelled) {
            finish();
            return false;
        }
        if (settled) dirty();
        return false;
    }
    void resume() {
        const auto self = shared_from_this();
        UserActivationScope activation(activated);
        try { resumeImpl(); }
        catch (const A2uiError &error) {
            const auto surface = lifetime.lock();
            const bool limit = dynamic_cast<const RpcLimitError *>(&error) != nullptr;
            if (surface && surface->owner && (!limit || !surface->evaluationPass || !std::exchange(surface->evaluationPass->textLimitReported, true)))
                surface->owner->report({QStringLiteral("ExpressionError"), limit ? QStringLiteral("EXPRESSION_ERROR") : QStringLiteral("EXECUTION_ERROR"), error.info().message, {}, {}, {}, {}});
            finish();
        } catch (const std::exception &error) {
            const auto surface = lifetime.lock();
            if (surface && surface->owner) detail::SurfaceAccess::warnings(*surface->owner).publish({QStringLiteral("ExpressionError"), QStringLiteral("EXECUTION_ERROR"), QString::fromUtf8(error.what()), {}, {}, {}, {}});
            if (surface && surface->owner) surface->owner->report({QStringLiteral("ExpressionError"), QStringLiteral("EXECUTION_ERROR"), QStringLiteral("An error occurred during function execution."), {}, {}, {}, {}});
            finish();
        } catch (...) {
            const auto surface = lifetime.lock();
            if (surface && surface->owner) surface->owner->report({QStringLiteral("ExpressionError"), QStringLiteral("EXECUTION_ERROR"), QStringLiteral("Action callback failed"), {}, {}, {}, {}});
            finish();
        }
    }
    void resumeImpl() {
        const auto self = shared_from_this();
        auto surface = lifetime.lock();
        if (!surface || !surface->owner || finished) { finish(); return; }
        if (event.isEmpty()) {
            if (evaluate(function)) {
                const auto value = current.value; const auto callback = completion;
                finish(); if (callback) callback(value);
            }
            return;
        }
        while (step < entries.size()) {
            const auto key = entries[step];
            if (!evaluate(event.value(QStringLiteral("context")).toObject().value(key), QStringLiteral("Action event context entry '%1' is invalid: ").arg(key))) return;
            if (memory && memory->retainActions) contextLeases.push_back(retainActionValue(surface, current.value));
            context.insert(key, current.value); ++step;
            if (memory) {
                const bool retaining = memory->retainActions;
                memory = std::make_shared<EvaluationMemory>();
                memory->retainActions = retaining;
            }
        }
        QJsonValue message;
        if (event.contains(QStringLiteral("userMessage"))) {
            if (!evaluate(event.value(QStringLiteral("userMessage")), QStringLiteral("Action event userMessage is invalid: "))) return;
            message = current.value;
            if (!message.isNull() && !message.isUndefined() && !message.isString()) {
                surface->owner->report({QStringLiteral("ExpressionError"), QStringLiteral("INVALID_ACTION"), QStringLiteral("Action event userMessage must resolve to a string or null"), {}, {}, {}, {}});
                finish(); return;
            }
        }
        if (!surface->owner || (peerCurrent && !peerCurrent())) { finish(); return; }
        const auto clock = surface->owner->hostFunctions().timestamp;
        const auto surfaceId = surface->owner->id();
        const auto timestamp = clock ? clock() : QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        if (!surface->owner || finished || (peerCurrent && !peerCurrent())) { finish(); return; }
        QJsonObject action{{QStringLiteral("name"), event.value(QStringLiteral("name"))}, {QStringLiteral("surfaceId"), surfaceId}, {QStringLiteral("sourceComponentId"), source}, {QStringLiteral("timestamp"), timestamp}, {QStringLiteral("context"), context}};
        if (message.isString() && !message.toString().isEmpty()) action.insert(QStringLiteral("userMessage"), message);
        if (metadata.isValid()) action.insert(QStringLiteral("metadata"), QJsonValue::fromVariant(metadata));
        validateOutbound({{QStringLiteral("version"), QStringLiteral("1.0")}, {QStringLiteral("action"), action}});
        // Remove ownership before notifying a host that may delete this surface.
        finish();
        if (surface->owner) detail::SurfaceAccess::actions(*surface->owner).publish(action, peerCurrent);
    }
};
void finishSurfaceActions(SurfaceLifetime &surface) {
    const auto actions = surface.actions;
    for (const auto &[id, action] : actions) { Q_UNUSED(id); action->finish(); }
}
// Actions containing calls need snapshots before the first effect executes.
// Literal/path event actions do not need call memory.
static bool containsFunctionCall(QJsonValue value, qsizetype &visits, int depth = 0)
{
    if (++visits > limits::EvaluationVisits || depth > limits::ExpressionDepth) return true;
    if (value.isObject()) {
        const auto object = value.toObject();
        if (object.contains(QStringLiteral("@call"))) return true;
        for (const auto &child : object)
            if (containsFunctionCall(child, visits, depth + 1)) return true;
    } else if (value.isArray()) {
        for (const auto &child : value.toArray())
            if (containsFunctionCall(child, visits, depth + 1)) return true;
    }
    return false;
}
bool SurfaceModel::dispatchAction(QJsonObject payload, QString source, ActionDispatchOptions options, QString scope, std::optional<qsizetype> index, ActivationIntent intent)
{
    if (m_disposed) return false;
    const auto lifetime = m_lifetime;
    detail::EvaluationPassScope pass(lifetime);
    const auto error = [&](QString message, QString code = QStringLiteral("INVALID_ACTION")) {
        if (lifetime->owner) lifetime->owner->report({QStringLiteral("ExpressionError"), std::move(code), std::move(message), {}, {}, {}, {}});
    };
    try {
        validateMetadata(options.metadata.isValid() ? QJsonValue::fromVariant(options.metadata) : QJsonValue(QJsonValue::Undefined));
        const auto eventValue = payload.value(QStringLiteral("event"));
        if (payload.size() != 1 || (!eventValue.isObject() && !payload.value(QStringLiteral("functionCall")).isObject())) { error(QStringLiteral("Invalid action")); return false; }
        const auto event = eventValue.toObject();
        if (eventValue.isObject()) {
            if (!event.value(QStringLiteral("name")).isString() || (event.contains(QStringLiteral("context")) && !event.value(QStringLiteral("context")).isObject())
                || (event.contains(QStringLiteral("userMessage")) && !event.value(QStringLiteral("userMessage")).isString() && !event.value(QStringLiteral("userMessage")).isObject())) { error(QStringLiteral("Invalid event name, context or userMessage")); return false; }
            for (auto it = event.begin(); it != event.end(); ++it) if (it.key() != QLatin1String("name") && it.key() != QLatin1String("context") && it.key() != QLatin1String("userMessage")) { error(QStringLiteral("Unknown event field: ") + it.key()); return false; }
        }
        if (eventValue.isObject()) {
            const auto admit = lifetime->admitAction;
            if (admit && !admit()) return false;
            if (!lifetime->owner) return false;
        }
        const DataContext data(m_data, JsonPointer::parse(scope), *this, index);
        const bool routed = data.canRoute(payload);
        const auto waiting = std::count_if(lifetime->actions.begin(), lifetime->actions.end(), [](const auto &entry) { return entry.second->memory && entry.second->memory->retainActions; });
        if (routed && waiting >= limits::WaitingActions) { error(QStringLiteral("Waiting action limit exceeded"), QStringLiteral("EXPRESSION_ERROR")); return false; }
        auto continuation = std::make_shared<ActionContinuation>(data, m_scheduler);
        if (lifetime->capturePeer) continuation->peerCurrent = lifetime->capturePeer();
        continuation->lifetime = lifetime; continuation->source = std::move(source); continuation->metadata = std::move(options.metadata); continuation->completion = std::move(options.completion);
        continuation->activated = intent == ActivationIntent::UserGesture;
        continuation->id = ++lifetime->nextAction;
        continuation->event = event; continuation->entries = event.value(QStringLiteral("context")).toObject().keys();
        continuation->function = payload.value(QStringLiteral("functionCall"));
        qsizetype visits = 0;
        if (routed || containsFunctionCall(payload, visits)) {
            continuation->memory = std::make_shared<EvaluationMemory>();
            continuation->memory->retainActions = routed;
        }
        try { if (routed) continuation->wireLease = retainActionValue(lifetime, QJsonObject{{QStringLiteral("payload"), payload}, {QStringLiteral("source"), continuation->source}, {QStringLiteral("metadata"), QJsonValue::fromVariant(continuation->metadata)}}); }
        catch (const A2uiError &e) { error(e.info().message, QStringLiteral("EXPRESSION_ERROR")); return false; }
        lifetime->actions[continuation->id] = continuation;
        UserActivationScope activation(intent == ActivationIntent::UserGesture);
        try { continuation->resume(); }
        catch (const A2uiError &e) { error(e.info().message, QStringLiteral("EXECUTION_ERROR")); continuation->finish(); }
        catch (...) { error(QStringLiteral("Action callback failed"), QStringLiteral("EXECUTION_ERROR")); continuation->finish(); }
        return true;
    } catch (const A2uiError &e) {
        if (lifetime->owner) lifetime->owner->report(e.info());
        return false;
    }
}
}
