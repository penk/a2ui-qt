// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "schema_internal.h"
#include <QDateTime>

namespace a2ui::schema {
bool assertFormat(QStringView format, QStringView text)
{
    // The default 2020-12 format vocabulary is annotation-only. This opt-in
    // matches the API's established date-time/regex use; unsupported assertion
    // formats refuse explicitly instead of silently accepting an unknown check.
    if (format == QLatin1String("date-time"))
        return QDateTime::fromString(text.toString(), Qt::ISODateWithMs).isValid();
    if (format == QLatin1String("regex")) {
        try {
            compilePattern(text);
            return true;
        } catch (const std::exception &) {
            return false;
        }
    }
    throw A2uiValidationError(QStringLiteral("Unsupported format assertion: ") + format.toString());
}
} // namespace a2ui::schema
