// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "popupcontainment.h"
#include <quick/surface/a2uisurface.h>
#include <QQuickWindow>
#include <QMouseEvent>
#include <QSGSimpleRectNode>
#include <QChildEvent>
#include <QMetaMethod>
#include <QMetaEnum>
#include <QScopeGuard>
#include <algorithm>

namespace a2ui::quick {
class PopupShield : public QQuickItem {
public:
    explicit PopupShield(QQuickItem *parent) : QQuickItem(parent) {
        setFlag(ItemHasContents); setAcceptedMouseButtons(Qt::AllButtons);
        setAcceptTouchEvents(true);
    }
    bool dim = false;
    std::function<void()> pressedOutside;
protected:
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override {
        auto *node = static_cast<QSGSimpleRectNode *>(old);
        if (!node) node = new QSGSimpleRectNode;
        node->setRect(boundingRect());
        node->setColor(dim ? QColor(0, 0, 0, 96) : QColor(Qt::transparent));
        return node;
    }
    void mousePressEvent(QMouseEvent *event) override {
        event->accept();
        const auto callback = pressedOutside;
        if (callback) callback();
    }
    void mouseReleaseEvent(QMouseEvent *event) override { event->accept(); }
    void touchEvent(QTouchEvent *event) override {
        event->accept();
        const auto callback = pressedOutside;
        if (event->type() == QEvent::TouchBegin && callback) callback();
    }
};

class PopupFence : public QObject {
    Q_OBJECT
public:
    PopupFence(QObject *popup, PopupContainment *boundary, QObject *owner)
        : QObject(popup), m_popup(popup), m_boundary(boundary)
    {
        m_modal = popup->property("modal").toBool();
        m_dim = popup->property("dim").toBool();
        m_popupType = popup->property("popupType").toInt();
        const auto slot = metaObject()->method(metaObject()->indexOfSlot("sync()"));
        for (const auto *name : {"aboutToShow()", "opened()", "closed()", "visibleChanged()", "modalChanged()", "dimChanged()", "popupTypeChanged()", "contentItemChanged()"}) {
            const int signal = popup->metaObject()->indexOfSignal(name);
            if (signal >= 0) connect(popup, popup->metaObject()->method(signal), this, slot);
        }
        connect(boundary, &PopupContainment::areaChanged, this, &PopupFence::sync);
        if (auto *item = qobject_cast<QQuickItem *>(owner)) connect(item, &QQuickItem::visibleChanged, this, [this, item] {
            if (!item->isVisible()) close();
        });
        sync();
    }
    ~PopupFence() override {
        if (m_window) m_window->removeEventFilter(this);
        // The native popup owns its panel. Detach before reclaiming our shell.
        if (m_panel && m_panel->parentItem() == m_shell) m_panel->setParentItem(nullptr);
        delete m_shell;
        delete m_shield;
    }
    void close() {
        if (m_popup) QMetaObject::invokeMethod(m_popup, "close", Qt::DirectConnection);
    }
protected:
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() != QEvent::MouseButtonPress || !m_popup || !m_panel || !m_boundary
            || !m_boundary->contained() || !m_popup->property("visible").toBool()) return false;
        for (const auto &fence : m_boundary->m_fences)
            if (fence && fence != this && fence->m_order > m_order && fence->m_popup
                && fence->m_popup->property("visible").toBool()) return false;
        const auto point = static_cast<QMouseEvent *>(event)->position();
        auto *area = m_boundary->area();
        const bool inArea = area && area->contains(area->mapFromScene(point));
        if (inArea && m_panel->contains(m_panel->mapFromScene(point))) return false;
        const bool block = m_modal && inArea;
        const auto *meta = m_popup->metaObject();
        for (int i = 0; i < meta->enumeratorCount(); ++i) {
            bool ok = false;
            const int flag = meta->enumerator(i).keyToValue("CloseOnPressOutside", &ok);
            if (ok && (m_popup->property("closePolicy").toInt() & flag)) { close(); break; }
            const int parentFlag = meta->enumerator(i).keyToValue("CloseOnPressOutsideParent", &ok);
            auto *parent = m_popup->property("parent").value<QQuickItem *>();
            if (ok && (m_popup->property("closePolicy").toInt() & parentFlag)
                && parent && !parent->contains(parent->mapFromScene(point))) { close(); break; }
        }
        if (block) event->accept();
        return block;
    }
