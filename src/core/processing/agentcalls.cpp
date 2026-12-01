// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/surfaceaccess.h>
#include "agentcalls.h"
#include "surface.h"
#include <core/datamodel/datacontext.h>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonArray>

namespace a2ui {
static QJsonValue canonical(QJsonValue value)
{
    // Normalize negative zero explicitly; retain Qt's exact integer storage
    // for other numbers instead of round-tripping large integers via double.
    if (value.isDouble() && value.toDouble() == 0) return QJsonValue(0);
    if (value.isArray()) {
        auto array = value.toArray();
        for (qsizetype i = 0; i < array.size(); ++i) array[i] = canonical(array[i]);
        return array;
    }
    if (value.isObject()) {
        auto object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) it.value() = canonical(it.value());
        return object;
    }
    return value;
}
QByteArray agentCallKey(const QJsonObject &call)
{
    // QJsonObject keeps keys sorted recursively; Qt's JSON number encoder
    // uses the same shortest representation for integral numeric values.
    return QJsonDocument(canonical(call).toObject()).toJson(QJsonDocument::Compact);
}
std::shared_ptr<void> retainActionValue(const std::shared_ptr<SurfaceLifetime> &surface, QJsonValue value)
{
    if (!surface || !surface->owner) throw A2uiStateError(QStringLiteral("Surface disposed"));
    if (value.isUndefined()) value = QJsonValue(QJsonValue::Null);
    const auto bytes = rpcJsonBytes(value, limits::WaitingActionBytes);
    if (bytes > limits::WaitingActionBytes - surface->actionBytes)
        throw RpcLimitError(QStringLiteral("Waiting action byte limit exceeded"));
    auto retained = DataContext::retainAnswer(surface, value);
    surface->actionBytes += bytes;
    return std::shared_ptr<void>(new char, [surface, retained = std::move(retained), bytes](void *p) mutable {
        delete static_cast<char *>(p); surface->actionBytes -= bytes; retained.reset();
    });
}
void SurfaceModel::setAgentFunctionCaller(AgentFunctionCaller caller, std::function<RpcHandle()> defer)
{
    const auto lifetime = m_lifetime;
    if (!lifetime->agentCalls) lifetime->agentCalls = std::make_shared<AgentCallCache>();
    const auto cache = lifetime->agentCalls;
    lifetime->deferAgentCalls = std::move(defer);
    ++cache->generation; cache->caller = std::move(caller);
    cache->pending.clear(); cache->answers.clear(); cache->oldest.clear(); cache->bytes = 0;
    const auto entries = cache->entries;
    for (const auto &weak : entries) if (const auto call = weak.lock()) {
        call->status = AgentCallStatus::Cancelled;
        call->handle.reset();
        // A live mount remembers its outcome and identity across peer loss.
        // Disposal releases these even if a cancellation hook destroyed it.
        if (!lifetime->owner) {
            call->request.reset();
            call->retained.reset();
            call->result = {};
            call->key.reset();
        }
        call->changed->set(AgentCallStatus::Cancelled);
    }
    if (!lifetime->owner) cache->entries.clear();
    else std::erase_if(cache->entries, [](const auto &entry) { return entry.expired(); });
    cache->nextCompaction = qMax(size_t(256), cache->entries.size() * 2);
}
std::shared_ptr<AgentCallState> agentCallValue(const std::shared_ptr<SurfaceLifetime> &lifetime, QJsonObject call,
                                             EvaluationUse use, const std::shared_ptr<EvaluationMemory> &memory, const QString &site, bool snapshot)
{
    if (!lifetime || !lifetime->owner) throw A2uiStateError(QStringLiteral("Surface disposed"));
    const auto cache = lifetime->agentCalls;
    const auto name = call.value(QStringLiteral("@call")).toString();
    const auto key = agentCallKey(call);
    const auto digest = QCryptographicHash::hash(key, QCryptographicHash::Sha256);
    const bool action = use == EvaluationUse::Action;
    if (snapshot) {
        // Read the mount's answer even after surface cache eviction. This path
        // never charges, writes memory, shares a new pending call or sends.
        if (memory) {
            const auto previous = memory->calls.find(site);
            if (previous != memory->calls.end() && previous->second->key && *previous->second->key == key) {
                if (previous->second->status != AgentCallStatus::Cancelled)
                    return previous->second;
                auto saved = std::make_shared<AgentCallState>();
                saved->status = previous->second->outcome;
                saved->result = previous->second->result;
                saved->reported = previous->second->reported;
                saved->changed = std::make_shared<StateSource<AgentCallStatus>>(saved->status);
                return saved;
            }
        }
        auto pending = std::make_shared<AgentCallState>();
        pending->changed = std::make_shared<StateSource<AgentCallStatus>>(AgentCallStatus::Pending);
        return pending; // No answer for this argument set yet: pending passes.
    }

    if (!cache || !cache->caller) throw A2uiExpressionError(QStringLiteral("Function '%1' has no local implementation or agent caller").arg(name));

    if (use != EvaluationUse::OneShot && memory) {
        if (!memory->positions.contains(site)) memory->positions[site] = action ? retainActionValue(lifetime, QJsonValue(site)) : DataContext::retainAnswer(lifetime, QJsonValue(site));
        const auto found = memory->calls.find(site);
        if (found != memory->calls.end()) {
            const auto &previous = found->second;
            if (previous->key && *previous->key == key && previous->generation == cache->generation
                && (action || previous->status != AgentCallStatus::Cancelled)) return previous;
            memory->calls.erase(found);
        }
    }
    if (!action) {
        const auto [begin, end] = cache->answers.equal_range(digest);
        for (auto it = begin; it != end; ++it) if (*it->second.state->key == key) {
            if (use != EvaluationUse::OneShot && memory) memory->calls[site] = it->second.state;
            return it->second.state;
        }
        if (use == EvaluationUse::OneShot)
            throw A2uiExpressionError(QStringLiteral("Function '%1' runs on the agent; a one-shot read cannot wait").arg(name));
        const auto range = cache->pending.equal_range(digest);
        for (auto it = range.first; it != range.second;) {
            const auto shared = it->second.lock();
            if (!shared) { it = cache->pending.erase(it); continue; }
            if (shared->key && *shared->key == key && shared->status == AgentCallStatus::Pending) {
                if (memory) memory->calls[site] = shared;
                return shared;
            }
            ++it;
        }
    }
    auto entry = std::make_shared<AgentCallState>();
    entry->key = std::make_shared<const QByteArray>(key); entry->generation = cache->generation;
    entry->changed = std::make_shared<StateSource<AgentCallStatus>>(AgentCallStatus::Pending, detail::SurfaceAccess::scheduler(*lifetime->owner));
    // Charge the canonical key for the entire entry lifetime, including
    // mounted answers after cache eviction. RpcHandler separately bounds
    // complete in-flight requests; no second full key is stored in an index.
    const auto keyValue = QJsonValue(QString::fromUtf8(key));
    entry->request = action ? retainActionValue(lifetime, keyValue) : DataContext::retainAnswer(lifetime, keyValue);
    if (memory) memory->calls[site] = entry;
    if (!action) cache->pending.emplace(digest, entry);
    entry->onDestroy = [owner = std::weak_ptr<AgentCallCache>(cache), digest] {
        if (const auto c = owner.lock()) {
            const auto range = c->pending.equal_range(digest);
            for (auto it = range.first; it != range.second;) { if (it->second.expired()) it = c->pending.erase(it); else ++it; }
        }
    };
    if (cache->entries.size() >= cache->nextCompaction) {
        std::erase_if(cache->entries, [](const auto &weak) { return weak.expired(); });
        cache->nextCompaction = qMax(size_t(256), cache->entries.size() * 2);
    }
    cache->entries.push_back(entry);
    const auto caller = cache->caller;
    const auto complete = [weak = std::weak_ptr<AgentCallState>(entry), owner = std::weak_ptr<SurfaceLifetime>(lifetime), action, digest](RpcResult result) {
        const auto current = weak.lock();
        const auto surface = owner.lock();
        if (!current || !surface || !surface->owner || current->status != AgentCallStatus::Pending) return;
        const auto cache = surface->agentCalls;
        if (!cache || current->generation != cache->generation) return;
        if (!action) {
            const auto range = cache->pending.equal_range(digest);
            for (auto it = range.first; it != range.second;) {
                if (it->second.lock() == current) it = cache->pending.erase(it); else ++it;
            }
        }
        current->result = std::move(result);
        current->status = current->result.error ? AgentCallStatus::Failed : AgentCallStatus::Answered;
        if (current->result.error && current->result.error->code == QLatin1String("CANCELLED")) {
            current->status = AgentCallStatus::Cancelled;
            current->changed->set(current->status); return;
        }
        if (!current->result.error) {
            try {
                const auto bytes = rpcJsonBytes(current->result.value, limits::RpcAnswerBytes) + current->key->size();
                // Evict before charging an answer so an old unused answer
                // cannot prevent its own replacement under the text budget.
                if (!action) {
                    while (!cache->oldest.empty() && (cache->answers.size() >= size_t(limits::RpcCacheEntries) || cache->bytes + bytes > limits::RpcCacheBytes)) {
                        const auto oldest = cache->oldest.front().lock(); cache->oldest.pop_front();
                        for (auto it = cache->answers.begin(); it != cache->answers.end(); ++it) if (it->second.state == oldest) { cache->bytes -= it->second.bytes; cache->answers.erase(it); break; }
                    }
                }
                current->retained = action ? retainActionValue(surface, current->result.value) : DataContext::retainAnswer(surface, current->result.value);
                if (!action) { cache->oldest.push_back(current); cache->answers.emplace(digest, AgentCallCache::Answer{current, bytes}); cache->bytes += bytes; }
            } catch (const A2uiError &e) {
                current->result.error = e.info(); current->result.error->code = QStringLiteral("EXPRESSION_ERROR");
                current->result.error->functionCallId = current->result.functionCallId;
                current->result.limitExceeded = dynamic_cast<const RpcLimitError *>(&e) != nullptr;
                current->result.value = QJsonValue(QJsonValue::Null); current->status = AgentCallStatus::Failed;
            }
        }
        current->outcome = current->status;
        current->changed->set(current->status);
    };
    try {
        auto handle = caller(std::move(call), complete);
        if (entry->status == AgentCallStatus::Pending && entry->generation == cache->generation)
            entry->handle = std::move(handle);
    } catch (const A2uiError &error) {
        RpcResult result;
        result.error = error.info();
        complete(std::move(result));
    } catch (...) {
        RpcResult result;
        result.error = A2uiErrorInfo{QStringLiteral("RpcError"), QStringLiteral("EXECUTION_ERROR"),
                                   QStringLiteral("Agent function caller failed"), {}, {}, {}, {}};
        complete(std::move(result));
    }
    return entry;
}
}
