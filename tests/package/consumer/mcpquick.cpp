// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <mcp/mcpuibinding.h>
#include <quick/registry/mcpappnotice.h>
#include <quick/registry/implementationregistry.h>
#include <quick/surface/a2uisurface.h>
#include <QElapsedTimer>
#include <QFontInfo>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QQuickWindow>
#include <functional>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QFontInfo(QFont(QStringLiteral("Sans Serif"))).family();
    QQmlEngine engine;
    int warnings = 0;
    QObject::connect(&engine, &QQmlEngine::warnings, &app, [&] { ++warnings; });
    a2ui::MessageProcessor processor;
    a2ui::mcp::McpUiBinding binding(processor);
    const auto catalog = binding.createPublishedCatalog();
    processor.addCatalog(catalog);
    a2ui::quick::ImplementationRegistry::forEngine(&engine).registerComponent(catalog.api().id(),
        {catalog.api().components().value(QStringLiteral("McpApp")), a2ui::quick::mcpAppNoticeUrl(), {}});
    const auto error = processor.tryProcessBytes(R"({"version":"1.0","createSurface":{
        "surfaceId":"s","catalogId":"https://a2ui.org/specification/v1_0/catalogs/mcp/catalog.json",
        "components":[{"id":"root","component":"McpApp","title":"Installed notice","htmlContent":"<script>bad()</script>"}]}})");
    if (error) return 1;
    QQuickWindow window;
    window.resize(400, 300);
    a2ui::quick::A2uiSurface surface(window.contentItem());
    surface.setSize(QSizeF(400, 300));
    surface.setEngine(&engine);
    surface.setSurface(processor.model().surface(u"s"));
    window.show();
    bool found = false;
    QElapsedTimer elapsed;
    elapsed.start();
    while (!found && elapsed.elapsed() < 5000) {
        app.processEvents();
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            if (item->objectName() == QLatin1String("mcpAppUnsupportedNotice")
                && item->property("text") == QLatin1String("This tool provides a web app that this client cannot display")) found = true;
            for (auto *child : item->childItems()) walk(child);
        };
        walk(&surface);
    }
    const bool ready = surface.ready();
    surface.setSurface(nullptr);
    return found && ready && !warnings && processor.model().surface(u"s")->subscriptionStats().total() == 0 ? 0 : 2;
}
