// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "cockpithost.h"
#include <QCommandLineParser>
#include <QDir>
#include <QGuiApplication>
#include <QFont>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTextStream>
#include <QTimer>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    app.setFont(QFont(QStringLiteral("Helvetica Neue"), 13));
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    app.setApplicationName(QStringLiteral("a2ui-cockpit"));
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOptions({
        {{QStringLiteral("driving")}, QStringLiteral("Start with agent UI withdrawn")},
        {{QStringLiteral("dark")}, QStringLiteral("Dark appearance (default)")},
        {{QStringLiteral("light")}, QStringLiteral("Light appearance")},
        {{QStringLiteral("ws")}, QStringLiteral("Connect to an agent with the a2ui-qt/1 binding"), QStringLiteral("URL")},
        {{QStringLiteral("screenshot")}, QStringLiteral("Save 1280x720 PNG and exit"), QStringLiteral("OUT.png")}
    });
    parser.process(app);
    if (parser.isSet(QStringLiteral("dark")) && parser.isSet(QStringLiteral("light"))) return 2;
    int warnings = 0;
    QQmlApplicationEngine engine;
    engine.addImportPath(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../../qml")));
    CockpitHost host(&engine);
    host.setDriving(parser.isSet(QStringLiteral("driving")));
    engine.rootContext()->setContextProperty(QStringLiteral("cockpit"), &host);
    engine.rootContext()->setContextProperty(QStringLiteral("initialDark"), !parser.isSet(QStringLiteral("light")));
    QObject::connect(&engine, &QQmlEngine::warnings, &app, [&](const auto &errors) { warnings += errors.size(); });
    engine.loadFromModule(QStringLiteral("A2uiCockpit"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty()) return 1;
    if (parser.isSet(QStringLiteral("ws"))) {
        if (!host.startWebSocket(QUrl(parser.value(QStringLiteral("ws"))))) return 2;
    } else host.startOffline();
    bool saved = false;
    if (parser.isSet(QStringLiteral("screenshot"))) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QTimer::singleShot(900, &app, [&, window] {
            const auto image = window->grabWindow();
            saved = !image.isNull() && image.save(parser.value(QStringLiteral("screenshot")));
            app.quit();
        });
    }
    const int result = app.exec();
    // Unmount QML while host objects are still alive.
    const auto roots = engine.rootObjects();
    for (auto *root : roots) delete root;
    host.stop();
    if (parser.isSet(QStringLiteral("screenshot"))) {
        QTextStream(stdout) << "screenshot=" << (saved ? "saved" : "failed") << " qmlWarnings=" << warnings
            << " unexpectedErrors=" << host.unexpectedErrors() << '\n';
        return result == 0 && saved && warnings == 0 && host.unexpectedErrors() == 0 ? 0 : 1;
    }
    return result;
}
