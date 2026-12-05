// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "viewersession.h"
#include <quick/surface/a2uisurface.h>
#ifdef A2UI_VIEWER_DATA
#include <quick/registry/a2uidatacatalog.h>
#endif
#ifdef A2UI_VIEWER_GRAPHS
#include <quick/registry/a2uidatagraphs.h>
#endif
#include "jsonlines.h"
#include "viewerintegration.h"
#include <transport/jsonltransport.h>
#include <transport/stdiodevice.h>
#include <transport/websockettransport.h>
#include <catalogsample.h>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QFontInfo>
#include <QMetaEnum>
#include <QPalette>
#include <QQmlProperty>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTextStream>
#include <QTimer>

static QString discoverExamples()
{
    const QString relative = QStringLiteral("third_party/a2ui/catalogs/basic/v1/examples");
    const QStringList candidates{QDir(QStringLiteral(A2UI_VIEWER_SOURCE_ROOT)).filePath(relative),
        QDir::current().filePath(relative), QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../../../") + relative),
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("examples"))};
    for (const auto &candidate : candidates) if (QDir(candidate).exists()) return QDir(candidate).absolutePath();
    return {};
}
static int graphsViews(QQuickItem *item)
{
    int count = item->inherits("QGraphsView") && item->isVisible() ? 1 : 0;
    for (auto *child : item->childItems()) count += graphsViews(child);
    return count;
}
static bool applySurfacePalette(QQuickItem *item, const QMap<QString, QColor> &roles, QQmlEngine &engine, int &surfaces)
{
    if (qobject_cast<a2ui::quick::A2uiSurface *>(item)) {
        ++surfaces;
        auto *palette = item->property("palette").value<QObject *>();
        if (!palette) return false;
        for (auto it = roles.cbegin(); it != roles.cend(); ++it)
            if (!QQmlProperty(palette, it.key(), &engine).write(it.value())) return false;
    }
    for (auto *child : item->childItems())
        if (!applySurfacePalette(child, roles, engine, surfaces)) return false;
    return true;
}
int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("a2ui-viewer"));
    app.setApplicationVersion(QStringLiteral("0.2.0"));
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("A2UI 1.0 desktop gallery and message replay"));
    parser.addHelpOption(); parser.addVersionOption();
    parser.addOptions({
        {{QStringLiteral("examples")}, QStringLiteral("Sample directory"), QStringLiteral("DIR")},
        {{QStringLiteral("replay")}, QStringLiteral("Replay a JSON file (auto-play unless --step is set)"), QStringLiteral("FILE")},
        {{QStringLiteral("step")}, QStringLiteral("Process exactly N messages"), QStringLiteral("N")},
        {{QStringLiteral("screenshot")}, QStringLiteral("Render to PNG and exit; errors and QML warnings fail"), QStringLiteral("OUT.png")},
        {{QStringLiteral("list")}, QStringLiteral("List available samples and exit")},
        {{QStringLiteral("dump-catalog")}, QStringLiteral("Emit the generated sample HMI catalog and exit")},
        {{QStringLiteral("dark")}, QStringLiteral("Use dark appearance")},
        {{QStringLiteral("light")}, QStringLiteral("Use light appearance")},
        {{QStringLiteral("stdio")}, QStringLiteral("Live JSONL agent on stdin/stdout")},
        {{QStringLiteral("ws")}, QStringLiteral("Live WebSocket agent"), QStringLiteral("URL")},
        {{QStringLiteral("a2a")}, QStringLiteral("A2A agent card URL or origin"), QStringLiteral("URL")},
        {{QStringLiteral("a2a-offer-ui")}, QStringLiteral("Offer A2UI 1.0 even when the agent card does not advertise it")},
        {{QStringLiteral("a2a-loopback")}, QStringLiteral("Allow credential-free loopback HTTP for A2A")},
        {{QStringLiteral("prompt")}, QStringLiteral("Initial A2A message"), QStringLiteral("TEXT"), QStringLiteral("Hello")},
        {{QStringLiteral("size")}, QStringLiteral("Window size (default 1280x800)"), QStringLiteral("WxH")}
    });
#ifdef A2UI_VIEWER_GRAPHS
    parser.addOption({QStringLiteral("graphs"), QStringLiteral("Draw Data charts with Qt Graphs")});
#endif
    parser.addOption({QStringLiteral("viewport"), QStringLiteral("Preview width: Full, Phone, Tablet or HMI"), QStringLiteral("NAME"), QStringLiteral("Full")});
    parser.addOption({QStringLiteral("palette"), QStringLiteral("Surface palette as a JSON object of Qt color roles"), QStringLiteral("FILE")});
