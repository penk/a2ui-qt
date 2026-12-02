// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "mediafetch.h"
#include <QThread>
#include <QMutexLocker>
#include <utility>

namespace a2ui::quick::contract {
MediaFetch::MediaFetch(QNetworkAccessManager *manager, MediaLimits limits)
    : m_manager(manager), m_limits(std::move(limits))
{
    m_timer.setParent(this);
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this] { refuse(); });
}
MediaFetch::~MediaFetch() { cancel(); }
void MediaFetch::destroy(MediaFetch *fetch)
{
    if (!fetch) return;
    if (fetch->thread() == QThread::currentThread()) delete fetch;
    else QMetaObject::invokeMethod(fetch, [fetch] { delete fetch; }, Qt::BlockingQueuedConnection);
}
void MediaFetch::cancel()
{
    m_cancelled = true;
    m_timer.stop();
    QPointer<QNetworkReply> reply = m_reply;
    m_reply = nullptr;
    if (reply) disconnect(reply, nullptr, this, nullptr);
    m_bytes = {};
    const auto reserved = std::exchange(m_reserved, 0);
    if (m_limits.budget) {
        QMutexLocker lock(&m_limits.budget->mutex);
        m_limits.budget->bytes -= reserved;
    }
    if (reply) {
        reply->abort();
        if (reply) reply->deleteLater();
    }
}
void MediaFetch::refuse()
{
    QPointer<MediaFetch> alive(this);
    cancel();
    if (alive) emit failed();
}
bool MediaFetch::append(QByteArray bytes)
{
    if (!m_limits.budget || bytes.size() > m_limits.playerBytes - m_reserved) return false;
    {
        QMutexLocker lock(&m_limits.budget->mutex);
        if (bytes.size() > m_limits.totalBytes - m_limits.budget->bytes) return false;
        m_limits.budget->bytes += bytes.size();
        m_reserved += bytes.size();
    }
    m_bytes += bytes;
    return true;
}
bool MediaFetch::reserveData(qint64 size)
{
    if (m_cancelled || !m_limits.budget || size < 0 || size > m_limits.playerBytes || m_reserved) return false;
    QMutexLocker lock(&m_limits.budget->mutex);
    if (size > m_limits.totalBytes - m_limits.budget->bytes) return false;
    m_limits.budget->bytes += size;
    m_reserved = size;
    return true;
}
void MediaFetch::setData(QByteArray bytes)
{
    if (m_cancelled) return;
    if (m_reserved) {
        if (bytes.size() != m_reserved || !m_bytes.isEmpty()) { refuse(); return; }
        m_bytes = std::move(bytes);
    } else if (!append(std::move(bytes))) { refuse(); return; }
    emit complete();
}
void MediaFetch::request(QUrl url)
{
    if (m_cancelled) return;
    if (!m_manager) { emit failed(); return; }
    if (!m_timer.isActive()) m_timer.start(m_limits.timeoutMs);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(m_limits.timeoutMs);
    QPointer<MediaFetch> alive(this);
    QPointer<QNetworkReply> created = m_manager->get(request);
    if (!alive || m_cancelled) {
        if (created) created->abort();
        if (created) created->deleteLater();
        return;
    }
    m_reply = created;
    auto *reply = m_reply.data();
    if (!reply) { refuse(); return; }
    reply->setReadBufferSize(64 * 1024);
    connect(reply, &QNetworkReply::metaDataChanged, this, [this,reply] {
        if (reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > m_limits.playerBytes) {
            refuse();
        }
    });
    connect(reply, &QIODevice::readyRead, this, [this,reply] {
        QPointer<MediaFetch> alive(this);
        while (reply->bytesAvailable()) {
            const auto bytes = reply->read(64 * 1024);
            if (!alive || m_cancelled) return;
            if (!append(bytes)) { refuse(); return; }
        }
    });
    connect(reply, &QNetworkReply::finished, this, &MediaFetch::finish);
}
void MediaFetch::finish()
{
    auto *reply = m_reply.data();
    if (!reply) return;
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    auto target = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
    const bool success = reply->error() == QNetworkReply::NoError;
    if (!target.isEmpty() && target.isRelative()) target = reply->url().resolved(target);
    m_reply = nullptr;
    reply->deleteLater();
    if (success && status >= 300 && status < 400 && !target.isEmpty()) {
        // Keep the original deadline across hops. The GUI thread authorizes
        // each target before another request is made.
        {
            QMutexLocker lock(&m_limits.budget->mutex);
            m_limits.budget->bytes -= m_reserved;
        }
        m_reserved = 0; m_bytes = {};
        emit redirect(target);
    } else if (success && status >= 200 && status < 300) {
        m_timer.stop();
        emit complete();
    } else { refuse(); }
}
}
