// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "nodeview.h"
#include <quick/surface/surfacecontext.h>
#include <quick/surface/a2uisurface.h>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlProperty>
#include <QJSValue>
#include <QScopeGuard>

namespace a2ui::quick {
NodeView::NodeView(contract::Node *node, SurfaceContext *context, QQuickItem *parent, QString parentType, bool deferRefresh)
    : AbstractNodeView(parent), m_node(node), m_context(context), m_parentType(std::move(parentType))
{
    contract::ViewContext::get(this)->setFactory(context);
    if (node) {
        connect(node, &contract::Node::identityChanged, this, &NodeView::refresh);
        connect(node, &contract::Node::propsChanged, this, [this] {
            if (auto *core = coreNode(); core && core->disposed()) {
                // A replacement is retargeted synchronously in its stable slot.
                // Let that notification stack finish before clearing a retired view.
                QMetaObject::invokeMethod(this, &NodeView::refresh, Qt::QueuedConnection);
            } else refresh();
        });
        connect(node, &QObject::destroyed, this, &NodeView::refresh);
    }
    connect(context, &SurfaceContext::fallbacksChanged, this, &NodeView::refresh);
    for (auto *p = contract::ViewContext::parentItem(this); p; p = contract::ViewContext::parentItem(p)) {
        if (auto *view = qobject_cast<NodeView *>(p)) {
            connect(view, &NodeView::accessibilityChanged, this, &NodeView::accessibilityChanged);
            break;
        }
    }
    if (!deferRefresh) refresh();
}
NodeView::~NodeView() { clear(); }
ComponentNode *NodeView::coreNode() const
{
    auto *source = m_node ? qobject_cast<ComponentSource *>(m_node->source()) : nullptr;
    return source ? source->coreNode() : nullptr;
}
QString NodeView::stateName() const
{
    auto *node = coreNode();
    if (!node) return QStringLiteral("pending");
    switch (node->state()) {
    case ComponentNode::Resolved: return QStringLiteral("resolved");
    case ComponentNode::Pending: return QStringLiteral("pending");
    case ComponentNode::UnknownType: return QStringLiteral("unknown-type");
    case ComponentNode::Cyclic: return QStringLiteral("cyclic");
    }
    return {};
}
bool NodeView::accessibilityHidden() const
{
    auto *source = m_node ? qobject_cast<ComponentSource *>(m_node->source()) : nullptr;
    const bool own = source && source->props().value(QStringLiteral("@accessibility")).toMap().value(QStringLiteral("hidden")).toBool();
    if (own) return true;
    for (auto *p = contract::ViewContext::parentItem(const_cast<NodeView *>(this)); p; p = contract::ViewContext::parentItem(p))
        if (auto *view = qobject_cast<NodeView *>(p)) return view->accessibilityHidden();
    return false;
}
qreal NodeView::contractMargin() const { return m_item ? m_item->property("contractMargin").toDouble() : 0; }
qreal NodeView::contractMinimumWidth() const
{
    return m_item ? m_item->property("contractMinimumWidth").toDouble() : 0;
}
void NodeView::clear()
{
    disconnect(m_targetDestroyed);
    delete m_accessibility;
    m_accessibility = nullptr;
    m_accessibilityTarget = nullptr;
    QPointer<NodeView> alive(this);
    const auto item = m_item;
    m_item = nullptr;
    if (item) {
        disconnect(item, nullptr, this, nullptr);
        // Detach synchronously. Delay reclamation so deleteSurface is safe from
        // within a QML native signal handler on this implementation.
        item->setVisible(false);
        if (!alive) return;
        if (!item) return;
        item->setParentItem(nullptr);
        if (!alive) return;
        if (!item) return;
        item->setParent(nullptr);
        if (!alive) return;
        if (!item) return;
        // Any native signal (popup opened/closed, tab selection, clicked),
        // not only invokeAction(), can unmount us while Qt is delivering it.
        item->deleteLater();
    }
    m_item = nullptr;
    m_implementationFacade = nullptr;
    if (m_creationContext) m_creationContext->deleteLater();
    m_creationContext = nullptr;
    m_url = QUrl{};
    m_catalogId.clear(); m_type.clear(); m_componentIdentity = nullptr;
}
void NodeView::refresh() noexcept
{
    QPointer<NodeView> surviving(this);
    try {
        if (m_refreshLimitReached) return;
        if (m_refreshing) {
            m_refreshPending = true;
            return;
        }
        QPointer<NodeView> alive(this);
        m_refreshing = true;
        constexpr int maximumPasses = 8;
        int passes = 0;
        do {
            m_refreshPending = false;
            refreshOnce();
            if (!alive) return;
            ++passes;
        } while (m_refreshPending && passes < maximumPasses);
        m_refreshing = false;
        if (m_refreshPending) {
            m_refreshPending = false;
            // Suppress reentrant refresh from the diagnostic itself as well.
            m_refreshLimitReached = true;
            if (m_context && m_context->active && m_context->surface) {
                m_context->surface->report({QStringLiteral("StateError"), QStringLiteral("INVALID_STATE"),
                    QStringLiteral("Component refresh exceeded its reentrancy limit"), {}, {}, {}, {}});
            }
            if (alive) m_refreshLimitReached = false;
        }
    } catch (const std::exception &error) {
        if (surviving && m_context && m_context->active) m_context->host->failMount(QString::fromUtf8(error.what()));
    } catch (...) {
        if (surviving && m_context && m_context->active) m_context->host->failMount(QStringLiteral("Unknown component rendering failure"));
    }
}
void NodeView::refreshOnce()
{
    if (!m_context || !m_context->active) { clear(); return; }
    // A native container completes by constructing ChildViews. Finish that
    // QQmlComponent before instantiating their implementations: Qt caps nested
    // creation of one compiled QML type, independently of graph recursion.
    // The surface drains this worklist synchronously after completeCreate.
    if (m_context->creationDepth) { m_context->schedule(this); return; }
    QPointer<NodeView> alive(this);
    const QPointer<SurfaceContext> context = m_context;
    const auto active = [&] {
        return alive && context && context == m_context && context->active
            && context->engine && context->surface && !context->surface->isDisposed();
    };
    contract::ViewContext::get(this)->setProperty("componentType", m_node ? m_node->type() : QString{});
    auto *source = m_node ? qobject_cast<ComponentSource *>(m_node->source()) : nullptr;
    if (m_source != source) {
        m_privateProps.reset();
        m_source = source;
        if (source && source->coreNode()) m_privateProps = source->coreNode()->trackConnection(
            connect(source, &contract::NodeSource::propsChanged, this, &NodeView::refresh), NodeConnectionKind::QuickBridge);
    }
    QPointer<ComponentNode> node = coreNode();
    QPointer<QQmlComponent> component;
    QString accessibilityTarget;
    bool fallback = false;
    const auto state = stateName();
    QVariantMap info{{QStringLiteral("componentId"), node ? node->componentId() : QStringLiteral("root")}};
    if (!m_parentType.isEmpty()) info.insert(QStringLiteral("parentComponentType"), m_parentType);
    if (node && !node->disposed() && node->state() == ComponentNode::Resolved) {
        if (const auto *impl = m_context->registry->find(node->catalogId(), node->type())) {
            component = m_context->registry->component(impl->registeredUrl);
            accessibilityTarget = impl->accessibilityTarget;
            if (component && component == m_failedComponent && node->id() == m_failedNode) {
                component = nullptr;
                info.insert(QStringLiteral("error"), QVariantMap{{QStringLiteral("type"), QStringLiteral("creation-failed")}, {QStringLiteral("componentType"), node->type()}});
            }
        } else {
            info.insert(QStringLiteral("error"), QVariantMap{{QStringLiteral("type"), QStringLiteral("unresolved-reference")}, {QStringLiteral("componentType"), node->type()}});
            if (m_context->firstMissingImplementation(node)) {
                m_context->surface->report({QStringLiteral("IntegrityError"), QStringLiteral("UNKNOWN_COMPONENT_TYPE"),
                    QStringLiteral("No Quick implementation registered for %1").arg(node->type()), {}, {}, node->componentId(), {}});
                if (!active()) return;
                if (!m_context->surface || m_context->surface->isDisposed()) { return; }
            }
        }
    } else if (state != QLatin1String("pending")) {
        info.insert(QStringLiteral("error"), QVariantMap{{QStringLiteral("type"), state}, {QStringLiteral("componentType"), node ? node->type() : QString{}}});
    }
    if (!component && (!node || !node->disposed())) {
        fallback = true;
        component = info.contains(QStringLiteral("error")) ? m_context->host->errorFallback() : m_context->host->pendingFallback();
    }
    const QUrl url = component ? component->url() : QUrl{};
    const auto catalogId = node ? node->catalogId() : QString{};
    const auto type = node ? node->type() : QString{};
    if (component && m_item && m_url == url && m_isFallback == fallback && m_catalogId == catalogId && m_type == type
        && (!fallback || (m_componentIdentity == component && m_fallbackInfo == info))) {
        if (m_implementationFacade) m_implementationFacade->setSource(m_node ? m_node->source() : nullptr);
        if (!active()) return;
        auto *currentSource = m_node ? qobject_cast<ComponentSource *>(m_node->source()) : nullptr;
        if (m_accessibility) {
            m_accessibility->setProperty("attributes", currentSource
                ? currentSource->props().value(QStringLiteral("@accessibility"), QVariantMap{}) : QVariantMap{});
        }
        emit accessibilityChanged();
        if (!active()) return;
        return;
    }
    clear();
    if (!active()) return;
    if (component && component->isReady() && m_context->engine) {
        struct CreationGuard {
            QPointer<QQmlComponent> component;
            QPointer<SurfaceContext> context;
            CreationGuard(QQmlComponent *c, SurfaceContext *s) : component(c), context(s) { ++context->creationDepth; c->setProperty("a2uiCreating", true); }
            ~CreationGuard() {
                if (context) --context->creationDepth;
                if (component) {
                    component->setProperty("a2uiCreating", false);
                    if (component && component->property("a2uiEphemeral").toBool()) component->deleteLater();
                }
            }
        } creating(component, m_context);
        if (!component || !active()) return;
        auto *parentContext = component->creationContext();
        if (!parentContext) parentContext = m_context->engine->rootContext();
        m_creationContext = new QQmlContext(parentContext, this);
        QPointer<QObject> object = component->beginCreate(m_creationContext);
        bool retained = false;
        const auto cleanup = qScopeGuard([&] { if (object && !retained) object->deleteLater(); });
        bool incomplete = true;
        const auto complete = [&] {
            if (!incomplete) return;
            incomplete = false;
            if (component) component->completeCreate();
        };
        const auto completion = qScopeGuard(complete);
        if (!component || !active()) return;
        if (object) {
            QQmlEngine::setObjectOwnership(object, QQmlEngine::CppOwnership);
            QPointer<QQuickItem> item = qobject_cast<QQuickItem *>(object.data());
            if (item) {
                item->setParent(this);
                item->setParentItem(this);
                contract::ViewContext::get(item)->setFactory(m_context);
                if (!component || !object || !active()) return;
            }
            if (!fallback) {
                // A virtualized delegate may outlive its model facade during a
                // native notification. Give its QML bindings a facade owned by
                // the implementation, backed by the same shared source bridge.
                m_implementationFacade = new contract::Node(m_node ? m_node->source() : nullptr, object, true);
            }
            component->setInitialProperties(object, fallback ? QVariantMap{{QStringLiteral("info"), info}}
                : QVariantMap{{QStringLiteral("node"), QVariant::fromValue(m_implementationFacade.data())}});
            if (!component || !object || !active()) return;
            if (item) m_context->popups->watch(item);
            complete();
            // Completion can destroy the borrowed Component or withdraw the mount.
            if (!component || !object || !active()) return;
            if (!m_context->active || !m_context->surface || m_context->surface->isDisposed()) {
                if (object) object->deleteLater();
                return;
            }
            if (item && !component->isError()) {
                m_item = item;
                retained = true;
                m_url = url;
                m_catalogId = catalogId; m_type = type; m_isFallback = fallback; m_componentIdentity = component;
                m_fallbackInfo = info;
                if (node) {
                    item->setObjectName(QStringLiteral("a2ui.%1.%2").arg(m_context->surface->id(), node->componentId()));
                    item->setProperty("a2uiComponentId", node->componentId());
                    item->setProperty("a2uiType", node->type());
                    item->setProperty("a2uiDataPath", node->dataPath());
                    item->setProperty("a2uiInstanceId", node->instanceId());
                    item->setProperty("a2uiNodeId", node->id());
                    if (!active()) return;
                }
                QQmlProperty(item, QStringLiteral("contractMargin")).connectNotifySignal(this, SIGNAL(contractMarginChanged()));
                QQmlProperty(item, QStringLiteral("contractMinimumWidth")).connectNotifySignal(this, SIGNAL(contractMinimumWidthChanged()));
                connect(item, &QQuickItem::implicitWidthChanged, this, &NodeView::sync);
                connect(item, &QQuickItem::implicitHeightChanged, this, &NodeView::sync);
                if (!fallback) {
                    setupAccessibility(accessibilityTarget);
                    if (!active()) return;
                    // Native editor identity can change with a mode/variant.
                    // Observe the contract's input property, not its QML shape.
                    QQmlProperty(item, accessibilityTarget).connectNotifySignal(this, SLOT(retargetAccessibility()));
                }
            } else {
                object->deleteLater();
                creationFailed(component, catalogId, type, fallback, item ? component->errorString() : QStringLiteral("Component root must be a QQuickItem"));
                if (!active()) return;
            }
        }
        if (!component || !active()) return;
        if (!object || component->isError()) {
            creationFailed(component, catalogId, type, fallback, component->errorString());
            if (!active()) return;
        }
    } else if (component && !component->isReady()) {
        creationFailed(component, catalogId, type, fallback, component->errorString());
        if (!active()) return;
    }
    // QML construction must finish before a view can request its children.
    // Otherwise an item view fills its viewport with incomplete zero-size rows.
    // Keep the model object stable and publish rows synchronously here.
    if (m_implementationFacade) m_implementationFacade->completeCreation();
    if (!active()) return;
    sync();
    if (!active()) return;
    emit hasContentsChanged();
    if (!active()) return;
    emit contractMarginChanged();
    if (!active()) return;
    emit contractMinimumWidthChanged();
    if (!active()) return;
    emit accessibilityChanged();
    if (!active()) return;
    m_context->drain();
    if (active()) polishContents();
}
void NodeView::polishContents()
{
    QPointer<NodeView> alive(this);
    if (m_item) m_item->ensurePolished();
    if (alive) sync();
}
void NodeView::creationFailed(QQmlComponent *component, const QString &catalog, const QString &type, bool fallback, QString reason)
{
    const auto identity = coreNode() ? coreNode()->id() : QString{};
    if (m_failedComponent == component && m_failedNode == identity) return;
    m_failedComponent = component;
    m_failedNode = identity;
    const auto message = QStringLiteral("Catalog %1 component %2 (%3): %4").arg(catalog, type, component->url().toString(), reason);
    QPointer<NodeView> alive(this);
    auto *host = m_context->host.data();
    if (!fallback && host->errorFallback() && host->errorFallback() != component) {
        emit host->mountFailed(message);
        if (alive && m_context && m_context->active) m_refreshPending = true;
    } else {
        host->failMount(message);
    }
}
void NodeView::retargetAccessibility()
{
    if (m_item) setupAccessibility(m_accessibilityTargetName);
}
void NodeView::setupAccessibility(const QString &targetName)
{
    m_accessibilityTargetName = targetName;
    if (!m_item || !m_context || !m_context->active) return;
    auto *source = m_node ? qobject_cast<ComponentSource *>(m_node->source()) : nullptr;
    const auto attributes = source
        ? source->props().value(QStringLiteral("@accessibility"), QVariantMap{}) : QVariantMap{};
    disconnect(m_targetDestroyed);
    delete m_accessibility;
    m_accessibility = nullptr;
    auto *target = targetName.isEmpty() ? m_item.data() : m_item->property(targetName.toUtf8().constData()).value<QQuickItem *>();
    if (!target && !targetName.isEmpty()) target = m_item->findChild<QQuickItem *>(targetName);
    if (!target) target = m_item;
    m_accessibilityTarget = target;
    m_targetDestroyed = connect(target, &QObject::destroyed, this, [this, targetName] {
        QMetaObject::invokeMethod(this, [this, targetName] { if (m_item) setupAccessibility(targetName); }, Qt::QueuedConnection);
    });
    auto *component = m_context->registry->component(QUrl(QStringLiteral("qrc:/qt/qml/A2UI/nodes/Accessibility.qml")));
    if (!component || !component->isReady()) {
        if (component) creationFailed(component, m_catalogId, m_type, true, component->errorString());
        return;
    }
    QPointer<NodeView> alive(this);
    QPointer<QObject> object = component->beginCreate(m_creationContext);
    if (!alive) return;
    if (!object) return;
    object->setParent(this);
    component->setInitialProperties(object, {{QStringLiteral("target"), QVariant::fromValue(target)},
        {QStringLiteral("implementation"), QVariant::fromValue(m_item.data())},
        {QStringLiteral("node"), QVariant::fromValue(m_implementationFacade.data())}, {QStringLiteral("view"), QVariant::fromValue(this)},
        {QStringLiteral("attributes"), attributes}});
    component->completeCreate();
    if (!alive) return;
    if (component->isError()) {
        object->deleteLater();
        creationFailed(component, m_catalogId, m_type, true, component->errorString());
    }
    else m_accessibility = object;
}
void NodeView::sync()
{
    // A virtual view can reclaim this delegate synchronously when its extent
    // changes. Never access this after an implicit-size notification deletes it.
    QPointer<NodeView> alive(this);
    const auto width = m_item ? m_item->implicitWidth() : 0;
    setImplicitWidth(width);
    if (!alive) return;
    // Width observers can reflow or replace the implementation. Read its
    // current height only after checking that this dispatcher survived.
    setImplicitHeight(m_item ? m_item->implicitHeight() : 0);
    if (alive) polish();
}
void NodeView::geometryChange(const QRectF &geometry, const QRectF &old)
{
    AbstractNodeView::geometryChange(geometry, old);
    polish();
}
void NodeView::updatePolish() { if (m_item) m_item->setSize(size()); }
}
