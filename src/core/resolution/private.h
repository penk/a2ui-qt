// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <core/processing/surfaceaccess.h>
#include "node.h"
#include <core/datamodel/datacontext.h>
#include <map>
#include <QJsonArray>

namespace a2ui::resolution {
// Internal immutable membership token. Public props() expands it into a node
// list; adapter snapshots expose its model without touching unseen rows.
struct ChildListValue {
    ChildListModel *model = nullptr;
    QStringList instances;
    QList<quint64> generations;
    bool operator==(const ChildListValue &) const = default;
};
struct Endpoint {
    bool active = true;
    QPointer<ComponentNode> node;
    DataContext context;
    QString path;
    QJsonObject action;
    Endpoint(ComponentNode *n, DataContext c) : node(n), context(std::move(c)) {}
};
struct BoundValue {
    QJsonValue payload;
    PropertyKind kind;
    Schema valueSchema = QJsonValue(QJsonValue::Undefined);
    EvaluationUse use = EvaluationUse::Binding;
    Evaluation value;
    StateSubscription<Evaluation> subscription;
    std::shared_ptr<Endpoint> endpoint;
};
struct TemplateWatch {
    QString path;
    qsizetype count = 0;
    StateSubscription<QJsonValue> subscription;
};
struct NodeData {
    std::weak_ptr<ResolverState> resolver;
    QPointer<ComponentNode> object, parent;
    QString instance, unique, component, type, scope;
    ComponentNode::NodeState state = ComponentNode::Pending;
    int depth = 0;
    std::optional<qsizetype> index;
    bool disposed = false, initial = true, retiring = false;
    bool lazy = false;
    qsizetype retainedSubtree = 0;
    quint64 lastAccess = 0;
    QString slot;
    std::optional<ComponentModel> definition;
    QVariant impl, metadata;
    QVariantMap props;
    QJsonArray checks;
    QMap<QString, ComponentNode *> childSlots;
    QMap<QString, ChildListModel *> lists;
    ChildListModel *empty = nullptr;
    QMap<QString, std::shared_ptr<BoundValue>> bindings;
    QMap<QString, std::shared_ptr<Endpoint>> actions;
    QMap<QString, std::shared_ptr<TemplateWatch>> templates;
    std::vector<std::function<void()>> cleanups;
    EventSource<int> destroyed;
    qsizetype propsListeners = 0, metadataListeners = 0, quickListeners = 0;
    quint64 nextLease = 0;
    std::map<quint64, std::shared_ptr<detail::Slot>> connectionLeases;
    explicit NodeData(ReactiveScheduler scheduler) : destroyed(std::move(scheduler)) {}
};
// State touched while computing a generation, before any model or property
// notification is published. The journal contains only affected existing nodes.
struct NodeBackup {
    std::shared_ptr<NodeData> data;
    std::optional<ComponentModel> definition;
    QVariant impl, metadata;
    QVariantMap props;
    QJsonArray checks;
    QMap<QString, ComponentNode *> childSlots;
    QMap<QString, ChildListModel *> lists;
    QMap<QString, std::shared_ptr<BoundValue>> bindings;
    QMap<QString, std::shared_ptr<Endpoint>> actions;
    QMap<QString, std::shared_ptr<TemplateWatch>> templates;
    explicit NodeBackup(std::shared_ptr<NodeData> d)
        : data(d), definition(d->definition), impl(d->impl), metadata(d->metadata),
          props(d->props), checks(d->checks), childSlots(d->childSlots), lists(d->lists),
          bindings(d->bindings), actions(d->actions), templates(d->templates) {}
    void restore();
};
struct ResolverState : std::enable_shared_from_this<ResolverState> {
    QPointer<NodeResolver> object;
    QPointer<SurfaceModel> surface;
    QObject *arena = nullptr;
    QPointer<ComponentNode> root;
    ReactiveScheduler scheduler;
    std::shared_ptr<int> flushKey = std::make_shared<int>(0);
    qsizetype quickListeners = 0;
    quint64 nextLease = 0;
    std::map<quint64, std::shared_ptr<detail::Slot>> connectionLeases;
    Subscription definitions, recovery;
    std::shared_ptr<SurfaceLifetime::ResolverObserver> observer;
    QMetaObject::Connection teardown;
    bool disposed = false, rootDirty = false;
    bool onDemand = false, trimQueued = false;
    quint64 accessClock = 0;
    qsizetype liveCount = 0, lastResolved = 0, propsEmissions = 0;
    QHash<QString, QSet<ComponentNode *>> instances;
    QSet<ComponentNode *> dirty, retryDirty;
    QHash<QString, quint64> generations, reported;
    std::vector<ComponentNode *> retired, created;
    std::vector<NodeBackup> journal;
    std::vector<std::shared_ptr<Endpoint>> deactivate;
    struct ListUpdate { QPointer<ChildListModel> list; QList<ChildListModel::Entry> nodes; };
    std::vector<ListUpdate> listUpdates;
    quint64 nextInstance = 0;
    struct Publication { QPointer<ComponentNode> node; bool props, metadata; int depth; };
    std::vector<Publication> publications;
    explicit ResolverState(SurfaceModel &s) : surface(&s), scheduler(detail::SurfaceAccess::scheduler(s)) {}
    ~ResolverState();
    void schedule(ComponentNode *);
    void flush();
    ComponentNode *mount(ComponentNode *, QString key, QString component, QString scope,
                         std::optional<qsizetype> index, ComponentNode *old = nullptr, QString instance = {});
    ComponentNode *materialize(ComponentNode *, const ChildListModel::Entry &);
    void queueTrim();
    void trim();
    void commit(bool recover = true);
    void refresh(ComponentNode *);
    void reportPlaceholder(ComponentNode *);
    void rollback(ComponentNode *);
    void failed(std::exception_ptr);
    void retire(ComponentNode *);
    void stop() noexcept;
    SubscriptionStats stats() const;
};
QString propertyPath(QStringView);
QVariant propertyAt(const QVariantMap &, QStringView);
}

Q_DECLARE_METATYPE(a2ui::resolution::ChildListValue)
