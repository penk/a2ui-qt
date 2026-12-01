// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <a2uicore_export.h>
#include <QtCore/QJsonValue>
#include <QtCore/QString>
#include <exception>
#include <optional>

namespace a2ui {
struct SchemaIssue { QString instancePath, schemaPath, keyword, message; bool operator==(const SchemaIssue &) const = default; };
struct A2uiErrorInfo {
    QString category, code, message;
    std::optional<QString> surfaceId, functionCallId, path;
    QList<SchemaIssue> details;
    bool operator==(const A2uiErrorInfo &) const = default;
};
class A2UICORE_EXPORT A2uiError : public std::exception {
public:
    explicit A2uiError(QString message, QString category = QStringLiteral("Error"),
                       QString code = QStringLiteral("EXECUTION_ERROR"));
    explicit A2uiError(A2uiErrorInfo info);
    const char *what() const noexcept override;
    const A2uiErrorInfo &info() const noexcept { return m_info; }
private:
    A2uiErrorInfo m_info;
    QByteArray m_what;
};
#define A2UI_ERROR(Type, Base, Category, Code) \
class A2UICORE_EXPORT Type : public Base { \
public: \
    explicit Type(A2uiErrorInfo info) : Base(std::move(info)) {} \
    explicit Type(QString message, QString category = QStringLiteral(Category), \
                  QString code = QStringLiteral(Code)) \
        : Base(std::move(message), std::move(category), std::move(code)) {} \
};
A2UI_ERROR(A2uiValidationError, A2uiError, "ValidationError", "VALIDATION_FAILED")
A2UI_ERROR(A2uiIntegrityError, A2uiValidationError, "IntegrityError", "INTEGRITY_ERROR")
A2UI_ERROR(A2uiRecursionError, A2uiValidationError, "RecursionError", "RECURSION_LIMIT_EXCEEDED")
A2UI_ERROR(A2uiCatalogError, A2uiError, "CatalogError", "CATALOG_ERROR")
A2UI_ERROR(A2uiDataError, A2uiError, "DataError", "DATA_ERROR")
A2UI_ERROR(A2uiStateError, A2uiError, "StateError", "STATE_ERROR")
A2UI_ERROR(A2uiParseError, A2uiError, "ParseError", "PARSE_ERROR")
A2UI_ERROR(A2uiExpressionError, A2uiError, "ExpressionError", "EXPRESSION_ERROR")
A2UI_ERROR(A2uiRpcError, A2uiError, "RpcError", "EXECUTION_ERROR")
#undef A2UI_ERROR
// Call BEFORE QJsonValue(double), which otherwise silently converts non-finite values to null.
A2UICORE_EXPORT QJsonValue jsonNumber(double value);
}
