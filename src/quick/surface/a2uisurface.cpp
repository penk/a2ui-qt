// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "a2uisurface.h"
#include "surfacecontext.h"
#include <quick/nodes/nodeview.h>
#include <QQmlEngine>
#include <QPointerEvent>
#include <QGuiApplication>
#include <QMetaProperty>
#include <QQuickWindow>

namespace a2ui::quick {
SurfaceContext::SurfaceContext(A2uiSurface *view, SurfaceModel *model, QQmlEngine *qmlEngine)
    : ViewFactory(nullptr), host(view), surface(model), engine(qmlEngine),
      registry(&ImplementationRegistry::forEngine(qmlEngine)), popups(new PopupContainment(view, this)), resolver(*model, NodeResolver::ChildResolution::OnDemand), sources(), rootFacade()
{
    connect(popups, &PopupContainment::areaChanged, this, &contract::ViewFactory::popupAreaChanged);
    if (!host) return;
    QQmlComponent styleComponent(qmlEngine, QUrl(QStringLiteral("qrc:/qt/qml/A2UI/nodes/SurfaceStyle.qml")));
    style = qobject_cast<QQuickItem *>(styleComponent.createWithInitialProperties({
        {QStringLiteral("host"), QVariant::fromValue(view)}}));
    if (!style) throw A2uiCatalogError(styleComponent.errorString());
    style->setParent(view);
    style->setParentItem(view);
    rootView = new NodeView(&rootFacade, this, style, {}, true);
    rootView->setParent(this);
    rootLease = resolver.trackConnection(connect(&resolver, &NodeResolver::rootNodeChanged, this, [this] {
        QPointer<SurfaceContext> alive(this);
        try {
            auto *source = sources.source(resolver.rootNode());
            if (!alive || !active) return;
            rootFacade.setSource(source);
            if (alive && rootView) rootView->refresh();
        } catch (const std::exception &error) {
            if (alive && host) host->failMount(QString::fromUtf8(error.what()));
        } catch (...) {
            if (alive && host) host->failMount(QStringLiteral("Unknown root resolution failure"));
        }
    }));
    connect(host, &A2uiSurface::fallbacksChanged, this, &SurfaceContext::fallbacksChanged);
}
SurfaceContext::~SurfaceContext()
{
    delete rootView;
    delete style;
    rootFacade.setSource(nullptr);
    resolver.dispose();
}
contract::AbstractNodeView *SurfaceContext::create(contract::Node *node, QQuickItem *parent, const QString &parentType)
{
    return new NodeView(node, this, parent, parentType);
}
bool SurfaceContext::firstMissingImplementation(ComponentNode *node)
{
    // A delegate can be reconstructed by native ancestry changes. Diagnostics
    // belong to the Core generation, not to the lifetime of that native view.
    for (auto it = m_missingImplementations.begin(); it != m_missingImplementations.end();) {
        if (!it.value() || it.value()->disposed()) it = m_missingImplementations.erase(it);
        else ++it;
    }
    const auto generation = node->id();
    if (m_missingImplementations.contains(generation)) return false;
    m_missingImplementations.insert(generation, node);
    return true;
}
void SurfaceContext::schedule(NodeView *view) { m_pending.emplace_back(view); }
void SurfaceContext::drain()
{
    if (m_draining || creationDepth) return;
    QPointer<SurfaceContext> alive(this);
    m_draining = true;
    while (!m_pending.empty()) {
        std::vector<QPointer<NodeView>> created;
        while (!m_pending.empty()) {
            const auto view = m_pending.front(); m_pending.pop_front();
            if (view) { view->refresh(); created.push_back(view); }
            if (!alive) return;
        }
        // A virtual view needs the row's extent before requesting the next row.
        // Complete descendant layouts first, then their containing layouts.
        for (auto it = created.rbegin(); it != created.rend(); ++it) {
            if (*it) (*it)->polishContents();
            if (!alive) return;
        }
    }
    m_draining = false;
}
A2uiSurface::A2uiSurface(QQuickItem *parent) : QQuickItem(parent)
{
    connect(this, &QQuickItem::parentChanged, this, &A2uiSurface::observeFontAncestors);
    connect(this, &QQuickItem::windowChanged, this, &A2uiSurface::observeFontWindow);
    observeFontWindow(window());
    observeFontAncestors();
    setClip(true);
    setFiltersChildMouseEvents(true);
}
bool A2uiSurface::eventFilter(QObject *object, QEvent *event)
{
    QPointer<A2uiSurface> alive(this);
    if (object == m_fontWindow && event->type() == QEvent::ApplicationFontChange) resolveFont();
    return alive ? QQuickItem::eventFilter(object, event) : false;
}
void A2uiSurface::observeFontWindow(QQuickWindow *window)
{
    if (m_fontWindow) m_fontWindow->removeEventFilter(this);
    m_fontWindow = window;
    if (window) window->installEventFilter(this);
    resolveFont();
}
void A2uiSurface::setFont(const QFont &font)
{
    if (m_requestedFont == font && m_requestedFont.resolveMask() == font.resolveMask()) return;
    m_requestedFont = font;
    resolveFont();
}
void A2uiSurface::observeFontAncestors()
{
    for (const auto &connection : std::as_const(m_fontAncestors)) disconnect(connection);
    m_fontAncestors.clear();
    const auto slot = metaObject()->method(metaObject()->indexOfSlot("resolveFont()"));
    for (auto *item = parentItem(); item; item = item->parentItem()) {
        m_fontAncestors << connect(item, &QQuickItem::parentChanged, this, &A2uiSurface::observeFontAncestors);
        const int index = item->metaObject()->indexOfProperty("font");
        if (index >= 0) {
            const auto property = item->metaObject()->property(index);
            if (property.hasNotifySignal()) m_fontAncestors << connect(item, property.notifySignal(), this, slot);
        }
    }
    resolveFont();
}
void A2uiSurface::resolveFont()
{
    QFont inherited = QGuiApplication::font();
    for (auto *item = parentItem(); item; item = item->parentItem()) {
        const auto font = item->property("font");
        if (font.canConvert<QFont>()) { inherited = font.value<QFont>(); break; }
    }
    auto resolved = m_requestedFont.resolve(inherited);
    resolved.setResolveMask(m_requestedFont.resolveMask());
    if (resolved == m_resolvedFont && resolved.resolveMask() == m_resolvedFont.resolveMask()) return;
    m_resolvedFont = resolved;
    emit fontChanged();
}
bool A2uiSurface::childMouseEventFilter(QQuickItem *item, QEvent *event)
{
    // Gestures must start within the host's surface rectangle. Qt 6.8 can
    // otherwise hit overflowing descendants when visual clipping is disabled.
    // Preserve native grabs for gestures that already started inside.
    if (const auto *pointer = dynamic_cast<QPointerEvent *>(event); pointer && pointer->isBeginEvent()) {
        for (const auto &point : pointer->points()) {
            if (!contains(mapFromScene(point.scenePosition()))) {
                event->accept();
                return true;
            }
        }
    }
    return QQuickItem::childMouseEventFilter(item, event);
}
void A2uiSurface::setWindowPopups(bool value) noexcept
{
    QPointer<A2uiSurface> alive(this);
    try {
        if (m_windowPopups == value) return;
        m_windowPopups = value;
        emit windowPopupsChanged();
    } catch (...) {
        if (alive) failMount(QStringLiteral("Popup containment failed"));
    }
}
A2uiSurface::~A2uiSurface()
{
    m_destroying = true;
    disconnect(this, &QQuickItem::windowChanged, this, &A2uiSurface::observeFontWindow);
    if (m_fontWindow) m_fontWindow->removeEventFilter(this);
    try { unmount(); }
    catch (...) {}
}
void A2uiSurface::setEngine(QQmlEngine *engine) noexcept
{
    if (m_destroying) return;
    QPointer<A2uiSurface> alive(this);
    try {
        if (m_engine == engine && (engine || !m_context)) return;
        const auto revision = ++m_revision;
        QPointer<QQmlEngine> requested(engine);
        unmount();
        if (!alive || m_revision != revision) return;
        disconnect(m_engineDestroyed);
        m_engine = requested;
        if (requested) m_engineDestroyed = connect(requested, &QObject::destroyed, this, [this] { setEngine(nullptr); });
        mount();
    } catch (const std::exception &error) {
        if (alive) failMount(QString::fromUtf8(error.what()));
    } catch (...) {
        if (alive) failMount(QStringLiteral("Unknown engine setup failure"));
    }
}
void A2uiSurface::setSurface(SurfaceModel *surface) noexcept
{
    if (m_destroying) return;
    QPointer<A2uiSurface> alive(this);
    try {
        if (m_surface == surface && (!surface || m_context)) return;
        const auto revision = ++m_revision;
        QPointer<SurfaceModel> requested(surface);
        unmount();
        if (!alive || m_revision != revision) return;
        disconnect(m_dispose);
        m_surface = requested && !requested->isDisposed() ? requested.data() : nullptr;
        observeSurface();
        mount();
        if (alive && m_revision == revision) emit surfaceChanged();
    } catch (const std::exception &error) {
        if (alive) failMount(QString::fromUtf8(error.what()));
    } catch (...) {
        if (alive) failMount(QStringLiteral("Unknown surface mount failure"));
    }
}
void A2uiSurface::observeSurface()
{
    disconnect(m_dispose);
    m_dispose = {};
    if (m_surface) m_dispose = connect(m_surface, &SurfaceModel::aboutToDispose, this, [this, model = m_surface] {
        if (m_surface == model) setSurface(nullptr);
    });
}
void A2uiSurface::failMount(QString message) noexcept
{
    const bool reporting = m_reportingFailure;
    QPointer<A2uiSurface> alive(this);
    m_reportingFailure = true;
    if (m_surface && !message.startsWith(QLatin1String("Catalog ")))
        message = QStringLiteral("Surface %1 catalog %2: %3").arg(m_surface->id(), m_surface->defaultCatalogId().value_or(QString{}), message);
    ++m_revision;
    disconnect(m_dispose);
    m_dispose = {};
    m_surface = nullptr;
    try {
        unmount();
        if (!alive) return;
        emit surfaceChanged();
        if (!alive) return;
        if (!reporting) emit mountFailed(message);
    } catch (...) {
        // Never unwind through Qt event delivery, including a host signal slot.
    }
    if (alive && !reporting) m_reportingFailure = false;
}
// A fallback is usually a Component owned by host QML. QVariant holds it as a raw
// pointer, so forget it the moment the host destroys it.
void A2uiSurface::setFallback(QPointer<QQmlComponent> &slot, QMetaObject::Connection &destroyed, QQmlComponent *value)
{
    if (slot == value) return;
    disconnect(destroyed);
    destroyed = {};
    slot = value;
    if (auto *object = slot.data()) {
        destroyed = connect(object, &QObject::destroyed, this, [this, &slot] {
            slot = {};
            emit fallbacksChanged();
        });
    }
    emit fallbacksChanged();
}
void A2uiSurface::setPendingFallback(QQmlComponent *value) noexcept
{
    QPointer<A2uiSurface> alive(this);
    try { setFallback(m_pending, m_pendingDestroyed, value); }
    catch (...) { if (alive) failMount(QStringLiteral("Pending fallback setup failed")); }
}
void A2uiSurface::setErrorFallback(QQmlComponent *value) noexcept
{
    QPointer<A2uiSurface> alive(this);
    try { setFallback(m_error, m_errorDestroyed, value); }
    catch (...) { if (alive) failMount(QStringLiteral("Error fallback setup failed")); }
}
bool A2uiSurface::ready() const
{
    return m_context && m_context->rootView && m_context->rootView->hasContents();
}
void A2uiSurface::componentComplete() noexcept
{
    QPointer<A2uiSurface> alive(this);
    try {
        QQuickItem::componentComplete();
        if (!m_engine) setEngine(qmlEngine(this));
        if (alive) mount();
    } catch (const std::exception &error) {
        if (alive) failMount(QString::fromUtf8(error.what()));
    } catch (...) {
        if (alive) failMount(QStringLiteral("Unknown component completion failure"));
    }
}
void A2uiSurface::mount()
{
    if (m_context || !m_engine || !m_surface || m_surface->isDisposed()) return;
    if (!m_dispose) observeSurface();
    QPointer<A2uiSurface> alive(this);
    const auto revision = m_revision;
    auto *created = new SurfaceContext(this, m_surface, m_engine);
    if (!alive || m_revision != revision || !created->host) {
        delete created;
        return;
    }
    m_context = created;
    created->setParent(this);
    QPointer<SurfaceContext> context(created);
    m_context->surfaceLease = m_context->resolver.trackConnection(m_dispose);
    contract::ViewContext::get(this)->setFactory(m_context);
    if (!alive || !context || !context->active) return;
    auto *root = m_context->rootView;
    connect(root, &QQuickItem::implicitWidthChanged, this, &A2uiSurface::sync);
    connect(root, &QQuickItem::implicitHeightChanged, this, &A2uiSurface::sync);
    connect(root, &contract::AbstractNodeView::hasContentsChanged, this, &A2uiSurface::readyChanged);
    auto *source = context->sources.source(context->resolver.rootNode());
    if (!alive || !context || !context->active) return;
    context->rootFacade.setSource(source);
    if (!alive || !context || !context->active) return;
    root->refresh();
    if (!alive || m_context != context || !context || !context->active) return;
    sync();
    if (alive) emit readyChanged();
}
void A2uiSurface::unmount()
{
    if (!m_context) return;
    QPointer<A2uiSurface> alive(this);
    const auto revision = m_revision;
    auto *context = std::exchange(m_context, nullptr);
    context->active = false;
    context->setParent(nullptr);
    disconnect(context->rootView, nullptr, this, nullptr);
    // Release every counted listener now, even when reclamation is deferred.
    context->rootLease.reset();
    context->surfaceLease.reset();
    m_dispose = {};
    context->resolver.dispose();
    context->rootView->setVisible(false);
    context->rootView->setParentItem(nullptr);
    context->popups->shutdown();
    context->deleteLater();
    if (!alive || m_revision != revision) return;
    contract::ViewContext::get(this)->setFactory(nullptr);
    if (!alive || m_revision != revision) return;
    setImplicitWidth(0);
    if (!alive || m_revision != revision) return;
    setImplicitHeight(0);
    if (alive && !m_destroying) emit readyChanged();
}
void A2uiSurface::sync()
{
    QPointer<A2uiSurface> alive(this);
    QPointer<NodeView> root = m_context ? m_context->rootView : nullptr;
    setImplicitWidth(root ? root->implicitWidth() : 0);
    if (!alive) return;
    setImplicitHeight(root ? root->implicitHeight() : 0);
    if (!alive) return;
    if (m_context && m_context->style) m_context->style->setSize(size());
    if (root) root->setSize(size());
}
void A2uiSurface::geometryChange(const QRectF &geometry, const QRectF &old)
{
    QQuickItem::geometryChange(geometry, old);
    if (m_context) {
        m_context->style->setSize(geometry.size());
        m_context->rootView->setSize(geometry.size());
    }
}
}
