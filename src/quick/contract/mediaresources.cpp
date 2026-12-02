// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "mediaresources.h"
#include "safeimage.h"

namespace a2ui::quick::contract {
MediaResources *MediaResources::get(QQmlEngine *engine)
{
    if (!engine) return nullptr;
    for (auto *child : engine->children())
        if (auto *resources = qobject_cast<MediaResources *>(child)) return resources;
    return new MediaResources(engine);
}
void MediaResources::configure(QQmlEngine *engine, std::function<MediaLimits()> limits)
{
    if (auto *resources = get(engine)) {
        resources->m_limits = std::move(limits);
        emit resources->changed();
    }
}
MediaLimits MediaResources::limits() const { return m_limits ? m_limits() : MediaLimits{}; }
QUrl MediaResources::allowedUrl(const QString &source) const
{
    const auto config = limits();
    if (!config.enabled) return {};
    const auto text = QStringView(source).trimmed();
    if (text.startsWith(QLatin1String("data:"))) {
        if (text.size() > config.playerBytes * 4 / 3 + 128) return {};
        const auto comma = text.indexOf(QLatin1Char(','));
        if (comma < 0 || comma > 64) return {};
        const auto header = text.first(comma);
        constexpr QLatin1StringView types[] = {QLatin1StringView("data:audio/wav;base64"), QLatin1StringView("data:audio/mpeg;base64"),
            QLatin1StringView("data:audio/mp4;base64"), QLatin1StringView("data:video/mp4;base64"),
            QLatin1StringView("data:audio/ogg;base64"), QLatin1StringView("data:video/ogg;base64"),
            QLatin1StringView("data:audio/flac;base64"), QLatin1StringView("data:audio/webm;base64"),
            QLatin1StringView("data:video/webm;base64")};
        for (auto type : types)
            if (header == type) return QUrl(text.toString(), QUrl::StrictMode);
        return {};
    }
    auto url = ImageResources::allowedUrl(qobject_cast<QQmlEngine *>(parent()), source);
    return url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https") ? url : QUrl{};
}
}
