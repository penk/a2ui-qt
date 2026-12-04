// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <core/common/reactive.h>
#include <QJsonValue>

namespace a2ui {
enum class DeferredFunctionStatus { Pending, Value, Error, Cancelled };
struct DeferredFunctionOutcome {
    DeferredFunctionStatus status = DeferredFunctionStatus::Pending;
    QJsonValue value = QJsonValue(QJsonValue::Null);
    QString error;
    bool operator==(const DeferredFunctionOutcome &) const = default;
};
/// One terminal result, used only on the owning thread. No implicit retries.
/// Callbacks may re-enter or destroy owners; never retain an invocation context.
class A2UICORE_EXPORT DeferredFunctionResult final {
public:
    /// Cancellation invokes the supplied callback once, containing its exceptions.
    explicit DeferredFunctionResult(std::function<void()> onCancel = {});
    ~DeferredFunctionResult();
    DeferredFunctionResult(const DeferredFunctionResult &) = delete;
    DeferredFunctionResult &operator=(const DeferredFunctionResult &) = delete;
    DeferredFunctionOutcome outcome() const;
    /// Return false after any terminal settlement, including cancellation.
    bool resolve(QJsonValue);
    bool reject(QString safeMessage);
    bool cancel();
    /// Weak, copyable cancellation callback; safe after the result is destroyed.
    std::function<void()> cancellationHandle() const;
    /// Replays the current outcome synchronously. Retain the token to listen.
    [[nodiscard]] StateSubscription<DeferredFunctionOutcome> subscribe(
        std::function<void(const DeferredFunctionOutcome &)>, std::function<void()> overflow = {}) const;
private:
    struct State;
    std::shared_ptr<State> m_state;
};
}
