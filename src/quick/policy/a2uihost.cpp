// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "a2uihost.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>
#include <QMutexLocker>
#include <QRecursiveMutex>
#include <quick/contract/safeimage.h>
#include <quick/contract/mediaresources.h>

namespace a2ui::quick {
struct A2uiHost::State {
    QRecursiveMutex mutex;
    UrlAllowlist allow;
    std::function<void(const QUrl &)> open;
    QUrl base;
    contract::MediaLimits media{false, 32 * 1024 * 1024, 64 * 1024 * 1024, 10000, std::make_shared<contract::MediaBudget>()};
};
namespace {
class DeniedReply : public QNetworkReply {
public:
    DeniedReply(const QNetworkRequest &request, QObject *parent) : QNetworkReply(parent) {
        setRequest(request); setUrl(request.url());
        open(QIODevice::ReadOnly);
        setError(QNetworkReply::ContentAccessDenied, QStringLiteral("Host denied network resource"));
        setFinished(true);
        QTimer::singleShot(0, this, [this] { QPointer<DeniedReply> alive(this); emit errorOccurred(error()); if (alive) emit finished(); });
    }
    void abort() override {}
    qint64 readData(char *, qint64) override { return -1; }
};
class GuardedManager : public QNetworkAccessManager {
public:
    GuardedManager(A2uiHost::UrlAllowlist allow, QObject *parent) : QNetworkAccessManager(parent), m_allow(std::move(allow)) {}
protected:
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *data) override {
        const auto url = request.url();
        if (url.scheme() == QLatin1String("qrc") || (m_allow && (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http")) && !url.host().isEmpty() && m_allow(url))) {
            auto guarded = request;
            // No implicit redirect can escape the host's allowlist.
            guarded.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
            return QNetworkAccessManager::createRequest(op, guarded, data);
        }
        return new DeniedReply(request, this);
    }
private:
    A2uiHost::UrlAllowlist m_allow;
};
class Factory : public QObject, public QQmlNetworkAccessManagerFactory {
public:
    Factory(A2uiHost::UrlAllowlist allow, QObject *parent) : QObject(parent), m_allow(std::move(allow)) {}
    QNetworkAccessManager *create(QObject *parent) override { return new GuardedManager(m_allow, parent); }
private:
    A2uiHost::UrlAllowlist m_allow;
};
}
A2uiHost::A2uiHost(QObject *parent) : QObject(parent), m_state(std::make_shared<State>()) {}
A2uiHost::~A2uiHost() = default;
void A2uiHost::setNetworkAllowlist(UrlAllowlist allow)
{
    QMutexLocker lock(&m_state->mutex);
    m_state->allow = std::move(allow);
    lock.unlock();
    emit mediaPolicyChanged();
}
void A2uiHost::setOpenUrlHandler(std::function<void(const QUrl &)> handler)
{
    QMutexLocker lock(&m_state->mutex);
    m_state->open = std::move(handler);
}
void A2uiHost::setBaseUrl(QUrl base)
{
    QMutexLocker lock(&m_state->mutex);
    m_state->base = std::move(base);
    lock.unlock();
    emit mediaPolicyChanged();
}
bool A2uiHost::mediaEnabled() const
{
    QMutexLocker lock(&m_state->mutex);
    return m_state->media.enabled;
}
bool A2uiHost::allowsMedia(const QUrl &url) const
{
    QMutexLocker lock(&m_state->mutex);
    const auto allow = m_state->allow;
    if (!m_state->media.enabled || !url.isValid() || !url.userInfo().isEmpty()
        || url.host().isEmpty() || (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))) return false;
    try { return allow && allow(url); } catch (...) { return false; }
}
void A2uiHost::setMediaEnabled(bool enabled)
{
    { QMutexLocker lock(&m_state->mutex); m_state->media.enabled = enabled; }
    emit mediaPolicyChanged();
}
void A2uiHost::setMediaByteLimit(qint64 bytes)
{
    { QMutexLocker lock(&m_state->mutex); m_state->media.playerBytes = qBound(qint64(1), bytes, qint64(256 * 1024 * 1024)); }
    emit mediaPolicyChanged();
}
void A2uiHost::setMediaTotalByteLimit(qint64 bytes)
{
    { QMutexLocker lock(&m_state->mutex); m_state->media.totalBytes = qMax<qint64>(1, bytes); }
    emit mediaPolicyChanged();
}
void A2uiHost::setMediaTimeout(int milliseconds)
{
    { QMutexLocker lock(&m_state->mutex); m_state->media.timeoutMs = qBound(1, milliseconds, 300000); }
    emit mediaPolicyChanged();
}
void A2uiHost::configure(QQmlEngine *engine)
{
    const auto state = m_state;
    const auto allow = [state](const QUrl &url) {
        // QML may create its network manager on a resource-loader thread.
        // Serialize callback execution and configuration, including reentrant
        // replacement by the callback itself. Copy before invoking it.
        QMutexLocker lock(&state->mutex);
        const auto callback = state->allow;
        try { return callback && callback(url); }
        catch (...) { return false; }
    };
    contract::ImageResources::configureDynamic(engine, [state] {
        QMutexLocker lock(&state->mutex);
        return state->base;
    }, allow);
    engine->setNetworkAccessManagerFactory(new Factory(allow, engine));
    contract::MediaResources::configure(engine, [state] {
        QMutexLocker lock(&state->mutex);
        return state->media;
    });
    auto *media = contract::MediaResources::get(engine);
    connect(this, &A2uiHost::mediaPolicyChanged, media, &contract::MediaResources::invalidate, Qt::UniqueConnection);
}
HostFunctions A2uiHost::hostFunctions() const
{
    HostFunctions functions;
    const auto state = m_state;
    {
        QMutexLocker lock(&state->mutex);
        functions.baseUrl = state->base;
    }
    functions.openUrl = [state](const QUrl &url) {
        std::function<void(const QUrl &)> handler;
        {
            QMutexLocker lock(&state->mutex);
            handler = state->open;
        }
        if (!handler) throw A2uiExpressionError(QStringLiteral("openUrl is disabled by the host"));
        if ((url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https")) || url.host().isEmpty())
            throw A2uiExpressionError(QStringLiteral("openUrl requires an HTTP(S) URL"));
        handler(url);
    };
    return functions;
}
}