private slots:
    void sync() {
        if (m_syncing || !m_popup || !m_boundary) return;
        m_syncing = true;
        QPointer<PopupFence> alive(this);
        const auto syncing = qScopeGuard([alive] {
            if (alive) alive->m_syncing = false;
        });
        const bool local = m_boundary->contained();
        // Capture authored updates, but never treat our own forced false as a
        // new host preference. Restore native window modality only on opt-in.
        if (sender() == m_popup) {
            const auto signal = m_popup->metaObject()->method(senderSignalIndex()).name();
            if (signal == "modalChanged") m_modal = m_popup->property("modal").toBool();
            if (signal == "dimChanged") m_dim = m_popup->property("dim").toBool();
            if (signal == "popupTypeChanged") m_popupType = m_popup->property("popupType").toInt();
        }
        const int popupType = local ? 0 : m_popupType; // Public Popup.Item enum value.
        if (m_popup->metaObject()->indexOfProperty("popupType") >= 0 && m_popup->property("popupType").toInt() != popupType) {
            if (m_popup->property("visible").toBool()) close();
            if (!alive || !m_popup) return;
            if (!m_popup->property("visible").toBool()) m_popup->setProperty("popupType", popupType);
        }
        m_popup->setProperty("modal", local ? false : m_modal);
        if (!alive || !m_popup) return;
        m_popup->setProperty("dim", local ? false : m_dim);
        if (!alive || !m_popup) return;
        auto *content = m_popup->property("contentItem").value<QQuickItem *>();
        auto *panel = content ? content->parentItem() : nullptr;
        if (panel && m_panel != panel) {
            m_panel = panel;
            connect(panel, &QQuickItem::parentChanged, this, &PopupFence::sync);
        }
        if (m_panel && m_panel->window() != m_window) {
            if (m_window) m_window->removeEventFilter(this);
            m_window = m_panel->window();
            if (m_window) m_window->installEventFilter(this);
        }
        auto *area = m_boundary->area();
        const bool visible = m_popup->property("visible").toBool();
        if (visible && !m_wasVisible) m_order = ++m_boundary->m_order;
        m_wasVisible = visible;
        if (!visible) { m_polished = false; m_layoutScheduled = false; }
        if (local && area && m_panel && visible) {
            if (!m_layoutScheduled) {
                m_layoutScheduled = true;
                QMetaObject::invokeMethod(this, [this] { m_polished = false; sync(); }, Qt::QueuedConnection);
            }
            // Force Item popups in registered implementations. No native window
            // or menu is needed by the stock catalog.
            if (!m_shell) { m_shell = new QQuickItem(area); m_shell->setZ(2); }
            m_shell->setSize(area->size());
            m_panel->setParentItem(m_shell);
            if (!alive) return;
            // contentItem may be replaced synchronously by parentChanged. The
            // native panel is still alive; never delete it inside setParentItem.
            if (!m_popup || !m_popup->property("contentItem").value<QQuickItem *>()) {
                m_panel = nullptr;
                return;
            }
            if (!m_panel) return;
            if (!m_polished && m_popup->property("opened").toBool()) {
                m_polished = true;
                // Reparenting leaves native positioners/layouts dirty. Finish
                // their public polish work before exposing an opened popup;
                // no event-loop recursion or private Control APIs are needed.
                for (int wave = 0; wave < 3; ++wave) {
                    QList<QPointer<QQuickItem>> items{m_panel};
                    for (qsizetype i = 0; i < items.size(); ++i)
                        if (items[i]) for (auto *child : items[i]->childItems()) items.append(child);
                    for (const auto &item : items) {
                        if (item) item->ensurePolished();
                        if (!alive || !m_panel) return;
                    }
                    for (auto it = items.crbegin(); it != items.crend(); ++it) {
                        if (*it) (*it)->ensurePolished();
                        if (!alive || !m_panel) return;
                    }
                }
            }
            auto *anchor = m_popup->property("parent").value<QQuickItem *>();
            QPointF at = anchor ? area->mapFromItem(anchor, QPointF(m_popup->property("x").toReal(), m_popup->property("y").toReal())) : QPointF{};
            if (m_modal) at = QPointF((area->width() - m_panel->width()) / 2, (area->height() - m_panel->height()) / 2);
            at.setX(std::clamp(at.x(), 0., std::max(0., area->width() - m_panel->width())));
            at.setY(std::clamp(at.y(), 0., std::max(0., area->height() - m_panel->height())));
            // Qt keeps positioning its panel in overlay coordinates. Translate
            // the shell instead of writing the panel's x/y back during polish.
            m_shell->setPosition(at - m_panel->position());
            if (!alive || !m_panel) return;
            if (m_modal) {
                if (!m_shield) {
                    m_shield = new PopupShield(area);
                    QPointer<PopupFence> fence(this);
                    m_shield->pressedOutside = [fence] {
                        if (!fence || !fence->m_popup) return;
                        const auto *meta = fence->m_popup->metaObject();
                        for (int i = 0; i < meta->enumeratorCount(); ++i) {
                            bool ok = false;
                            const int flag = meta->enumerator(i).keyToValue("CloseOnPressOutside", &ok);
                            if (ok && (fence->m_popup->property("closePolicy").toInt() & flag)) {
                                fence->close(); return;
                            }
                        }
                    };
                }
                m_shield->dim = m_dim;
                m_shield->setZ(1); m_shield->setSize(area->size());
                m_shield->setVisible(true); m_shield->update();
            }
        }
        if (m_shield && (!local || !visible || !m_modal)) m_shield->setVisible(false);
    }
private:
    QPointer<QObject> m_popup;
    QPointer<PopupContainment> m_boundary;
    QPointer<QQuickItem> m_panel;
    QPointer<QQuickWindow> m_window;
    QPointer<QQuickItem> m_shell;
    QPointer<PopupShield> m_shield;
    bool m_modal = false, m_dim = false, m_syncing = false, m_polished = false, m_layoutScheduled = false;
    int m_popupType = 0;
    quint64 m_order = 0;
    bool m_wasVisible = false;
};