#if A2UI_HAS_MCP
    addViewerMcpOptions(parser);
#endif
    parser.process(app);
    QFontInfo(QFont(QStringLiteral("Sans Serif"))).family();
    const auto fail = [](const QString &message) { QTextStream(stderr) << message << '\n'; return 2; };
    bool mcpEnabled=false;
#if A2UI_HAS_MCP
    ViewerMcpOptions mcpOptions;
    try {mcpOptions=parseViewerMcpOptions(parser,qgetenv("A2UI_MCP_BEARER_TOKEN"));mcpEnabled=mcpOptions.enabled;}
    catch (const a2ui::A2uiError &error) {return fail(error.info().message);}
#endif
    const bool live = mcpEnabled || parser.isSet(QStringLiteral("stdio")) || parser.isSet(QStringLiteral("ws")) || parser.isSet(QStringLiteral("a2a"));
    if (live && (parser.isSet(QStringLiteral("replay")) || parser.isSet(QStringLiteral("step"))
        || parser.isSet(QStringLiteral("screenshot")) || parser.isSet(QStringLiteral("list"))))
        return fail(QStringLiteral("Live transport cannot be combined with replay/step/screenshot/list"));
    const int liveModes = int(parser.isSet(QStringLiteral("stdio"))) + int(parser.isSet(QStringLiteral("ws"))) + int(parser.isSet(QStringLiteral("a2a")));
    if (liveModes > 1) return fail(QStringLiteral("Choose one of --stdio, --ws or --a2a"));
    if (parser.isSet(QStringLiteral("dump-catalog"))) {
        try { QTextStream(stdout) << QJsonDocument(catalogsample::document()).toJson(QJsonDocument::Indented); return 0; }
        catch (const std::exception &error) { return fail(QString::fromUtf8(error.what())); }
    }
    if (parser.isSet(QStringLiteral("dark")) && parser.isSet(QStringLiteral("light"))) return fail(QStringLiteral("Choose --dark or --light"));
    const QMap<QString, int> viewports{{QStringLiteral("Full"), 0}, {QStringLiteral("Phone"), 390},
        {QStringLiteral("Tablet"), 768}, {QStringLiteral("HMI"), 1024}};
    const auto viewport = parser.value(QStringLiteral("viewport"));
    if (!viewports.contains(viewport)) return fail(QStringLiteral("--viewport requires Full, Phone, Tablet or HMI"));
    QMap<QString, QColor> paletteRoles;
    if (parser.isSet(QStringLiteral("palette"))) {
        QFile file(parser.value(QStringLiteral("palette")));
        if (!file.open(QIODevice::ReadOnly) || file.size() > 16384) return fail(QStringLiteral("Cannot read palette file"));
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(file.readAll(), &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) return fail(QStringLiteral("Palette must be a JSON object"));
        QPalette colors = QGuiApplication::palette();
        const auto roles = QMetaEnum::fromType<QPalette::ColorRole>();
        const auto object = document.object();
        for (auto it = object.begin(); it != object.end(); ++it) {
            auto name = it.key();
            if (name.isEmpty()) return fail(QStringLiteral("Empty palette role"));
            name[0] = name[0].toUpper();
            const int role = roles.keyToValue(name.toLatin1().constData());
            const QColor color(it.value().toString());
            if (role < 0 || role >= QPalette::NColorRoles || role == QPalette::NoRole || !color.isValid())
                return fail(QStringLiteral("Unknown palette role or invalid color: ") + it.key());
            colors.setColor(QPalette::ColorRole(role), color);
            paletteRoles.insert(it.key(), color);
        }
        QGuiApplication::setPalette(colors);
    }
    int steps = -1;
    if (parser.isSet(QStringLiteral("step"))) {
        bool valid = false; steps = parser.value(QStringLiteral("step")).toInt(&valid);
        if (!valid || steps < 0) return fail(QStringLiteral("--step requires a nonnegative integer"));
    }
    int width = 1280, height = 800;
    if (parser.isSet(QStringLiteral("size"))) {
        const auto size = QRegularExpression(QStringLiteral("^(\\d+)x(\\d+)$")).match(parser.value(QStringLiteral("size")));
        if (!size.hasMatch()) return fail(QStringLiteral("--size requires WxH"));
        width = size.captured(1).toInt(); height = size.captured(2).toInt();
        if (width < 640 || height < 480 || width > 8192 || height > 8192) return fail(QStringLiteral("--size must be between 640x480 and 8192x8192"));
    }
    a2ui::transport::StdioDevice stdio;
    std::unique_ptr<a2ui::transport::Transport> transport;
    auto engineOwner = std::make_unique<QQmlApplicationEngine>();
    auto &engine = *engineOwner;
    ViewerSession session; // Destroy sessions before their transports and endpoints.
    std::unique_ptr<ViewerSession> mcpSidecar;
