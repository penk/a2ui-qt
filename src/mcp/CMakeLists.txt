# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

find_package(Qt6 6.8 REQUIRED COMPONENTS Network)
add_library(A2uiMcp jmespath.cpp jmespath.h schema.cpp schema.h types.cpp types.h codec.cpp codec.h ledger.cpp ledger.h
    mcptransport.h mcpclient.cpp mcpclient.h
    mcpuibinding.cpp mcpuibinding.h publishedcatalog.cpp bindingaccess.h nativefunctions.cpp nativefunctions.h
    framing.cpp framing.h stdiotransport.cpp stdiotransport.h stdioaccess.h
    sse.cpp sse.h httptransport.cpp httptransport.h)
target_compile_definitions(A2uiMcp PRIVATE A2UI_MCP_VERSION="${PROJECT_VERSION}")
target_link_libraries(A2uiMcp PUBLIC A2uiCore Qt6::Core)
target_link_libraries(A2uiMcp PRIVATE Qt6::Network)
a2ui_library(A2uiMcp a2uimcp)
qt_add_resources(A2uiMcp a2ui_mcp_catalog
    OUTPUT_TARGETS mcp_resource_targets
    PREFIX "/a2ui/mcp"
    BASE "${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/mcp/v1"
    FILES "${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/mcp/v1/catalog.json")
set_property(GLOBAL PROPERTY A2uiMcp_qml_targets "${mcp_resource_targets}")
