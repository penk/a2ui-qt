// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "implementationregistry.h"
#include <a2uidata_export.h>

namespace a2ui::quick {
class A2UIDATA_EXPORT A2uiDataCatalog
{
public:
    /// Registers Data components atomically before mounting, preserving compatible host mappings.
    static Catalog createCatalog(ImplementationRegistry &registry);
    static Catalog createCatalog(QQmlEngine *engine);
};
}
