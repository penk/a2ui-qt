// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "testhelpers.h"
#include <QCryptographicHash>
#include <mcp/codec.h>
#include <mcp/sse.h>
using namespace a2ui::mcp;
using namespace a2ui::mcp::detail;
namespace
{
QByteArray captured(QString name)
{
    QFile file(QStringLiteral(A2UI_MCP_FIXTURES "/sdk/") + name);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Cannot read captured SDK fixture");
    return file.readAll();
}
QJsonObject sources()
{
    return QJsonDocument::fromJson(captured(QStringLiteral("sources.json"))).object();
}
}
class CapturedTest : public QObject
{
    Q_OBJECT
private slots:
    void provenance()
    {
        const auto source = sources();
        QCOMPARE(source.value(QStringLiteral("a2ui")).toObject().value(QStringLiteral("revision")).toString(),
            QStringLiteral("53a931343970b374ee4a213ef036282afd5f27b4"));
        QCOMPARE(source.value(QStringLiteral("rows")).toArray().size(), 22);
        const auto files = source.value(QStringLiteral("files")).toObject();
        QVERIFY(!files.isEmpty());
        bool unicode = false;
        for (auto it = files.begin(); it != files.end(); ++it)
        {
            const auto body = captured(it.key());
            QCOMPARE(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex(),
                it.value().toString().toLatin1());
            if (it.key().endsWith(QLatin1String(".sse")))
                unicode = unicode || body.contains(QStringLiteral("✓").toUtf8());
        }
        QVERIFY(unicode);
    }
    void dialogs_data()
    {
        QTest::addColumn<QString>("directory");
        QTest::addColumn<QString>("wire");
        QTest::addColumn<QString>("peer");
        for (const auto& value : sources().value(QStringLiteral("rows")).toArray())
        {
            const auto row = value.toObject();
            QTest::newRow(qPrintable(row.value(QStringLiteral("directory")).toString()))
                << row.value(QStringLiteral("directory")).toString()
                << row.value(QStringLiteral("wire")).toString()
                << row.value(QStringLiteral("peer")).toString();
        }
    }
    void dialogs()
    {
        QFETCH(QString, directory);
        QFETCH(QString, wire);
        QFETCH(QString, peer);
        const auto version = wire == QLatin1String("2026-07-28") ? Version::V20260728 : Version::V20251125;
        const auto rows = QJsonDocument::fromJson(captured(directory + QStringLiteral("/rpc.json"))).array();
        QMap<QString, Message> requests;
        QSet<QString> cancelled;
        QMap<QString, CompiledTool> tools;
        int discoveries = 0, reads = 0, calls = 0, errors = 0;
        for (const auto& value : rows)
        {
            const auto row = value.toObject();
            const auto direction = row.value(QStringLiteral("direction")).toString();
            if (direction == QLatin1String("http"))
                continue;
            const auto object = row.value(QStringLiteral("object")).toObject();
            Message message;
            const auto raw = direction == QLatin1String("received")
                ? row.value(QStringLiteral("wire")).toString().toUtf8()
                : QJsonDocument(object).toJson(QJsonDocument::Compact);
            QVERIFY2(!parse(raw, {}, message), raw.constData());
            QCOMPARE(QJsonDocument::fromJson(raw).object(), object);
            if (direction == QLatin1String("sent"))
            {
                if (message.method==QLatin1String("notifications/cancelled")) cancelled.insert(message.params.value(QStringLiteral("requestId")).toString());
                if (message.kind == Message::Request)
                {
                    QVERIFY(!requests.contains(message.id.toString()));
                    requests.insert(message.id.toString(), message);
                }
                continue;
            }
            if (message.kind == Message::Notification)
                continue;
            QVERIFY(requests.contains(message.id.toString()));
            const auto request = requests.value(message.id.toString());
            if (message.kind == Message::Failure)
            {
                QCOMPARE(message.error.code, Error::RemoteError);
                if (request.method==QLatin1String("tools/call")) {
                    QCOMPARE(request.params.value(QStringLiteral("name")).toString(),QStringLiteral("slow"));
                    QVERIFY(cancelled.contains(message.id.toString())); QCOMPARE(message.error.remoteCode,0);
                } else {
                    QVERIFY(peer==QLatin1String("calculator"));
                    QCOMPARE(request.method,QStringLiteral("resources/read")); ++reads;
                }
                continue;
            }
            QCOMPARE(message.kind, Message::Result);
            if (request.method == QLatin1String("initialize")
                || request.method == QLatin1String("server/discover"))
            {
                ServerInfo info;
                QVERIFY(!discovery(message.result, version, info));
                QCOMPARE(info.version, version);
                ++discoveries;
            }
            else if (request.method == QLatin1String("tools/list"))
            {
                QVERIFY(!resultType(message.result, version));
                for (const auto& descriptor : message.result.value(QStringLiteral("tools")).toArray())
                {
                    CompiledTool compiled;
                    QVERIFY(!tool(descriptor, version, {}, compiled));
                    QVERIFY2(compiled.tool.enabled, qPrintable(compiled.tool.disabledReason));
                    tools.insert(compiled.tool.name, compiled);
                }
            }
            else if (request.method == QLatin1String("resources/read"))
            {
                QList<ResourceContent> contents;
                QVERIFY(!resources(message.result, version, {}, contents));
                QVERIFY(!contents.isEmpty());
                ++reads;
            }
            else if (request.method == QLatin1String("tools/call"))
            {
                const auto name = request.params.value(QStringLiteral("name")).toString();
                QVERIFY(tools.contains(name));
                const auto error = toolResult(tools.value(name), message.result, version, {});
                if (message.result.value(QStringLiteral("isError")).toBool())
                {
                    QCOMPARE(error.code, Error::ToolError);
                    ++errors;
                }
                else
                {
                    QVERIFY2(!error, qPrintable(error.message));
                    ++calls;
                }
            }
        }
        QCOMPARE(discoveries, 1);
        QVERIFY(reads >= 1);
        QVERIFY(calls >= 1);
        if (peer != QLatin1String("recipe") && peer != QLatin1String("calculator"))
        {
            QVERIFY(calls >= 3);
            QCOMPARE(errors, 1);
        }
    }
    void sseByteSplits_data()
    {
        QTest::addColumn<QString>("path");
        for (const auto& value : sources().value(QStringLiteral("rows")).toArray())
        {
            const auto row = value.toObject();
            for (const auto& file : row.value(QStringLiteral("sse")).toArray())
            {
                const auto path
                    = row.value(QStringLiteral("directory")).toString() + QLatin1Char('/') + file.toString();
                QTest::newRow(qPrintable(path)) << path;
            }
        }
    }
    void sseByteSplits()
    {
        QFETCH(QString, path);
        const auto raw = captured(path);
        SseDecoder baseline(4 * 1024 * 1024);
        QList<SseEvent> expected;
        QVERIFY(!baseline.append(raw, expected));
        QVERIFY(!baseline.finish());
        QVERIFY(!expected.isEmpty());
        for (qsizetype split = 0; split <= raw.size(); ++split)
        {
            SseDecoder decoder(4 * 1024 * 1024);
            QList<SseEvent> actual;
            QVERIFY(!decoder.append(QByteArrayView(raw).first(split), actual));
            QVERIFY(!decoder.append(QByteArrayView(raw).sliced(split), actual));
            QVERIFY(!decoder.finish());
            QCOMPARE(actual.size(), expected.size());
            for (qsizetype i = 0; i < actual.size(); ++i)
            {
                QCOMPARE(actual[i].type, expected[i].type);
                QCOMPARE(actual[i].data, expected[i].data);
            }
        }
    }
    // These are authored mutations of a captured result, never SDK output.
    void adversarialMutations_data()
    {
        QTest::addColumn<int>("mutation");
        QTest::newRow("authored-null-id") << 0;
        QTest::newRow("authored-fractional-id") << 1;
        QTest::newRow("authored-result-error-conflict") << 2;
        QTest::newRow("authored-batch") << 3;
    }
    void adversarialMutations()
    {
        QFETCH(int, mutation);
        const auto rows
            = QJsonDocument::fromJson(captured(QStringLiteral("py-v2-2026-07-28-stdio/rpc.json"))).array();
        QJsonObject result;
        for (const auto& value : rows)
        {
            const auto object = value.toObject().value(QStringLiteral("object")).toObject();
            if (object.contains(QStringLiteral("result")))
            {
                result = object;
                break;
            }
        }
        QVERIFY(!result.isEmpty());
        if (mutation == 0)
            result.insert(QStringLiteral("id"), QJsonValue::Null);
        if (mutation == 1)
            result.insert(QStringLiteral("id"), 1.5);
        if (mutation == 2)
            result.insert(QStringLiteral("error"),
                QJsonObject { { QStringLiteral("code"), -32603 },
                    { QStringLiteral("message"), QStringLiteral("authored conflict") } });
        const auto raw
            = mutation == 3 ? QJsonDocument(QJsonArray { result }).toJson() : QJsonDocument(result).toJson();
        Message message;
        QCOMPARE(parse(raw, {}, message).code, Error::InvalidMessage);
    }
};
QTEST_GUILESS_MAIN(CapturedTest)
#include "tst_captured.moc"
