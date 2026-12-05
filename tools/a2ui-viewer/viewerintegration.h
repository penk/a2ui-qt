// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <quick/policy/a2uihost.h>
#include <quick/registry/a2uibasiccatalog.h>
#include <catalogsample.h>
#if A2UI_HAS_MCP
#include <quick/registry/mcpappnotice.h>
#endif

// The single integration seam for the gallery's renderer. The session owns the
// executable Core catalog; this registers the matching native implementations.
inline void prepareViewerIntegration(QQmlEngine &engine, const a2ui::Catalog *publishedMcp = nullptr)
{
    auto *host = new a2ui::quick::A2uiHost(&engine);
    host->configure(&engine); // Empty allowlist: remote content and media denied.
    a2ui::quick::A2uiBasicCatalog::createCatalog(&engine);
    catalogsample::install(&engine);
#if A2UI_HAS_MCP
    if (publishedMcp)
        a2ui::quick::ImplementationRegistry::forEngine(&engine).registerComponent(
            publishedMcp->api().id(), {publishedMcp->api().components().value(QStringLiteral("McpApp")),
                a2ui::quick::mcpAppNoticeUrl(), {}});
#else
    Q_UNUSED(publishedMcp);
#endif
}
inline constexpr bool viewerHasRealSurface = true;

#if A2UI_HAS_MCP
#include "viewersession.h"
#include <QGuiApplication>
#include <QTimer>

// Keep the event loop running through bounded stdio cleanup before normal exit.
// The returned context disconnects before the sessions leave scope.
inline std::unique_ptr<QObject> coordinateViewerMcpShutdown(QGuiApplication &app,
    ViewerSession &session, ViewerSession *sidecar = nullptr)
{
    auto context = std::make_unique<QObject>();
    struct State { bool closing = false, scheduled = false; };
    auto state = std::make_shared<State>();
    const QPointer<ViewerSession> primary(&session), secondary(sidecar);
    const auto pending = [primary, secondary] {
        return (primary && primary->mcpStopping()) || (secondary && secondary->mcpStopping());
    };
    const auto finish = [&app, owner = context.get(), state, pending] {
        if (!state->closing || state->scheduled || pending()) return;
        state->scheduled = true;
        QTimer::singleShot(0, owner, [&app, state, pending] {
            state->scheduled = false;
            if (pending()) return;
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            app.quit();
        });
    };
    app.setQuitOnLastWindowClosed(false);
    QObject::connect(&app, &QGuiApplication::lastWindowClosed, context.get(), [primary, secondary, state, finish] {
        state->closing = true;
        if (primary) primary->closeMcp();
        if (secondary) secondary->closeMcp();
        finish();
    });
    QObject::connect(&session, &ViewerSession::connectionStatusChanged, context.get(), finish);
    if (sidecar) QObject::connect(sidecar, &ViewerSession::connectionStatusChanged, context.get(), finish);
    return context;
}
#endif
