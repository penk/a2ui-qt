// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "nativefunctions.h"
#include <QJsonArray>
namespace a2ui::mcp::detail {
QJsonObject dynamicValueSchema() { return {{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/DynamicValue")}}; }
QJsonObject dynamicStringSchema() { return {{QStringLiteral("$ref"), QStringLiteral("common_types.json#/$defs/DynamicString")}}; }
QJsonObject functionSchema(QJsonObject properties, QStringList required)
{
    return {{QStringLiteral("returnType"),QStringLiteral("any")},
        {QStringLiteral("allowedCallers"),QStringLiteral("rendererOnly")},
        {QStringLiteral("parameters"),QJsonObject{{QStringLiteral("type"),QStringLiteral("object")},
            {QStringLiteral("properties"),properties},{QStringLiteral("required"),QJsonArray::fromStringList(required)},
            {QStringLiteral("additionalProperties"),false}}}};
}
QJsonObject nativeFunctionSchemas() { return {}; }
QMap<QString, FunctionImplementation> nativeFunctionImplementations() { return {}; }
}
