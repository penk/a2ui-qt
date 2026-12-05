// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uia2a_export.h>
#include <QObject>
#include <QUrl>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>

namespace a2ui {
class MessageProcessor;
namespace a2a {
struct A2UIA2A_EXPORT SessionLimits {
    qsizetype cardBytes = 256 * 1024;
    qsizetype jsonBytes = 1024 * 1024;
    qsizetype lineBytes = 4 * 1024 * 1024;
    qsizetype eventBytes = 4 * 1024 * 1024;
    qsizetype exchangeBytes = 16 * 1024 * 1024;
    qsizetype outgoingBytes = 4 * 1024 * 1024;
    qsizetype pendingBytes = 8 * 1024 * 1024;
    qsizetype queuedEntries = 64;
    qsizetype identityEntries = 4096;
    qsizetype identityBytes = 8 * 1024 * 1024;
};
struct A2UIA2A_EXPORT HttpProxy {
    QString host;
    quint16 port = 0;
};
struct A2UIA2A_EXPORT Options {
    QUrl cardUrl;
    bool allowLoopbackHttp = false;
    bool offerUnadvertisedA2ui = false;
    QStringList approvedInlineCatalogs;
    std::function<QByteArray(const QUrl &origin)> bearerToken;
    std::optional<HttpProxy> httpProxy;
    SessionLimits limits;
    int headerTimeoutMs = 10000;
    int idleTimeoutMs = 30000;
    int totalTimeoutMs = 120000;
    enum MessageMode { Automatic, Streaming, NonStreaming };
    MessageMode messageMode = Automatic; // Automatic follows capabilities.streaming.
};
class A2UIA2A_EXPORT A2aSession final : public QObject {
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString contextId READ contextId NOTIFY contextChanged)
    Q_PROPERTY(QString taskId READ taskId NOTIFY taskChanged)
public:
    enum State { Closed, Discovering, Ready, Streaming, InputRequired, AuthRequired,
                 Interrupted, Observing, Failed };
    Q_ENUM(State)
    enum Outcome { Completed, NeedsInput, NeedsAuth, Cancelled, Rejected, TaskFailed,
                   Incomplete, RequestFailed };
    Q_ENUM(Outcome)
    enum Layer { Network, Http, JsonRpc, Task, Binding, Core };
    Q_ENUM(Layer)
    // Borrows an empty processor on its event-loop thread. Throws A2uiStateError
    // for an occupied processor or invalid limits. Destroy the session first.
    A2aSession(MessageProcessor &, Options, QObject *parent = nullptr);
    ~A2aSession() override;
    State state() const;
    QString contextId() const;
    QString taskId() const;
    Q_INVOKABLE void open();
    // Returns a local turn ID, or an empty string on admission refusal.
    Q_INVOKABLE QString sendText(QString text, bool offerUi = true);
    Q_INVOKABLE QString replyToInput(QString taskId, QString text);
    Q_INVOKABLE bool cancelTask();
    Q_INVOKABLE bool observeInterruptedTask();
    Q_INVOKABLE void close();
signals:
    void stateChanged();
    void contextChanged();
    void taskChanged();
    void taskStatus(QString taskId, QString wireState);
    void textReceived(QString turnId, QString text);
    void turnFinished(QString turnId, Outcome outcome);
    void failure(QString turnId, Layer layer, int code, QString safeReason);
private:
    struct Private;
    std::shared_ptr<Private> d;
};
}
}
