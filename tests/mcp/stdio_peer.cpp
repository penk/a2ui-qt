// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Deterministic framing/process peer; uses no network or renderer.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QTimer>
#include <cstdio>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <csignal>
#include <iostream>
#include <string>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto mode = app.arguments().value(1);
    QFile output, error;
    if (!output.open(stdout, QIODevice::WriteOnly) || !error.open(stderr, QIODevice::WriteOnly)) return 2;
    if (mode == QLatin1String("closed-input") || mode == QLatin1String("closed-input-partial")) {
        const auto release = app.arguments().value(2);
        QFileSystemWatcher watcher;
        if (release.isEmpty() || !watcher.addPath(QFileInfo(release).absolutePath()) || std::fclose(stdin) != 0) return 2;
        QObject::connect(&watcher,&QFileSystemWatcher::directoryChanged,&app,[&] { if (QFile::exists(release)) app.quit(); });
        if (mode.endsWith(QLatin1String("-partial"))) { output.write("{\"jsonrpc\":"); output.flush(); }
        error.write("stdin-closed\n"); error.flush();
        QTimer::singleShot(10000,&app,&QCoreApplication::quit);
        if (!QFile::exists(release)) app.exec();
        return 0;
    }
    if (mode == QLatin1String("exit")) return 0;
    if (mode == QLatin1String("bad")) { output.write("not JSON\n"); output.flush(); return 0; }
    if (mode == QLatin1String("partial")) { output.write("{\"jsonrpc\":"); output.flush(); return 0; }
    if (mode == QLatin1String("oversize")) { output.write(QByteArray(8192, 'x')); output.flush(); return 0; }
    if (mode == QLatin1String("stubborn")) {
        std::signal(SIGTERM, SIG_IGN);
        error.write("ready\n"); error.flush();
        for (;;) QThread::msleep(100);
    }
    if (mode == QLatin1String("stderr")) { error.write(QByteArray(128 * 1024, 's')); error.flush(); }
    auto send = [&](QJsonObject object) {
        auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
        if (mode == QLatin1String("fragment")) {
            bytes += "\r\n";
            // Single bytes split both CRLF and multibyte Unicode sequences.
            for (char c : bytes) { output.write(&c, 1); output.flush(); }
        } else { output.write(bytes + '\n'); output.flush(); }
    };
    QJsonValue pending(QJsonValue::Undefined);
    std::string inputLine;
    int calls = 0;
    while (std::getline(std::cin, inputLine)) {
        const auto line = QByteArray::fromStdString(inputLine);
        auto object = QJsonDocument::fromJson(line).object();
        const auto id = object.value(QStringLiteral("id"));
        const auto method = object.value(QStringLiteral("method")).toString();
        const auto params = object.value(QStringLiteral("params")).toObject();
        QJsonObject result;
        if (method == QLatin1String("notifications/cancelled")) {
            send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("notifications/observed")},
                  {QStringLiteral("params"), QJsonObject{{QStringLiteral("requestId"), params.value(QStringLiteral("requestId"))}}}});
            if (!pending.isUndefined()) {
                send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), pending},
                    {QStringLiteral("result"), QJsonObject{{QStringLiteral("content"), QJsonArray{}}, {QStringLiteral("resultType"), QStringLiteral("complete")}}}});
                pending = QJsonValue(QJsonValue::Undefined);
            }
            continue;
        }
        if (id.isUndefined()) continue;
        if (method == QLatin1String("server/discover")) {
            if (mode == QLatin1String("legacy")) {
                send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id},
                      {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), -32601}, {QStringLiteral("message"), QStringLiteral("unknown")}}}});
                continue;
            }
            result = {{QStringLiteral("supportedVersions"), QJsonArray{QStringLiteral("2026-07-28")}},
                {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}, {QStringLiteral("resources"), QJsonObject{}}}},
                {QStringLiteral("ttlMs"), 0}, {QStringLiteral("cacheScope"), QStringLiteral("private")}};
        } else if (method == QLatin1String("initialize")) {
            result = {{QStringLiteral("protocolVersion"), QStringLiteral("2025-11-25")},
                {QStringLiteral("serverInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("stdio-fixture")}, {QStringLiteral("version"), QStringLiteral("1")}}},
                {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}, {QStringLiteral("resources"), QJsonObject{}}}}};
        } else if (method == QLatin1String("tools/list")) {
            result = {{QStringLiteral("tools"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("echo")},
                {QStringLiteral("inputSchema"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}}}},
                {QStringLiteral("ttlMs"), 0}, {QStringLiteral("cacheScope"), QStringLiteral("private")}};
        } else if (method == QLatin1String("tools/call")) {
            ++calls;
            const auto arguments = params.value(QStringLiteral("arguments")).toObject();
            const auto timing = arguments.value(QStringLiteral("timing")).toString();
            if (!timing.isEmpty()) {
                const auto token = params.value(QStringLiteral("_meta")).toObject().value(QStringLiteral("progressToken"));
                const auto progress = [&](QJsonValue selected, int value) {
                    send({{QStringLiteral("jsonrpc"),QStringLiteral("2.0")},{QStringLiteral("method"),QStringLiteral("notifications/progress")},
                        {QStringLiteral("params"),QJsonObject{{QStringLiteral("progressToken"),selected},{QStringLiteral("progress"),value}}}});
                };
                if (timing == QLatin1String("never")) continue;
                if (timing == QLatin1String("partial")) { output.write("{\"jsonrpc\":"); output.flush(); continue; }
                if (timing == QLatin1String("quiet")) QThread::msleep(1000);
                else {
                    progress(token,0);
                    const int steps = timing == QLatin1String("absolute-progress") ? 40 : 10;
                    for (int step=1;step<=steps;++step) {
                        QThread::msleep(120);
                        progress(timing == QLatin1String("foreign-progress") ? QJsonValue(QStringLiteral("other-request")) : token,step);
                    }
                }
            }
            if (arguments.value(QStringLiteral("slow")).toBool()) { pending = id; continue; }
            result = {{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), QStringLiteral("✓ 日本語")}}}},
                {QStringLiteral("structuredContent"), QJsonObject{{QStringLiteral("arguments"), arguments},{QStringLiteral("calls"),calls},
                    {QStringLiteral("cwd"), QDir::currentPath()},
                    {QStringLiteral("secret"), qEnvironmentVariable("MCP_TEST_SECRET")},
                    {QStringLiteral("allowed"), qEnvironmentVariable("MCP_TEST_ALLOWED")},
                    {QStringLiteral("explicit"), qEnvironmentVariable("MCP_TEST_EXPLICIT")},
                    {QStringLiteral("argv"), QJsonArray::fromStringList(app.arguments().mid(2))}}}};
        } else if (method == QLatin1String("resources/read")) {
            result = {{QStringLiteral("contents"), QJsonArray{QJsonObject{{QStringLiteral("uri"), params.value(QStringLiteral("uri"))},
                {QStringLiteral("mimeType"), QStringLiteral("text/plain")}, {QStringLiteral("text"), QStringLiteral("fixture")}}}},
                {QStringLiteral("ttlMs"), 0}, {QStringLiteral("cacheScope"), QStringLiteral("private")}};
        }
        if (mode != QLatin1String("legacy")) result.insert(QStringLiteral("resultType"), QStringLiteral("complete"));
        send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
    }
    return 0;
}
