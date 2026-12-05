// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "mcpuibinding.h"
#include <QFile>
#include <QJsonDocument>
#include <QResource>

static void initializeMcpCatalogResources() { Q_INIT_RESOURCE(a2ui_mcp_catalog); }

namespace a2ui::mcp {
Catalog McpUiBinding::createPublishedCatalog() const
{
    static const bool initialized = [] {
        initializeMcpCatalogResources();
        return true;
    }();
    Q_UNUSED(initialized);
    QFile file(QStringLiteral(":/a2ui/mcp/catalog.json"));
    if (!file.open(QIODevice::ReadOnly))
        throw A2uiCatalogError(QStringLiteral("Cannot load the published MCP catalog"));
    auto document = QJsonDocument::fromJson(file.readAll()).object();
    // Keep the published wire signatures and describe the host's fixed notice.
    document.insert(
        QStringLiteral("description"), QStringLiteral("MCP functions with an unsupported web-app notice"));
    auto components = document.value(QStringLiteral("components")).toObject();
    auto app = components.value(QStringLiteral("McpApp")).toObject();
    app.insert(QStringLiteral("description"),
        QStringLiteral("Fixed unsupported notice; optional title is plain text"));
    components.insert(QStringLiteral("McpApp"), app);
    document.insert(QStringLiteral("components"), components);
    const auto api = CatalogApi::fromJson(document);
    const auto native = createCatalog();
    if (api.functions().size() != 5 || api.functions().keys() != native.api().functions().keys())
        throw A2uiCatalogError(QStringLiteral("The published MCP profile requires all five functions"));
    QMap<QString, FunctionImplementation> functions;
    for (const auto &name : api.functions().keys()) {
        const auto implementation = native.implementation(name);
        if (!implementation || !*implementation)
            throw A2uiCatalogError(QStringLiteral("Missing published MCP function implementation"));
        functions.insert(name, *implementation);
    }
    return Catalog(api, std::move(functions));
}
}