#if A2UI_HAS_MCP
    if (mcpOptions.publishedCatalog && parser.isSet(QStringLiteral("a2a")))
        session.enablePublishedMcpCatalog();
#endif
    session.addCatalog(a2ui::Catalog(a2ui::CatalogApi::fromJson(catalogsample::document())));
#ifdef A2UI_VIEWER_DATA
    session.addCatalog(a2ui::quick::A2uiDataCatalog::createCatalog(&engine));
#endif
#ifdef A2UI_VIEWER_GRAPHS
    if (parser.isSet(QStringLiteral("graphs"))) a2ui::quick::registerDataGraphs(&engine);
#endif
    const auto examples = parser.isSet(QStringLiteral("examples")) ? parser.value(QStringLiteral("examples")) : discoverExamples();
    if ((!QDir(examples).exists() || examples.isEmpty()) && !mcpEnabled) return fail(QStringLiteral("Examples directory not found; use --examples DIR"));
    if (!examples.isEmpty() && QDir(examples).exists()) session.discoverExamples(examples);
    if (parser.isSet(QStringLiteral("list"))) {
        const auto *samples = session.samples();
        QTextStream output(stdout);
        for (int row = 0; row < samples->rowCount(); ++row)
            output << samples->data(samples->index(row, 0), ViewerRecords::Title).toString() << '\t'
                   << samples->data(samples->index(row, 0), ViewerRecords::Source).toString() << '\n';
        return 0;
    }
    const QString replay = parser.isSet(QStringLiteral("replay")) ? parser.value(QStringLiteral("replay"))
        : session.samples()->data(session.samples()->index(0, 0), ViewerRecords::Source).toString();
    if (!live && replay.isEmpty()) return fail(QStringLiteral("No examples found in: ") + examples);
    if (!live && !session.loadFile(replay)) return fail(QStringLiteral("Could not load replay: ") + replay);
    if (parser.isSet(QStringLiteral("stdio"))) {
        if (!stdio.start()) return fail(QStringLiteral("Could not open asynchronous stdio"));
        auto jsonl = std::make_unique<a2ui::transport::JsonlTransport>(&stdio, &stdio);
        session.connectTransport(*jsonl);
        QTimer::singleShot(0, jsonl.get(), &a2ui::transport::JsonlTransport::start);
        transport = std::move(jsonl);
    }
    if (parser.isSet(QStringLiteral("ws"))) {
#if A2UI_HAS_WEBSOCKETS
        auto socket = std::make_unique<a2ui::transport::WebSocketTransport>();
        session.connectTransport(*socket);
        if (!socket->open(QUrl(parser.value(QStringLiteral("ws"))))) return fail(QStringLiteral("Could not open WebSocket"));
        transport = std::move(socket);
#else
        return fail(QStringLiteral("QtWebSockets is unavailable in this build"));
#endif
    }
    if (parser.isSet(QStringLiteral("a2a"))) {
#if A2UI_HAS_A2A
        a2ui::a2a::Options options;
        // Task snapshots may repeat an app payload in history and status.
        options.limits.jsonBytes = options.limits.eventBytes;
        options.cardUrl = QUrl(parser.value(QStringLiteral("a2a")), QUrl::StrictMode);
        if (options.cardUrl.path().isEmpty() || options.cardUrl.path() == QLatin1String("/"))
            options.cardUrl.setPath(QStringLiteral("/.well-known/agent-card.json"));
        options.allowLoopbackHttp = parser.isSet(QStringLiteral("a2a-loopback"));
        options.offerUnadvertisedA2ui = parser.isSet(QStringLiteral("a2a-offer-ui"));
        const auto token = qgetenv("A2UI_A2A_BEARER_TOKEN");
        if (!token.isEmpty()) options.bearerToken = [token](const QUrl &) { return token; };
        session.connectA2a(std::move(options), parser.value(QStringLiteral("prompt")));
#else
        return fail(QStringLiteral("A2A support requires A2UI_WITH_A2A=ON"));
#endif
    }
#if A2UI_HAS_MCP
    if (mcpEnabled) {
        if (parser.isSet(QStringLiteral("a2a"))) {
            mcpSidecar=std::make_unique<ViewerSession>();
            mcpSidecar->connectMcp(std::move(mcpOptions));
            session.setSidecar(mcpSidecar.get());
        } else session.connectMcp(std::move(mcpOptions));
    }
