// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <quick/policy/a2uihost.h>
#include <core/processing/messageprocessor.h>
#include <transport/transportsession.h>
#include <transport/websockettransport.h>
#include <QQmlEngine>

class CockpitHost : public QObject {
    Q_OBJECT
    Q_PROPERTY(a2ui::SurfaceModel *surface READ surface NOTIFY surfaceChanged)
    Q_PROPERTY(a2ui::SurfaceModel *displayedSurface READ displayedSurface NOTIFY displayedSurfaceChanged)
    Q_PROPERTY(bool driving READ driving WRITE setDriving NOTIFY drivingChanged)
    Q_PROPERTY(QStringList traffic READ traffic NOTIFY trafficChanged)
    Q_PROPERTY(QString connection READ connection NOTIFY connectionChanged)
public:
    explicit CockpitHost(QQmlEngine *, QObject *parent = nullptr);
    ~CockpitHost() override;
    a2ui::SurfaceModel *surface() const { return m_surface; }
    a2ui::SurfaceModel *displayedSurface() const { return m_driving ? nullptr : m_surface.data(); }
    bool driving() const { return m_driving; }
    void setDriving(bool);
    QStringList traffic() const { return m_traffic; }
    QString connection() const { return m_connection; }
    void startOffline();
    void playOffline(QJsonArray messages);
    /// Owning thread: releases the offline listener and owns one live session.
    /// Returns endpoint admission; callbacks may reenter. Core setup errors may throw.
    bool startWebSocket(const QUrl &);
    int unexpectedErrors() const { return m_unexpectedErrors; }
    void stop();
signals:
    void displayedSurfaceChanged();
    void surfaceChanged(); void drivingChanged(); void trafficChanged(); void connectionChanged();
    void agentMessageReceived(QJsonObject);
    void rendererFrameSent(QJsonObject);
    void agentTurnEnded();
private:
    void log(QString);
    void outbound(QJsonObject);
    a2ui::quick::A2uiHost m_host;
    std::unique_ptr<a2ui::MessageProcessor> m_processor;
#if A2UI_HAS_WEBSOCKETS
    std::unique_ptr<a2ui::transport::WebSocketTransport> m_socket;
    std::unique_ptr<a2ui::transport::TransportSession> m_session;
#endif
    QPointer<a2ui::SurfaceModel> m_surface;
    QStringList m_traffic;
    QString m_connection = QStringLiteral("Scripted local agent");
    bool m_driving = true;
    bool m_offline = false;
    int m_unexpectedErrors = 0;
};
