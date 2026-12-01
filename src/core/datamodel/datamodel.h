// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "jsonpointer.h"
#include <core/common/reactive.h>
#include <QtCore/QJsonObject>
#include <concepts>
namespace a2ui {
namespace detail { struct DataModelState; }
struct DataModelLimits {
    qsizetype maxDepth = 256;       // host policy, independent of message depth 50
    qsizetype maxPadding = limits::ArrayPadding; // total new array positions per atomic write
    qsizetype maxBytes = limits::SurfaceDataBytes;
};
struct DataModelDiagnostics {
    qsizetype accountedBytes = 0;
    qsizetype lastAccountingVisits = 0;
    qsizetype sparseBookkeepingBytes = 0;
    qsizetype sparseHoleCount = 0;
    qsizetype retainedExternalBytes = 0;
};
class DataContext;
class A2UICORE_EXPORT DataModel {
public:
    explicit DataModel(QJsonValue initial = QJsonObject{}, ReactiveScheduler scheduler = ReactiveScheduler(), DataModelLimits limits = {});
    template<std::floating_point T>
    explicit DataModel(T initial, ReactiveScheduler scheduler = ReactiveScheduler(), DataModelLimits limits = {})
        : DataModel(jsonNumber(static_cast<double>(initial)), std::move(scheduler), limits) {}
    DataModel(const DataModel &) = delete;
    DataModel &operator=(const DataModel &) = delete;
    ~DataModel();
    QJsonValue get(const JsonPointer &) const;
    void set(const JsonPointer &, QJsonValue);
    template<std::floating_point T> void set(const JsonPointer &path, T value) {
        set(path, jsonNumber(static_cast<double>(value)));
    }
    void remove(const JsonPointer &path) { set(path, QJsonValue(QJsonValue::Undefined)); }
    /// Returns an owning subscription on the owner thread. Retain it to keep listening.
    /// Setup can throw A2uiError; callbacks may re-enter or destroy owners.
    [[nodiscard]] StateSubscription<QJsonValue> subscribe(const JsonPointer &, std::function<void(QJsonValue)>);
    ReactiveBatch batch();
    QJsonValue jsonSnapshot() const;
    SubscriptionStats subscriptionStats() const;
    DataModelDiagnostics diagnostics() const; // owning-thread snapshot of cached counters
    /// Borrows a subscribe-only change source on the owner thread. Does not throw.
    const EventSource<JsonPointer> &changes() const;
    std::shared_ptr<void> retainExternal(QJsonValue);
    // Tombstone all listeners immediately, including the rest of a dispatch
    // wave. Direct get/set remain usable; new subscriptions are refused.
    // Destruction also makes surviving subscription snapshots Undefined.
    // clearStorage leaves a read-only tombstone: reads are Undefined, writes
    // fail, accounting is zero. Surface teardown uses this stronger form.
    void dispose(bool clearStorage = false) noexcept;
private:
    friend class DataContext;
    ReactiveScheduler scheduler() const;
    std::shared_ptr<detail::DataModelState> m_state;
    static QJsonValue read(const std::shared_ptr<detail::DataModelState> &, const JsonPointer &);
    static void write(const std::shared_ptr<detail::DataModelState> &, const JsonPointer &, QJsonValue);
    static StateSubscription<QJsonValue> watch(const std::shared_ptr<detail::DataModelState> &, const JsonPointer &, std::function<void(QJsonValue)>);
};
}
