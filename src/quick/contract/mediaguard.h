// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "safeimage.h"
#include <QIODevice>

namespace a2ui::quick::contract {
// Host-only extension point. The stock catalog never calls open() and never
// constructs a player, even when a service is installed. A future implementation
// must consume the returned device, never hand a URL to a multimedia backend.
class A2UICONTRACT_EXPORT MediaService : public QObject {
public:
    using QObject::QObject;
    virtual QIODevice *open(const QUrl &approvedSource, QObject *owner) = 0;
};
class A2UICONTRACT_EXPORT MediaGuard : public QObject {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(QUrl approvedSource READ approvedSource NOTIFY sourceChanged)
public:
    using QObject::QObject;
    QString source() const { return m_source; }
    void setSource(QString source);
    QUrl approvedSource() const;
    // Engine-scoped, weak, C++ only. There is deliberately no QML playback API.
    static void setService(QQmlEngine *, MediaService *);
    static MediaService *service(QQmlEngine *);
signals:
    void sourceChanged();
private:
    QString m_source;
};
}
