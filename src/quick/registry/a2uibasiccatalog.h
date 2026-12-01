// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "implementationregistry.h"

namespace a2ui::quick {
class A2UIQUICK_EXPORT A2uiBasicCatalog {
public:
    /// Installs all Basic mappings atomically on the GUI thread, before mounting.
    /// Existing entries with the Basic schema are kept, so host overrides survive and
    /// several processors can share an engine. An entry with a different schema throws
    /// A2uiCatalogError without any changes.
    static Catalog createCatalog(ImplementationRegistry &registry, QString id = {});
    static Catalog createCatalog(QQmlEngine *engine, QString id = {});
};
}
