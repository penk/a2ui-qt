// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uidatagraphs_export.h>
class QQmlEngine;
namespace a2ui::quick {
/// Selects Qt Graphs for Data charts in this engine. Call before mounting.
/// Binaries using this backend fall under GPLv3 unless a commercial Qt license is used.
A2UIDATAGRAPHS_EXPORT void registerDataGraphs(QQmlEngine *engine);
}
