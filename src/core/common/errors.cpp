// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "errors.h"
#include <cmath>
namespace a2ui {
A2uiError::A2uiError(QString message, QString category, QString code)
    : A2uiError(A2uiErrorInfo{std::move(category), std::move(code), std::move(message), {}, {}, {}, {}}) {}
A2uiError::A2uiError(A2uiErrorInfo info) : m_info(std::move(info)), m_what(m_info.message.toUtf8()) {}
const char *A2uiError::what() const noexcept { return m_what.constData(); }
QJsonValue jsonNumber(double value)
{
    if (!std::isfinite(value))
        throw A2uiDataError(QStringLiteral("JSON number must be finite"));
    return QJsonValue(value == 0 ? 0.0 : value);
}
}
