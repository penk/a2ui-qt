// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <core/processing/surface.h>
#include <QAbstractListModel>
#include <QPointer>

namespace a2ui {
namespace resolution { struct ResolverState; struct NodeData; struct Endpoint; }
enum class NodeConnectionKind { Props, Metadata, QuickBridge };
struct A2UICORE_EXPORT ResolvedBinding {
    QJsonValue value = QJsonValue(QJsonValue::Undefined);
    bool operator==(const ResolvedBinding &) const = default;
};
struct A2UICORE_EXPORT WritableBinding : ResolvedBinding {
    void set(QJsonValue) const;
    bool operator==(const WritableBinding &) const;
private:
    std::weak_ptr<resolution::Endpoint> endpoint;
    friend class GenericBinder;
};
class A2UICORE_EXPORT NodeAction {
public:
    /// Invokes on the owner thread with explicit trusted intent. Options own their values.
    /// May re-enter or destroy owners. False for expired capabilities or admission refusal.
    /// True once accepted, even when execution subsequently fails.
    bool invoke(ActionDispatchOptions = {}, ActivationIntent = ActivationIntent::Passive) const;
    bool operator==(const NodeAction &) const;
private:
    std::weak_ptr<resolution::Endpoint> endpoint;
    friend class GenericBinder;
};
class ComponentNode;
class A2UICORE_EXPORT ChildListModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Role { NodeRole = Qt::UserRole + 1, InstanceIdRole };
    explicit ChildListModel(QObject *parent = nullptr);
    ~ChildListModel() override;
    int rowCount(const QModelIndex & = {}) const override;
    QVariant data(const QModelIndex &, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    ComponentNode *at(int) const;
private:
    struct Entry {
        QString key, instance, component, scope;
        std::optional<qsizetype> index;
        QPointer<ComponentNode> node;
        quint64 generation = 0;
        bool operator==(const Entry &) const = default;
    };
    struct Sequence;
    std::unique_ptr<Sequence> d;
    void reconcile(const QList<Entry> &);
    Entry prepare(QString key, QString component, QString scope,
                  std::optional<qsizetype> index, ComponentNode *node = nullptr) const;
    QPointer<ComponentNode> m_owner;

    friend struct resolution::ResolverState;
    friend class GenericBinder;
};
class A2UICORE_EXPORT ComponentNode : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString instanceId READ instanceId CONSTANT)
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(QString componentId READ componentId CONSTANT)
    Q_PROPERTY(QString type READ type CONSTANT)
    Q_PROPERTY(QString dataPath READ dataPath CONSTANT)
    Q_PROPERTY(NodeState state READ state CONSTANT)
    Q_PROPERTY(bool isPlaceholder READ isPlaceholder CONSTANT)
    Q_PROPERTY(bool disposed READ disposed NOTIFY disposedChanged)
    Q_PROPERTY(QVariant impl READ impl CONSTANT)
    Q_PROPERTY(QVariantMap props READ props NOTIFY propsChanged)
    Q_PROPERTY(QVariant metadata READ metadata NOTIFY metadataChanged)
    Q_PROPERTY(a2ui::ChildListModel *children READ children CONSTANT)
public:
    enum NodeState { Resolved, Pending, UnknownType, Cyclic }; Q_ENUM(NodeState)
    ~ComponentNode() override;
    QString instanceId() const; QString id() const; QString componentId() const;
    QString type() const; QString dataPath() const; NodeState state() const;
    // Resolved identity for adapter dispatch; never inferred from wire props.
    QString catalogId() const;
    bool isPlaceholder() const; bool disposed() const; QVariant impl() const;
    QVariantMap props() const; QVariant metadata() const;
    // Same resolved values, with structural lists represented by live models.
    QVariantMap propsWithChildModels() const;
    // Keeps a demand-resolved row alive. Does not count as a subscription.
    [[nodiscard]] std::shared_ptr<void> retain();
    ChildListModel *children() const;
    ChildListModel *childList(QStringView propertyPath) const;
    void write(QStringView propertyPath, QJsonValue);
    /// Invokes a property path synchronously with trusted intent on the owner thread.
    /// May re-enter or destroy owners. False for invalid/disposed actions or admission refusal.
    /// True once accepted, even when execution subsequently fails.
    bool invokeAction(QStringView propertyPath, ActionDispatchOptions = {}, ActivationIntent = ActivationIntent::Passive);
    void addCleanup(std::function<void()>);
    /// Returns an owning subscription on the owner thread. Retain it to keep listening.
    /// Setup can throw A2uiError; callbacks may re-enter or destroy owners.
    [[nodiscard]] Subscription onDestroyed(std::function<void()>);
    SubscriptionStats subscriptionStats() const;
    // Adapter-owned signal connections get explicit RAII leases; harness probes
    // and Qt binding-engine internals do not enter the mount ledger.
    /// Returns an owning subscription on the owner thread. Retain it to keep listening.
    /// Setup can throw A2uiError; callbacks may re-enter or destroy owners.
    [[nodiscard]] Subscription trackConnection(QMetaObject::Connection, NodeConnectionKind = NodeConnectionKind::Props);
signals:
    void propsChanged(); void metadataChanged(); void disposedChanged(); void disposedOnce();
private:
    ComponentNode(std::shared_ptr<resolution::NodeData>, QObject *);
    std::shared_ptr<resolution::NodeData> d;
    friend struct resolution::ResolverState;
    friend class GenericBinder;
    friend class ChildListModel;
    friend class NodeAction;
    friend class NodeResolver;
};
struct NodeResolverDiagnostics {
    qsizetype mountedNodeCount = 0;
    qsizetype lastResolvedNodeCount = 0;
    qsizetype propsEmissionCount = 0;
};
class A2UICORE_EXPORT NodeResolver : public QObject {
    Q_OBJECT
    Q_PROPERTY(a2ui::ComponentNode *rootNode READ rootNode NOTIFY rootNodeChanged)
public:
    enum class ChildResolution { Eager, OnDemand };
    explicit NodeResolver(SurfaceModel &, QObject *parent = nullptr);
    NodeResolver(SurfaceModel &, ChildResolution, QObject *parent = nullptr);
    ~NodeResolver() override;
    ComponentNode *rootNode() const;
    SubscriptionStats subscriptionStats() const;
    void dispose() noexcept;
    /// Returns an owning subscription on the owner thread. Retain it to keep listening.
    /// Setup can throw A2uiError; callbacks may re-enter or destroy owners.
    [[nodiscard]] Subscription trackConnection(QMetaObject::Connection); // root/adapter bridge
    NodeResolverDiagnostics diagnostics() const; // owning-thread diagnostic snapshot
signals:
    void rootNodeChanged();
private:
    std::shared_ptr<resolution::ResolverState> d;
    friend struct resolution::ResolverState;
};
// Schema-plan traversal lives entirely in Core. Adapters only unwrap snapshots.
class A2UICORE_EXPORT GenericBinder {
public:
    static QVariantMap bind(ComponentNode &);
};
}
Q_DECLARE_METATYPE(a2ui::ResolvedBinding)
Q_DECLARE_METATYPE(a2ui::WritableBinding)
Q_DECLARE_METATYPE(a2ui::NodeAction)
Q_DECLARE_METATYPE(a2ui::ComponentApi)
