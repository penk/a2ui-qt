// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "pipeline.h"
#include <quick/contract/mediaresources.h>
#include <quick/contract/mediaformat.h>
#include <quick/contract/mediafetch.h>
#include <QThread>
#include <QTcpServer>
#include <QTcpSocket>
#include <QDataStream>
#include <QVideoSink>
#include <QVideoFrame>
#include <QProcess>
#include <QStandardPaths>
#include <QFontInfo>
#include <QTemporaryDir>
#include <QFile>
#include <QtEndian>

using namespace quicktest;
using namespace a2ui::quick::contract;
namespace {
QByteArray wav()
{
    QByteArray bytes;
    QDataStream out(&bytes,QIODevice::WriteOnly); out.setByteOrder(QDataStream::LittleEndian);
    out.writeRawData("RIFF",4); out<<quint32(36+48000);
    out.writeRawData("WAVEfmt ",8); out<<quint32(16)<<quint16(1)<<quint16(1)<<quint32(8000)<<quint32(16000)<<quint16(2)<<quint16(16);
    out.writeRawData("data",4); out<<quint32(48000);
    for (int i=0;i<24000;++i) out<<qint16((i%40<20) ? 1000 : -1000);
    return bytes;
}
class Server : public QTcpServer {
public:
    QByteArray body=wav();
    QStringList paths;
    QList<QPointer<QTcpSocket>> sockets;
    QByteArray redirect;
    bool hang=false, partial=false, unknownLength=false;
    Server() {
        if (!listen(QHostAddress::LocalHost)) qFatal("Cannot listen");
        connect(this,&QTcpServer::newConnection,this,[this] {
            while (hasPendingConnections()) {
                auto *socket=nextPendingConnection(); sockets.append(socket);
                connect(socket,&QTcpSocket::readyRead,this,[this,socket,bytes=QByteArray{}]() mutable {
                    bytes+=socket->readAll();
                    if (!bytes.contains("\r\n\r\n")) return;
                    disconnect(socket,&QTcpSocket::readyRead,this,nullptr);
                    paths.append(QString::fromLatin1(bytes.split(' ').value(1)));
                    if (hang) return;
                    const auto location=paths.last()==QLatin1String("/done") ? QByteArray{} : redirect;
                    QByteArray response=location.isEmpty() ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 302 Found\r\nLocation: "+location+"\r\n";
                    if(!unknownLength) response+="Content-Length: "+QByteArray::number(body.size())+"\r\n";
                    response+="Connection: close\r\n\r\n";
                    socket->write(response+(partial ? body.first(64) : body));
                    if (!partial) socket->disconnectFromHost();
                });
            }
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1/media").arg(serverPort()); }
    int connected() const { int count=0; for(auto socket:sockets) if(socket && socket->state()==QAbstractSocket::ConnectedState) ++count; return count; }
};
void mount(Pipeline &p, const QString &url, const QString &type=QStringLiteral("AudioPlayer"))
{
    p.process(create(QJsonArray{QJsonObject{{"id","root"},{"component",type},{"url",url}}}));
}
QObject *backend(Pipeline &p) { return p.item(QStringLiteral("root"))->findChild<QObject *>(QStringLiteral("mediaPlayback")); }
QQuickItem *play(Pipeline &p) {
    for(auto *item:p.item(QStringLiteral("root"))->findChildren<QQuickItem *>(QStringLiteral("mediaPlay")))
        if(item->isVisible()) return item;
    return nullptr;
}
void gesture(Pipeline &p)
{
    auto *button=play(p); QVERIFY(button);
    button->forceActiveFocus();
    QTest::keyClick(&p.window,Qt::Key_Space);
}
qint64 retained(Pipeline &p) {
    auto budget=MediaResources::get(&p.engine)->limits().budget;
    if (!budget) return 0;
    QMutexLocker lock(&budget->mutex); return budget->bytes;
}
void allow(Pipeline &p, Server &server) {
    p.host.setNetworkAllowlist([port=server.serverPort()](const QUrl &url) { return url.host()==QLatin1String("127.0.0.1") && url.port()==port; });
    p.host.setMediaEnabled(true);
}
}
class MediaTest : public QObject {
    Q_OBJECT
private slots:
    // Resolving a missing default family makes Qt warn once on some platforms.
    // Let that happen here, before every other warning fails a test.
    void initTestCase() { QFontInfo(QFont(QStringLiteral("Sans Serif"))).family(); }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void defaultOff()
    {
        Server server; Pipeline p;
        mount(p,server.url()); QTest::qWait(50);
        QVERIFY(!p.item(QStringLiteral("root"))->property("playbackEnabled").toBool());
        QCOMPARE(server.paths.size(),0);
        allow(p,server); settle();
        QVERIFY(p.item(QStringLiteral("root"))->property("playbackEnabled").toBool());
        QTest::qWait(50); QCOMPARE(server.paths.size(),0); QCOMPARE(server.sockets.size(),0);
        gesture(p); QTRY_VERIFY(backend(p)->property("position").toLongLong()>100);
        QCOMPARE(server.paths.size(),1);
        gesture(p); QTRY_VERIFY(!backend(p)->property("playing").toBool());
        QCOMPARE(server.paths.size(),1);
        auto *iface=QAccessible::queryAccessibleInterface(play(p)); QVERIFY(iface);
        QCOMPARE(iface->role(),QAccessible::Button); QCOMPARE(iface->text(QAccessible::Name),QStringLiteral("Play"));
        auto *slider=p.item(QStringLiteral("root"))->findChild<QQuickItem *>(QStringLiteral("mediaSeek"));
        // The disabled placeholder also has a seek control.
        for(auto *candidate:p.item(QStringLiteral("root"))->findChildren<QQuickItem *>(QStringLiteral("mediaSeek"))) if(candidate->isVisible()) slider=candidate;
        QVERIFY(slider && slider->isEnabled());
        auto *seekIface=QAccessible::queryAccessibleInterface(slider); QVERIFY(seekIface); QCOMPARE(seekIface->role(),QAccessible::Slider);
        const auto before=backend(p)->property("position").toLongLong();
        slider->forceActiveFocus(); QTest::keyClick(&p.window,Qt::Key_Right);
        QTRY_VERIFY(backend(p)->property("position").toLongLong()>before);
        p.host.setMediaEnabled(false); QCOMPARE(retained(p),0); QVERIFY(!backend(p)->property("playing").toBool());
        QVERIFY(p.outbound.isEmpty()); QVERIFY(p.errors.isEmpty()); QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }
    void refusal_data()
    {
        QTest::addColumn<QString>("kind");
        for(auto kind:{"scheme","allowlist","redirect","size","stream-size","timeout","content","hls","reference","budget","data-invalid"}) QTest::newRow(kind)<<QString::fromLatin1(kind);
    }
    void refusal()
    {
        QFETCH(QString,kind);
        Server server, forbidden; Pipeline p; allow(p,server);
        auto url=server.url();
        if(kind==QLatin1String("scheme")) url=QStringLiteral("file:///tmp/media.wav");
        if(kind==QLatin1String("allowlist")) url=forbidden.url();
        if(kind==QLatin1String("redirect")) server.redirect=forbidden.url().toLatin1();
        if(kind==QLatin1String("size")) p.host.setMediaByteLimit(100);
        if(kind==QLatin1String("stream-size")) { server.body=QByteArray(100000,'x'); server.unknownLength=true; p.host.setMediaByteLimit(1000); }
        if(kind==QLatin1String("timeout")) { server.hang=true; p.host.setMediaTimeout(40); }
        if(kind==QLatin1String("content")) server.body="<html>not media</html>";
        if(kind==QLatin1String("hls")) server.body="#EXTM3U\n#EXT-X-VERSION:3\n"+forbidden.url().toLatin1();
        if(kind==QLatin1String("reference")) {
            auto box=[](QByteArray type,QByteArray bytes) { QByteArray header(8,'\0'); qToBigEndian(quint32(bytes.size()+8),header.data()); header.replace(4,4,type); return header+bytes; };
            const auto location=QByteArray::fromHex("0000000075726c2000000000")+forbidden.url().toLatin1();
            server.body=box("ftyp",QByteArray("qt  \0\0\0\0qt  ",12))
                +box("moov",box("rmra",box("rmda",box("rdrf",location))));
        }
        if(kind==QLatin1String("budget")) p.host.setMediaTotalByteLimit(100);
        if(kind==QLatin1String("data-invalid")) url=QStringLiteral("data:audio/wav;base64,I0VYVE0zVQ==");
        mount(p,url); gesture(p);
        QTRY_VERIFY(!backend(p)->property("errorText").toString().isEmpty());
        QCOMPARE(backend(p)->property("errorText").toString(),QStringLiteral("Unable to play this media"));
        QCOMPARE(forbidden.paths.size(),0); QCOMPARE(forbidden.sockets.size(),0); QCOMPARE(retained(p),0);
        QVERIFY(!backend(p)->property("playing").toBool()); QVERIFY(p.outbound.isEmpty()); QVERIFY(p.errors.isEmpty());
    }
    void teardown_data()
    {
        QTest::addColumn<QString>("operation"); QTest::addColumn<bool>("download");
        for (auto op:{"withdraw","remove","hide","delete","component","url","engine","disable"}) {
            QTest::newRow(qPrintable(QString::fromLatin1(op)+"-download"))<<QString::fromLatin1(op)<<true;
            QTest::newRow(qPrintable(QString::fromLatin1(op)+"-playback"))<<QString::fromLatin1(op)<<false;
        }
    }
    void teardown()
    {
        QFETCH(QString,operation); QFETCH(bool,download);
        Server server; Pipeline p; allow(p,server); server.partial=download;
        mount(p,server.url()); QPointer<QObject> player=backend(p); gesture(p);
        if(download) { QTRY_COMPARE(server.paths.size(),1); QTRY_VERIFY(retained(p)>0); QVERIFY(player->property("buffering").toBool()); }
        else QTRY_VERIFY(player->property("position").toLongLong()>100);
        if(operation==QLatin1String("withdraw")) p.surface->setSurface(nullptr);
        if(operation==QLatin1String("remove")) delete p.surface;
        if(operation==QLatin1String("hide")) p.surface->setVisible(false);
        if(operation==QLatin1String("delete")) p.processor->processMessages(json(R"({"version":"1.0","deleteSurface":{"surfaceId":"s"}})"));
        if(operation==QLatin1String("component")) p.processor->processMessages(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"Text","text":"Replaced"}]}})"));
        if(operation==QLatin1String("url")) p.processor->processMessages(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"root","component":"AudioPlayer","url":""}]}})"));
        if(operation==QLatin1String("engine")) p.surface->setEngine(nullptr);
        if(operation==QLatin1String("disable")) p.host.setMediaEnabled(false);
        QCOMPARE(retained(p),0);
        if(player) QVERIFY(!player->property("playing").toBool());
        QTRY_COMPARE(server.connected(),0);
        settle(); QVERIFY(p.outbound.isEmpty()); QVERIFY(p.errors.isEmpty());
    }
    void dataAndTotalBudget()
    {
        Pipeline p; p.host.setMediaEnabled(true);
        mount(p,QStringLiteral("data:audio/wav;base64,")+QString::fromLatin1(wav().toBase64())); gesture(p);
        QTRY_VERIFY(backend(p)->property("position").toLongLong()>100);
        QCOMPARE(retained(p),wav().size());
        p.surface->setVisible(false); QCOMPARE(retained(p),0);
        p.surface->setVisible(true); p.host.setMediaTotalByteLimit(wav().size()-1);
        gesture(p); QTRY_VERIFY(!backend(p)->property("errorText").toString().isEmpty());
        QCOMPARE(retained(p),0);
    }
    void baseAndRedirect()
    {
        Server server; server.redirect="/done"; Pipeline p; allow(p,server);
        p.host.setBaseUrl(QUrl(server.url()));
        mount(p,QStringLiteral("  ./media  ")); gesture(p);
        QTRY_VERIFY(backend(p)->property("position").toLongLong()>100);
        QCOMPARE(server.paths,QStringList({QStringLiteral("/media"),QStringLiteral("/done")}));
        QCOMPARE(server.sockets.size(),2);
    }
    void sharedBudget()
    {
        Server server; Pipeline p; allow(p,server);
        p.host.setMediaTotalByteLimit(wav().size()+100);
        mount(p,server.url()); gesture(p);
        QTRY_VERIFY(backend(p)->property("position").toLongLong()>100);
        const auto first=retained(p);
        QQmlEngine second;
        second.addImportPath(QStringLiteral(A2UI_QML_DIR)); p.host.configure(&second);
        auto catalog=A2uiBasicCatalog::createCatalog(&second);
        MessageProcessor processor({catalog}); processor.processMessages(create(QJsonArray{QJsonObject{{"id","root"},{"component","AudioPlayer"},{"url",server.url()}}}));
        A2uiSurface surface(p.window.contentItem()); surface.setEngine(&second); surface.setSurface(processor.model().surface(u"s")); surface.setSize({320,400});
        auto *item=view(&surface,QStringLiteral("root"))->implementation(); QVERIFY(item);
        auto *button=item->findChild<QQuickItem *>(QStringLiteral("mediaPlay")); QVERIFY(button);
        button->forceActiveFocus(); QTest::keyClick(&p.window,Qt::Key_Space);
        auto *player=item->findChild<QObject *>(QStringLiteral("mediaPlayback")); QVERIFY(player);
        QTRY_VERIFY(!player->property("errorText").toString().isEmpty());
        QCOMPARE(retained(p),first);
        surface.setSurface(nullptr); p.surface->setSurface(nullptr); QCOMPARE(retained(p),0);
    }
    void engineDestruction_data()
    {
        QTest::addColumn<bool>("download"); QTest::newRow("download")<<true; QTest::newRow("playback")<<false;
    }
    void engineDestruction()
    {
        QFETCH(bool,download); Server server; server.partial=download;
        auto engine=std::make_unique<QQmlEngine>(); engine->addImportPath(QStringLiteral(A2UI_QML_DIR));
        A2uiHost host; host.setMediaEnabled(true); host.setNetworkAllowlist([](const QUrl &) { return true; }); host.configure(engine.get());
        auto budget=MediaResources::get(engine.get())->limits().budget;
        MessageProcessor processor({A2uiBasicCatalog::createCatalog(engine.get())});
        processor.processMessages(create(QJsonArray{QJsonObject{{"id","root"},{"component","AudioPlayer"},{"url",server.url()}}}));
        QQuickWindow window; window.resize(320,400); window.show();
        A2uiSurface surface(window.contentItem()); surface.setEngine(engine.get()); surface.setSurface(processor.model().surface(u"s")); surface.setSize({320,400});
        auto *item=view(&surface,QStringLiteral("root"))->implementation(); QVERIFY(item);
        auto *button=item->findChild<QQuickItem *>(QStringLiteral("mediaPlay")); QVERIFY(button);
        QPointer<QObject> player=item->findChild<QObject *>(QStringLiteral("mediaPlayback")); QVERIFY(player);
        button->forceActiveFocus(); QTest::keyClick(&window,Qt::Key_Space);
        if(download) QTRY_VERIFY(budget->bytes>0);
        else QTRY_VERIFY(player->property("position").toLongLong()>100);
        engine.reset(); QCOMPARE(budget->bytes,0);
        if(player) QVERIFY(!player->property("playing").toBool());
        QTRY_COMPARE(server.connected(),0); settle();
    }
    void narrowLayout()
    {
        Pipeline p; p.host.setMediaEnabled(true);
        mount(p,QStringLiteral("data:audio/wav;base64,")+QString::fromLatin1(wav().toBase64()));
        auto *item=p.item(QStringLiteral("root")); QVERIFY(item);
        item->setProperty("font",QFont(QStringLiteral("Sans"),32));
        p.surface->setSize({160,900}); settle();
        auto *button=play(p); QVERIFY(button);
        QVERIFY(button->width()>0); QVERIFY(button->mapToItem(item,{button->width(),0}).x()<=item->width());
        for(auto *slider:item->findChildren<QQuickItem *>(QStringLiteral("mediaSeek"))) {
            if(!slider->isVisible()) continue;
            QVERIFY(slider->width()>0); QVERIFY(slider->mapToItem(item,{slider->width(),0}).x()<=item->width());
        }
        QVERIFY2(p.warnings.isEmpty(),qPrintable(p.warnings.join('\n')));
    }
    void networkThread()
    {
        Server server; server.partial=true;
        struct Worker {
            QThread thread;
            QNetworkAccessManager *manager = new QNetworkAccessManager;
            MediaFetch *fetch = nullptr;
            Worker() { manager->moveToThread(&thread); thread.start(); }
            ~Worker() {
                MediaFetch::destroy(fetch);
                QMetaObject::invokeMethod(manager,[this] { delete manager; },Qt::BlockingQueuedConnection);
                thread.quit(); thread.wait();
            }
        } worker;
        MediaLimits limits; limits.enabled=true; limits.budget=std::make_shared<MediaBudget>();
        worker.fetch=new MediaFetch(worker.manager,limits); worker.fetch->moveToThread(&worker.thread);
        QSignalSpy errors(worker.fetch,&MediaFetch::failed);
        QMetaObject::invokeMethod(worker.fetch,[&] { worker.fetch->request(QUrl(server.url())); },Qt::QueuedConnection);
        QTRY_COMPARE(server.connected(),1);
        auto bytes=[&] { QMutexLocker lock(&limits.budget->mutex); return limits.budget->bytes; };
        QTRY_VERIFY(bytes()>0);
        MediaFetch::destroy(worker.fetch); worker.fetch=nullptr;
        QCOMPARE(bytes(),0); QTRY_COMPARE(server.connected(),0); QCOMPARE(errors.size(),0);
    }
    void withdrawalInsideAllowlist()
    {
        Server server; Pipeline p;
        int checks=0;
        p.host.setNetworkAllowlist([&](const QUrl &) {
            if (++checks == 2) p.surface->setSurface(nullptr);
            return true;
        });
        p.host.setMediaEnabled(true);
        mount(p,server.url()); gesture(p);
        QTRY_VERIFY(!p.surface->surface());
        QCOMPARE(checks,2); QCOMPARE(retained(p),0);
        QTRY_COMPARE(server.connected(),0);
        QVERIFY(p.outbound.isEmpty()); QVERIFY(p.errors.isEmpty());
    }
    void encodedAudio_data()
    {
        QTest::addColumn<QString>("suffix"); QTest::addColumn<QString>("codec"); QTest::addColumn<QByteArray>("format");
        QTest::newRow("m4a")<<QStringLiteral("m4a")<<QStringLiteral("aac")<<QByteArray("mp4");
        QTest::newRow("webm")<<QStringLiteral("webm")<<QStringLiteral("libopus")<<QByteArray("webm");
        QTest::newRow("ogg")<<QStringLiteral("ogg")<<QStringLiteral("vorbis")<<QByteArray("ogg");
        QTest::newRow("mp3")<<QStringLiteral("mp3")<<QStringLiteral("libmp3lame")<<QByteArray("mp3");
        QTest::newRow("flac")<<QStringLiteral("flac")<<QStringLiteral("flac")<<QByteArray("flac");
    }
    void encodedAudio()
    {
        QFETCH(QString,suffix); QFETCH(QString,codec); QFETCH(QByteArray,format);
        QTemporaryDir directory; QVERIFY(directory.isValid());
        const auto path=directory.filePath(QStringLiteral("audio.")+suffix);
        const auto ffmpeg=QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
        if (ffmpeg.isEmpty()) QSKIP("ffmpeg is not installed");
        QProcess encoder;
        encoder.start(ffmpeg, {QStringLiteral("-v"),QStringLiteral("error"),QStringLiteral("-f"),QStringLiteral("lavfi"),QStringLiteral("-i"),QStringLiteral("sine=frequency=440:sample_rate=8000"),QStringLiteral("-t"),QStringLiteral("1"),QStringLiteral("-ac"),QStringLiteral("2"),QStringLiteral("-strict"),QStringLiteral("experimental"),QStringLiteral("-c:a"),codec,path});
        QVERIFY2(encoder.waitForFinished(15000),qPrintable(encoder.errorString()));
        QCOMPARE(encoder.exitCode(),0);
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); Server server; server.body=file.readAll();
        QCOMPARE(mediaFormat(server.body),format);
        Pipeline p; allow(p,server); mount(p,server.url());
