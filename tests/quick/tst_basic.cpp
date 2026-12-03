// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QtQuickTest/quicktest.h>
#include <QJsonDocument>
#include "pipeline.h"
#include <quick/contract/safeimage.h>
#include <quick/contract/childview.h>
#include <quick/contract/safesvg.h>
#include <QBuffer>
#include <QFile>
#include <QFontDatabase>
#include <QRawFont>
#include <QPainter>
#include <QPalette>
#include <QTemporaryDir>
#include <QTimer>
using namespace quicktest;
using a2ui::quick::contract::SafeImage;
using a2ui::quick::contract::ImageResources;
using a2ui::quick::contract::SafeSvg;

namespace {
QByteArray png(QSize size = {80, 40}) {
    QImage image(size, QImage::Format_ARGB32); image.fill(Qt::red);
    QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly); image.save(&buffer, "PNG"); return bytes;
}
QString dataUrl(const QByteArray &bytes) { return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(bytes.toBase64()); }
class Reply : public QNetworkReply {
public:
    QByteArray bytes; qint64 pos = 0;
    Reply(const QNetworkRequest &request, QByteArray body, int status, qint64 length, QObject *parent) : QNetworkReply(parent), bytes(std::move(body)) {
        setRequest(request); setUrl(request.url()); setOperation(QNetworkAccessManager::GetOperation); open(QIODevice::ReadOnly);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        if (status == 302) setAttribute(QNetworkRequest::RedirectionTargetAttribute, QUrl(QStringLiteral("file:///private/secret.png")));
        if (length >= 0) setHeader(QNetworkRequest::ContentLengthHeader, length);
        QTimer::singleShot(0, this, [this] { emit metaDataChanged(); if (!isFinished()) { emit readyRead(); setFinished(true); emit finished(); } });
    }
    void abort() override { setFinished(true); }
    qint64 bytesAvailable() const override { return bytes.size() - pos + QNetworkReply::bytesAvailable(); }
    qint64 readData(char *data, qint64 count) override { auto n = qMin(count, bytes.size()-pos); if (!n) return -1; memcpy(data, bytes.constData()+pos, n); pos += n; return n; }
};
class RecordingFactory : public QQmlNetworkAccessManagerFactory {
public:
    QStringList requests;
    QByteArray body = png();
    int status = 200; qint64 length = -1;
    class Manager : public QNetworkAccessManager {
    public:
        RecordingFactory *factory;
        Manager(RecordingFactory *f, QObject *parent) : QNetworkAccessManager(parent), factory(f) {}
        QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *) override {
            factory->requests << request.url().toString();
            if (request.attribute(QNetworkRequest::RedirectPolicyAttribute) != QNetworkRequest::ManualRedirectPolicy) qFatal("Automatic redirects enabled");
            return new Reply(request, factory->body, factory->status, factory->length, this);
        }
    };
    QNetworkAccessManager *create(QObject *parent) override { return new Manager(this, parent); }
};
SafeImage *imageItem(Pipeline &p) { return p.item(QStringLiteral("root"))->findChild<SafeImage *>(); }
}
class BasicTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
#ifdef Q_OS_MACOS
        QGuiApplication::setFont(QFont(QStringLiteral("Helvetica Neue"), 13));
#endif
    }
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void geometryAndFallbacks();
    void symbolsAndSvg();
    void hostileUrls();
    void remoteAndBounds();
    void fitsAndVariants();
    void paletteRenders();
    void missingGenerationReports();
};
void BasicTest::geometryAndFallbacks() {
    Pipeline p;
    p.process(create(components(R"([{"id":"root","component":"Column","children":["card","row"]},{"id":"card","component":"Card","child":"late"},{"id":"row","component":"Row","align":"stretch","children":["a","v","b"]},{"id":"a","component":"Icon","name":"home"},{"id":"v","component":"Divider","axis":"vertical"},{"id":"b","component":"Icon","name":"star"}])")));
    QVERIFY(p.item(QStringLiteral("card")));
    QTRY_COMPARE_WITH_TIMEOUT(p.item(QStringLiteral("card"))->implicitHeight(), 32., 30000);
    const auto cardSize = p.item(QStringLiteral("card"))->implicitHeight();
    QCOMPARE(cardSize, 32.);
    auto *pending = p.node(QStringLiteral("late")); QVERIFY(pending && !pending->hasContents());
    QVERIFY(!pending->isVisible()); QCOMPARE(pending->implicitWidth(), 0.); QCOMPARE(pending->implicitHeight(), 0.);
    auto *card = p.item(QStringLiteral("card"));
    p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"late","component":"Text","text":"Card child"}]}})"));
    QTRY_VERIFY(card->implicitHeight() > cardSize);
    QCOMPARE(p.item(QStringLiteral("card")), card);
    auto *vertical = p.item(QStringLiteral("v")); QCOMPARE(vertical->implicitWidth(), 1.);
    QTRY_VERIFY_WITH_TIMEOUT(vertical->height() >= 24, 30000);
    QVERIFY(p.errors.isEmpty()); QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}
