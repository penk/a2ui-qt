// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <quick/contract/mediafetch.h>
#include <quick/contract/mediaformat.h>
#include <QQuickWindow>
#include <QThread>
#include <QtQml/qqml.h>
#include <QQuickItem>
#include <QBuffer>
#include <QMediaPlayer>
#include <QAudioOutput>
#include <memory>

namespace a2ui::quick {
class MediaPlayback : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool playing READ playing NOTIFY changed)
    Q_PROPERTY(bool buffering READ buffering NOTIFY changed)
    Q_PROPERTY(bool seekable READ seekable NOTIFY changed)
    Q_PROPERTY(qint64 position READ position NOTIFY changed)
    Q_PROPERTY(qint64 duration READ duration NOTIFY changed)
    Q_PROPERTY(QString errorText READ errorText NOTIFY changed)
    Q_PROPERTY(QObject *videoOutput READ videoOutput WRITE setVideoOutput NOTIFY videoOutputChanged)
public:
    explicit MediaPlayback(QQuickItem *parent = nullptr);
    ~MediaPlayback() override;
    QString source() const { return m_source; }
    void setSource(QString);
    // Whether the host has enabled playback. QQuickItem::enabled is unrelated.
    bool available() const;
    bool playing() const;
    bool buffering() const;
    bool seekable() const;
    qint64 position() const;
    qint64 duration() const;
    QString errorText() const { return m_error; }
    QObject *videoOutput() const { return m_videoOutput; }
    void setVideoOutput(QObject *);
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void seek(qint64);
    Q_INVOKABLE void stop();
signals:
    void sourceChanged();
    void videoOutputChanged();
    void changed();
protected:
    void componentComplete() override;
private:
    void fetch(QUrl);
    void loaded(QByteArray);
    void fail();
    void clear();
    QString m_source, m_error;
    QPointer<contract::MediaResources> m_resources;
    QPointer<contract::MediaFetch> m_fetch;
    QPointer<QObject> m_videoOutput;
    std::unique_ptr<QBuffer> m_buffer;
    std::unique_ptr<QAudioOutput> m_audio;
    std::unique_ptr<QMediaPlayer> m_player;
    bool m_loading = false;
    int m_redirects = 0;
    quint64 m_revision = 0;
    QMetaObject::Connection m_windowVisibility;
};

