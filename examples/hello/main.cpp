// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/messageprocessor.h>
#include <quick/registry/a2uibasiccatalog.h>

#include <cstdlib>
#include <QGuiApplication>
#include <QQmlApplicationEngine>

using namespace a2ui;

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QQmlApplicationEngine engine;

    MessageProcessor processor({quick::A2uiBasicCatalog::createCatalog(&engine)});
    processor.setOutboundListener([](const QJsonObject &message) {
        qInfo() << message; // send this back to your agent
    });

    // Normally these bytes come from your agent.
    processor.processBytes(R"([
      {"version": "1.0", "createSurface": {
        "surfaceId": "hello",
        "catalogId": "https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json",
        "components": [
          {"id": "root", "component": "Column", "children": ["title", "button"]},
          {"id": "title", "component": "Text", "text": "## Hello from an agent"},
          {"id": "button", "component": "Button", "child": "label",
           "action": {"event": {"name": "hello"}}},
          {"id": "label", "component": "Text", "text": "Say hello back"}]}}
    ])");

    engine.setInitialProperties({{"surface", QVariant::fromValue(processor.model().surface(u"hello"))}});
    engine.loadFromModule("HelloModule", "Main");
    if (engine.rootObjects().isEmpty()) return EXIT_FAILURE;
    return app.exec();
}
