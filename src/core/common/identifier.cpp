// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "identifier.h"
#include <QtCore/QRegularExpression>
namespace a2ui {
static const QRegularExpression &identifierPattern()
{
    static const QRegularExpression pattern(QStringLiteral("\\A[\\p{XID_Start}_][\\p{XID_Continue}]*\\z"), QRegularExpression::UseUnicodePropertiesOption);
    return pattern;
}
bool isIdentifier(QStringView text) { return identifierPattern().matchView(text).hasMatch(); }
bool isXidContinue(char32_t point)
{
    static const QRegularExpression pattern(QStringLiteral("\\A\\p{XID_Continue}\\z"), QRegularExpression::UseUnicodePropertiesOption);
    const auto text = QString::fromUcs4(&point, 1);
    return pattern.match(text).hasMatch();
}
}
