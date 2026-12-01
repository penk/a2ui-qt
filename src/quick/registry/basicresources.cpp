// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "basicresources.h"
#include <QResource>

// Resource entry points must be declared in the global namespace.
static void initializeResources()
{
    Q_INIT_RESOURCE(A2uiBasic_raw_qml_0);
}

void a2ui::quick::initializeBasicResources()
{
    // Keep the resource library in the ELF dependency graph with --as-needed,
    // and pull its resource object into static links as well. Registration uses
    // qrc URLs before the engine has imported the Basic QML module.
    static const bool initialized = [] { initializeResources(); return true; }();
    Q_UNUSED(initialized);
}
