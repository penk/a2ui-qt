// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "deferredfunctionresult.h"

namespace a2ui {
struct DeferredFunctionResult::State {
    ReactiveScheduler scheduler;
    StateSource<DeferredFunctionOutcome> changed{{}, scheduler};
    std::function<void()> onCancel;
    explicit State(std::function<void()> callback) : onCancel(std::move(callback)) {}
    static bool finish(std::shared_ptr<State> state, DeferredFunctionOutcome outcome) {
        if (state->changed.value().status != DeferredFunctionStatus::Pending) return false;
        ReactiveBatch batch(state->scheduler);
        auto callback = std::exchange(state->onCancel, {});
        const bool cancelled = outcome.status == DeferredFunctionStatus::Cancelled;
        state->changed.set(std::move(outcome));
        if (cancelled && callback) state->scheduler.invoke(callback);
        return true;
    }
};
DeferredFunctionResult::DeferredFunctionResult(std::function<void()> onCancel)
    : m_state(std::make_shared<State>(std::move(onCancel))) {}
DeferredFunctionResult::~DeferredFunctionResult() { cancel(); }
DeferredFunctionOutcome DeferredFunctionResult::outcome() const { return m_state->changed.value(); }
bool DeferredFunctionResult::resolve(QJsonValue value) {
    return State::finish(m_state, {DeferredFunctionStatus::Value, std::move(value), {}});
}
bool DeferredFunctionResult::reject(QString message) {
    return State::finish(m_state, {DeferredFunctionStatus::Error, QJsonValue(QJsonValue::Null), std::move(message)});
}
bool DeferredFunctionResult::cancel() {
    return State::finish(m_state, {DeferredFunctionStatus::Cancelled, QJsonValue(QJsonValue::Null), {}});
}
std::function<void()> DeferredFunctionResult::cancellationHandle() const {
    return [weak = std::weak_ptr<State>(m_state)] {
        if (const auto state = weak.lock())
            State::finish(state, {DeferredFunctionStatus::Cancelled, QJsonValue(QJsonValue::Null), {}});
    };
}
StateSubscription<DeferredFunctionOutcome> DeferredFunctionResult::subscribe(
        std::function<void(const DeferredFunctionOutcome &)> callback, std::function<void()> overflow) const {
    return m_state->changed.subscribe(std::move(callback), std::move(overflow));
}
}
