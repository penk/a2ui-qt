// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <core/catalog/catalog.h>
#include "rpchandler.h"
#include <core/datamodel/datamodel.h>
#include <QObject>
#include <QUrl>
#include <map>

namespace a2ui {
namespace detail { class SurfaceAccess; class ComponentGraph; }
struct ValidationConfig {
    bool allowOrphanComponents = false, allowDanglingReferences = false;
    bool allowMissingRoot = false, allowUnknownElements = false;
    std::optional<QStringList> allowedMessages;
};
struct HostFunctions {
    QString locale = QStringLiteral("en-US");
    QUrl baseUrl;
    std::function<void(const QUrl &)> openUrl;
    std::function<QString()> timestamp;
};
class SurfaceModel;
struct TextAllocation;
struct AgentCallCache;
struct ActionContinuation;
struct SurfaceLifetime {
    SurfaceModel *owner = nullptr;
    std::shared_ptr<AgentCallCache> agentCalls;
    std::function<RpcHandle()> deferAgentCalls;
    std::function<std::function<bool()>()> capturePeer;
    std::function<bool()> admitAction;
    std::map<quint64, std::shared_ptr<ActionContinuation>> actions;
    quint64 nextAction = 0;
    qsizetype actionBytes = 0, actionSubscriptions = 0;
    qsizetype evaluatedTextBytes = 0, peakEvaluatedTextBytes = 0;
    qsizetype maxEvaluatedTextBytes = limits::SurfaceTextBytes;
    struct EvaluationPass {
        bool textLimitReported = false;
        QSet<const void *> resolverFailures;
    };
    std::shared_ptr<EvaluationPass> evaluationPass;
    quint64 nextTextAllocation = 0;
    std::map<quint64, std::weak_ptr<TextAllocation>> textAllocations;
    size_t nextEvaluationCompaction = 256;
    std::vector<std::weak_ptr<detail::Slot>> evaluations;
    // Mount-owned QObject signal leases supplement the value-layer ledger.
    struct ResolverObserver { std::function<SubscriptionStats()> snapshot; };
    std::vector<std::weak_ptr<ResolverObserver>> resolverObservers;
};
namespace detail {
// Nested mount/flush/snapshot work shares its enclosing pass, including error
// delivery that starts a scheduler drain. No generation counter participates.
class EvaluationPassScope {
public:
    explicit EvaluationPassScope(std::shared_ptr<SurfaceLifetime> lifetime)
        : m_lifetime(std::move(lifetime))
    {
        if (m_lifetime && !m_lifetime->evaluationPass) {
            m_lifetime->evaluationPass = std::make_shared<SurfaceLifetime::EvaluationPass>();
            m_ownsPass = true;
        }
    }
    ~EvaluationPassScope() {
        if (m_ownsPass) m_lifetime->evaluationPass.reset();
    }
    EvaluationPassScope(const EvaluationPassScope &) = delete;
    EvaluationPassScope &operator=(const EvaluationPassScope &) = delete;
private:
    std::shared_ptr<SurfaceLifetime> m_lifetime;
    bool m_ownsPass = false;
};
}
struct A2UICORE_EXPORT ComponentModel {
    QString id, type;
    std::shared_ptr<const Catalog> catalog;
    QJsonObject properties;
    QVariant metadata;
    bool operator==(const ComponentModel &) const = default;
    QJsonObject json() const;
};
struct ComponentChange {
    enum Kind { Created, Updated, Removed, Metadata } kind;
    QString id;
};
struct ComponentReference { QString id; JsonPointer path; bool collection = false; };
class A2UICORE_EXPORT SurfaceComponentsModel {
public:
    explicit SurfaceComponentsModel(ReactiveScheduler = ReactiveScheduler());
    std::optional<ComponentModel> get(QStringView) const;
    QMap<QString, ComponentModel> snapshot() const { return m_components; }
    qsizetype size() const { return m_components.size(); }
    void validateComponentsUpdate(const QList<ComponentModel> &, const ValidationConfig &) const;
    void validateTopology(const ValidationConfig &) const;
    QList<A2uiErrorInfo> validateReferences(const ValidationConfig &) const;
    void addComponent(ComponentModel);
    void replaceComponents(const QList<ComponentModel> &);
    void removeComponent(QStringView);
    void setMetadata(QString, QVariant);
    void setExtension(QString, QString, QJsonValue);
    void removeExtension(QStringView, QStringView);
    /// Borrows a subscribe-only source on the owner thread. Does not throw.
    const EventSource<ComponentChange> &changes() const { return m_changes; }
    void dispose() noexcept;
    static QList<ComponentReference> references(const ComponentModel &);
private:
    friend class detail::ComponentGraph;
    QMap<QString, ComponentModel> m_components;
    mutable std::shared_ptr<detail::ComponentGraph> m_graph;
    void componentChanged(const QString &);
    ReactiveScheduler m_scheduler;
    EventSource<ComponentChange> m_changes;
    bool m_disposed = false;
};
/// Trusted gesture intent for a synchronous action on the owner thread.
enum class ActivationIntent { Passive, UserGesture };
struct ActionDispatchOptions {
    /// Owned metadata snapshot attached to the outgoing action.
    QVariant metadata;
    /// Invoked on completion on the owner thread; may re-enter or destroy owners.
    std::function<void(QJsonValue)> completion;
    /// Creates empty action options. Does not throw or invoke callbacks.
    ActionDispatchOptions() = default;
    /// Owns metadata and callback. No activation is inferred from these values.
    /// Use on the owner thread; moving the values does not invoke callbacks.
    explicit ActionDispatchOptions(QVariant m, std::function<void(QJsonValue)> done = {})
        : metadata(std::move(m)), completion(std::move(done)) {}
};
struct SurfaceModelDiagnostics {
    qsizetype evaluatedTextBytes = 0;
    qsizetype peakEvaluatedTextBytes = 0;
    qsizetype retainedActionBytes = 0;
};
class A2UICORE_EXPORT SurfaceModel : public QObject {
    Q_OBJECT
public:
    SurfaceModel(QString id, QMap<QString, std::shared_ptr<const Catalog>>, std::optional<QString> defaultCatalog = {},
                 bool sendDataModel = false, HostFunctions = {},
                 qsizetype maxDataModelBytes = limits::SurfaceDataBytes,
                 qsizetype maxEvaluatedTextBytes = limits::SurfaceTextBytes);
    ~SurfaceModel() override;
    QString id() const { return m_id; }
    bool sendDataModel() const { return m_sendDataModel; }
    bool isDisposed() const { return m_disposed; }
    /// Borrows the owned data model on this thread. Does not throw.
    DataModel &dataModel() { return m_data; }
    /// Borrows the owned data model for reading on this thread. Does not throw.
    const DataModel &dataModel() const { return m_data; }
    /// Borrows the component store on this thread. Does not throw.
    SurfaceComponentsModel &componentsModel() { return m_components; }
    /// Borrows the component store for reading on this thread. Does not throw.
    const SurfaceComponentsModel &componentsModel() const { return m_components; }
    std::shared_ptr<const Catalog> resolveCatalog(std::optional<QString> = {}) const;
    QMap<QString, std::shared_ptr<const Catalog>> availableCatalogs() const { return m_catalogs; }
    std::optional<QString> defaultCatalogId() const { return m_default; }
    QVariant metadata() const { return m_metadata.value(); }
    /// Borrows a read/subscribe-only state source on this thread. Does not throw.
    const StateSource<QVariant> &metadataSource() const { return m_metadata; }
    void setMetadata(QVariant);
    void setExtension(QString, QJsonValue);
    void removeExtension(QStringView);
    /// Borrows a subscribe-only source on this thread. Does not throw.
    const EventSource<QJsonObject> &actions() const { return m_actions; }
    /// Borrows a subscribe-only source on this thread. Does not throw.
    const EventSource<A2uiErrorInfo> &errors() const { return m_errors; }
    /// Borrows a subscribe-only source on this thread. Does not throw.
    const EventSource<A2uiErrorInfo> &warnings() const { return m_warnings; }
    void report(A2uiErrorInfo);
    /// Dispatches synchronously on the owner thread; callbacks may re-enter or destroy this.
    /// Only intent supplies activation. Options own metadata and a completion callback.
    /// False on refusal before admission; true once accepted, even if execution fails.
    bool dispatchAction(QJsonObject, QString sourceComponentId, ActionDispatchOptions = {},
                        QString scope = QStringLiteral("/"), std::optional<qsizetype> index = {},
                        ActivationIntent intent = ActivationIntent::Passive);
    // Resolved snapshots without live nodes.
    QMap<QString, QJsonObject> resolvedComponents(bool coerceProperties = true);
    SubscriptionStats subscriptionStats() const;
    HostFunctions &hostFunctions() { return m_host; }
    // Releases payloads synchronously. A borrowed pointer may inspect identity,
    // disposal state and empty stores until DeferredDelete; writes/actions and
    // new subscriptions are refused. Keep QPointer for any later event turn.
    void dispose() noexcept;
    SurfaceModelDiagnostics diagnostics() const { // owning-thread snapshot
        return {m_lifetime->evaluatedTextBytes, m_lifetime->peakEvaluatedTextBytes, m_lifetime->actionBytes};
    }
signals:
    void aboutToDispose();
    void disposed();
private:
    friend class detail::SurfaceAccess;
    void setAgentFunctionCaller(AgentFunctionCaller, std::function<RpcHandle()> defer = {});
    QString m_id;
    QMap<QString, std::shared_ptr<const Catalog>> m_catalogs;
    std::optional<QString> m_default;
    bool m_sendDataModel, m_disposed = false;
    ReactiveScheduler m_scheduler;
    DataModel m_data;
    SurfaceComponentsModel m_components;
    StateSource<QVariant> m_metadata;
    EventSource<QJsonObject> m_actions;
    EventSource<A2uiErrorInfo> m_errors, m_warnings;
    HostFunctions m_host;
    std::shared_ptr<SurfaceLifetime> m_lifetime;
};
class A2UICORE_EXPORT SurfaceGroupModel : public QObject {
    Q_OBJECT
public:
    ~SurfaceGroupModel() override;
    /// Returns a nullable surface borrowed from this group on its owner thread.
    /// Removal invalidates the borrow. Does not invoke callbacks; allocation can throw.
    SurfaceModel *surface(QStringView);
    /// Returns a nullable read-only borrow on the owner thread. Allocation can throw.
    const SurfaceModel *surface(QStringView) const;
    QStringList surfaceIds() const;
    void addSurface(std::unique_ptr<SurfaceModel>);
    void deleteSurface(QStringView);
    void dispose() noexcept;
signals:
    void surfaceAdded(SurfaceModel *);
    void surfaceAboutToBeRemoved(QString);
    void surfaceRemoved(QString);
private:
    std::map<QString, std::unique_ptr<SurfaceModel>> m_surfaces;
    ReactiveScheduler m_scheduler;
    QSet<QString> m_removing;
    bool m_disposed = false;
};
}
