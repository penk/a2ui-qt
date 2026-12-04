// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "datamodel.h"
#include <core/expressions/evaluation.h>
#include <optional>
namespace a2ui {
namespace detail { struct EvaluationMemoryAccess; }
class SurfaceModel;
class Catalog;
class MessageProcessor;
enum class PropertyKind;
struct SurfaceLifetime;
struct HostFunctions;
/// Copyable weak surface identity. An ID reused by a new surface is a different origin.
/// All queries run on the owner thread; this handle never retains a surface.
class A2UICORE_EXPORT InvocationOrigin {
public:
    InvocationOrigin() = default;
    QString surfaceId() const { return m_id; }
    bool active() const;
    bool sameSurface(const InvocationOrigin &) const;
private:
    friend class DataContext;
    QString m_id;
    std::weak_ptr<SurfaceLifetime> m_lifetime;
};
// Scoped data access and evaluation retain weak model and surface lifetimes.
class A2UICORE_EXPORT DataContext {
public:
    explicit DataContext(DataModel &, JsonPointer scope = {}, std::optional<qsizetype> templateIndex = {});
    DataContext(DataModel &, JsonPointer scope, SurfaceModel &, std::optional<qsizetype> templateIndex = {});
    std::shared_ptr<const Catalog> resolveFunctionCatalog(std::optional<QString>) const;
    HostFunctions invocationHost() const;
    InvocationOrigin invocationOrigin() const;
    std::optional<A2uiErrorInfo> agentFailure() const;
    void recordAgentFailure(const A2uiErrorInfo &) const;
    JsonPointer path() const { return m_scope; }
    JsonPointer resolvePath(QStringView text) const { return JsonPointer::resolve(text, m_scope); }
    DataContext nested(QStringView, std::optional<qsizetype> index = {}) const;
    std::optional<qsizetype> templateIndex() const { return m_index; }
    QJsonValue get(QStringView) const;
    void set(QStringView, QJsonValue) const;
    template<std::floating_point T> void set(QStringView path, T value) const {
        set(path, jsonNumber(static_cast<double>(value)));
    }
    Evaluation resolveDynamicValue(QJsonValue, EvaluationOptions = {}) const;
    static void releaseText(Evaluation &);
    static std::shared_ptr<void> retainAnswer(std::shared_ptr<SurfaceLifetime>, QJsonValue);
    static void releaseSurfaceText(SurfaceLifetime &);
    static EvaluationCoercion coercionFor(PropertyKind);
    /// Returns an owning subscription on the owner thread. Retain it to keep listening.
    /// Setup can throw A2uiError; callbacks may re-enter or destroy owners.
    [[nodiscard]] StateSubscription<Evaluation> subscribeDynamicValue(QJsonValue, EvaluationOptions, std::function<void(const Evaluation &)>) const;
    bool canRoute(QJsonValue) const;
    QJsonObject evaluateChecks(QJsonArray, EvaluationOptions = {EvaluationUse::Check}) const;
    /// Returns an owning subscription on the owner thread. Retain it to keep listening.
    /// Setup can throw A2uiError; callbacks may re-enter or destroy owners.
    [[nodiscard]] StateSubscription<QJsonValue> subscribe(QStringView, std::function<void(QJsonValue)>) const;
private:
    friend class MessageProcessor;
    friend struct detail::EvaluationMemoryAccess;
    Evaluation evaluateDynamicValue(QJsonValue, EvaluationOptions,
        std::shared_ptr<EvaluationMemory> *memorySlot, const bool *memoryReleased) const;
    struct AgentContext;
    std::shared_ptr<const AgentContext> m_agent;
    void configureAgent(QMap<QString, std::shared_ptr<const Catalog>>, std::optional<QString>, HostFunctions);
    std::weak_ptr<detail::DataModelState> m_model;
    std::weak_ptr<SurfaceLifetime> m_surface;
    ReactiveScheduler m_scheduler;
    JsonPointer m_scope;
    std::optional<qsizetype> m_index;
};
/// Synchronous borrow supplied to a host function on the invoking thread.
/// Never retain this object, its address, or a method bound to it after return.
struct A2UICORE_EXPORT FunctionInvocationContext {
    /// Copyable scoped weak model handle. Retaining it does not retain the model.
    DataContext data;
    /// Owned weak origin snapshot, safe to copy for deferred work.
    InvocationOrigin origin;
    /// Invocation settings for this synchronous call.
    EvaluationOptions evaluation;
    /// Owned catalog ID snapshot for this invocation.
    std::optional<QString> resolvedCatalogId;
    /// Borrows evaluator callbacks and host for this synchronous invocation only.
    /// Use on the invoking thread. Construction can throw when copying values.
    FunctionInvocationContext(DataContext, EvaluationOptions, std::optional<QString>,
                              std::function<QJsonValue(QStringView)>,
                              std::function<QJsonValue(QJsonValue)>, HostFunctions &);
    /// A synchronous borrow cannot be copied or retained for deferred work.
    FunctionInvocationContext(const FunctionInvocationContext &) = delete;
    /// A synchronous borrow cannot be reassigned.
    FunctionInvocationContext &operator=(const FunctionInvocationContext &) = delete;
    /// A synchronous borrow cannot be moved out of its invocation.
    FunctionInvocationContext(FunctionInvocationContext &&) = delete;
    /// A synchronous borrow cannot be move-assigned.
    FunctionInvocationContext &operator=(FunctionInvocationContext &&) = delete;
    /// Reads synchronously and returns an owned JSON snapshot. Can throw A2uiError.
    /// May re-enter host code. Valid only on the invoking thread until callback return.
    QJsonValue read(QStringView path) const { return m_read(path); }
    /// Interpolates synchronously into an owned value. Can throw A2uiError.
    /// May re-enter host code. Valid only on the invoking thread until callback return.
    QJsonValue interpolate(QJsonValue value) const { return m_interpolate(std::move(value)); }
    /// Same synchronous borrow and exception contract as interpolate().
    QJsonValue formatString(QJsonValue value) const { return interpolate(std::move(value)); }
    /// Invokes the host synchronously on this thread. Can re-enter or destroy owners.
    /// Throws A2uiExpressionError for invalid URLs, missing activation or disabled handlers.
    /// Exceptions from the host handler propagate to the evaluator.
    void openUrl(QStringView);
    /// Returns an owned locale snapshot on this thread. Does not invoke host code.
    QString localeName() const;
private:
    std::function<QJsonValue(QStringView)> m_read;
    std::function<QJsonValue(QJsonValue)> m_interpolate;
    HostFunctions &m_host;
};
}
