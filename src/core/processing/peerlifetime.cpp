// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "peerlifetime.h"
#include "processoraccess.h"
#include "surfaceaccess.h"
#include <QAbstractEventDispatcher>
#include <QHash>
#include <QThread>
#include <QTimer>
#include <QScopeGuard>

namespace a2ui::detail {
// One registry in Core serves every binding, including separate shared libraries.
static thread_local QHash<SurfaceGroupModel *, QPair<QPointer<QObject>, PeerLifetime *>> attachments;
void CoreCallbacks::post(std::function<void()> callback)
{
    if (depth) waiting.push_back(std::move(callback));
    else QTimer::singleShot(0, QAbstractEventDispatcher::instance(),
        [self = shared_from_this(), callback = std::move(callback)]() mutable {
            if (self->depth) self->waiting.push_back(std::move(callback));
            else callback();
        });
}
void CoreCallbacks::leave()
{
    if (--depth) return;
    auto callbacks = std::exchange(waiting, {});
    for (auto &callback : callbacks) post(std::move(callback));
}
void PeerCleanup::run()
{
    if (std::exchange(started, true)) return;
    for (const auto &[id, surface] : surfaces) {
        if (!model) break;
        if (surface && model->surface(id) == surface) model->deleteSurface(id);
    }
    finished = true;
    const auto notify = completed;
    if (notify) notify();
}
void PeerCleanup::schedule()
{
    if (finished || std::exchange(scheduled, true)) return;
    coreCallbacks->post([self = shared_from_this()] { self->run(); });
}
PeerLifetime::PeerLifetime(MessageProcessor &processor, QObject &owner)
    : model(&processor.model()), m_processor(processor), m_owner(&owner)
{
    Q_ASSERT(model->thread() == owner.thread() && owner.thread() == QThread::currentThread());
    if (attachments.value(model).first)
        throw A2uiStateError(QStringLiteral("Processor already belongs to a live session"));
    if (processor.hasOutboundListener())
        throw A2uiStateError(QStringLiteral("Processor already has an outbound listener"));
    for (const auto &id : model->surfaceIds()) {
        m_existingSurfaces.append({id, model->surface(id)});
        m_existingOrigins.push_back(SurfaceAccess::lifetime(*model->surface(id)));
    }
    attachments.insert(model, {&owner, this});
    QObject::connect(model, &QObject::destroyed, &owner, [key = model.data(), token = this] {
        if (attachments.value(key).second == token) attachments.remove(key);
    });
}
PeerLifetime::~PeerLifetime()
{
    // Normally the session has already revoked. Keep constructor unwinding safe.
    if (model && attachments.value(model).second == this) attachments.remove(model);
}
bool PeerLifetime::ownsAttachment() const
{
    return model && m_owner && attachments.value(model).second == this;
}
void PeerLifetime::installListener(std::function<void(QJsonObject)> listener, std::function<bool(QStringView)> admitAction)
{
    const auto weak = weak_from_this();
    std::function<bool(QStringView)> actionAdmission;
    if (admitAction) actionAdmission = [weak, admit = std::move(admitAction)](QStringView surface) {
        const auto self = weak.lock();
        if (!self || !self->ownsAttachment()) return false;
        const auto callbacks = self->callbacks;
        ++callbacks->depth;
        const auto leave = qScopeGuard([callbacks] { callbacks->leave(); });
        return admit(surface);
    };
    const auto admission = [weak](std::weak_ptr<SurfaceLifetime> origin) {
        const auto self = weak.lock();
        return self && self->ownsAttachment() && !self->concernsLocalSurface(origin);
    };
    // Incoming ownership follows the attachment, not the host's current listener.
    ProcessorAccess::setPeerSurfaceAdmission(m_processor, admission);
    ProcessorAccess::setOutboundListener(m_processor,
        [weak, listener = std::move(listener)](QJsonObject message, std::weak_ptr<SurfaceLifetime> origin) {
            const auto self = weak.lock();
            if (self && self->ownsAttachment() && !self->concernsLocalSurface(origin)) listener(std::move(message));
        }, admission, std::move(actionAdmission));
}
void PeerLifetime::revoke(bool removeListener)
{
    if (!ownsAttachment()) return;
    if (removeListener) {
        attachments.remove(model);
        ProcessorAccess::setPeerSurfaceAdmission(m_processor, {});
        m_processor.setOutboundListener({});
    } else m_processor.cancelAgentCalls();
}
bool PeerLifetime::concernsLocalSurface(const std::weak_ptr<SurfaceLifetime> &origin) const
{
    for (const auto &local : m_existingOrigins)
        if (!local.owner_before(origin) && !origin.owner_before(local)) return true;
    return false;
}
bool PeerLifetime::ownsSurface(QString id, QPointer<SurfaceModel> surface) const
{
    return !m_existingSurfaces.contains({id, surface});
}
std::optional<QJsonObject> PeerLifetime::rendererDataModel() const
{
    if (!model || !ownsAttachment()) return {};
    auto snapshot = m_processor.getRendererDataModel();
    if (!snapshot) return {};
    auto surfaces = snapshot->value(QStringLiteral("surfaces")).toObject();
    for (auto it = surfaces.begin(); it != surfaces.end();) {
        if (!ownsSurface(it.key(), model->surface(it.key()))) it = surfaces.erase(it);
        else ++it;
    }
    if (surfaces.isEmpty()) return {};
    snapshot->insert(QStringLiteral("surfaces"), surfaces);
    return snapshot;
}
std::shared_ptr<PeerCleanup> PeerLifetime::prepareCleanup()
{
    if (!cleanup || cleanup->finished) {
        cleanup = std::make_shared<PeerCleanup>(); cleanup->model = model; cleanup->coreCallbacks = callbacks;
        if (ownsAttachment()) {
            for (const auto &id : model->surfaceIds()) {
                const QPointer<SurfaceModel> surface(model->surface(id));
                if (ownsSurface(id, surface)) cleanup->surfaces.append({id, surface});
            }
        }
    }
    return cleanup;
}
}