#endif
    qmlRegisterType<JsonLines>("A2uiViewer.Models", 1, 0, "JsonLines");
    qmlRegisterUncreatableType<a2ui::SurfaceModel>("A2uiViewer.Models", 1, 0, "SurfaceModel", QStringLiteral("Owned by ViewerSession"));
    int qmlWarnings = 0;
    bool screenshotSaved = false;
    int renderedGraphs = 0;
    engine.addImportPath(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../../qml")));
#if A2UI_HAS_MCP
    const auto publishedMcp = mcpSidecar ? mcpSidecar->publishedMcpCatalog() : session.publishedMcpCatalog();
    prepareViewerIntegration(engine, publishedMcp ? &*publishedMcp : nullptr);
#else
    prepareViewerIntegration(engine);
#endif
    engine.rootContext()->setContextProperty(QStringLiteral("viewerSession"), &session);
    engine.rootContext()->setContextProperty(QStringLiteral("initialViewportWidth"), viewports.value(viewport));
    engine.rootContext()->setContextProperty(QStringLiteral("initialWidth"), width);
    engine.rootContext()->setContextProperty(QStringLiteral("initialHeight"), height);
    engine.rootContext()->setContextProperty(QStringLiteral("initialAppearance"), parser.isSet(QStringLiteral("dark")) ? 2 : parser.isSet(QStringLiteral("light")) ? 1 : 0);
    engine.rootContext()->setContextProperty(QStringLiteral("integratedSurface"), viewerHasRealSurface);
    QObject::connect(&engine, &QQmlEngine::warnings, &app, [&](const QList<QQmlError> &warnings) {
        qmlWarnings += int(warnings.size());
        for (const auto &warning : warnings) session.reportViewerError(QStringLiteral("QML"), warning.toString());
    });
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreated, &session, [&session](QObject *object) {
        if (!object) return;
        for (auto *surface : object->findChildren<a2ui::quick::A2uiSurface *>())
            QObject::connect(surface, &a2ui::quick::A2uiSurface::mountFailed, &session, [&session](const QString &message) {
                session.reportViewerError(QStringLiteral("Surface"), message);
            });
    });
    engine.loadFromModule(QStringLiteral("A2uiViewer"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty()) return 1;
    if (!paletteRoles.isEmpty()) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        int surfaces = 0;
        if (!window || !applySurfacePalette(window->contentItem(), paletteRoles, engine, surfaces) || !surfaces)
            return fail(QStringLiteral("Could not apply the surface palette"));
    }
    if (steps >= 0) session.advance(steps);
    else if (parser.isSet(QStringLiteral("screenshot"))) session.advance(session.total());
    else session.play();
    if (parser.isSet(QStringLiteral("screenshot"))) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        if (!window) return fail(QStringLiteral("Gallery did not create a window"));
        // Allow Controls layout, font loading and the software renderer to settle.
        QTimer::singleShot(450, &app, [&, window] {
            const QImage image = window->grabWindow();
            renderedGraphs = graphsViews(window->contentItem());
            screenshotSaved = !image.isNull() && image.save(parser.value(QStringLiteral("screenshot")), "PNG");
            app.exit(screenshotSaved ? 0 : 1);
        });
    }
#if A2UI_HAS_MCP
    std::unique_ptr<QObject> mcpShutdown;
    if (mcpEnabled) mcpShutdown = coordinateViewerMcpShutdown(app, session, mcpSidecar.get());
#endif
    const int result = app.exec();
    engineOwner.reset(); // Include teardown warnings in screenshot mode's verdict.
    if (parser.isSet(QStringLiteral("screenshot"))) {
        QTextStream(stdout) << "screenshot=" << (screenshotSaved ? "saved" : "failed") << " processed=" << session.processed()
            << '/' << session.total() << " errors=" << session.errorCount() << " qmlWarnings=" << qmlWarnings
            << " graphsViews=" << renderedGraphs << " viewport=" << viewports.value(viewport)
            << " integration=" << (viewerHasRealSurface ? "real" : "stand-in") << '\n';
        // Preserve full diagnostics in batch screenshot evidence, including the
        // offending component/path. A count alone cannot distinguish causes.
        auto *records = session.errors();
        for (int row = 0; row < records->rowCount(); ++row)
            QTextStream(stdout) << "diagnostic=" << QString::fromUtf8(QJsonDocument::fromVariant(QVariantMap{
                {QStringLiteral("origin"), records->data(records->index(row, 0), ViewerRecords::Title)},
                {QStringLiteral("detail"), records->data(records->index(row, 0), ViewerRecords::Detail)}}).toJson(QJsonDocument::Compact)) << '\n';
        return result == 0 && screenshotSaved && session.errorCount() == 0 && qmlWarnings == 0 && viewerHasRealSurface ? 0 : 1;
    }
    return result;
}
