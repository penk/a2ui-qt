// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicore_export.h>
#include <QStringView>
namespace a2ui {
// Parser, static analysis and translation share one AST. Throws A2uiExpressionError.
A2UICORE_EXPORT bool regexMatches(QStringView pattern, QStringView value);
}
