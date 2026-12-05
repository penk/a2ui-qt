// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uia2a_export.h>
#include <QByteArrayView>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QUrl>
#include <deque>
#include <functional>
#include <optional>
#include <stdexcept>

namespace a2ui::a2a {
struct Limits {
    qsizetype cardBytes = 256 * 1024;
    qsizetype jsonBytes = 1024 * 1024;
    qsizetype lineBytes = 4 * 1024 * 1024;
    qsizetype eventBytes = 4 * 1024 * 1024;
    qsizetype exchangeBytes = 16 * 1024 * 1024;
    qsizetype outgoingBytes = 4 * 1024 * 1024;
    qsizetype pendingBytes = 8 * 1024 * 1024;
    qsizetype queuedEntries = 64;
    qsizetype listItems = 1000; // protocol lists; data inside a part is bounded by bytes, depth and nodes
    qsizetype identityEntries = 4096;
    qsizetype identityBytes = 8 * 1024 * 1024;
    qsizetype idBytes = 256;
    int depth = 50;
};
// Charges payload bytes and 64 bytes per queued value.
class A2UIA2A_EXPORT PendingQueue {
public:
    explicit PendingQueue(Limits = {});
    bool append(QByteArray);
    QByteArray take();
    void clear();
    qsizetype entries() const { return qsizetype(m_values.size()); }
    qsizetype retainedBytes() const { return m_bytes; }
private:
    Limits m_limits;
    std::deque<QByteArray> m_values;
    qsizetype m_bytes = 0;
};
enum class Error { Malformed, Limit, UnsupportedVersion, UnsupportedBinding, UnsupportedExtension, IdentityConflict, UnsupportedStreaming };
class A2UIA2A_EXPORT CodecError : public std::runtime_error {
public:
    explicit CodecError(Error code);
    Error code() const { return m_code; }
private:
    Error m_code;
};
struct SseEvent {
    QByteArray data;
    QString id;
    std::optional<quint64> retry;
};
// One decoder per response. The consumer must not reenter the decoder.
class A2UIA2A_EXPORT SseDecoder {
public:
    explicit SseDecoder(Limits = {});
    void feed(QByteArrayView, const std::function<void(SseEvent)> &);
    // Drops an incomplete event. Completion is determined by EventDecoder.
    void finish();
    qsizetype retainedBytes() const;
    qsizetype receivedBytes() const { return m_received; }
private:
    void line(const std::function<void(SseEvent)> &);
    Limits m_limits;
    QByteArray m_line, m_data;
    QString m_event, m_id;
    std::optional<quint64> m_retry;
    qsizetype m_received = 0, m_eventBytes = 0;
    bool m_first = true, m_skipLf = false, m_hasData = false, m_finished = false, m_failed = false;
};
enum class WireVersion { V03, V10 };
enum class ReplyShape { Stream, Task, Send };
struct RpcReply {
    QJsonObject result;
    std::optional<qint32> errorCode;
    QString errorMessage;
    QJsonValue errorData;
};
A2UIA2A_EXPORT RpcReply decodeReply(QByteArrayView, QStringView expectedId, bool streamed, Limits = {},
    WireVersion = WireVersion::V03, ReplyShape = ReplyShape::Stream);
// Bounded discovery error inspection; a missing error leaves card validation to decodeCard.
A2UIA2A_EXPORT std::optional<qint32> decodeCardError(QByteArrayView, Limits = {});
A2UIA2A_EXPORT QString extensionUri();
A2UIA2A_EXPORT bool isA2uiPart(const QJsonObject &, WireVersion = WireVersion::V03);
struct AgentCard {
    QUrl endpoint;
    WireVersion wireVersion = WireVersion::V03;
    QString tenant;
    QStringList requiredExtensions;
    bool a2ui = false, acceptsInlineCatalogs = false, requiresBearer = false, streaming = false;
    QStringList supportedCatalogIds;
};
A2UIA2A_EXPORT AgentCard decodeCard(QByteArrayView, Limits = {},
    const std::function<bool(const QUrl &)> &acceptEndpoint = {});
A2UIA2A_EXPORT bool activate(const AgentCard &, const QStringList &requested);
struct Offer {
    bool ui = false;
    bool conversationUi = false;
    bool advertised = false;
    QJsonObject capabilities;
};
A2UIA2A_EXPORT Offer makeOffer(const AgentCard &, QJsonObject rendererCapabilities,
    const QStringList &approvedInlineCatalogs, bool offerUi = true, bool allowUnadvertised = false, Limits = {});
A2UIA2A_EXPORT QJsonObject textPart(QString, WireVersion = WireVersion::V03);
// Both wires send one envelope object per data part.
A2UIA2A_EXPORT QJsonObject dataPart(QJsonObject, WireVersion = WireVersion::V03);
A2UIA2A_EXPORT QByteArray makeRequest(QString rpcId, QString messageId, QString contextId,
    QJsonArray parts, const Offer &, std::optional<QJsonObject> dataModel = {}, QString taskId = {}, Limits = {},
    WireVersion = WireVersion::V03, QString tenant = {}, bool streaming = true);

struct Item {
    enum Kind { Text, Envelope, InvalidItem, UnrequestedUi } kind = InvalidItem;
    QString text;
    QJsonObject envelope;
};
struct Event {
    enum Kind { Message, Task, Status, Artifact } kind = Message;
    QString contextId, taskId, state, wireState, timestamp;
    bool final = false, finishesTurn = false, append = false, lastChunk = false;
    QString artifactId;
    QList<Item> items;
};
// A ledger belongs to one peer, across its response decoders. No entries are evicted.
class A2UIA2A_EXPORT IdentityLedger {
public:
    explicit IdentityLedger(Limits = {});
    qsizetype rememberMessage(QString context, QString task, QString id, QJsonArray parts);
    qsizetype rememberArtifact(QString context, QString task, QString id, QJsonArray parts);
    bool rememberCall(QString id, QJsonObject call);
    void rememberResult(QString id, QJsonObject result);
    std::optional<QJsonObject> callResult(QStringView id) const;
    qsizetype retainedBytes() const { return m_bytes; }
    qsizetype entries() const { return m_messages.size() + m_calls.size(); }
private:
    qsizetype rememberParts(QString kind, QString context, QString task, QString id, QJsonArray parts);
    struct Call { QByteArray payload; std::optional<QByteArray> result; };
    Limits m_limits;
    QMap<QString, QByteArray> m_messages;
    QMap<QString, Call> m_calls;
    qsizetype m_bytes = 0;
};
// One decoder per RPC response, with the immutable offer for that request.
class A2UIA2A_EXPORT EventDecoder {
public:
    EventDecoder(QString contextId, bool offeredUi, IdentityLedger &, Limits = {}, WireVersion = WireVersion::V03);
    Event decode(QJsonObject, bool controlTask = false, bool snapshot = false);
    Event decodeSnapshot(QJsonObject, bool rawTask = false);
    bool completeAtEof() const { return m_complete; }
    QString taskId() const { return m_task; }
private:
    QList<Item> message(QJsonObject, QString task, bool artifact = false);
    void bind(QString context, QString task);
    Limits m_limits;
    WireVersion m_wire = WireVersion::V03;
    bool m_started = false, m_messageOnly = false;
    QString m_context, m_task;
    bool m_ui = false, m_complete = false, m_finalSeen = false, m_indeterminate = false;
    IdentityLedger &m_identities;
};
}
