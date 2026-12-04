// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "rpchandler.h"
#include <core/expressions/evaluation.h>
#include <deque>
#include <map>

namespace a2ui {
struct SurfaceLifetime;
struct AgentCallState {
    AgentCallStatus status = AgentCallStatus::Pending;
    AgentCallStatus outcome = AgentCallStatus::Pending;
    // One canonical UTF-8 copy. Indexes store only fixed-size digests and
    // always compare these bytes exactly, including on a digest collision.
    std::shared_ptr<const QByteArray> key;
    quint64 generation = 0;
    RpcResult result;
    bool reported = false;
    std::shared_ptr<StateSource<AgentCallStatus>> changed;
    RpcHandle handle;
    std::function<void()> onDestroy;
    ~AgentCallState() { if (onDestroy) onDestroy(); }
    std::shared_ptr<void> retained, request;
};
struct DeferredCallState {
    QByteArray key;
    std::shared_ptr<DeferredFunctionResult> result;
    std::shared_ptr<void> retained, request;
    bool reported = false;
    ~DeferredCallState() { if (result) result->cancel(); }
};
struct EvaluationMemory {
    bool released = false;
    bool retainActions = true;
    quint64 nextWalk = 0;
    struct Completed { QJsonValue value; std::shared_ptr<void> retained; quint64 walk = 0; };
    std::map<QString, std::shared_ptr<AgentCallState>> calls;
    std::map<QString, std::shared_ptr<void>> positions;
    std::map<QString, Completed> completed;
    std::map<QString, std::shared_ptr<DeferredCallState>> deferredCalls;
};
namespace detail {
// Only the live binding lends its memory slot for one synchronous evaluation.
// Host-facing EvaluationOptions remain ordinary values without owner borrows.
struct EvaluationMemoryAccess {
    static Evaluation resolve(const DataContext &, QJsonValue, EvaluationOptions,
        std::shared_ptr<EvaluationMemory> &memorySlot, const bool &memoryReleased);
};
}
// Remove ownership before cancellation: host callbacks may re-enter evaluation.
inline void cancelDeferredCalls(EvaluationMemory &memory) {
    memory.released = true;
    const auto retired = std::exchange(memory.deferredCalls, {});
    for (const auto &[position, entry] : retired) {
        Q_UNUSED(position);
        entry->result->cancel();
    }
}
struct AgentCallCache {
    AgentFunctionCaller caller;
    quint64 generation = 0;
    std::multimap<QByteArray, std::weak_ptr<AgentCallState>> pending;
    struct Answer { std::shared_ptr<AgentCallState> state; qsizetype bytes; };
    std::multimap<QByteArray, Answer> answers;
    std::deque<std::weak_ptr<AgentCallState>> oldest;
    std::vector<std::weak_ptr<AgentCallState>> entries;
    qsizetype bytes = 0;
    size_t nextCompaction = 256;
};
void finishSurfaceActions(SurfaceLifetime &);
QByteArray agentCallKey(const QJsonObject &);
std::shared_ptr<void> retainActionValue(const std::shared_ptr<SurfaceLifetime> &, QJsonValue);
std::shared_ptr<AgentCallState> agentCallValue(const std::shared_ptr<SurfaceLifetime> &, QJsonObject,
                                             EvaluationUse, const std::shared_ptr<EvaluationMemory> &, const QString &, bool snapshot = false);
}
