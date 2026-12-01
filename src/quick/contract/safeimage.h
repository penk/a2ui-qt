// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "a2uicontract_export.h"
#include <QQuickPaintedItem>
#include <QImage>
#include <QPointer>
#include <QNetworkReply>
#include <QQmlEngine>
#include <functional>

namespace a2ui::quick::contract {
// Host-only setup, scoped to an engine. The QNAM factory must ALSO allow the
// request. Deny by default; no file/qrc URLs even when an allowlist is supplied.
class A2UICONTRACT_EXPORT ImageResources {
public:
    using Allowlist = std::function<bool(const QUrl &)>;
    static void configure(QQmlEngine *, QUrl base, Allowlist);
    static void configureDynamic(QQmlEngine *, std::function<QUrl()> base, Allowlist);
    static QUrl allowedUrl(QQmlEngine *, const QString &source);
    static constexpr qsizetype MaximumBytes = 4 * 1024 * 1024;
};
class A2UICONTRACT_EXPORT SafeImage : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(QString fit READ fit WRITE setFit NOTIFY fitChanged)
    Q_PROPERTY(bool round READ round WRITE setRound NOTIFY roundChanged)
    Q_PROPERTY(QSize sourceSize READ sourceSize WRITE setSourceSize NOTIFY sourceSizeChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    Q_PROPERTY(QSize naturalSize READ naturalSize NOTIFY readyChanged)
public:
    explicit SafeImage(QQuickItem *parent = nullptr);
    ~SafeImage() override;
    QString source() const { return m_source; }
    void setSource(QString);
    QString fit() const { return m_fit; }
    void setFit(QString);
    bool round() const { return m_round; }
    void setRound(bool);
    QSize sourceSize() const { return m_sourceSize; }
    void setSourceSize(QSize);
    bool ready() const { return !m_image.isNull(); }
    QSize naturalSize() const { return m_naturalSize; }
    void paint(QPainter *) override;
signals:
    void sourceChanged(); void fitChanged(); void roundChanged();
    void sourceSizeChanged(); void readyChanged();
protected:
    void componentComplete() override;
private:
    void load();
    void cancel();
    void decode(const QByteArray &);
    QString m_source, m_fit = QStringLiteral("fill");
    QSize m_sourceSize{1024, 1024}, m_naturalSize;
    bool m_round = false, m_complete = false;
    QImage m_image;
    QPointer<QNetworkReply> m_reply;
    QByteArray m_bytes;
};
}
