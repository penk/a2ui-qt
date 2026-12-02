// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/messageprocessor.h>
#include <quick/registry/a2uidatacatalog.h>
#include <quick/surface/a2uisurface.h>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QQuickWindow>
#include <functional>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QQmlEngine engine;
    auto catalog = a2ui::quick::A2uiDataCatalog::createCatalog(&engine);
    a2ui::MessageProcessor processor({catalog});
    const auto error = processor.tryProcessBytes(R"({"version":"1.0","createSurface":{
        "surfaceId":"s","catalogId":"urn:a2ui-qt:data:1","components":[{
        "id":"root","component":"LineChart","series":[{"name":"Power","points":[{"x":0,"y":1},{"x":1,"y":2}]}]}]}})");
    if (error) return 1;
    QQuickWindow window;
    window.resize(400, 300);
    a2ui::quick::A2uiSurface surface(window.contentItem());
    bool failed = false;
    QObject::connect(&surface, &a2ui::quick::A2uiSurface::mountFailed, &app, [&failed] { failed = true; });
    surface.setSize(QSizeF(400, 300));
    surface.setEngine(&engine);
    surface.setSurface(processor.model().surface(u"s"));
    window.show();
    for (int i = 0; i < 4; ++i) app.processEvents();
    bool found = false;
    std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        if (item->objectName() == QLatin1String("a2ui.s.root") && item->property("kind") == QLatin1String("line")) found = true;
        for (auto *child : item->childItems()) walk(child);
    };
    walk(&surface);
    if (!surface.ready() || failed || !found) return 2;
    surface.setSurface(nullptr);
    return 0;
}
