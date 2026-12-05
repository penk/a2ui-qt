// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
// Private, pure wire codec. Not installed.
#include "mcptransport.h"
#include <core/validation/schema.h>
#include <QSet>

namespace a2ui::mcp::detail {
struct Message {
    enum Kind { Result, Failure, Request, Notification } kind = Notification;
    QJsonValue id;
    QString method;
    QJsonObject params;
    QJsonObject result;
    Error error;
};
A2UIMCP_EXPORT Error parse(QByteArrayView, const Limits &, Message &, bool allowNullErrorId = false);
A2UIMCP_EXPORT Error checkValue(const QJsonValue &, const Limits &, qsizetype maxBytes);
A2UIMCP_EXPORT QJsonObject params(Version, QJsonObject, const QJsonObject &clientInfo);
A2UIMCP_EXPORT QJsonObject request(QString id, QString method, QJsonObject params);
A2UIMCP_EXPORT bool modernError(int code);
A2UIMCP_EXPORT Error cacheable(const QJsonObject &, Version);
A2UIMCP_EXPORT Error resultType(const QJsonObject &, Version);
A2UIMCP_EXPORT Error discovery(const QJsonObject &, Version, ServerInfo &);
struct HeaderProperty { QStringList path; QByteArray token; QString type; };
struct CompiledTool {
    Tool tool;
    CompiledSchema input;
    CompiledSchema output;
    QList<HeaderProperty> headers;
};
A2UIMCP_EXPORT Error tool(const QJsonValue &, Version, const Limits &, CompiledTool &);
A2UIMCP_EXPORT Error arguments(const CompiledTool &, const QJsonObject &, const Limits &,
                              QMap<QByteArray, QByteArray> &);
A2UIMCP_EXPORT Error toolResult(const CompiledTool &, const QJsonObject &, Version, const Limits &);
A2UIMCP_EXPORT Error resources(const QJsonObject &, Version, const Limits &, QList<ResourceContent> &);
A2UIMCP_EXPORT QByteArray headerValue(const QString &);
}
