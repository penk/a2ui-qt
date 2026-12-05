// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
// Private, bounded JMESPath 2015 evaluator. Not an installed API.
#include <a2uimcp_export.h>
#include <core/common/errors.h>

namespace a2ui::mcp::detail {
struct JmespathLimits {
    qsizetype expressionUnits = 16384;
    qsizetype parserDepth = 256;
    qsizetype astNodes = 4096;
    qsizetype evaluationDepth = 256;
    qsizetype fuel = 1000000;
    qsizetype valueDepth = 128;
    qsizetype valueNodes = 65536;
    qsizetype valueBytes = 1024 * 1024;
    qsizetype collectionItems = 16384;
    qsizetype allocatedNodes = 262144;
    qsizetype allocatedBytes = 8 * 1024 * 1024;
};
struct JmespathStats {
    qsizetype steps = 0, nodes = 0, bytes = 0;
};
class A2UIMCP_EXPORT JmespathError : public A2uiExpressionError {
public:
    enum Code { Syntax, InvalidType, InvalidArity, InvalidValue, UnknownFunction, Budget };
    JmespathError(Code code, QString reason)
        : A2uiExpressionError(std::move(reason))
        , code(code)
    {
    }
    const Code code;
};
A2UIMCP_EXPORT QJsonValue searchJmespath(
    QStringView, const QJsonValue &, const JmespathLimits & = {}, JmespathStats * = nullptr);
}
