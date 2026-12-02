// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "mediaresources.h"
#include <QPointer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>

namespace a2ui::quick::contract {
// Lives on the engine network manager's thread. The reservation follows the
// bytes until the player destroys this object after closing its memory device.
class A2UICONTRACT_EXPORT MediaFetch : public QObject {
    Q_OBJECT
public:
    MediaFetch(QNetworkAccessManager *, MediaLimits);
    ~MediaFetch() override;
    void request(QUrl);
    void cancel();
    bool reserveData(qint64);
    void setData(QByteArray);
    QByteArray bytes() const { return m_bytes; }
    static void destroy(MediaFetch *);
signals:
    void complete();
    void redirect(QUrl);
    void failed();
private:
    bool append(QByteArray);
    void finish();
    void refuse();
    QPointer<QNetworkAccessManager> m_manager;
    QPointer<QNetworkReply> m_reply;
    MediaLimits m_limits;
    QByteArray m_bytes;
    qint64 m_reserved = 0;
    bool m_cancelled = false;
    QTimer m_timer;
};
}