inline MediaPlayback::MediaPlayback(QQuickItem *parent) : QQuickItem(parent)
{
    connect(this, &QQuickItem::visibleChanged, this, [this] { if (!isVisible()) stop(); });
    connect(this, &QQuickItem::windowChanged, this, [this](QQuickWindow *window) {
        disconnect(m_windowVisibility);
        if (!window) { stop(); return; }
        m_windowVisibility = connect(window, &QWindow::visibleChanged, this, [this](bool visible) { if (!visible) stop(); });
    });
}
inline MediaPlayback::~MediaPlayback() { clear(); }
inline void MediaPlayback::componentComplete()
{
    QQuickItem::componentComplete();
    auto *engine = qmlEngine(this);
    m_resources = contract::MediaResources::get(engine);
    if (m_resources) connect(m_resources, &contract::MediaResources::changed, this, &MediaPlayback::stop);
    if (engine) connect(engine, &QObject::destroyed, this, &MediaPlayback::stop);
    emit changed();
}
inline bool MediaPlayback::available() const { return m_resources && m_resources->limits().enabled; }
inline bool MediaPlayback::playing() const { return m_player && m_player->playbackState() == QMediaPlayer::PlayingState; }
inline bool MediaPlayback::buffering() const
{
    return m_loading || (m_player && (m_player->mediaStatus() == QMediaPlayer::LoadingMedia
        || m_player->mediaStatus() == QMediaPlayer::BufferingMedia || m_player->mediaStatus() == QMediaPlayer::StalledMedia));
}
inline bool MediaPlayback::seekable() const { return m_player && m_player->isSeekable(); }
inline qint64 MediaPlayback::position() const { return m_player ? m_player->position() : 0; }
inline qint64 MediaPlayback::duration() const { return m_player ? m_player->duration() : 0; }
inline void MediaPlayback::setSource(QString source)
{
    if (source == m_source) return;
    QPointer<MediaPlayback> alive(this);
    clear();
    if (!alive) return;
    m_error.clear(); m_source = std::move(source);
    emit sourceChanged();
    if (alive) emit changed();
}
inline void MediaPlayback::setVideoOutput(QObject *output)
{
    if (m_videoOutput == output) return;
    m_videoOutput = output;
    QPointer<MediaPlayback> alive(this);
    if (m_player) m_player->setVideoOutput(output);
    if (alive) emit videoOutputChanged();
}
inline void MediaPlayback::clear()
{
    ++m_revision;
    m_loading = false;
    auto player = std::move(m_player);
    auto audio = std::move(m_audio);
    auto buffer = std::move(m_buffer);
    QPointer<contract::MediaFetch> fetcher = m_fetch;
    m_fetch = nullptr;
    if (player) disconnect(player.get(), nullptr, this, nullptr);
    if (fetcher) disconnect(fetcher, nullptr, this, nullptr);
    // Detach ownership before destruction can reenter through host callbacks.
    // The decoder must be gone before its device and payload reservation.
    player.reset(); audio.reset(); buffer.reset();
    contract::MediaFetch::destroy(fetcher);
}
inline void MediaPlayback::stop()
{
    QPointer<MediaPlayback> alive(this);
    clear();
    if (alive) emit changed();
}
inline void MediaPlayback::fail()
{
    QPointer<MediaPlayback> alive(this);
    clear();
    if (!alive) return;
    m_error = tr("Unable to play this media");
    emit changed();
}
inline void MediaPlayback::toggle()
{
    if (!available() || !isVisible() || !window() || !window()->isVisible()) return;
    if (m_loading) { stop(); return; }
    if (m_player) {
        if (playing()) m_player->pause(); else m_player->play();
        return;
    }
    QPointer<MediaPlayback> alive(this);
    const auto revision = m_revision;
    const auto url = m_resources->allowedUrl(m_source);
    if (!alive || revision != m_revision) return;
    if (url.isEmpty()) { fail(); return; }
    auto *engine = qmlEngine(this);
    if (!engine) { fail(); return; }
    auto *manager = engine->networkAccessManager();
    if (!alive || revision != m_revision || !m_resources) return;
    auto *fetcher = new contract::MediaFetch(manager, m_resources->limits());
    if (url.scheme() != QLatin1String("data")) fetcher->moveToThread(manager->thread());
    m_fetch = fetcher;
    m_loading = true; m_redirects = 0; m_error.clear();
    connect(fetcher, &contract::MediaFetch::complete, this, [this,revision] {
        if (revision != m_revision || !m_fetch) return;
        QByteArray bytes;
        auto *fetcher = m_fetch.data();
        if (fetcher->thread() == QThread::currentThread()) bytes = fetcher->bytes();
        else QMetaObject::invokeMethod(fetcher, [&bytes,fetcher] { bytes = fetcher->bytes(); }, Qt::BlockingQueuedConnection);
        loaded(std::move(bytes));
    }, Qt::QueuedConnection);
    connect(fetcher, &contract::MediaFetch::failed, this, [this,revision] { if(revision == m_revision) fail(); }, Qt::QueuedConnection);
    connect(fetcher, &contract::MediaFetch::redirect, this, [this,revision](QUrl target) {
        if (revision != m_revision) return;
        QPointer<MediaPlayback> alive(this);
        auto approved = m_resources ? m_resources->allowedUrl(target.toString(QUrl::FullyEncoded)) : QUrl{};
        if (!alive || revision != m_revision) return;
        if (++m_redirects > 5 || approved.isEmpty() || approved.scheme() == QLatin1String("data")) { fail(); return; }
        fetch(approved);
    }, Qt::QueuedConnection);
    if (url.scheme() == QLatin1String("data")) {
        const auto text = QStringView(m_source).trimmed();
        const auto payload = text.mid(text.indexOf(QLatin1Char(',')) + 1);
        const auto size = payload.size();
        if (size % 4 == 1) { fail(); return; }
        qint64 decodedSize = (size / 4) * 3 + (size % 4 ? size % 4 - 1 : 0);
        if (size && payload.last() == QLatin1Char('=')) --decodedSize;
        if (size > 1 && payload[size - 2] == QLatin1Char('=')) --decodedSize;
        if (!fetcher->reserveData(decodedSize)) { fail(); return; }
        auto decoded = QByteArray::fromBase64Encoding(payload.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded || decoded.decoded.size() != decodedSize) { fail(); return; }
        fetcher->setData(std::move(decoded.decoded));
    } else fetch(url);
    emit changed();
}
inline void MediaPlayback::fetch(QUrl url)
{
    auto *fetcher = m_fetch.data();
    if (fetcher) QMetaObject::invokeMethod(fetcher, [fetcher,url] { fetcher->request(url); }, Qt::QueuedConnection);
}
inline void MediaPlayback::loaded(QByteArray bytes)
{
    const auto format = contract::mediaFormat(bytes);
    if (format.isEmpty() || !available() || !isVisible()) { fail(); return; }
    m_loading = false;
    m_buffer = std::make_unique<QBuffer>();
    m_buffer->setData(std::move(bytes)); m_buffer->open(QIODevice::ReadOnly);
    m_audio = std::make_unique<QAudioOutput>();
    m_player = std::make_unique<QMediaPlayer>();
    m_player->setAudioOutput(m_audio.get());
    m_player->setVideoOutput(m_videoOutput);
    connect(m_player.get(), &QMediaPlayer::positionChanged, this, &MediaPlayback::changed, Qt::QueuedConnection);
    connect(m_player.get(), &QMediaPlayer::durationChanged, this, &MediaPlayback::changed, Qt::QueuedConnection);
    connect(m_player.get(), &QMediaPlayer::seekableChanged, this, &MediaPlayback::changed, Qt::QueuedConnection);
    connect(m_player.get(), &QMediaPlayer::playbackStateChanged, this, &MediaPlayback::changed, Qt::QueuedConnection);
    connect(m_player.get(), &QMediaPlayer::mediaStatusChanged, this, &MediaPlayback::changed, Qt::QueuedConnection);
    // Defer backend errors until its signal stack has returned.
    connect(m_player.get(), &QMediaPlayer::errorOccurred, this, [this,revision=m_revision] {
        if (revision == m_revision) fail();
    }, Qt::QueuedConnection);
    m_player->setLoops(1);
    QPointer<MediaPlayback> alive(this);
    const auto revision = m_revision;
    m_player->setSourceDevice(m_buffer.get(), QUrl(QStringLiteral("media.") + QString::fromLatin1(format)));
    if (!alive || revision != m_revision || !m_player) return;
    m_player->play();
    if (alive && revision == m_revision) emit changed();
}
inline void MediaPlayback::seek(qint64 position)
{
    if (m_player && m_player->isSeekable()) m_player->setPosition(qBound<qint64>(0,position,m_player->duration()));
}
}
