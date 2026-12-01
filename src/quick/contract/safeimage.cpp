// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "safeimage.h"
#include <QBuffer>
#include <QImageReader>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QtQml/qqml.h>

namespace a2ui::quick::contract {
namespace {
class Resources : public QObject {
public:
    using QObject::QObject;
    QUrl base;
    std::function<QUrl()> currentBase;
    ImageResources::Allowlist allow;
};
Resources *resources(QQmlEngine *engine) {
    if (!engine) return nullptr;
    for (auto *child : engine->children())
        if (child->objectName() == QLatin1String("a2ui.contract.imageResources")) return static_cast<Resources *>(child);
    return nullptr;
}
bool http(const QUrl &url) {
    return url.isValid() && (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http"))
        && !url.host().isEmpty() && url.userInfo().isEmpty();
}
// Reject parser disagreements before constructing a QUrl. In particular do not
// decode percent-escaped delimiters into a new authority/scheme or accept URL
// parsers' control stripping, backslash normalization, or Unicode colon tricks.
bool clean(QStringView s) {
    for (qsizetype i = 0; i < s.size(); ++i) {
        const auto c = s[i];
        if (c.isSpace() || c.category() == QChar::Other_Control || c.category() == QChar::Other_Format
            || c == QLatin1Char('\\') || c == QChar(0xff1a) || c == QChar(0x2236)) return false;
        if (c == QLatin1Char('%')) {
            if (i + 2 >= s.size()) return false;
            bool ok = false;
            const auto byte = s.mid(i + 1, 2).toString().toUInt(&ok, 16);
            if (!ok || byte <= 32 || byte == 127 || QStringView(u"%:/\\@?#").contains(QChar(ushort(byte)))) return false;
            i += 2;
        }
    }
    return true;
}
}
void ImageResources::configure(QQmlEngine *engine, QUrl base, Allowlist allow)
{
    if (!engine) return;
    auto *state = resources(engine);
    if (!state) {
        state = new Resources(engine);
        state->setObjectName(QStringLiteral("a2ui.contract.imageResources"));
    }
    state->currentBase = {};
    state->base = http(base) ? base : QUrl{};
    state->allow = std::move(allow);
}
void ImageResources::configureDynamic(QQmlEngine *engine, std::function<QUrl()> base, Allowlist allow)
{
    configure(engine, {}, std::move(allow));
    if (auto *state = resources(engine)) state->currentBase = std::move(base);
}
QUrl ImageResources::allowedUrl(QQmlEngine *engine, const QString &source)
{
    if (source.size() > MaximumBytes * 4 / 3 + 128) return {};
    const auto s = QStringView(source).trimmed();
    if (s.isEmpty()) return {};
    if (s.startsWith(QLatin1String("data:"))) {
        // Only bounded base64 raster payloads; no XML/SVG or percent-encoded
        // payload, which could introduce external-resource and parser paths.
        const auto comma = s.indexOf(QLatin1Char(','));
        if (comma < 0 || comma > 40) return {};
        const auto header = s.first(comma);
        if (header != QLatin1String("data:image/png;base64") && header != QLatin1String("data:image/jpeg;base64")
            && header != QLatin1String("data:image/webp;base64") && header != QLatin1String("data:image/gif;base64")) return {};
        return QUrl(s.toString(), QUrl::StrictMode);
    }
    if (s.size() > 8192 || !clean(s) || s.startsWith(QLatin1String("//"))) return {};
    const auto colon = s.indexOf(QLatin1Char(':'));
    auto *state = resources(engine);
    if (!state || !state->allow) return {};
    const auto base = state->currentBase ? state->currentBase() : state->base;
    QUrl url;
    if (colon >= 0 && (s.indexOf(QLatin1Char('/')) < 0 || colon < s.indexOf(QLatin1Char('/')))) {
        const auto prefix = s.first(colon).toString().toLower();
        if ((prefix != QLatin1String("http") && prefix != QLatin1String("https"))
            || s.mid(colon + 1, 2) != QLatin1String("//")) return {};
        url = QUrl(s.toString(), QUrl::StrictMode);
    } else {
        if (!http(base)) return {};
        const QUrl relative(s.toString(), QUrl::StrictMode);
        if (!relative.isRelative() || !relative.authority().isEmpty()) return {};
        url = base.resolved(relative);
        if (url.host() != base.host() || url.port() != base.port() || url.scheme() != base.scheme()) return {};
    }
    if (!http(url)) return {};
    try { return state->allow(url) ? url : QUrl{}; } catch (...) { return {}; }
}
SafeImage::SafeImage(QQuickItem *parent) : QQuickPaintedItem(parent) { setAntialiasing(true); }
SafeImage::~SafeImage() { cancel(); }
void SafeImage::componentComplete() { QQuickPaintedItem::componentComplete(); m_complete = true; load(); }
void SafeImage::setSource(QString value) { if (m_source == value) return; m_source = std::move(value); QPointer<SafeImage> alive(this); emit sourceChanged(); if (alive) load(); }
void SafeImage::setFit(QString value) { if (m_fit == value) return; m_fit = std::move(value); QPointer<SafeImage> alive(this); emit fitChanged(); if (alive) update(); }
void SafeImage::setRound(bool value) { if (m_round == value) return; m_round = value; QPointer<SafeImage> alive(this); emit roundChanged(); if (alive) update(); }
void SafeImage::setSourceSize(QSize value) {
    value = {qBound(1, value.width(), 2048), qBound(1, value.height(), 2048)};
    if (m_sourceSize == value) return;
    m_sourceSize = value; QPointer<SafeImage> alive(this); emit sourceSizeChanged(); if (alive) load();
}
void SafeImage::cancel() {
    if (m_reply) {
        auto *reply = m_reply.data(); m_reply = nullptr;
        disconnect(reply, nullptr, this, nullptr); reply->abort(); reply->deleteLater();
    }
    m_bytes.clear();
}
void SafeImage::load()
{
    if (!m_complete) return;
    QPointer<SafeImage> alive(this);
    cancel(); m_image = {}; m_naturalSize = {}; emit readyChanged();
    if (!alive) return;
    update();
    auto *engine = qmlEngine(this);
    const auto url = ImageResources::allowedUrl(engine, m_source);
    if (!alive) return;
    if (url.isEmpty()) return;
    if (url.scheme() == QLatin1String("data")) {
        const auto text = QStringView(m_source).trimmed();
        const auto payload = text.mid(text.indexOf(QLatin1Char(',')) + 1).toLatin1();
        const auto decoded = QByteArray::fromBase64Encoding(payload, QByteArray::AbortOnBase64DecodingErrors);
        if (decoded && decoded.decoded.size() <= ImageResources::MaximumBytes) decode(decoded.decoded);
        return;
    }
    if (!engine) return;
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(10000);
    m_reply = engine->networkAccessManager()->get(request);
    auto *reply = m_reply.data();
    reply->setReadBufferSize(ImageResources::MaximumBytes + 1);
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply] {
        if (reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > ImageResources::MaximumBytes) cancel();
    });
    connect(reply, &QIODevice::readyRead, this, [this, reply] {
        m_bytes += reply->read(ImageResources::MaximumBytes + 1 - m_bytes.size());
        if (m_bytes.size() > ImageResources::MaximumBytes) cancel();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        QPointer<SafeImage> alive(this);
        if (m_reply != reply) return;
        m_bytes += reply->read(ImageResources::MaximumBytes + 1 - m_bytes.size());
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // No redirect is followed, including same-host redirects. The host can
        // fetch redirects separately and supply an approved final source.
        if (reply->error() == QNetworkReply::NoError && status >= 200 && status < 300
            && !reply->attribute(QNetworkRequest::RedirectionTargetAttribute).isValid()
            && m_bytes.size() <= ImageResources::MaximumBytes) decode(m_bytes);
        if (alive) cancel();
    });
}
void SafeImage::decode(const QByteArray &bytes)
{
    if (bytes.size() > ImageResources::MaximumBytes) return;
    QBuffer buffer; buffer.setData(bytes); buffer.open(QIODevice::ReadOnly);
    QByteArray format;
    if (bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))) format = "png";
    else if (bytes.startsWith(QByteArray::fromHex("ffd8ff"))) format = "jpeg";
    else if (bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WEBP") format = "webp";
    else if (bytes.startsWith("GIF87a") || bytes.startsWith("GIF89a")) format = "gif";
    else return;
    // Select the raster plugin explicitly. SVG/XML never reaches any Qt image
    // plugin, even when hidden behind a permitted data MIME type or remote URL.
    QImageReader reader(&buffer, format);
    reader.setAutoDetectImageFormat(false);
    reader.setDecideFormatFromContent(false);
    const auto size = reader.size();
    if (size.width() <= 0 || size.height() <= 0 || size.width() > 4096 || size.height() > 4096
        || qint64(size.width()) * size.height() > 16 * 1024 * 1024) return;
    if (size.width() > m_sourceSize.width() || size.height() > m_sourceSize.height())
        reader.setScaledSize(size.scaled(m_sourceSize, Qt::KeepAspectRatio));
    auto image = reader.read();
    if (image.isNull()) return;
    m_naturalSize = size; m_image = std::move(image); QPointer<SafeImage> alive(this); emit readyChanged(); if (alive) update();
}
void SafeImage::paint(QPainter *painter)
{
    if (m_image.isNull() || width() <= 0 || height() <= 0) return;
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    if (m_round) { QPainterPath clip; clip.addEllipse(boundingRect()); painter->setClipPath(clip); }
    QSizeF size = boundingRect().size();
    if (m_fit == QLatin1String("contain")) size = QSizeF(m_naturalSize).scaled(size, Qt::KeepAspectRatio);
    else if (m_fit == QLatin1String("cover")) size = QSizeF(m_naturalSize).scaled(size, Qt::KeepAspectRatioByExpanding);
    else if (m_fit == QLatin1String("none")) size = m_naturalSize;
    else if (m_fit == QLatin1String("scaleDown")) {
        size = m_naturalSize;
        if (size.width() > width() || size.height() > height()) size.scale(boundingRect().size(), Qt::KeepAspectRatio);
    }
    painter->setClipRect(boundingRect(), Qt::IntersectClip);
    painter->drawImage(QRectF((width() - size.width())/2, (height() - size.height())/2, size.width(), size.height()), m_image);
}
}
