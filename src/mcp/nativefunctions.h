// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
// Private catalog construction shared by the binding and native data functions.
#include <core/catalog/catalog.h>
namespace a2ui { class DataContext; }
namespace a2ui::mcp { struct BindingOptions; }
namespace a2ui::mcp::detail {
QString dataTarget(const DataContext &,QStringView);
QJsonObject nativeFunctionSchemas();
QMap<QString, FunctionImplementation> nativeFunctionImplementations(const BindingOptions &);
QJsonObject functionSchema(QJsonObject properties, QStringList required);
QJsonObject dynamicValueSchema();
QJsonObject dynamicStringSchema();
}
