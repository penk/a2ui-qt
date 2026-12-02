// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicontract_export.h>
#include <QObject>
#include <QMutex>
#include <QQmlEngine>
#include <functional>
#include <memory>

namespace a2ui::quick::contract {
struct A2UICONTRACT_EXPORT MediaBudget {
    QMutex mutex;
    qint64 bytes = 0;
};
struct MediaLimits {
    bool enabled = false;
    qint64 playerBytes = 32 * 1024 * 1024;
    qint64 totalBytes = 64 * 1024 * 1024;
    int timeoutMs = 10000;
    std::shared_ptr<MediaBudget> budget;
};
// Engine-scoped host policy, independent of any playback backend.
class A2UICONTRACT_EXPORT MediaResources : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    static MediaResources *get(QQmlEngine *);
    static void configure(QQmlEngine *, std::function<MediaLimits()>);
    MediaLimits limits() const;
    QUrl allowedUrl(const QString &) const;
    void invalidate() { emit changed(); }
signals:
    void changed();
private:
    std::function<MediaLimits()> m_limits;
};
}
