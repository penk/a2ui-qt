// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>
#include <iostream>
#include <string>
namespace {
QJsonObject object(const char *text) { return QJsonDocument::fromJson(text).object(); }
QJsonObject textResult(const QString &text)
{
    const QJsonObject block { { QStringLiteral("type"), QStringLiteral("text") },
        { QStringLiteral("text"), text } };
    return { { QStringLiteral("content"), QJsonArray { block } } };
}
}
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QFile output, log, form;
    if (!output.open(stdout, QIODevice::WriteOnly))
        return 2;
    log.setFileName(app.arguments().value(1));
    form.setFileName(QStringLiteral(A2UI_MCP_SAMPLE_FORM));
    if (!log.open(QIODevice::WriteOnly) || !form.open(QIODevice::ReadOnly))
        return 2;
    const auto layout = QString::fromUtf8(form.readAll());
    const auto write = [](QFile &file, const QJsonObject &value) {
        const auto data = QJsonDocument(value).toJson(QJsonDocument::Compact) + '\n';
        return file.write(data) == data.size() && file.flush();
    };
    const auto answer = [&](QJsonValue id, QJsonObject result) {
        result.insert(QStringLiteral("resultType"), QStringLiteral("complete"));
        const QJsonObject reply { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
            { QStringLiteral("id"), id }, { QStringLiteral("result"), result } };
        return write(output, reply);
    };
    const auto greeting = [&](QJsonValue id, QString name) {
        const auto message = QStringLiteral("Hello, ") + name + QLatin1Char('!');
        auto result = textResult(message);
        result.insert(
            QStringLiteral("structuredContent"), QJsonObject { { QStringLiteral("message"), message } });
        return answer(id, result);
    };
    QJsonValue pending(QJsonValue::Undefined);
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto request = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        if (!write(log, request))
            return 2;
        const auto id = request.value(QStringLiteral("id"));
        const auto method = request.value(QStringLiteral("method")).toString();
        const auto params = request.value(QStringLiteral("params")).toObject();
        if (method == QLatin1String("notifications/cancelled")) {
            if (!pending.isUndefined() && !greeting(pending, QStringLiteral("late")))
                return 2;
            pending = QJsonValue(QJsonValue::Undefined);
            continue;
        }
        if (id.isUndefined())
            continue;
        QJsonObject result;
        if (method == QLatin1String("server/discover")) {
            result = object(
                R"({"supportedVersions":["2026-07-28"],"capabilities":{"tools":{},"resources":{}},"_meta":{"io.modelcontextprotocol/serverInfo":{"name":"viewer-fixture","version":"1"}},"ttlMs":0,"cacheScope":"private"})");
        } else if (method == QLatin1String("tools/list")) {
            QJsonArray tools;
            for (const auto &name : { QStringLiteral("show_form"), QStringLiteral("greet"),
                     QStringLiteral("forbidden"), QStringLiteral("html") }) {
                auto tool
                    = object(R"({"inputSchema":{"type":"object"},"annotations":{"destructiveHint":false}})");
                tool.insert(QStringLiteral("name"), name);
                auto annotations = tool.value(QStringLiteral("annotations")).toObject();
                annotations.insert(QStringLiteral("readOnlyHint"), name != QLatin1String("greet"));
                tool.insert(QStringLiteral("annotations"), annotations);
                if (name == QLatin1String("show_form"))
                    tool.insert(
                        QStringLiteral("_meta"), object(R"({"ui":{"resourceUri":"a2ui://greeting/form"}})"));
                tools.append(tool);
            }
            result = { { QStringLiteral("tools"), tools }, { QStringLiteral("ttlMs"), 0 },
                { QStringLiteral("cacheScope"), QStringLiteral("private") } };
        } else if (method == QLatin1String("resources/read")) {
            auto resource = object(R"({"uri":"a2ui://greeting/form","mimeType":"application/a2ui+json"})");
            resource.insert(QStringLiteral("text"), layout);
            result = { { QStringLiteral("contents"), QJsonArray { resource } },
                { QStringLiteral("ttlMs"), 60000 },
                { QStringLiteral("cacheScope"), QStringLiteral("private") } };
        } else if (method == QLatin1String("tools/call")) {
            const auto name = params.value(QStringLiteral("name")).toString();
            if (name == QLatin1String("greet")) {
                const auto who = params.value(QStringLiteral("arguments"))
                                     .toObject()
                                     .value(QStringLiteral("name"))
                                     .toString();
                if (who == QLatin1String("failure")) {
                    auto failure = textResult(QStringLiteral("private-server-error-value"));
                    failure.insert(QStringLiteral("isError"), true);
                    if (!answer(id, failure)) return 2;
                    continue;
                }
                if (who == QLatin1String("slow"))
                    pending = id;
                else if (!greeting(id, who))
                    return 2;
                continue;
            } else if (name == QLatin1String("html")) {
                result = object(
                    R"({"content":[{"type":"resource","resource":{"uri":"ui://app","mimeType":"text/html","text":"<script>private source</script>"}}]})");
            } else
                result = textResult(QStringLiteral("Edit the name, then press Greet."));
        }
        if (!answer(id, result))
            return 2;
    }
    return 0;
}
