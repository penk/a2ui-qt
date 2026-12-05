// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "viewermcp.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>
using namespace a2ui;
using namespace a2ui::mcp;
namespace {
[[noreturn]] void reject(const char *reason) { throw A2uiStateError(QString::fromLatin1(reason)); }
void keys(const QJsonObject &object, const QStringList &allowed)
{
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!allowed.contains(it.key()))
            reject("MCP configuration contains an unknown field");
}
void text(const QString &value, int maximum = 4096)
{
    if (value.size() > maximum)
        reject("MCP configuration string exceeds its limit");
    for (qsizetype i = 0; i < value.size(); ++i) {
        const auto c = value[i];
        if (c.unicode() == 0 || c.category() == QChar::Other_Control)
            reject("MCP configuration string contains a control character");
        if (c.isHighSurrogate()) {
            if (++i == value.size() || !value[i].isLowSurrogate())
                reject("MCP configuration has invalid Unicode");
        } else if (c.isLowSurrogate())
            reject("MCP configuration has invalid Unicode");
    }
}
QJsonDocument read(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024)
        reject("Cannot read MCP JSON file within 256 KiB");
    const auto bytes = file.read(256 * 1024 + 1);
    if (bytes.size() > 256 * 1024)
        reject("MCP JSON file exceeds 256 KiB");
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    decoder(bytes);
    if (decoder.hasError())
        reject("MCP JSON file is not UTF-8");
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError)
        reject("Invalid MCP JSON file");
    // Qt parses the grammar. Reject duplicate keys before using the collapsed
    // object.
    QList<QSet<QString>> objects;
    int depth = 0;
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        if (bytes[i] == '{' || bytes[i] == '[') {
            if (++depth > 32)
                reject("MCP JSON nesting exceeds its limit");
            if (bytes[i] == '{')
                objects.append(QSet<QString> {});
        } else if (bytes[i] == '}' || bytes[i] == ']') {
            --depth;
            if (bytes[i] == '}')
                objects.removeLast();
        } else if (bytes[i] == '"') {
            const auto begin = i++;
            while (i < bytes.size() && bytes[i] != '"') {
                if (bytes[i] == '\\')
                    ++i;
                ++i;
            }
            auto next = i + 1;
            while (next < bytes.size()
                && (bytes[next] == ' ' || bytes[next] == '\t' || bytes[next] == '\n' || bytes[next] == '\r'))
                ++next;
            if (next < bytes.size() && bytes[next] == ':') {
                const auto key = QJsonDocument::fromJson('[' + bytes.sliced(begin, i - begin + 1) + ']')
                                     .array()[0]
                                     .toString();
                if (objects.isEmpty() || objects.last().contains(key))
                    reject("MCP JSON file contains a duplicate key");
                objects.last().insert(key);
            }
        }
    }
    return document;
}
QStringList strings(QJsonValue value, int maximum = 256, bool unique = true)
{
    if (value.isUndefined())
        return {};
    if (!value.isArray() || value.toArray().size() > maximum)
        reject("MCP configuration requires a bounded string array");
    QStringList result;
    for (const auto &entry : value.toArray()) {
        if (!entry.isString())
            reject("MCP configuration array requires strings");
        const auto string = entry.toString();
        text(string);
        if (unique && result.contains(string))
            reject("MCP configuration contains a duplicate entry");
        result.append(string);
    }
    return result;
}
bool flag(const QJsonObject &object, const char *name)
{
    const auto value = object.value(QLatin1String(name));
    if (value.isUndefined())
        return false;
    if (!value.isBool())
        reject("MCP grant flags must be booleans");
    return value.toBool();
}
bool nativeUri(const QString &value)
{
    if (!value.startsWith(QLatin1String("a2ui://")) || value.toUtf8().size() > 4096)
        return false;
    for (QChar c : value)
        if (c.unicode() <= 0x20 || c.unicode() == 0x7f)
            return false;
    const QUrl uri(value, QUrl::StrictMode);
    if (!uri.isValid() || uri.isRelative() || uri.host().isEmpty() || uri.hasQuery() || uri.hasFragment()
        || !uri.userInfo().isEmpty() || uri.authority().contains(QLatin1Char('@')))
        return false;
    for (const auto &part : uri.path(QUrl::FullyDecoded).split(QLatin1Char('/')))
        if (part == QLatin1String(".") || part == QLatin1String(".."))
            return false;
    return true;
}
QList<ViewerMcpGrant> grants(const QString &path)
{
    const auto document = read(path);
    if (!document.isArray() || document.array().size() > 64)
        reject("MCP grants must be an array of at most 64 entries");
    QList<ViewerMcpGrant> result;
    QSet<QString> names;
    for (const auto &entry : document.array()) {
        if (!entry.isObject())
            reject("MCP grant must be an object");
        const auto object = entry.toObject();
        keys(object,
            { QStringLiteral("name"), QStringLiteral("mode"), QStringLiteral("allowTargetWrite"),
                QStringLiteral("allowHydration"), QStringLiteral("resourceUris"),
                QStringLiteral("resourcePrefixes") });
        if (!object.value(QStringLiteral("name")).isString())
            reject("MCP grant needs a tool name");
        ViewerMcpGrant grant;
        grant.name = object.value(QStringLiteral("name")).toString();
        text(grant.name, 256);
        if (grant.name.isEmpty() || grant.name.trimmed() != grant.name || names.contains(grant.name))
            reject("MCP grant tool name is empty or duplicated");
        names.insert(grant.name);
        const auto mode = object.value(QStringLiteral("mode")).toString();
        if (mode == QLatin1String("activatedAction"))
            grant.mode = ToolGrant::ActivatedAction;
        else if (mode == QLatin1String("readOnlyBackground"))
            grant.mode = ToolGrant::ReadOnlyBackground;
        else
            reject("MCP grant mode must be activatedAction or readOnlyBackground");
        grant.allowTargetWrite = flag(object, "allowTargetWrite");
        grant.allowHydration = flag(object, "allowHydration");
        grant.resourceUris = strings(object.value(QStringLiteral("resourceUris")), 64);
        grant.resourcePrefixes = strings(object.value(QStringLiteral("resourcePrefixes")), 64);
        for (const auto &uri : grant.resourceUris)
            if (!nativeUri(uri))
                reject("MCP grant resource URI must use a2ui:// without credentials or "
                       "fragment");
        for (const auto &uri : grant.resourcePrefixes)
            if (!nativeUri(uri) || !uri.endsWith(QLatin1Char('/')))
                reject("MCP grant resource prefix must be an a2ui:// namespace ending "
                       "in /");
        if (!grant.allowHydration && (!grant.resourceUris.isEmpty() || !grant.resourcePrefixes.isEmpty()))
            reject("MCP resource grants require allowHydration");
        result.append(grant);
    }
    return result;
}
StdioOptions stdio(const QString &path)
{
    const auto document = read(path);
    if (!document.isObject())
        reject("MCP stdio config must be an object");
    const auto object = document.object();
    keys(object,
        { QStringLiteral("program"), QStringLiteral("arguments"), QStringLiteral("workingDirectory"),
            QStringLiteral("inheritEnvironment"), QStringLiteral("environment") });
    if (!object.value(QStringLiteral("program")).isString()
        || object.value(QStringLiteral("program")).toString().isEmpty())
        reject("MCP stdio config needs program");
    const QDir base(QFileInfo(path).canonicalPath());
    StdioOptions options;
    const auto program = object.value(QStringLiteral("program")).toString();
    text(program);
    options.program = QFileInfo(base.filePath(program)).absoluteFilePath();
    if (!QFileInfo(options.program).isFile() || !QFileInfo(options.program).isExecutable())
        reject("MCP stdio program must be an existing executable");
    options.arguments = strings(object.value(QStringLiteral("arguments")), 256, false);
    auto cwd = object.value(QStringLiteral("workingDirectory"));
    if (!cwd.isUndefined() && !cwd.isString())
        reject("MCP stdio workingDirectory must be a string");
    text(cwd.toString());
    options.workingDirectory
        = QFileInfo(base.filePath(cwd.toString(QStringLiteral(".")))).canonicalFilePath();
    if (!QFileInfo(options.workingDirectory).isDir())
        reject("MCP stdio workingDirectory must be an existing directory");
    options.inheritEnvironment = strings(object.value(QStringLiteral("inheritEnvironment")), 128);
    const QRegularExpression environmentName(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    for (const auto &name : options.inheritEnvironment)
        if (!environmentName.match(name).hasMatch())
            reject("Invalid MCP inherited environment name");
    const auto env = object.value(QStringLiteral("environment"));
    if (!env.isUndefined() && !env.isObject())
        reject("MCP stdio environment must be an object");
    if (env.toObject().size() > 128)
        reject("MCP stdio environment exceeds its limit");
    const auto values = env.toObject();
    for (auto it = values.begin(); it != values.end(); ++it) {
        if (!environmentName.match(it.key()).hasMatch() || !it.value().isString())
            reject("Invalid MCP environment entry");
        text(it.value().toString(), 16384);
        options.environment.insert(it.key(), it.value().toString());
    }
    return options;
}
} // namespace
void addViewerMcpOptions(QCommandLineParser &parser)
{
    parser.addOptions({ { { QStringLiteral("mcp") }, QStringLiteral("MCP Streamable HTTP endpoint"),
                            QStringLiteral("URL") },
        { { QStringLiteral("mcp-loopback") }, QStringLiteral("Allow credential-free loopback HTTP for MCP") },
        { { QStringLiteral("mcp-legacy-sse") }, QStringLiteral("Use opt-in MCP legacy HTTP+SSE") },
        { { QStringLiteral("mcp-published-catalog") },
            QStringLiteral("Opt in to the published MCP catalog with a fixed web-app notice") },
        { { QStringLiteral("mcp-version") }, QStringLiteral("MCP version: auto, 2025-11-25 or 2026-07-28"),
            QStringLiteral("VERSION"), QStringLiteral("auto") },
        { { QStringLiteral("mcp-stdio-config") }, QStringLiteral("Trusted MCP process configuration"),
            QStringLiteral("FILE") },
        { { QStringLiteral("mcp-tools") }, QStringLiteral("Trusted MCP grants file"),
            QStringLiteral("FILE") },
        { { QStringLiteral("mcp-call") },
            QStringLiteral("Host bootstrap tool with an explicit read-only grant"), QStringLiteral("NAME") },
        { { QStringLiteral("mcp-call-args") }, QStringLiteral("Trusted bootstrap arguments object"),
            QStringLiteral("FILE") } });
}
ViewerMcpOptions parseViewerMcpOptions(const QCommandLineParser &parser, QByteArray token)
{
    ViewerMcpOptions result;
    const bool http = parser.isSet(QStringLiteral("mcp")),
               process = parser.isSet(QStringLiteral("mcp-stdio-config"));
    result.enabled = http || process;
    result.publishedCatalog = parser.isSet(QStringLiteral("mcp-published-catalog"));
    if (result.publishedCatalog && !result.enabled && !parser.isSet(QStringLiteral("a2a")))
        reject("--mcp-published-catalog requires an MCP or A2A connection");
    for (const auto *name : { "mcp", "mcp-stdio-config", "mcp-tools", "mcp-call", "mcp-call-args", "mcp-version" })
        if (parser.values(QLatin1String(name)).size() > 1)
            reject("MCP options may only be specified once");
    const bool ancillary = parser.isSet(QStringLiteral("mcp-loopback"))
        || parser.isSet(QStringLiteral("mcp-legacy-sse")) || parser.isSet(QStringLiteral("mcp-tools"))
        || parser.isSet(QStringLiteral("mcp-call")) || parser.isSet(QStringLiteral("mcp-call-args"))
        || parser.isSet(QStringLiteral("mcp-version"));
    if (!result.enabled) {
        if (ancillary)
            reject("MCP options require --mcp or --mcp-stdio-config");
        return result;
    }
    if (http && process)
        reject("Choose --mcp or --mcp-stdio-config");
    const auto version = parser.value(QStringLiteral("mcp-version"));
    if (version == QLatin1String("2025-11-25")) result.version = Version::V20251125;
    else if (version == QLatin1String("2026-07-28")) result.version = Version::V20260728;
    else if (version != QLatin1String("auto")) reject("Unsupported --mcp-version");
    if (parser.isSet(QStringLiteral("mcp-legacy-sse")) && result.version == Version::V20260728)
        reject("Legacy HTTP+SSE requires MCP 2025-11-25");
    for (const auto *name : { "stdio", "ws", "replay", "step", "screenshot", "list", "dump-catalog" })
        if (parser.isSet(QLatin1String(name)))
            reject("MCP cannot be combined with "
                   "stdio/ws/replay/step/screenshot/list/dump-catalog; A2A "
                   "sidecar is supported");
    if (process
        && (parser.isSet(QStringLiteral("mcp-loopback")) || parser.isSet(QStringLiteral("mcp-legacy-sse"))))
        reject("MCP HTTP flags require --mcp");
    if (parser.isSet(QStringLiteral("mcp-tools")))
        result.grants = grants(parser.value(QStringLiteral("mcp-tools")));
    if (process)
        result.stdio = stdio(parser.value(QStringLiteral("mcp-stdio-config")));
    else {
        result.http.endpoint = QUrl(parser.value(QStringLiteral("mcp")), QUrl::StrictMode);
        const auto &url = result.http.endpoint;
        result.http.allowLoopbackHttp = parser.isSet(QStringLiteral("mcp-loopback"));
        result.http.mode = parser.isSet(QStringLiteral("mcp-legacy-sse")) ? HttpOptions::LegacySse
                                                                          : HttpOptions::Streamable;
        if (!url.isValid() || url.host().isEmpty() || url.hasQuery() || url.hasFragment()
            || url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@')))
            reject("MCP endpoint must be an absolute URL without credentials, query "
                   "or fragment");
        if (url.scheme() != QLatin1String("https")
            && !(url.scheme() == QLatin1String("http") && result.http.allowLoopbackHttp
                && url.host() == QLatin1String("127.0.0.1")))
            reject("MCP requires HTTPS, or --mcp-loopback with http://127.0.0.1");
        if (!token.isEmpty()) {
            if (url.scheme() != QLatin1String("https"))
                reject("MCP bearer credentials require HTTPS");
            result.http.bearerToken = [token](const QUrl &) { return token; };
        }
    }
    if (parser.isSet(QStringLiteral("mcp-call-args")) && !parser.isSet(QStringLiteral("mcp-call")))
        reject("--mcp-call-args requires --mcp-call");
    if (parser.isSet(QStringLiteral("mcp-call"))) {
        result.call = parser.value(QStringLiteral("mcp-call"));
        text(result.call, 256);
        bool allowed = false;
        for (const auto &grant : result.grants)
            if (grant.name == result.call && grant.mode == ToolGrant::ReadOnlyBackground)
                allowed = true;
        if (!allowed)
            reject("--mcp-call requires an explicit readOnlyBackground grant for "
                   "that tool");
        if (parser.isSet(QStringLiteral("mcp-call-args"))) {
            const auto document = read(parser.value(QStringLiteral("mcp-call-args")));
            if (!document.isObject())
                reject("MCP bootstrap arguments must be a JSON object");
            result.arguments = document.object();
        }
    }
    return result;
}
