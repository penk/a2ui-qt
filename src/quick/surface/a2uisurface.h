// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uiquick_export.h>
#include <core/resolution/node.h>
#include <QQuickItem>
#include <QFont>
#include <QQmlComponent>
#include <QtQml/qqmlregistration.h>

namespace a2ui::quick {
struct SurfaceModelForeign {
    Q_GADGET
    QML_FOREIGN(a2ui::SurfaceModel)
    QML_NAMED_ELEMENT(SurfaceModel)
    QML_UNCREATABLE("Surface models are provided by Core")
};
class SurfaceContext;
class A2UIQUICK_EXPORT A2uiSurface : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(a2ui::SurfaceModel *surface READ surface WRITE setSurface RESET resetSurface NOTIFY surfaceChanged)
    Q_PROPERTY(QQmlComponent *pendingFallback READ pendingFallback WRITE setPendingFallback NOTIFY fallbacksChanged)
    Q_PROPERTY(QQmlComponent *errorFallback READ errorFallback WRITE setErrorFallback NOTIFY fallbacksChanged)
    Q_PROPERTY(QFont font READ font WRITE setFont RESET resetFont NOTIFY fontChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    Q_PROPERTY(bool windowPopups READ windowPopups WRITE setWindowPopups NOTIFY windowPopupsChanged)
public:
    /// Creates a GUI-thread item owned by parent. Callbacks may reenter setters.
    explicit A2uiSurface(QQuickItem *parent = nullptr);
    /// Withdraws and releases the owned mount on the GUI thread.
    ~A2uiSurface() override;
    /// Borrows the selected model on the GUI thread. Null means withdrawn.
    SurfaceModel *surface() const { return m_surface; }
    /// Borrows model; withdraws synchronously on null. Never throws. Latest reentrant request wins.
    void setSurface(SurfaceModel *surface) noexcept;
    /// Borrows a host-owned Component on the GUI thread; destruction clears it.
    QQmlComponent *pendingFallback() const { return m_pending; }
    /// Borrows a host-owned Component on the GUI thread; destruction clears it.
    QQmlComponent *errorFallback() const { return m_error; }
    /// Borrows a Component with required var info and an Item root. Never throws; may reenter.
    void setPendingFallback(QQmlComponent *value) noexcept;
    /// Borrows a Component with required var info and an Item root. Never throws; may reenter.
    void setErrorFallback(QQmlComponent *value) noexcept;
    /// Resolved host font; only explicitly set attributes override inherited values.
    QFont font() const { return m_resolvedFont; }
    void setFont(const QFont &font);
    void resetFont() { setFont(QFont{}); }
    /// True when the root has visual contents, including a fallback. GUI-thread read.
    bool ready() const;
    /// Returns the GUI-thread host popup choice.
    bool windowPopups() const { return m_windowPopups; }
    /// Changes popup containment on the GUI thread. Never throws; may reenter.
    void setWindowPopups(bool value) noexcept;
    /// Borrows the GUI-thread engine before mounting. Never throws; may reenter.
    void setEngine(QQmlEngine *engine) noexcept;
signals:
    void fontChanged();
    /// GUI-thread notifications. Direct callbacks may select or withdraw a model.
    void surfaceChanged();
    /// GUI-thread notification after a fallback changes.
    void fallbacksChanged();
    /// GUI-thread notification to reread visual root readiness.
    void readyChanged();
    /// GUI-thread notification after host popup choice changes.
    void windowPopupsChanged();
    /// Local GUI-thread failure, once per failed mount. No agent error is sent.
    void mountFailed(QString message);
protected:
    void componentComplete() noexcept override;
    bool eventFilter(QObject *, QEvent *) override;
    bool childMouseEventFilter(QQuickItem *, QEvent *) override;
    void geometryChange(const QRectF &, const QRectF &) override;
private slots:
    void resolveFont();
private:
    void observeFontAncestors();
    void observeFontWindow(QQuickWindow *window);
    void resetSurface() { setSurface(nullptr); }
    void mount();
    void unmount();
    void sync();
    void observeSurface();
    QPointer<SurfaceModel> m_surface;
    QPointer<QQmlEngine> m_engine;
    SurfaceContext *m_context = nullptr;
    void setFallback(QPointer<QQmlComponent> &slot, QMetaObject::Connection &destroyed, QQmlComponent *value);
    void failMount(QString message) noexcept;
    friend class NodeView;
    friend class SurfaceContext;
    QPointer<QQmlComponent> m_pending, m_error;
    quint64 m_revision = 0;
    bool m_reportingFailure = false;
    bool m_destroying = false;
    QMetaObject::Connection m_pendingDestroyed, m_errorDestroyed;
    QMetaObject::Connection m_dispose, m_engineDestroyed;
    bool m_windowPopups = false;
    QFont m_requestedFont, m_resolvedFont;
    QList<QMetaObject::Connection> m_fontAncestors;
    QPointer<QQuickWindow> m_fontWindow;
};
}
