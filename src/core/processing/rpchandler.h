// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <core/common/errors.h>
#include <QJsonObject>
#include <chrono>
#include <functional>
#include <memory>
#include <utility>

namespace a2ui {
namespace detail { class ProcessorAccess; class InvocationTicket; }
class MessageProcessor;
class DataContext;
struct SurfaceLifetime;
struct CallRendererFunctionMessage;
struct AgentFunctionResponseMessage;
// An owning cancellation token, also used by injected timers. Destruction is
// cancellation; moving transfers responsibility. It never owns a processor.
class A2UICORE_EXPORT RpcHandle {
public:
    RpcHandle() = default;
    explicit RpcHandle(std::function<void()> cancel) : m_cancel(std::move(cancel)) {}
    RpcHandle(const RpcHandle &) = delete;
    RpcHandle &operator=(const RpcHandle &) = delete;
    RpcHandle(RpcHandle &&other) noexcept : m_cancel(std::exchange(other.m_cancel, {})) {}
    RpcHandle &operator=(RpcHandle &&other) noexcept {
        if (this == &other) return *this;
        // Install first: cancelling the old token may destroy this token's owner.
        RpcHandle previous(std::exchange(m_cancel, std::exchange(other.m_cancel, {})));
        return *this;
    }
    ~RpcHandle() { reset(); }
    void reset() noexcept { auto cancel = std::exchange(m_cancel, {}); try { if (cancel) cancel(); } catch (...) {} }
private:
    std::function<void()> m_cancel;
};
using RpcScheduler = std::function<RpcHandle(std::chrono::milliseconds, std::function<void()>)>;
A2UICORE_EXPORT RpcScheduler defaultRpcScheduler();
enum class RpcErrorCode { INVALID_FUNCTION_CALL, EXECUTION_ERROR, TIMEOUT, DUPLICATE, CANCELLED, DISPOSED, NO_LISTENER };
A2UICORE_EXPORT QString rpcErrorCode(RpcErrorCode);
struct CallOptions {
    std::optional<std::chrono::milliseconds> timeout;
    /// Optional owned ID. Use a fresh ID for every invocation for this peer's lifetime.
    /// Only pending duplicates are detected. Reused IDs cannot distinguish late wire replies.
    std::optional<QString> functionCallId;
};
struct RpcResult {
    QString functionCallId;
    QJsonValue value = QJsonValue(QJsonValue::Null);
    std::optional<A2uiErrorInfo> error;
    bool limitExceeded = false;
};
using RpcCompletion = std::function<void(RpcResult)>;
using AgentFunctionCaller = std::function<RpcHandle(QJsonObject, RpcCompletion)>;
class A2UICORE_EXPORT RpcHandler {
public:
    ~RpcHandler();
    RpcHandler(const RpcHandler &) = delete;
    RpcHandler &operator=(const RpcHandler &) = delete;
    /// Returns an owning cancellation token bound to this invocation. Owner thread only.
    /// Completion can run before return, re-enter or destroy the owner. Rejections use
    /// RpcResult; allocation failures can throw. Explicit IDs follow CallOptions' contract.
    [[nodiscard]] RpcHandle callAgentFunction(QString surfaceId, QJsonObject call, RpcCompletion, CallOptions = {});
    void cancelSurfaceCalls(QStringView);
    void cancelAgentCalls();
    void dispose() noexcept;
    qsizetype pendingCallCount() const;
    qsizetype pendingRequestBytes() const;
private:
    friend class MessageProcessor;
    friend class detail::ProcessorAccess;
    detail::InvocationTicket invocationTicket(QStringView) const;
    bool isCurrent(const detail::InvocationTicket &) const;
    explicit RpcHandler(RpcScheduler = {}, std::chrono::milliseconds defaultTimeout = std::chrono::seconds(30));
    struct State;
    std::shared_ptr<State> m_state;
    quint64 peerEpoch() const;
    std::function<std::function<bool()>()> capturePeer() const;
    void setOutboundListener(std::function<void(QJsonObject, std::weak_ptr<SurfaceLifetime>)>);
    void setSurfaceAdmission(std::function<bool(std::weak_ptr<SurfaceLifetime>)>);
    void setSurfaceLookup(std::function<std::weak_ptr<SurfaceLifetime>(QStringView)>);
    RpcHandle deferDelivery();
    void send(QJsonObject, std::weak_ptr<SurfaceLifetime> = {});
    void handleAgentFunctionResponse(const AgentFunctionResponseMessage &);
    void handleCallRendererFunction(const CallRendererFunctionMessage &, DataContext);
};
// Checks faithful JSON representation and both byte/depth bounds. Undefined at
// the root is accepted only for a renderer void result, normalized by its caller.
class A2UICORE_EXPORT RpcLimitError : public A2uiExpressionError {
public:
    explicit RpcLimitError(QString message) : A2uiExpressionError(std::move(message)) {}
};
A2UICORE_EXPORT qsizetype rpcJsonBytes(QJsonValue, qsizetype maximumBytes, int maximumDepth = 50);
}
