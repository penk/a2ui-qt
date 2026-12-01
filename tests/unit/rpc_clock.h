// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <core/processing/rpchandler.h>
#include <map>
#include <vector>

namespace rpc_test {
// Owner-thread deterministic clock. Cancelled timers are removed immediately;
// advancing copies the due batch so callbacks may cancel or add timers safely.
class Clock {
    struct Timer { qint64 due; std::function<void()> run; };
    struct State { qint64 now = 0; quint64 next = 0; std::map<quint64, Timer> timers; };
    std::shared_ptr<State> state = std::make_shared<State>();
public:
    a2ui::RpcScheduler scheduler() const {
        return [state = state](std::chrono::milliseconds delay, std::function<void()> callback) {
            const auto id = ++state->next;
            state->timers.emplace(id, Timer{state->now + delay.count(), std::move(callback)});
            return a2ui::RpcHandle([weak = std::weak_ptr<State>(state), id] { if (const auto s = weak.lock()) s->timers.erase(id); });
        };
    }
    void advance(qint64 milliseconds) {
        state->now += milliseconds;
        std::vector<std::function<void()>> due;
        for (auto it = state->timers.begin(); it != state->timers.end();) {
            if (it->second.due <= state->now) { due.push_back(std::move(it->second.run)); it = state->timers.erase(it); } else ++it;
        }
        for (auto &callback : due) callback();
    }
    qsizetype pending() const { return qsizetype(state->timers.size()); }
};
}
