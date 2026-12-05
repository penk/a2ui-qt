// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <mcp/mcpclient.h>
#include <QFile>
#include <QJsonDocument>
#include <QtTest>

inline QJsonObject fixture(const char *name)
{
    QFile file(QString::fromUtf8(A2UI_MCP_FIXTURES) + QLatin1Char('/') + QString::fromUtf8(name) + QStringLiteral(".json"));
    if (!file.open(QIODevice::ReadOnly)) qFatal("Missing MCP fixture");
    QJsonParseError error;
    auto document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) qFatal("Invalid MCP fixture");
    return document.object();
}
inline QJsonObject resultEnvelope(QJsonValue id, QJsonObject result)
{
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}};
}
inline QJsonObject errorEnvelope(QJsonValue id, int code)
{
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id},
        {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), QStringLiteral("fixture error")}}}};
}
inline QByteArray json(QJsonObject object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }

inline QJsonObject progressEnvelope(QJsonValue token, double value)
{
    return {{QStringLiteral("jsonrpc"),QStringLiteral("2.0")},
        {QStringLiteral("method"),QStringLiteral("notifications/progress")},
        {QStringLiteral("params"),QJsonObject{{QStringLiteral("progressToken"),token},{QStringLiteral("progress"),value}}}};
}
inline QJsonValue progressToken(const QJsonObject &request)
{
    return request.value(QStringLiteral("params")).toObject().value(QStringLiteral("_meta")).toObject().value(QStringLiteral("progressToken"));
}
