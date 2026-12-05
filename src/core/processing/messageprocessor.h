// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "surface.h"
#include "rpchandler.h"
#include <QByteArrayView>
#include <QJsonArray>
#include <variant>
namespace a2ui {
namespace detail { class ProcessorAccess; }
struct A2UICORE_EXPORT CreateSurfaceMessage {
    explicit CreateSurfaceMessage(QJsonObject);
    QString surfaceId;
    std::optional<QString> catalogId;
    bool sendDataModel = false;
    std::optional<QJsonArray> components;
    QJsonObject dataModel;
    QJsonValue metadata = QJsonValue(QJsonValue::Undefined);
    QJsonObject json() const;
};
struct A2UICORE_EXPORT UpdateComponentsMessage {
    explicit UpdateComponentsMessage(QJsonObject);
    QString surfaceId;
    QJsonArray components;
    QJsonObject json() const;
};
struct A2UICORE_EXPORT UpdateDataModelMessage {
    explicit UpdateDataModelMessage(QJsonObject);
    QString surfaceId;
    std::optional<QString> path;
    QJsonValue value;
    QJsonObject json() const;
};
struct A2UICORE_EXPORT DeleteSurfaceMessage {
    explicit DeleteSurfaceMessage(QJsonObject);
    QString surfaceId;
    QJsonObject json() const;
};
struct A2UICORE_EXPORT CallRendererFunctionMessage {
    explicit CallRendererFunctionMessage(QJsonObject);
    std::optional<QString> surfaceId;
    QString functionCallId, name, catalogId;
    QJsonObject args;
    QJsonObject json() const;
};
struct A2UICORE_EXPORT AgentFunctionResponseMessage {
    explicit AgentFunctionResponseMessage(QJsonObject);
    QString functionCallId;
    std::optional<QJsonValue> value;
    std::optional<QJsonObject> error;
    QJsonObject json() const;
};
using AgentToRendererMessage = std::variant<CreateSurfaceMessage, UpdateComponentsMessage, UpdateDataModelMessage, DeleteSurfaceMessage, CallRendererFunctionMessage, AgentFunctionResponseMessage>;
struct ProcessorLimits {
    qsizetype maxSurfaces = 32;
    qsizetype maxDataModelBytes = limits::SurfaceDataBytes;
    qsizetype maxEvaluatedTextBytes = limits::SurfaceTextBytes;
    qsizetype maxBytes = 4 * 1024 * 1024, maxMessages = 1000, maxComponents = 10000, maxNodes = 200000;
};
struct ProcessorOptions {
    // No config skips catalog schema/composition/topology validation; routing
    // and input safety limits still apply. Parsing drops v1.0 theme in this
    // mode, or with all four ValidationConfig relaxation flags enabled.
    std::optional<ValidationConfig> validationConfig = ValidationConfig{};
    ProcessorLimits limits;
    HostFunctions host;
    RpcScheduler rpcScheduler;
    std::chrono::milliseconds defaultRpcTimeout = std::chrono::seconds(30);
};
struct ExecutionContext { std::optional<ValidationConfig> validationConfig; };
A2UICORE_EXPORT QList<AgentToRendererMessage> parseAll(QJsonValue);
A2UICORE_EXPORT QJsonObject serializeError(const A2uiErrorInfo &);
A2UICORE_EXPORT void validateOutbound(QJsonObject);
struct MessageProcessorDiagnostics {
    qsizetype inspectionPathBytes = 0;
};
class A2UICORE_EXPORT MessageProcessor {
public:
    explicit MessageProcessor(QList<Catalog> = {}, ProcessorOptions = {});
    ~MessageProcessor();
    /// Processors own identity and thread-bound state; copying is unavailable.
    MessageProcessor(const MessageProcessor &) = delete;
    /// Processors cannot be reassigned.
    MessageProcessor &operator=(const MessageProcessor &) = delete;
    /// Processors cannot be moved while callbacks borrow them.
    MessageProcessor(MessageProcessor &&) = delete;
    /// Processors cannot be move-assigned.
    MessageProcessor &operator=(MessageProcessor &&) = delete;
    /// Borrows the owned group on the processor thread. Does not throw or invoke callbacks.
    SurfaceGroupModel &model() { return m_model; }
    /// Borrows the owned group for reading on the processor thread. Does not throw.
    const SurfaceGroupModel &model() const { return m_model; }
    void addCatalog(Catalog);
    /// Processes synchronously on the owner thread; callbacks may re-enter or destroy this.
    /// Throws A2uiError for refused input/state; earlier messages remain applied.
    /// Reports input failures once to the agent. Allocation failures may also escape.
    void processMessages(QJsonValue, ExecutionContext = {});
    /// Borrows UTF-8 bytes for this call on the owner thread. May re-enter host code.
    /// Throws A2uiParseError for invalid UTF-8/JSON, A2uiError for limits/state/validation,
    /// or allocation failures. Reports input failures once; prior messages remain applied.
    void processBytes(QByteArrayView, ExecutionContext = {});
    /// Owns input for synchronous processing on the owner thread. Never throws.
    /// Returns the failure, or nullopt on success. Reports through processBytes only,
    /// without a second agent report. Callbacks may re-enter or destroy this processor.
    [[nodiscard]] std::optional<A2uiErrorInfo> tryProcessBytes(QByteArray, ExecutionContext = {}) noexcept;
    QJsonObject getRendererCapabilities(bool includeInlineCatalogs = false) const;
    std::optional<QJsonObject> getRendererDataModel(QStringView version = u"1.0") const;
    void setOutboundListener(std::function<void(QJsonObject)>);
    /// Whether an outbound listener is installed. Owner thread. Does not throw.
    bool hasOutboundListener() const { return bool(m_outbound); }
    /// Borrows the owned RPC handler on the processor thread. Does not throw.
    RpcHandler &rpc() { return m_rpc; }
    /// Borrows the owned RPC handler for reading on the processor thread. Does not throw.
    const RpcHandler &rpc() const { return m_rpc; }
    /// Owns a cancellation handle; keep it until completion. Owner thread only.
    /// Completion may run inline, re-enter or destroy this. Rejections use RpcResult;
    /// allocation failures can throw. Explicit IDs must be fresh for the peer lifetime.
    [[nodiscard]] RpcHandle callAgentFunction(QString surfaceId, QJsonObject call, RpcCompletion completion, CallOptions options = {}) {
        return m_rpc.callAgentFunction(std::move(surfaceId), std::move(call), std::move(completion), options);
    }
    void cancelAgentCalls();
    void dispose() noexcept;
    MessageProcessorDiagnostics diagnostics() const { return {m_inspectionPathBytes}; } // owning-thread snapshot
private:
    QMap<QString, std::shared_ptr<const Catalog>> m_catalogs;
    SurfaceGroupModel m_model;
    ProcessorOptions m_options;
    RpcHandler m_rpc;
    friend class detail::ProcessorAccess;
    using OutboundListener = std::function<void(QJsonObject, std::weak_ptr<SurfaceLifetime>)>;
    void setOutboundListenerWithOrigin(OutboundListener, std::function<bool(std::weak_ptr<SurfaceLifetime>)> = {},
        std::function<bool(QStringView)> = {});
    OutboundListener m_outbound;
    std::function<bool(std::weak_ptr<SurfaceLifetime>)> m_peerSurfaceAdmission;
    std::function<bool(QStringView)> m_actionAdmission;
    // Consumed by the next processed input; a nested host input is not the peer's.
    std::shared_ptr<bool> m_peerInput = std::make_shared<bool>(false);
    std::shared_ptr<std::weak_ptr<SurfaceLifetime>> m_inputSurface = std::make_shared<std::weak_ptr<SurfaceLifetime>>();
    std::map<QString, std::vector<Subscription>> m_forwarders;
    bool m_disposed = false;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    qsizetype m_inspectionPathBytes = 0;
    void emitOutbound(QJsonObject, std::weak_ptr<SurfaceLifetime> = {});
    void installAgentCaller(SurfaceModel &);
    std::weak_ptr<SurfaceLifetime> errorOrigin(const A2uiErrorInfo &) const;
    void processNow(QJsonValue, ExecutionContext);
    void apply(const AgentToRendererMessage &, const std::optional<ValidationConfig> &, bool malformedBarePath, bool peerInput);
    void update(SurfaceModel &, QJsonArray, const std::optional<ValidationConfig> &, bool malformedBarePath);
    void forward(SurfaceModel &);
};
}
