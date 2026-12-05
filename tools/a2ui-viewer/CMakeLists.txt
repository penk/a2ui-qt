# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

find_package(Qt6 6.8 REQUIRED GLOBAL COMPONENTS QuickControls2 Network)
add_library(a2ui-viewer-session STATIC viewersession.cpp viewersession.h jsonlines.cpp jsonlines.h)
target_link_libraries(a2ui-viewer-session PUBLIC A2uiCore A2uiTransport Qt6::Qml)
a2ui_target_defaults(a2ui-viewer-session)
qt_add_executable(a2ui-viewer main.cpp viewerintegration.h)
qt_add_qml_module(a2ui-viewer URI A2uiViewer VERSION 1.0
    QML_FILES Main.qml JsonPane.qml)
target_link_libraries(a2ui-viewer PRIVATE a2ui-viewer-session A2uiQuick A2uiBasic Qt6::QuickControls2 Qt6::Network)
target_link_libraries(a2ui-viewer PRIVATE A2uiSampleCatalog)
target_compile_definitions(a2ui-viewer PRIVATE "$<$<CONFIG:Debug>:QT_QML_DEBUG>"
    A2UI_VIEWER_SOURCE_ROOT="${PROJECT_SOURCE_DIR}")
a2ui_target_defaults(a2ui-viewer)

if(A2UI_WITH_A2A)
    target_link_libraries(a2ui-viewer-session PUBLIC A2uiA2a)
    target_compile_definitions(a2ui-viewer-session PUBLIC A2UI_HAS_A2A=1)
else()
    target_compile_definitions(a2ui-viewer-session PUBLIC A2UI_HAS_A2A=0)
endif()
if(TARGET A2uiData)
    target_link_libraries(a2ui-viewer PRIVATE A2uiData)
    target_compile_definitions(a2ui-viewer PRIVATE A2UI_VIEWER_DATA=1)
endif()

if(TARGET A2uiDataGraphs)
    target_link_libraries(a2ui-viewer PRIVATE A2uiDataGraphs)
    target_compile_definitions(a2ui-viewer PRIVATE A2UI_VIEWER_GRAPHS=1)
endif()

if(A2UI_WITH_MCP)
    target_link_libraries(a2ui-viewer PRIVATE A2uiMcpQuick)
    target_sources(a2ui-viewer-session PRIVATE viewermcp.cpp viewermcp.h viewermcpoptions.cpp)
    target_link_libraries(a2ui-viewer-session PUBLIC A2uiMcp A2uiMcpQuick)
    target_compile_definitions(a2ui-viewer-session PUBLIC A2UI_HAS_MCP=1)
else()
    target_compile_definitions(a2ui-viewer-session PUBLIC A2UI_HAS_MCP=0)
endif()
