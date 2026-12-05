// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "testhelpers.h"
#include <mcp/framing.h>
#include <mcp/stdiotransport.h>
#include <mcp/stdioaccess.h>
#include <QProcess>
#include <QDir>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QTemporaryDir>
using namespace a2ui::mcp;
class StdioTest : public QObject {
    Q_OBJECT
    static StdioOptions options(QString mode)
    {
        StdioOptions options;
        options.program = QString::fromUtf8(A2UI_MCP_STDIO_PEER);
        options.arguments = {mode};
        options.workingDirectory = QDir::tempPath();
        options.shutdownGraceMs = 20;
        return options;
    }
private slots:
    void framing()
    {
        detail::JsonLines lines(1024); QList<QByteArray> frames;
        const auto frame = json(resultEnvelope(QStringLiteral("a"), {{QStringLiteral("text"), QStringLiteral("✓")}}));
        const auto wire = frame + "\r\n" + frame + '\n';
        for (char c : wire) QVERIFY(!lines.append(QByteArrayView(&c, 1), frames));
        QCOMPARE(frames, QList<QByteArray>({frame,frame})); QVERIFY(!lines.finish());
        QVERIFY(!lines.append("{", frames)); QCOMPARE(lines.finish().code,Error::Interrupted);
        detail::JsonLines small(3); frames.clear(); QCOMPARE(small.append("long",frames).code,Error::LimitExceeded);
        detail::JsonLines empty(10); QCOMPARE(empty.append("\r\n",frames).code,Error::InvalidMessage);
    }
    void lifecycle_data()
    {
        QTest::addColumn<QString>("mode");
        for (const auto name : {"modern", "legacy", "fragment", "stderr"}) QTest::newRow(name) << QString::fromUtf8(name);
    }
    void lifecycle()
    {
        QFETCH(QString,mode);
        auto transport = std::make_unique<StdioTransport>(options(mode)); auto wire = transport.get();
        McpClient client(std::move(transport)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        QCOMPARE(client.serverInfo().version,mode == QLatin1String("legacy") ? Version::V20251125 : Version::V20260728);
        int callbacks = 0; Reply result;
        auto handle = client.callTool(QStringLiteral("echo"), {{QStringLiteral("value"),QStringLiteral("✓ 日本語")}}, [&](Reply reply) { result = reply; ++callbacks; });
        QTRY_COMPARE(callbacks,1); QVERIFY2(result.ok(),qPrintable(result.error.message));
        QCOMPARE(result.result.value(QStringLiteral("content")).toArray()[0].toObject().value(QStringLiteral("text")).toString(),QStringLiteral("✓ 日本語"));
        if (mode == QLatin1String("stderr")) { QCOMPARE(wire->stderrTail().size(),64*1024); QCOMPARE(wire->stderrTail(),QByteArray(64*1024,'s')); }
        auto resource = client.readResource(QStringLiteral("test://fixture"),[&](Reply reply) { result = reply; ++callbacks; });
        QTRY_COMPARE(callbacks,2); QVERIFY(result.ok());
        client.close(); QTRY_COMPARE(wire->processId(),0); QCOMPARE(client.pendingRequests(),0);
    }
    void environmentCwdAndLiteralArguments()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        const auto oldSecret = qgetenv("MCP_TEST_SECRET"), oldAllowed = qgetenv("MCP_TEST_ALLOWED");
        qputenv("MCP_TEST_SECRET","must-not-inherit"); qputenv("MCP_TEST_ALLOWED","allowed-value");
        auto opts = options(QStringLiteral("modern")); opts.workingDirectory = directory.path();
        const QString literal = QStringLiteral("; $(touch forbidden) `echo no` spaced argument");
        opts.arguments.append(literal); opts.inheritEnvironment = {QStringLiteral("MCP_TEST_ALLOWED")};
        opts.environment.insert(QStringLiteral("MCP_TEST_EXPLICIT"),QStringLiteral("explicit-value"));
        auto transport = std::make_unique<StdioTransport>(opts); auto wire = transport.get();
        McpClient client(std::move(transport)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        bool done = false; Reply result;
        auto handle = client.callTool(QStringLiteral("echo"),{},[&](Reply reply) { result = reply; done = true; });
        QTRY_VERIFY(done); QVERIFY(result.ok());
        const auto structured = result.result.value(QStringLiteral("structuredContent")).toObject();
        QCOMPARE(structured.value(QStringLiteral("secret")).toString(),QString{});
        QCOMPARE(structured.value(QStringLiteral("allowed")).toString(),QStringLiteral("allowed-value"));
        QCOMPARE(structured.value(QStringLiteral("explicit")).toString(),QStringLiteral("explicit-value"));
        QCOMPARE(QFileInfo(structured.value(QStringLiteral("cwd")).toString()).canonicalFilePath(),
                 QFileInfo(directory.path()).canonicalFilePath());
        QCOMPARE(structured.value(QStringLiteral("argv")).toArray(),QJsonArray{literal});
        QVERIFY(!QFile::exists(directory.filePath(QStringLiteral("forbidden"))));
        client.close(); QTRY_COMPARE(wire->processId(),0);
        if (oldSecret.isNull()) qunsetenv("MCP_TEST_SECRET"); else qputenv("MCP_TEST_SECRET",oldSecret);
        if (oldAllowed.isNull()) qunsetenv("MCP_TEST_ALLOWED"); else qputenv("MCP_TEST_ALLOWED",oldAllowed);
    }
    void cancellationDropsLateReply()
    {
        auto transport = std::make_unique<StdioTransport>(options(QStringLiteral("modern"))); auto wire = transport.get();
        McpClient client(std::move(transport)); bool observed = false;
        connect(wire,&McpTransport::received,&client,[&](QByteArray bytes,QString) {
            if (QJsonDocument::fromJson(bytes).object().value(QStringLiteral("method")).toString() == QLatin1String("notifications/observed")) observed = true;
        });
        client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int callbacks = 0;
        auto handle = client.callTool(QStringLiteral("echo"),{{QStringLiteral("slow"),true}},[&](Reply reply) { ++callbacks; QCOMPARE(reply.error.code,Error::Cancelled); });
        handle.cancel(); QTRY_VERIFY(observed); QCOMPARE(callbacks,1); QCOMPARE(client.state(),McpClient::Ready); QCOMPARE(client.pendingRequests(),0);
        client.close(); QTRY_COMPARE(wire->processId(),0);
    }
    void callDeadlines_data()
    {
        QTest::addColumn<QString>("behavior");
        QTest::addColumn<bool>("legacy");
        for (const auto name : {"quiet", "never", "partial", "progress", "foreign-progress", "absolute-progress"}) {
            for (bool legacy : {false,true}) QTest::newRow(qPrintable(QString::fromUtf8(name)+(legacy ? QStringLiteral("-2025") : QStringLiteral("-2026")))) << QString::fromUtf8(name) << legacy;
        }
    }
    void callDeadlines()
    {
        QFETCH(QString,behavior); QFETCH(bool,legacy);
        auto opts = options(legacy ? QStringLiteral("legacy") : QStringLiteral("modern")); opts.limits.idleTimeoutMs = 300; opts.limits.callTimeoutMs = 3000;
        ClientOptions config; config.limits = opts.limits;
        auto transport = std::make_unique<StdioTransport>(opts); auto wire = transport.get(); McpClient client(std::move(transport),config);
        client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        Reply result; int count = 0; QElapsedTimer elapsed; elapsed.start();
        auto call = client.callTool(QStringLiteral("echo"),{{QStringLiteral("timing"),behavior}},[&](Reply reply) { result = reply; ++count; });
        QTRY_COMPARE_WITH_TIMEOUT(count,1,6000);
        const bool success = behavior == QLatin1String("quiet") || behavior == QLatin1String("progress");
        QCOMPARE(result.error.code,success ? Error::None : Error::Timeout);
        if (success) QVERIFY(elapsed.elapsed() >= 900);
        else if (behavior == QLatin1String("partial") || behavior == QLatin1String("foreign-progress")) QVERIFY(elapsed.elapsed() < 2500);
        else QVERIFY(elapsed.elapsed() >= 2800 && elapsed.elapsed() < 5000);
        if (behavior == QLatin1String("partial")) QCOMPARE(result.error.message,QStringLiteral("MCP stdio frame stalled"));
        client.close(); QTRY_COMPARE(wire->processId(),0); QCOMPARE(count,1); QCOMPARE(client.pendingRequests(),0);
    }
    void failures_data()
    {
        QTest::addColumn<QString>("mode");
        for (const auto name : {"bad", "partial", "oversize", "exit"}) QTest::newRow(name) << QString::fromUtf8(name);
    }
    void failures()
    {
        QFETCH(QString,mode); auto opts = options(mode); opts.limits.frameBytes = 1024;
        auto transport = std::make_unique<StdioTransport>(opts); auto wire = transport.get();
        McpClient client(std::move(transport)); QSignalSpy failure(&client,&McpClient::errorOccurred);
        client.open(); QTRY_COMPARE(client.state(),McpClient::Failed); QTRY_COMPARE(wire->processId(),0);
        QCOMPARE(failure.size(),1); QCOMPARE(client.pendingRequests(),0);
        const auto expected = mode == QLatin1String("bad") ? Error::InvalidMessage
            : mode == QLatin1String("oversize") ? Error::LimitExceeded : Error::Interrupted;
        QCOMPARE(qvariant_cast<Error>(failure.last()[0]).code,expected);
        QTest::qWait(50); QCOMPARE(failure.size(),1); // No restart after process failure.
    }
    void pipeErrorBeforeFinished_data()
    {
        QTest::addColumn<bool>("partial"); QTest::addColumn<bool>("readError");
        QTest::newRow("write-exit") << false << false;
        QTest::newRow("write-partial") << true << false;
        QTest::newRow("read-exit") << false << true;
    }
    void pipeErrorBeforeFinished()
    {
        QFETCH(bool,partial); QFETCH(bool,readError); QTemporaryDir directory; QVERIFY(directory.isValid());
        const auto release = directory.filePath(QStringLiteral("release"));
        auto opts = options(partial ? QStringLiteral("closed-input-partial") : QStringLiteral("closed-input")); opts.arguments.append(release);
        StdioTransport wire(opts); QSignalSpy failure(&wire,&McpTransport::failed); wire.open();
        auto child = detail::StdioAccess::process(wire); QVERIFY(child);
        QSignalSpy errors(child,&QProcess::errorOccurred);
        QSignalSpy finished(child,qOverload<int,QProcess::ExitStatus>(&QProcess::finished));
        QTRY_VERIFY(wire.stderrTail().contains("stdin-closed"));
        if (readError) emit child->errorOccurred(QProcess::ReadError);
        else {
            OutboundMessage request; request.id = QStringLiteral("closed-pipe"); request.object = {{QStringLiteral("jsonrpc"),QStringLiteral("2.0")},{QStringLiteral("id"),request.id},{QStringLiteral("method"),QStringLiteral("server/discover")}};
            wire.send(request);
        }
        QTRY_VERIFY(!errors.isEmpty());
        QCOMPARE(qvariant_cast<QProcess::ProcessError>(errors.first()[0]),readError ? QProcess::ReadError : QProcess::WriteError);
        QCOMPARE(finished.size(),0); QCOMPARE(failure.size(),0);
        QFile control(release); QVERIFY(control.open(QIODevice::WriteOnly)); control.close();
        QTRY_COMPARE(failure.size(),1); QTRY_COMPARE(wire.processId(),0);
        const auto result = qvariant_cast<Error>(failure.first()[0]); QCOMPARE(result.code,Error::Interrupted);
        QCOMPARE(result.message,partial ? QStringLiteral("Unterminated stdio frame") : QStringLiteral("Stdio child exited"));
        QCOMPARE(finished.size(),1);
    }
    void pipeErrorHasBoundedFallback()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        auto opts = options(QStringLiteral("closed-input")); opts.arguments.append(directory.filePath(QStringLiteral("never-released")));
        StdioTransport wire(opts); QSignalSpy failure(&wire,&McpTransport::failed); wire.open();
        QTRY_VERIFY(wire.stderrTail().contains("stdin-closed"));
        auto child = detail::StdioAccess::process(wire); QVERIFY(child);
        emit child->errorOccurred(QProcess::ReadError);
        QCOMPARE(failure.size(),0);
        QTRY_COMPARE(failure.size(),1); QCOMPARE(qvariant_cast<Error>(failure.first()[0]).code,Error::Interrupted);
        QTRY_COMPARE(wire.processId(),0);
        QTest::qWait(50); QCOMPARE(failure.size(),1);
    }
    void invalidHostConfiguration_data()
    {
        QTest::addColumn<int>("which");
        for (int i = 0; i < 5; ++i) QTest::newRow(qPrintable(QString::number(i))) << i;
    }
    void invalidHostConfiguration()
    {
        QFETCH(int,which); auto opts = options(QStringLiteral("modern"));
        if (which == 0) opts.program = QStringLiteral("mcp-stdio-peer");
        if (which == 1) opts.workingDirectory = QStringLiteral("relative");
        if (which == 2) opts.environment.insert(QStringLiteral("bad=name"),QStringLiteral("value"));
        if (which == 3) opts.arguments.append(QString(QChar::Null));
        if (which == 4) opts.inheritEnvironment.append(QStringLiteral("bad=name"));
        StdioTransport transport(opts); QSignalSpy failed(&transport,&McpTransport::failed); transport.open();
        QCOMPARE(failed.size(),1); QCOMPARE(transport.processId(),0);
        QCOMPARE(qvariant_cast<Error>(failed.last()[0]).code,Error::InvalidOptions);
    }
    void partialWritesStayFramed()
    {
        auto opts = options(QStringLiteral("modern")); opts.limits.argumentsBytes = 600*1024;
        ClientOptions clientOptions; clientOptions.limits = opts.limits;
        auto transport = std::make_unique<StdioTransport>(opts); auto wire = transport.get(); McpClient client(std::move(transport),clientOptions);
        client.open(); QTRY_COMPARE(client.state(),McpClient::Ready); int callbacks = 0;
        const QString payload(500*1024,QLatin1Char('x'));
        auto handle = client.callTool(QStringLiteral("echo"),{{QStringLiteral("payload"),payload}},[&](Reply reply) {
            QVERIFY(reply.ok()); QCOMPARE(reply.result.value(QStringLiteral("structuredContent")).toObject().value(QStringLiteral("arguments")).toObject().value(QStringLiteral("payload")).toString(),payload); ++callbacks;
        });
        QTRY_COMPARE(callbacks,1); client.close(); QTRY_COMPARE(wire->processId(),0);
    }
    void admissionRecheckedBeforeFirstByte()
    {
        auto transport = std::make_unique<StdioTransport>(options(QStringLiteral("modern"))); auto wire = transport.get();
        McpClient client(std::move(transport)); client.open(); QTRY_COMPARE(client.state(),McpClient::Ready);
        int checks = 0,callbacks = 0;
        auto denied = client.callTool(QStringLiteral("echo"),{},[&](Reply reply) { ++callbacks; QCOMPARE(reply.error.code,Error::Cancelled); },[&] { return ++checks == 1; });
        QTRY_COMPARE(callbacks,1); QCOMPARE(checks,2);
        auto accepted = client.callTool(QStringLiteral("echo"),{},[&](Reply reply) {
            QVERIFY(reply.ok()); QCOMPARE(reply.result.value(QStringLiteral("structuredContent")).toObject().value(QStringLiteral("calls")).toInt(),1); ++callbacks;
        });
        QTRY_COMPARE(callbacks,2); QCOMPARE(client.state(),McpClient::Ready);
        client.close(); QTRY_COMPARE(wire->processId(),0);
    }
    void shutdownIsAsynchronousAndEscalates()
    {
        auto transport = std::make_unique<StdioTransport>(options(QStringLiteral("stubborn"))); auto wire = transport.get();
        QSignalSpy closed(wire,&McpTransport::closed); wire->open(); QTRY_VERIFY(wire->stderrTail().contains("ready"));
        wire->close(); QVERIFY(wire->processId() > 0);
        QTRY_COMPARE(closed.size(),1); QCOMPARE(wire->processId(),0);
    }
    void destructionContinuesCleanup()
    {
        auto transport = std::make_unique<StdioTransport>(options(QStringLiteral("stubborn"))); auto wire = transport.get();
        wire->open(); QTRY_VERIFY(wire->stderrTail().contains("ready"));
        const auto pid = wire->processId();
        transport.reset();
#ifdef Q_OS_LINUX
        QTRY_VERIFY(!QFile::exists(QStringLiteral("/proc/") + QString::number(pid)));
#else
        Q_UNUSED(pid);
        QTest::qWait(150);
#endif
        // The OS exit can precede Qt's SIGCHLD delivery. Keep the event loop
        // running through that delivery and the subsequent deferred deletion.
        QTest::qWait(150);
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    }
};
QTEST_GUILESS_MAIN(StdioTest)
#include "tst_stdio.moc"
