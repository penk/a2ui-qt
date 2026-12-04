// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "testhelpers.h"
#include <mcp/sse.h>
#include <mcp/codec.h>
using namespace a2ui::mcp;
using namespace a2ui::mcp::detail;
class SseTest : public QObject {
    Q_OBJECT
private slots:
    void fixtureFraming_data()
    {
        QTest::addColumn<QByteArray>("separator");
        QTest::newRow("LF") << QByteArray("\n"); QTest::newRow("CRLF") << QByteArray("\r\n"); QTest::newRow("CR") << QByteArray("\r");
    }
    void fixtureFraming()
    {
        QFETCH(QByteArray,separator); QFile file(QString::fromUtf8(A2UI_MCP_FIXTURES)+QStringLiteral("/reply.sse")); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = QByteArray("\xef\xbb\xbf") + file.readAll().replace("\n",separator);
        SseDecoder decoder(4096); QList<SseEvent> events;
        for (char c : bytes) QVERIFY(!decoder.append(QByteArrayView(&c,1),events));
        QVERIFY(!decoder.finish()); QCOMPARE(events.size(),1); QCOMPARE(events[0].type,QStringLiteral("message"));
        Message message; QVERIFY(!parse(events[0].data,{},message)); QCOMPARE(message.id.toString(),QStringLiteral("fixture"));
        QCOMPARE(message.result.value(QStringLiteral("content")).toArray()[0].toObject().value(QStringLiteral("text")).toString(),QStringLiteral("✓"));
    }
    void primingAndUnknownFields()
    {
        SseDecoder decoder(1024); QList<SseEvent> events;
        QVERIFY(!decoder.append("data:\n\nevent: ignored\ndata: {bad}\n\nunknown: x\ndata: hello\n\n",events));
        QCOMPARE(events.size(),3); QVERIFY(events[0].data.isEmpty()); QCOMPARE(events[1].type,QStringLiteral("ignored")); QCOMPARE(events[2].data,QByteArray("hello"));
    }
    void boundsAndEof()
    {
        QList<SseEvent> events; SseDecoder line(5); QCOMPARE(line.append("data: x",events).code,Error::LimitExceeded);
        SseDecoder event(12); QCOMPARE(event.append("data: abcdef\ndata: abcdef\n\n",events).code,Error::LimitExceeded);
        SseDecoder partial(100); QVERIFY(!partial.append("data: {}\n",events)); QCOMPARE(partial.finish().code,Error::Interrupted);
        SseDecoder invalid(100); QCOMPARE(invalid.append(QByteArray("data: \xff\n\n"),events).code,Error::InvalidMessage);
        SseDecoder truncated(100); QCOMPARE(truncated.append(QByteArray("data: \xc3\n\n"),events).code,Error::InvalidMessage);
        SseDecoder incomplete(100); QVERIFY(!incomplete.append("data: {}",events)); QCOMPARE(incomplete.finish().code,Error::Interrupted);
    }
};
QTEST_GUILESS_MAIN(SseTest)
#include "tst_sse.moc"
