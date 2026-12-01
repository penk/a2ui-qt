// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "errors.h"
#include "limits.h"
#include <QtCore/QMap>
#include <QtCore/QHash>
#include <QtCore/QDebug>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace a2ui {
class SurfaceModel;
namespace detail {
struct Slot {
    bool active = true;
    qsizetype functionLeases = 0;
    std::function<void()> unlink;
    void reset() noexcept {
        if (!std::exchange(active, false)) return;
        try { if (unlink) unlink(); } catch (...) { /* unlink must not escape RAII */ }
    }
};
}
class Subscription {
public:
    Subscription() = default;
    explicit Subscription(const std::shared_ptr<detail::Slot> &slot) : m_slot(slot) {}
    Subscription(const Subscription &) = delete;
    Subscription &operator=(const Subscription &) = delete;
    Subscription(Subscription &&other) noexcept : m_slot(std::move(other.m_slot)) { other.m_slot.reset(); }
    Subscription &operator=(Subscription &&other) noexcept {
        if (this != &other) { reset(); m_slot = std::move(other.m_slot); other.m_slot.reset(); }
        return *this;
    }
    ~Subscription() { reset(); }
    void reset() noexcept { if (auto slot = m_slot.lock()) slot->reset(); m_slot.reset(); }
    bool active() const noexcept { const auto slot = m_slot.lock(); return slot && slot->active; }
    qsizetype functionLeaseCount() const noexcept {
        const auto slot = m_slot.lock();
        return slot && slot->active ? slot->functionLeases : 0;
    }
private:
    std::weak_ptr<detail::Slot> m_slot;
};
template<class T> struct StateSubscription {
    Subscription handle;
    std::function<T()> snapshot;
    T value() const { return snapshot(); }
};
struct SubscriptionStats {
    qsizetype dataPaths = 0, definitions = 0, structure = 0, functions = 0;
    qsizetype nodeProps = 0, nodeMetadata = 0, surfaceEvents = 0, quickBridges = 0;
    qsizetype total() const { return dataPaths + definitions + structure + functions + nodeProps + nodeMetadata + surfaceEvents + quickBridges; }
};
// Copyable scheduler handles share one owning-thread transaction queue. Jobs must
// capture weak owner state; no scheduler job may capture a raw model pointer.
class ReactiveScheduler {
    struct Job {
        std::weak_ptr<void> key;
        std::function<void()> run;
        std::function<std::function<void()>()> prepare;
        std::unique_ptr<std::function<void()>> overflow;
    };
    struct State {
        int depth = 0;
        bool draining = false;
        std::vector<Job> notify, compute;
        QHash<const void *, size_t> notifyKeys, computeKeys;
        std::function<void(std::exception_ptr)> errors;
        qsizetype maxWaves = limits::DrainWaves;
        std::function<std::shared_ptr<void>()> computationScope;
    };
    std::shared_ptr<State> m_state = std::make_shared<State>();
public:
    enum class Phase { Notification, Computation };
    explicit ReactiveScheduler(qsizetype maxWaves = limits::DrainWaves) {
        if (maxWaves < 1) throw A2uiStateError(QStringLiteral("Drain wave limit must be positive"));
        m_state->maxWaves = maxWaves;
    }
    void setErrorHandler(std::function<void(std::exception_ptr)> handler) { m_state->errors = std::move(handler); }
    void report(std::exception_ptr failure) const noexcept {
        auto state = m_state;
        try { if (state->errors) state->errors(failure); else qWarning("A2UI reactive callback failed"); } catch (...) { qWarning("A2UI reactive error handler failed"); }
    }
    void invoke(const std::function<void()> &callback) const noexcept {
        const auto scheduler = *this;
        try { callback(); } catch (...) { scheduler.report(std::current_exception()); }
    }
    void begin() { ++m_state->depth; }
    void end() noexcept { if (--m_state->depth == 0) drain(); }
    void enqueue(std::shared_ptr<void> key, std::function<void()> callback, Phase phase = Phase::Notification, std::function<void()> overflow = {}) {
        schedule(std::move(key), std::move(callback), {}, phase, std::move(overflow));
    }
    // Freeze every source's payload before any user callback in a wave runs.
    void enqueuePrepared(std::shared_ptr<void> key, std::function<std::function<void()>()> prepare, std::function<void()> overflow = {}) {
        schedule(std::move(key), {}, std::move(prepare), Phase::Notification, std::move(overflow));
    }
private:
    friend class SurfaceModel;
    void setComputationScope(std::function<std::shared_ptr<void>()> factory) {
        m_state->computationScope = std::move(factory);
    }
    void schedule(std::shared_ptr<void> key, std::function<void()> callback,
                  std::function<std::function<void()>()> prepare, Phase phase, std::function<void()> overflow = {}) {
        auto &queue = phase == Phase::Notification ? m_state->notify : m_state->compute;
        auto &keys = phase == Phase::Notification ? m_state->notifyKeys : m_state->computeKeys;
        auto onOverflow = overflow ? std::make_unique<std::function<void()>>(std::move(overflow)) : nullptr;
        const auto found = keys.constFind(key.get());
        if (found != keys.cend() && !queue[found.value()].key.expired()) {
            auto &job = queue[found.value()];
            job = {key, std::move(callback), std::move(prepare), std::move(onOverflow)};
            return;
        }
        keys.insert(key.get(), queue.size());
        queue.push_back({key, std::move(callback), std::move(prepare), std::move(onOverflow)});
        if (m_state->depth == 0) drain();
    }
public:
    void drain() noexcept {
        auto state = m_state;
        if (state->draining || state->depth) return;
        state->draining = true;
        std::shared_ptr<void> computationScope;
        try {
            if (state->computationScope) computationScope = state->computationScope();
        } catch (...) { report(std::current_exception()); }
        qsizetype waves = 0;
        bool recovering = false;
        while (!state->notify.empty() || !state->compute.empty()) {
            if (++waves > state->maxWaves) {
                auto notify = std::exchange(state->notify, {});
                auto compute = std::exchange(state->compute, {});
                state->notifyKeys.clear(); state->computeKeys.clear();
                bool completed = false;
                for (const auto &job : notify) if (job.overflow) {
                    completed = true;
                    invoke(*job.overflow);
                }
                for (const auto &job : compute) if (job.overflow) {
                    completed = true;
                    invoke(*job.overflow);
                }
                try { throw A2uiStateError(QStringLiteral("Reactive drain wave limit exceeded")); } catch (...) { report(std::current_exception()); }
                // Give terminal notifications from aborted imperative work one
                // bounded drain, after ordinary feedback has been discarded.
                if (completed && !std::exchange(recovering, true)) {
                    waves = 0;
                    continue;
                }
                break;
            }
            // Compute only once all path-notification waves are collected.
            if (!state->notify.empty()) state->notifyKeys.clear(); else state->computeKeys.clear();
            auto jobs = !state->notify.empty() ? std::exchange(state->notify, {}) : std::exchange(state->compute, {});
            for (auto &job : jobs) if (job.prepare) {
                try { job.run = job.prepare(); } catch (...) { report(std::current_exception()); }
            }
            for (const auto &job : jobs) if (job.run) invoke(job.run);
        }
        state->draining = false;
    }
};
class ReactiveBatch {
public:
    explicit ReactiveBatch(ReactiveScheduler scheduler) : m_scheduler(std::move(scheduler)) { m_scheduler.begin(); }
    ReactiveBatch(const ReactiveBatch &) = delete;
    ReactiveBatch &operator=(const ReactiveBatch &) = delete;
    ~ReactiveBatch() noexcept { m_scheduler.end(); }
private:
    ReactiveScheduler m_scheduler;
};