void BasicTest::symbolsAndSvg() {
    QFile file(QStringLiteral(A2UI_SOURCE_DIR "/src/quick/catalog/basic/fonts/names.json")); QVERIFY(file.open(QIODevice::ReadOnly));
    const auto names = QJsonDocument::fromJson(file.readAll()).object(); QCOMPARE(names.size(), 59);
    const int fontId = QFontDatabase::addApplicationFont(QStringLiteral(A2UI_SOURCE_DIR "/src/quick/catalog/basic/fonts/MaterialSymbolsSubset.ttf")); QVERIFY(fontId >= 0);
    QFont font(QFontDatabase::applicationFontFamilies(fontId).first()); font.setPixelSize(24);
    const auto raw = QRawFont::fromFont(font); QVERIFY(raw.isValid());
    Pipeline p(true);
    p.process(create(QJsonArray{QJsonObject{{"id","root"},{"component","Icon"},{"name",QJsonObject{{"@path","/icon"}}}}}, QJsonObject{{"icon","home"}}));
    for (auto it = names.begin(); it != names.end(); ++it) {
        bool ok; const auto cp = it.value().toString().toUInt(&ok,16); QVERIFY(ok); QVERIFY(raw.supportsCharacter(cp));
        p.process(QJsonObject{{"version","1.0"},{"updateDataModel",QJsonObject{{"surfaceId","s"},{"path","/icon"},{"value",it.key()}}}});
        QCOMPARE(p.item(QStringLiteral("root"))->property("glyph").toString(), QString(QChar(ushort(cp))));
    }
    const QStringList bad{QStringLiteral(""), QStringLiteral("L0 0"), QStringLiteral("M0"), QStringLiteral("M0 0 L1"), QStringLiteral("MNaN 0"), QStringLiteral("M1e999 0"), QStringLiteral("M0 0 A1 1 0 2 0 4 4"), QStringLiteral("M0 0 url(file:///secret)"), QStringLiteral("<svg/>"), QStringLiteral("M0 0Z,"), QStringLiteral("M\u00a00 0"), QStringLiteral("M0 0\u2028L1 1"), QString(8193, 'M')};
    for (const auto &path : bad) {
        QVERIFY(SafeSvg::prepare(path).isEmpty());
        p.process(QJsonObject{{"version","1.0"},{"updateDataModel",QJsonObject{{"surfaceId","s"},{"path","/icon"},{"value",QJsonObject{{"svgPath",path}}}}}});
        QCOMPARE(p.item(QStringLiteral("root"))->property("pathData").toString(), QString{});
    }
    const QString valid = QStringLiteral("M2 2 L22 2 12 22 Z"); QCOMPARE(SafeSvg::prepare(valid), valid);
    p.process(QJsonObject{{"version","1.0"},{"updateDataModel",QJsonObject{{"surfaceId","s"},{"path","/icon"},{"value",QJsonObject{{"svgPath",valid}}}}}});
    QCOMPARE(p.item(QStringLiteral("root"))->property("pathData").toString(), valid);
    QTest::qWait(25);
    p.process(QJsonObject{{"version","1.0"},{"updateDataModel",QJsonObject{{"surfaceId","s"},{"path","/icon"},{"value","futureIcon"}}}});
    QCOMPARE(p.item(QStringLiteral("root"))->property("glyph").toString(), QString(QChar(0x25a1)));
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}
void BasicTest::hostileUrls() {
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto canary = dir.filePath(QStringLiteral("canary.png"));
    QFile file(canary); QVERIFY(file.open(QIODevice::WriteOnly)); file.write(png({997,743})); file.close();
    RecordingFactory recording;
    Pipeline p; p.engine.setNetworkAccessManagerFactory(&recording);
    p.process(create(QJsonArray{QJsonObject{{"id","root"},{"component","Image"},{"url",""},{"description","Private image"},{"fit","cover"},{"variant","avatar"}}}));
    auto *image = imageItem(p); QVERIFY(image);
    const QString local = QUrl::fromLocalFile(canary).toString();
    QStringList urls{local,canary,QStringLiteral("qrc:/secret.png"),QStringLiteral(":/secret.png"),QStringLiteral("data:image/svg+xml;base64,PHN2Zy8+"),QStringLiteral("data:text/html;base64,PGltZz4="),QStringLiteral("data:image/png;base64,@@@@"),QStringLiteral(""),QStringLiteral(" "),QStringLiteral("//host/a"),QStringLiteral("\\\\host\\a"),QStringLiteral("/\\host/a"),QStringLiteral("/\t/host/a"),QStringLiteral("ht\ttps://host/a"),QStringLiteral("https:host/a"),QStringLiteral("https:/host/a"),QStringLiteral("https:///a"),QStringLiteral("https://user:pass@host/a"),QStringLiteral("https://host/%0a.png"),QStringLiteral("https://host/%00.png"),QStringLiteral("https://host/%252f.png"),QStringLiteral("https://host/%2f.png"),QStringLiteral("https://host/%5c.png"),QStringLiteral("https://host/%3a.png"),QStringLiteral("https://host/%40.png"),QStringLiteral("https://host/%zz"),QStringLiteral("https://host/%"),QStringLiteral("https\uff1a//host/a"),QStringLiteral("https\u2236//host/a"),QStringLiteral("https://host/\u200ba"),QStringLiteral("https://host/\u202ea"),QStringLiteral("https://host/\0x"),QStringLiteral("https://host/\na"),QStringLiteral("https://host/\ra"),QStringLiteral("https://host/\ta"),QStringLiteral("https://host/ a"),QStringLiteral("../private.png"),QStringLiteral("/private.png"),QStringLiteral("relative.png"),QStringLiteral("./a.png"),QStringLiteral("https://example.invalid/a.png"),QStringLiteral("http://127.0.0.1/a.png"),QStringLiteral("http://[::1]/a.png"),QStringLiteral("https://host\\@evil/a"),QStringLiteral("%66ile:///secret.png"),QStringLiteral("%2f%2fhost/a"),QStringLiteral("/%2Fhost/a"),QStringLiteral("https%3a//host/a"),QStringLiteral("https://host/a#fragment"),QStringLiteral("https://host/a?q=x"),QStringLiteral("data:image/png,"),QStringLiteral("DATA:image/png;base64,AAAA"),QStringLiteral("data:image/png;base64,")+QString(6*1024*1024,'A')};
    for (const auto &scheme : {"file","FILE","content","blob","ftp","javascript","qrc","asset","resource","httpx","httpsx","datax","mailto","gopher","C"}) urls << QString::fromLatin1(scheme)+QStringLiteral("://host/a.png");
    QVERIFY(urls.size() >= 60);
    for (const auto &url : urls) {
        image->setSource(url); settle();
        QVERIFY2(!image->ready(), qPrintable(url.left(100)));
        QCOMPARE(p.item(QStringLiteral("root"))->property("variant").toString(), QStringLiteral("avatar"));
        QCOMPARE(p.item(QStringLiteral("root"))->property("fit").toString(), QStringLiteral("cover"));
        QCOMPARE(p.item(QStringLiteral("root"))->implicitWidth(), 40.);
    }
    QCOMPARE(recording.requests.size(), 0);
    // Positive local control: Qt can decode the canary; our service did not.
    QImage positive(canary); QCOMPARE(positive.size(), QSize(997,743));
    auto *iface = QAccessible::queryAccessibleInterface(p.node(QStringLiteral("root"))->accessibilityTarget()); QVERIFY(iface);
    QCOMPARE(iface->text(QAccessible::Description), QStringLiteral("Private image"));
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    qInfo("Hostile URLs: %lld rejected; QNAM requests: 0; local canary: not loaded", qlonglong(urls.size()));
}
void BasicTest::remoteAndBounds() {
    RecordingFactory recording;
    Pipeline p; p.engine.setNetworkAccessManagerFactory(&recording);
    ImageResources::configure(&p.engine, QUrl(QStringLiteral("https://allowed.test/base/")), [](const QUrl &url) { return url.scheme() == QLatin1String("https") && url.host() == QLatin1String("allowed.test"); });
    p.process(create(QJsonArray{QJsonObject{{"id","root"},{"component","Image"},{"url","pic.png"}}}));
    auto *image = imageItem(p); QVERIFY(image); QTRY_VERIFY(image->ready()); QCOMPARE(recording.requests, QStringList{QStringLiteral("https://allowed.test/base/pic.png")});
    QCOMPARE(image->naturalSize(), QSize(80,40));
    const QStringList denied{QStringLiteral("https://evil.test/a"),QStringLiteral("file:///private/x"),QStringLiteral("qrc:/x"),QStringLiteral("//evil.test/x"),QStringLiteral("https://allowed.test/%252f"),QStringLiteral("https://allowed.test/%0a"),QStringLiteral("/\t/evil.test/a"),QStringLiteral("ht\ttps://allowed.test/a"),QStringLiteral("https://allowed.test\\@evil.test/a")};
    for (const auto &s : denied) { image->setSource(s); settle(); QVERIFY(!image->ready()); }
    QCOMPARE(recording.requests.size(), 1);
    recording.status = 302; image->setSource(QStringLiteral("https://allowed.test/redirect")); settle(); QVERIFY(!image->ready()); QCOMPARE(recording.requests.size(), 2);
    recording.status = 404; image->setSource(QStringLiteral("https://allowed.test/missing")); settle(); QVERIFY(!image->ready());
    recording.status = 200; recording.length = ImageResources::MaximumBytes+1; image->setSource(QStringLiteral("https://allowed.test/large")); settle(); QVERIFY(!image->ready());
    recording.length = -1; recording.body = QByteArray(ImageResources::MaximumBytes+1,'x'); image->setSource(QStringLiteral("https://allowed.test/chunked")); settle(); QVERIFY(!image->ready());
    image->setSource(dataUrl(png({5000,1}))); QVERIFY(!image->ready());
    image->setSourceSize({100000,100000}); QCOMPARE(image->sourceSize(), QSize(2048,2048));
    image->setSource(dataUrl(png({3000,2000}))); QVERIFY(image->ready()); QCOMPARE(image->naturalSize(), QSize(3000,2000));
    // Replacement cancels in-flight replies; stale bytes cannot replace the new source.
    recording.body = png(); image->setSource(QStringLiteral("https://allowed.test/pending")); image->setSource(QStringLiteral("file:///private/x")); settle(); QVERIFY(!image->ready());
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}
void BasicTest::fitsAndVariants() {
    Pipeline p;
    p.process(create(QJsonArray{QJsonObject{{"id","root"},{"component","Image"},{"url",dataUrl(png())}}}));
    auto *image = imageItem(p); QVERIFY(image && image->ready()); p.surface->setSize({100,100}); QTRY_COMPARE(image->size(), QSizeF(100,100));
    for (const auto &fit : {"contain","cover","fill","none","scaleDown"}) {
        image->setFit(QString::fromLatin1(fit)); QImage canvas(100,100,QImage::Format_ARGB32); canvas.fill(Qt::transparent); QPainter painter(&canvas); image->paint(&painter); painter.end();
        QVERIFY2(qRed(canvas.pixel(50,50)) > 200, qPrintable(QStringLiteral("fit=%1 size=%2x%3 ready=%4 natural=%5x%6 center=%7").arg(fit).arg(image->width()).arg(image->height()).arg(image->ready()).arg(image->naturalSize().width()).arg(image->naturalSize().height()).arg(canvas.pixel(50,50))));
        const bool full = QByteArray(fit)=="cover" || QByteArray(fit)=="fill";
        QCOMPARE(qAlpha(canvas.pixel(50,5))>0, full);
        if (QByteArray(fit)=="none" || QByteArray(fit)=="scaleDown") QCOMPARE(qAlpha(canvas.pixel(5,50)), 0);
        else QVERIFY(qAlpha(canvas.pixel(5,50))>0);
    }
    image->setRound(true); QImage canvas(100,100,QImage::Format_ARGB32); canvas.fill(Qt::transparent); QPainter painter(&canvas); image->setFit(QStringLiteral("cover")); image->paint(&painter); painter.end(); QCOMPARE(qAlpha(canvas.pixel(0,0)), 0);
    const QList<QPair<QString,QSizeF>> sizes{{"icon",{24,24}},{"avatar",{40,40}},{"smallFeature",{100,100}},{"mediumFeature",{240,200}},{"largeFeature",{400,320}},{"header",{400,200}}};
    for (const auto &[variant,size] : sizes) {
        p.process(QJsonObject{{"version","1.0"},{"updateComponents",QJsonObject{{"surfaceId","s"},{"components",QJsonArray{QJsonObject{{"id","root"},{"component","Image"},{"url","file:///denied"},{"variant",variant}}}}}}});
        QCOMPARE(QSizeF(p.item(QStringLiteral("root"))->implicitWidth(),p.item(QStringLiteral("root"))->implicitHeight()), size);
        QVERIFY(!image->ready());
        if (variant == QLatin1String("avatar") || variant == QLatin1String("icon")) {
            QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000));
            QTRY_COMPARE_WITH_TIMEOUT(image->width(), image->height(), 30000);
            QTRY_VERIFY_WITH_TIMEOUT(image->width() <= size.width(), 30000);
        }
    }
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}
void BasicTest::missingGenerationReports() {
    Pipeline p(false, unimplementedCatalog());
    p.process(create(components(R"([{"id":"root","component":"Card","child":"missing"},{"id":"missing","component":"FallbackOnly"}])")));
    QTRY_COMPARE_WITH_TIMEOUT(p.errors.size(), 1, 30000);
    auto *node = p.node(QStringLiteral("missing")); QVERIFY(node);
    const auto generation = node->coreNode()->id();
    for (int i = 0; i < 20; ++i) {
        node->refresh();
        p.surface->setSize({qreal(600+i),qreal(400+i)});
        settle();
    }
    QCOMPARE(p.errors.size(), 1);
    QCOMPARE(node->coreNode()->id(), generation);
    // Native container completion can reparent a ChildView through an extra
    // visual shell without changing the factory or logical parent type.
    auto *card = p.item(QStringLiteral("root"));
    auto *slot = qobject_cast<contract::ChildView *>(card->property("contentItem").value<QQuickItem *>()); QVERIFY(slot);
    QPointer<NodeView> stable = node;
    auto *holder = new QQuickItem(card);
    slot->setParentItem(holder); settle();
    QVERIFY(stable); QCOMPARE(p.node(QStringLiteral("missing")), stable.data());
    slot->setParentItem(card); delete holder; settle();
    QVERIFY(stable); QCOMPARE(p.errors.size(), 1);
    // A real type replacement is a new offending generation and must report.
    p.process(json(R"({"version":"1.0","updateComponents":{"surfaceId":"s","components":[{"id":"missing","component":"FallbackOther"},{"id":"trigger","component":"Text","text":"Open"},{"id":"body","component":"Text","text":"Body"}]}})"));
    QCOMPARE(p.errors.size(), 2);
    QVERIFY(p.node(QStringLiteral("missing"))->coreNode()->id() != generation);
    QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
}
void BasicTest::paletteRenders() {
    for (bool dark : {false,true}) {
        Pipeline p;
        QPalette palette; palette.setColor(QPalette::WindowText,dark ? Qt::white : Qt::black); palette.setColor(QPalette::Mid,dark ? Qt::gray : Qt::darkGray); palette.setColor(QPalette::AlternateBase,dark ? QColor(40,40,40) : QColor(245,245,245));
        QGuiApplication::setPalette(palette); p.window.setColor(dark ? QColor(25,25,25) : Qt::white);
        p.process(create(components(R"([{"id":"root","component":"Card","child":"col"},{"id":"col","component":"Column","children":["icon","line","image"]},{"id":"icon","component":"Icon","name":"star"},{"id":"line","component":"Divider"},{"id":"image","component":"Image","url":"file:///denied","description":"Image unavailable","variant":"smallFeature"}])")));
        QVERIFY(QQuickTest::qWaitForPolish(&p.window, 30000)); const auto shot = p.window.grabWindow(); QVERIFY(!shot.isNull());
        QDir().mkpath(QStringLiteral(A2UI_OUTPUT_DIR)); QVERIFY(shot.save(QStringLiteral(A2UI_OUTPUT_DIR "/batch1-%1.png").arg(dark ? "dark" : "light")));
        QVERIFY2(p.warnings.isEmpty(), qPrintable(p.warnings.join('\n')));
    }
}
QTEST_MAIN(BasicTest)
#include "tst_basic.moc"
