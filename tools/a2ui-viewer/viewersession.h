// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <core/processing/messageprocessor.h>
#include <QAbstractListModel>
#include <QPointer>
#include <QTimer>
#include <transport/transportsession.h>
#if A2UI_HAS_MCP
#include "viewermcp.h"
#endif
#if A2UI_HAS_A2A
#include <a2a/a2asession.h>
#endif

class ViewerRecords : public QAbstractListModel
{
    Q_OBJECT
public:
    enum Role { Title = Qt::UserRole + 1, Detail, Source, Group, State, Number };
    explicit ViewerRecords(QObject *parent = nullptr) : QAbstractListModel(parent) {}
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    void replace(QList<QVariantMap>);
    void append(QVariantMap, int maximumRows = 0);
    void setState(int row, const QString &);
    void upsert(QVariantMap, int maximumRows);
private:
    QList<QVariantMap> m_rows;
};

class ViewerSession : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel *samples READ samples CONSTANT)
    Q_PROPERTY(QAbstractItemModel *messages READ messages CONSTANT)
    Q_PROPERTY(QAbstractItemModel *actions READ actions CONSTANT)
    Q_PROPERTY(QAbstractItemModel *errors READ errors CONSTANT)
    Q_PROPERTY(a2ui::SurfaceModel *surface READ surface NOTIFY surfaceChanged)
    Q_PROPERTY(QStringList surfaceIds READ surfaceIds NOTIFY surfaceChanged)
    Q_PROPERTY(QString activeSurfaceId READ activeSurfaceId WRITE setActiveSurfaceId NOTIFY surfaceChanged)
    Q_PROPERTY(QString dataJson READ dataJson NOTIFY dataChanged)
    Q_PROPERTY(QString title READ title NOTIFY scenarioChanged)
    Q_PROPERTY(QString description READ description NOTIFY scenarioChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY scenarioChanged)
    Q_PROPERTY(int processed READ processed NOTIFY progressChanged)
    Q_PROPERTY(int total READ total NOTIFY progressChanged)
    Q_PROPERTY(int errorCount READ errorCount NOTIFY errorsChanged)
    Q_PROPERTY(int actionCount READ actionCount NOTIFY actionsChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY progressChanged)
    Q_PROPERTY(bool live READ isLive NOTIFY connectionStatusChanged)
    Q_PROPERTY(ViewerSession *sidecar READ sidecar NOTIFY sidecarChanged)
    Q_PROPERTY(bool isMcp READ isMcp NOTIFY connectionStatusChanged)
    Q_PROPERTY(bool mcpOpen READ mcpOpen NOTIFY connectionStatusChanged)
    Q_PROPERTY(qsizetype mcpPending READ mcpPending NOTIFY connectionStatusChanged)
    Q_PROPERTY(QString connectionStatus READ connectionStatus NOTIFY connectionStatusChanged)
public:
    explicit ViewerSession(QObject *parent = nullptr);
    ~ViewerSession() override;
    QAbstractItemModel *samples() { return &m_samples; }
    QAbstractItemModel *messages() { return &m_messages; }
    QAbstractItemModel *actions() { return &m_actions; }
    QAbstractItemModel *errors() { return &m_errors; }
    a2ui::SurfaceModel *surface() const { return m_surface; }
    QStringList surfaceIds() const;
    QString activeSurfaceId() const;
    void setActiveSurfaceId(const QString &);
    QString dataJson() const;
    QString title() const { return m_title; }
    QString description() const { return m_description; }
    QString fileName() const { return m_fileName; }
    int processed() const { return m_processed; }
    int total() const { return isLive() ? m_processed : int(m_input.size()); }
    int errorCount() const { return m_errors.rowCount(); }
    int actionCount() const { return m_actions.rowCount(); }
    bool playing() const { return m_timer.isActive(); }
    QString connectionStatus() const;
    /// Owning thread: borrows transport and replaces replay with one live session.
    /// Releases the replay listener first. Setup errors may throw; callbacks may reenter.
    void connectTransport(a2ui::transport::Transport &);
    #if A2UI_HAS_A2A
    void connectA2a(a2ui::a2a::Options, QString prompt);
#endif
    ViewerSession *sidecar() const { return m_sidecar; }
    void setSidecar(ViewerSession *);
    bool isMcp() const;
    bool mcpOpen() const;
    bool mcpStopping() const;
    qsizetype mcpPending() const;
    Q_INVOKABLE void cancelMcp();
    Q_INVOKABLE void closeMcp();
#if A2UI_HAS_MCP
    void connectMcp(ViewerMcpOptions);
    // Call before opening an outer session. It gets a separate, default-deny
    // binding; sidecar clients and grants are never shared with that processor.
    void enablePublishedMcpCatalog();
    std::optional<a2ui::Catalog> publishedMcpCatalog() const { return m_publishedCatalog; }
#endif
    void discoverExamples(const QString &directory);
    void addCatalog(a2ui::Catalog catalog) { m_processor->addCatalog(catalog); m_catalogs.append(std::move(catalog)); }
    Q_INVOKABLE void search(const QString &query);
    Q_INVOKABLE bool loadFile(const QString &path);
    bool loadDocument(const QJsonValue &, const QString &fileName = {});
    Q_INVOKABLE void reset();
    Q_INVOKABLE bool step();
    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    void advance(int count);
    void reportViewerError(const QString &origin, const QString &detail);
signals:
    void surfaceChanged();
    void dataChanged();
    void scenarioChanged();
    void progressChanged();
    void errorsChanged();
    void actionsChanged();
    void connectionStatusChanged();
    void sidecarChanged();
private:
    bool isLive() const {
#if A2UI_HAS_MCP
        if (m_mcp) return true;
#endif
#if A2UI_HAS_A2A
        if (m_a2a) return true;
#endif
        return bool(m_live);
    }
    void createProcessor();
    void attach(a2ui::SurfaceModel *);
    void appendAction(const QJsonObject &);
    void appendError(const QString &, const QString &);
    ViewerRecords m_samples, m_messages, m_actions, m_errors;
    QList<QVariantMap> m_allSamples;
    QJsonArray m_input;
    QString m_title, m_description, m_fileName;
    int m_processed = 0;
    quint64 m_errorSerial = 0;
    QTimer m_timer;
    std::unique_ptr<a2ui::MessageProcessor> m_processor;
    std::unique_ptr<a2ui::transport::TransportSession> m_live;
#if A2UI_HAS_A2A
    std::unique_ptr<a2ui::a2a::A2aSession> m_a2a;
#endif
#if A2UI_HAS_MCP
    void retireMcp();
    void reapMcpLater();
    std::unique_ptr<ViewerMcpConnection> m_mcp;
    std::vector<std::unique_ptr<ViewerMcpConnection>> m_retiredMcp;
    bool m_usePublishedMcp = false;
    std::unique_ptr<a2ui::mcp::McpUiBinding> m_publishedBinding;
    std::optional<a2ui::Catalog> m_publishedCatalog;
#endif
    QPointer<ViewerSession> m_sidecar;
    QList<a2ui::Catalog> m_catalogs;
    QPointer<a2ui::SurfaceModel> m_surface;
    std::map<QString, std::vector<a2ui::Subscription>> m_listeners;
};
