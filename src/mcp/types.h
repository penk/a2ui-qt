// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uimcp_export.h>
#include <QJsonObject>
#include <QJsonArray>
#include <QStringList>
#include <functional>
#include <memory>

namespace a2ui::mcp {
enum class Version { Auto, V20260728, V20251125 };
A2UIMCP_EXPORT QString versionString(Version);

struct Limits {
    qsizetype frameBytes = 4 * 1024 * 1024;
    qsizetype exchangeBytes = 16 * 1024 * 1024;
    qsizetype outgoingBytes = 1024 * 1024;
    qsizetype argumentsBytes = 64 * 1024;
    qsizetype listBytes = 1024 * 1024;
    qsizetype toolResultBytes = 1024 * 1024;
    qsizetype resourceBytes = 4 * 1024 * 1024;
    qsizetype jsonDepth = 50;
    qsizetype jsonNodes = 200000;
    qsizetype idBytes = 256;
    qsizetype identifierBytes = 4096;
    qsizetype tools = 1000;
    qsizetype pages = 32;
    qsizetype inFlight = 16;
    qsizetype queued = 64;
    qsizetype queuedBytes = 8 * 1024 * 1024;
    qsizetype tombstones = 4096;
    qsizetype tombstoneBytes = 1024 * 1024;
    qsizetype stderrBytes = 64 * 1024;
    int openTimeoutMs = 10000;
    int probeTimeoutMs = 2000;
    int idleTimeoutMs = 30000; // Partial-frame stalls or gaps after matching progress.
    int callTimeoutMs = 120000; // Absolute deadline, including quiet waits and queueing.
};

struct Error {
    enum Code { None, InvalidOptions, NotReady, LimitExceeded, InvalidMessage,
                UnsupportedVersion, UnsupportedInteraction, UnsupportedSchema,
                InvalidArguments, InvalidResult, RemoteError, ToolError,
                Cancelled, Timeout, Interrupted, ProcessError, NetworkError,
                HttpError, AuthenticationError, HeaderMismatch, LegacyDiscovery };
    Code code = None;
    QString message;
    int remoteCode = 0;
    int httpStatus = 0;
    explicit operator bool() const { return code != None; }
};
struct Reply {
    QJsonObject result;
    Error error;
    bool ok() const { return !error; }
};
using Completion = std::function<void(Reply)>;

// Snapshots own their JSON. Discovery is metadata, never authorization.
struct Tool {
    QString name;
    QString description;
    QJsonObject inputSchema;
    QJsonValue outputSchema = QJsonValue(QJsonValue::Undefined);
    QJsonObject annotations;
    QJsonObject raw;
    bool enabled = false;
    QString disabledReason;
};
struct ResourceContent {
    QString uri;
    QString mimeType;
    QString text;
    QString blob;
    QJsonObject raw;
    bool isText = false;
};
struct ServerInfo {
    Version version = Version::Auto;
    QJsonObject capabilities;
    QJsonObject implementation;
    QString instructions;
};

// Move-only owner-thread cancellation. Keep the handle until completion.
// Dropping it cancels local waiting; a remote effect may already have occurred.
class A2UIMCP_EXPORT RequestHandle {
public:
    RequestHandle() = default;
    explicit RequestHandle(std::function<void()> cancel);
    ~RequestHandle();
    RequestHandle(RequestHandle &&) noexcept;
    RequestHandle &operator=(RequestHandle &&) noexcept;
    RequestHandle(const RequestHandle &) = delete;
    RequestHandle &operator=(const RequestHandle &) = delete;
    void cancel();
private:
    std::function<void()> m_cancel;
};
}
Q_DECLARE_METATYPE(a2ui::mcp::Error)
