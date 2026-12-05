# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

add_library(A2uiMcpQuick)
set_source_files_properties(McpAppNotice.qml PROPERTIES QT_QML_INTERNAL_TYPE TRUE)
qt_add_qml_module(A2uiMcpQuick
    OUTPUT_TARGETS A2uiMcpQuick_qml_targets
    URI A2UI.Mcp VERSION 1.0
    IMPORTS A2UI.Contract
    OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/qml/A2UI/Mcp"
    SOURCES ../../registry/mcpappnotice.cpp ../../registry/mcpappnotice.h
    QML_FILES McpAppNotice.qml)
target_link_libraries(A2uiMcpQuick PUBLIC A2uiContract Qt6::QuickControls2)
a2ui_library(A2uiMcpQuick a2uimcpquick)
include("${PROJECT_SOURCE_DIR}/cmake/A2uiQml.cmake")
a2ui_qml_link(A2uiMcpQuick McpQuick)
