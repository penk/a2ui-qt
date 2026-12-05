// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicore_export.h>
#include <QStringView>
namespace a2ui {
// Parser, static analysis and translation share one AST. Throws A2uiExpressionError.
// Nested or overlapping repeats exceeding 1024 finite paths are refused.
// Private shared translation for bounded capture functions; no raw host syntax.
A2UICORE_EXPORT QString safeRegexPattern(QStringView pattern, qsizetype maxExpansion = 0);
A2UICORE_EXPORT bool regexMatches(QStringView pattern, QStringView value);
}
