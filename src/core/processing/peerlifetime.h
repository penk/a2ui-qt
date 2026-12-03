// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "messageprocessor.h"
#include <QPointer>

namespace a2ui::detail {
// Waiters survive the session and park until the outermost Core call unwinds.
struct A2UICORE_EXPORT CoreCallbacks : std::enable_shared_from_this<CoreCallbacks> {
    int depth = 0;
    std::vector<std::function<void()>> waiting;
    void post(std::function<void()>);
    void leave();
};
// Holds only old surface identities, so a replacement peer cannot be removed.
struct A2UICORE_EXPORT PeerCleanup : std::enable_shared_from_this<PeerCleanup> {
    QPointer<SurfaceGroupModel> model;
    QList<QPair<QString, QPointer<SurfaceModel>>> surfaces;
    std::shared_ptr<CoreCallbacks> coreCallbacks;
    std::function<void()> completed;
    bool started = false, finished = false, scheduled = false;
    void run();
    void schedule();
};
// All access, including destruction, belongs to the processor's event-loop thread.
class A2UICORE_EXPORT PeerLifetime : public std::enable_shared_from_this<PeerLifetime> {
public:
    PeerLifetime(MessageProcessor &, QObject &owner);
    ~PeerLifetime();
    PeerLifetime(const PeerLifetime &) = delete;
    PeerLifetime &operator=(const PeerLifetime &) = delete;
    void installListener(std::function<void(QJsonObject)>, std::function<bool(QStringView)> admitAction = {});
    bool ownsAttachment() const;
    // Synchronous revocation may destroy the owner, processor or this object.
    void revoke(bool removeListener);
    bool concernsLocalSurface(const std::weak_ptr<SurfaceLifetime> &) const;
    bool ownsSurface(QString id, QPointer<SurfaceModel>) const;
    std::optional<QJsonObject> rendererDataModel() const;
    std::shared_ptr<PeerCleanup> prepareCleanup();
    quint64 epoch = 0;
    QPointer<SurfaceGroupModel> model;
    std::shared_ptr<CoreCallbacks> callbacks = std::make_shared<CoreCallbacks>();
    std::shared_ptr<PeerCleanup> cleanup;
private:
    MessageProcessor &m_processor;
    QPointer<QObject> m_owner;
    QList<QPair<QString, QPointer<SurfaceModel>>> m_existingSurfaces;
    std::vector<std::weak_ptr<SurfaceLifetime>> m_existingOrigins;
};
}