#if defined(Q_OS_LINUX) && QT_VERSION <= QT_VERSION_CHECK(6, 8, 2)
        // These versions report an unset WebM stream duration before reading its metadata.
        if (suffix == QLatin1String("webm"))
            QTest::ignoreMessage(QtWarningMsg, "AVStream duration -9223372036854775808 is invalid. Taking it from the metadata");
#endif
        gesture(p);
        QTRY_VERIFY(backend(p)->property("position").toLongLong()>100);
        QTRY_VERIFY(!backend(p)->property("playing").toBool());
        QTest::qWait(150); QVERIFY(!backend(p)->property("playing").toBool());
        QCOMPARE(server.paths.size(),1);
    }
    void video()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        const auto path=directory.filePath(QStringLiteral("video.mp4"));
        const auto ffmpeg=QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
        if (ffmpeg.isEmpty()) QSKIP("ffmpeg is not installed");
        QProcess encoder;
        encoder.start(ffmpeg, {QStringLiteral("-v"),QStringLiteral("error"),QStringLiteral("-f"),QStringLiteral("lavfi"),QStringLiteral("-i"),QStringLiteral("testsrc=size=64x48:rate=10"),QStringLiteral("-t"),QStringLiteral("3"),QStringLiteral("-c:v"),QStringLiteral("libx264"),QStringLiteral("-pix_fmt"),QStringLiteral("yuv420p"),QStringLiteral("-map_metadata"),QStringLiteral("-1"),path});
        QVERIFY2(encoder.waitForFinished(15000),qPrintable(encoder.errorString()));
        QCOMPARE(encoder.exitCode(),0);
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); Server server; server.body=file.readAll();
        QCOMPARE(mediaFormat(server.body),QByteArray("mp4"));
        Pipeline p; allow(p,server);
        QImage image(8,8,QImage::Format_RGB32); image.fill(Qt::red);
        QByteArray png; QBuffer buffer(&png); QVERIFY(buffer.open(QIODevice::WriteOnly)); QVERIFY(image.save(&buffer,"PNG"));
        p.process(create(QJsonArray{QJsonObject{{"id","root"},{"component","Video"},{"url",server.url()},
            {"posterUrl",QStringLiteral("data:image/png;base64,")+QString::fromLatin1(png.toBase64())}}}));
        auto *poster=p.item(QStringLiteral("root"))->findChild<QQuickItem *>(QStringLiteral("mediaPoster")); QVERIFY(poster);
        QVERIFY(poster->property("ready").toBool()); QVERIFY(poster->isVisible()); QCOMPARE(server.paths.size(),0);
        auto *output=p.item(QStringLiteral("root"))->findChild<QObject *>(QStringLiteral("mediaVideoOutput")); QVERIFY(output);
        auto *sink=output->property("videoSink").value<QVideoSink *>(); QVERIFY(sink);
        QSignalSpy frames(sink,&QVideoSink::videoFrameChanged);
        int validFrames=0;
        qint64 firstFrameTime=-1, lastFrameTime=-1;
        QObject::connect(sink,&QVideoSink::videoFrameChanged,&p.engine,[&](const QVideoFrame &frame) {
            if (!frame.isValid()) return;
            if (!validFrames) firstFrameTime=frame.startTime();
            lastFrameTime=frame.startTime(); ++validFrames;
        });
        gesture(p); QTRY_VERIFY(validFrames>=2); QTRY_VERIFY(lastFrameTime>firstFrameTime);
        QTRY_VERIFY(backend(p)->property("position").toLongLong()>100);
        QVERIFY(sink->videoFrame().isValid()); QCOMPARE(server.paths.size(),1);
        QTRY_VERIFY(!poster->isVisible());
        const auto content=output->property("contentRect").toRectF();
        QVERIFY(content.height()>0); QVERIFY(qAbs(content.width()/content.height()-4.0/3.0)<0.01);
        p.surface->setSurface(nullptr); QCOMPARE(retained(p),0);
    }
};
QTEST_MAIN(MediaTest)
#include "tst_media.moc"
