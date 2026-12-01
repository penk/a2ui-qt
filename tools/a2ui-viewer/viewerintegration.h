// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <quick/policy/a2uihost.h>
#include <quick/registry/a2uibasiccatalog.h>
#include <catalogsample.h>

// The single integration seam for the gallery's renderer. The session owns the
// executable Core catalog; this registers the matching native implementations.
inline void prepareViewerIntegration(QQmlEngine &engine)
{
    auto *host = new a2ui::quick::A2uiHost(&engine);
    host->configure(&engine); // Empty allowlist: remote content and media denied.
    a2ui::quick::A2uiBasicCatalog::createCatalog(&engine);
    catalogsample::install(&engine);
}
inline constexpr bool viewerHasRealSurface = true;