class PopupObserver : public QObject {
public:
    PopupObserver(QObject *root, PopupContainment *boundary) : QObject(root), m_boundary(boundary), m_root(root) { inspect(root); }
    qsizetype observedObjectCount() const { return m_seen.size(); }
private:
    void inspect(QObject *object) {
        if (!object || !m_boundary) return;
        if (!m_seen.contains(object)) {
            m_seen.insert(object);
            object->installEventFilter(this);
            connect(object, &QObject::destroyed, this, [this, object] { m_seen.remove(object); });
        }
        const auto *meta = object->metaObject();
        if (!object->property("_a2uiPopupFenced").toBool() && meta->indexOfProperty("closePolicy") >= 0 && meta->indexOfProperty("modal") >= 0
            && meta->indexOfSignal("opened()") >= 0 && meta->indexOfProperty("contentItem") >= 0) {
            object->setProperty("_a2uiPopupFenced", true);
            auto *fence = new PopupFence(object, m_boundary, m_root);
            m_boundary->m_fences.append(fence);
            connect(fence, &QObject::destroyed, m_boundary, [boundary = m_boundary, fence] {
                if (!boundary) return;
                boundary->m_fences.removeIf([fence](const auto &entry) {
                    return !entry || entry == fence;
                });
            });
        }
        // Materialize deferred ComboBox/Menu popups before the next gesture.
        if (meta->indexOfProperty("popup") >= 0) inspect(object->property("popup").value<QObject *>());
        const auto children = object->children();
        for (auto *child : children)
            if (child != this && !qobject_cast<PopupFence *>(child) && !child->property("logicalNodeView").toBool()) inspect(child);
    }
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() == QEvent::ChildAdded || event->type() == QEvent::ChildPolished) {
            // ChildAdded can arrive with only QObject's vtable installed.
            // Observe it immediately and inspect its parent again as its own
            // children materialize. Popup content is constructed before show.
            inspect(object);
            inspect(static_cast<QChildEvent *>(event)->child());
        }
        return false;
    }
    QPointer<PopupContainment> m_boundary;
    QObject *m_root;
    QSet<QObject *> m_seen;
};

PopupContainment::PopupContainment(A2uiSurface *host, QObject *parent) : QObject(parent), m_host(host)
{
    m_area = new QQuickItem(host);
    m_area->setParent(this); m_area->setClip(true); m_area->setZ(1000000);
    m_area->setObjectName(QStringLiteral("surfacePopupArea"));
    connect(host, &A2uiSurface::windowPopupsChanged, this, [this] {
        const auto fences = m_fences;
        for (const auto &fence : fences) if (fence) fence->close();
        emit areaChanged();
    });
    observeAncestors();
}
bool PopupContainment::contained() const { return !m_host || !m_host->windowPopups(); }
QQuickItem *PopupContainment::area() const {
    return m_host && m_host->windowPopups() && m_host->window() ? m_host->window()->contentItem() : m_area.data();
}
void PopupContainment::watch(QObject *implementation)
{
    auto *observer = new PopupObserver(implementation, this);
    m_observers.append(observer);
    connect(observer, &QObject::destroyed, this, [this, observer] {
        m_observers.removeIf([observer](const auto &entry) { return !entry || entry == observer; });
    });
}
qsizetype PopupContainment::observedObjectCount() const
{
    qsizetype count = 0;
    for (const auto &observer : m_observers)
        if (observer) count += observer->observedObjectCount();
    return count;
}
void PopupContainment::shutdown() {
    m_active = false;
    const auto fences = m_fences;
    for (const auto &fence : fences) if (fence) fence->close();
    if (m_area) { m_area->setVisible(false); m_area->setParentItem(nullptr); }
}
void PopupContainment::observeAncestors() {
    for (const auto &connection : std::as_const(m_ancestry)) disconnect(connection);
    m_ancestry.clear();
    for (auto *item = static_cast<QQuickItem *>(m_host); item; item = item->parentItem()) {
        for (auto signal : {&QQuickItem::xChanged, &QQuickItem::yChanged, &QQuickItem::widthChanged, &QQuickItem::heightChanged})
            m_ancestry << connect(item, signal, this, &PopupContainment::updateArea);
        m_ancestry << connect(item, &QQuickItem::clipChanged, this, &PopupContainment::updateArea);
        m_ancestry << connect(item, &QQuickItem::parentChanged, this, &PopupContainment::observeAncestors);
    }
    updateArea();
}
void PopupContainment::updateArea() {
    if (!m_host || !m_area || !m_active) return;
    QRectF bounds = m_host->boundingRect();
    for (auto *item = m_host->parentItem(); item; item = item->parentItem())
        if (item->clip() || !item->parentItem()) bounds = bounds.intersected(m_host->mapRectFromItem(item, item->boundingRect()));
    m_area->setPosition(bounds.topLeft()); m_area->setSize(bounds.size());
    emit areaChanged();
}
}
#include "popupcontainment.moc"
