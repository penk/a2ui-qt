// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicore_export.h>
#include <QtCore/QStringView>
namespace a2ui {
A2UICORE_EXPORT bool isIdentifier(QStringView text);
A2UICORE_EXPORT bool isXidContinue(char32_t point);
}