template<class T> class EventSource {
protected:
    struct Listener : detail::Slot { std::function<void(const T &)> callback; };
    struct State {
        QMap<quint64, std::shared_ptr<Listener>> listeners;
        quint64 next = 0;
        bool disposed = false;
        ReactiveScheduler scheduler;
        explicit State(ReactiveScheduler s) : scheduler(std::move(s)) {}
    };
    std::shared_ptr<State> m_state;
public:
    explicit EventSource(ReactiveScheduler scheduler = ReactiveScheduler()) : m_state(std::make_shared<State>(std::move(scheduler))) {}
    EventSource(const EventSource &) = delete;
    EventSource &operator=(const EventSource &) = delete;
    virtual ~EventSource() { dispose(); }
    /// Subscribes on the source thread without replay. Own the returned token to listen.
    /// Throws A2uiStateError after disposal. Delivery may re-enter or destroy owners.
    [[nodiscard]] Subscription subscribe(std::function<void(const T &)> callback) const {
        auto state = m_state;
        if (state->disposed) throw A2uiStateError(QStringLiteral("Source disposed"));
        auto slot = std::make_shared<Listener>(); slot->callback = std::move(callback);
        const auto id = ++state->next;
        slot->unlink = [weak = std::weak_ptr<State>(state), id] { if (auto s = weak.lock()) s->listeners.remove(id); };
        state->listeners.insert(id, slot);
        return Subscription(slot);
    }
    void publish(T value, std::function<bool()> current = {}) {
        auto state = m_state;
        if (state->disposed) return;
        const auto listeners = state->listeners;
        state->scheduler.enqueue(std::make_shared<int>(0), [listeners, weak = std::weak_ptr<State>(state), value = std::move(value), current = std::move(current)] {
            const auto owner = weak.lock();
            if (!owner || owner->disposed) return;
            for (const auto &slot : listeners) if (slot->active) {
                if (current && !current()) return;
                // The outer queue traps each callback independently.
                owner->scheduler.invoke([slot, value] { slot->callback(value); });
            }
        });
    }
    void dispose() noexcept {
        auto state = m_state;
        state->disposed = true;
        for (const auto &slot : std::as_const(state->listeners)) slot->active = false;
        state->listeners.clear();
    }
    qsizetype subscriberCount() const { return m_state->listeners.size(); }
};
template<class T> class StateSource {
    struct Listener : detail::Slot {
        T last;
        std::function<void(const T &)> callback;
        std::function<void()> overflow;
        Listener(T value, std::function<void(const T &)> cb) : last(std::move(value)), callback(std::move(cb)) {}
    };
    struct State {
        T value;
        std::shared_ptr<T> snapshot;
        QMap<quint64, std::shared_ptr<Listener>> listeners;
        quint64 next = 0;
        bool disposed = false;
        qsizetype overflowListeners = 0;
        ReactiveScheduler scheduler;
        State(T v, ReactiveScheduler s) : value(std::move(v)), snapshot(std::make_shared<T>(value)), scheduler(std::move(s)) {}
    };
    std::shared_ptr<State> m_state;
public:
    explicit StateSource(T value = {}, ReactiveScheduler scheduler = ReactiveScheduler()) : m_state(std::make_shared<State>(std::move(value), std::move(scheduler))) {}
    StateSource(const StateSource &) = delete;
    StateSource &operator=(const StateSource &) = delete;
    ~StateSource() { dispose(); }
    T value() const { return m_state->value; }
    /// Replays synchronously on the source thread before returning an owning token.
    /// Throws A2uiStateError after disposal. Callback may re-enter or destroy owners.
    [[nodiscard]] StateSubscription<T> subscribe(std::function<void(const T &)> callback, std::function<void()> overflow = {}) const {
        auto state = m_state;
        if (state->disposed) throw A2uiStateError(QStringLiteral("Source disposed"));
        auto slot = std::make_shared<Listener>(state->value, std::move(callback));
        slot->overflow = std::move(overflow);
        const bool imperative = bool(slot->overflow);
        state->overflowListeners += imperative;
        const auto id = ++state->next;
        slot->unlink = [weak = std::weak_ptr<State>(state), id, imperative] {
            if (auto s = weak.lock()) {
                s->overflowListeners -= imperative;
                s->listeners.remove(id);
            }
        };
        state->listeners.insert(id, slot);
        auto snapshot = [current = state->snapshot] { return *current; };
        state->scheduler.invoke([slot, value = state->value] { slot->callback(value); });
        return {Subscription(slot), std::move(snapshot)};
    }
    void set(T value) {
        auto state = m_state;
        if (state->disposed || state->value == value) return;
        state->value = std::move(value);
        *state->snapshot = state->value;
        std::function<void()> overflow;
        if (state->overflowListeners) overflow = [weak = std::weak_ptr<State>(state)] {
            const auto owner = weak.lock();
            if (!owner || owner->disposed) return;
            const auto listeners = owner->listeners;
            for (const auto &slot : listeners)
                if (slot->active && slot->overflow) owner->scheduler.invoke(slot->overflow);
        };
        state->scheduler.enqueuePrepared(state, [weak = std::weak_ptr<State>(state)]() -> std::function<void()> {
            const auto s = weak.lock();
            if (!s || s->disposed) return {};
            const auto listeners = s->listeners;
            const auto snapshot = s->value;
            std::vector<std::shared_ptr<Listener>> wave;
            for (const auto &slot : listeners) if (slot->active && slot->last != snapshot) {
                slot->last = snapshot; wave.push_back(slot);
            }
            return [s, wave = std::move(wave), snapshot] {
                for (const auto &slot : wave) if (slot->active)
                    s->scheduler.invoke([slot, snapshot] { slot->callback(snapshot); });
            };
        }, std::move(overflow));
    }
    void dispose(bool clearValue = false) noexcept {
        auto state = m_state;
        state->disposed = true;
        for (const auto &slot : std::as_const(state->listeners)) slot->active = false;
        state->listeners.clear();
        if (clearValue) {
            state->value = T{};
            *state->snapshot = T{};
        }
    }
    qsizetype subscriberCount() const { return m_state->listeners.size(); }
};
}
