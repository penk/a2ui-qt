// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "harness.h"
namespace conformance {
void registerNodeHandlers(Registry &);
// Used unchanged by upstream v1.0 cases and our explicitly labelled v1.0 ports.
Outcome runNodeCase(const Case &, const QString &fixtureRoot, const QString &upstreamRoot);
}
