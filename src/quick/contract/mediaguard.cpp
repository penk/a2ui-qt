// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "mediaguard.h"
#include <QtQml/qqml.h>

namespace a2ui::quick::contract {
namespace {
class MediaState : public QObject {
public:
    using QObject::QObject;
    QPointer<MediaService> service;
};
MediaState *state(QQmlEngine *engine)
{
    if (!engine) return nullptr;
    for (auto *child : engine->children())
        if (child->objectName() == QLatin1String("a2ui.contract.mediaService")) return static_cast<MediaState *>(child);
    return nullptr;
}
}
void MediaGuard::setSource(QString source)
{
    if (m_source == source) return;
    m_source = std::move(source);
    emit sourceChanged();
}
QUrl MediaGuard::approvedSource() const
{
    // The same check as for Image (including its conservative data MIME restriction).
    // Validation cannot open a device or access a multimedia backend.
    return ImageResources::allowedUrl(qmlEngine(this), m_source);
}
void MediaGuard::setService(QQmlEngine *engine, MediaService *service)
{
    if (!engine) return;
    auto *resources = state(engine);
    if (!resources) {
        resources = new MediaState(engine);
        resources->setObjectName(QStringLiteral("a2ui.contract.mediaService"));
    }
    resources->service = service;
}
MediaService *MediaGuard::service(QQmlEngine *engine)
{
    const auto *resources = state(engine);
    return resources ? resources->service.data() : nullptr;
}
}
